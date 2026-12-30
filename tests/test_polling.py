#!/usr/bin/env python3
"""Exercise the actual polling worker against local diagnostic servers."""
from contextlib import contextmanager
from pathlib import Path
import select
import socket
import subprocess
import sys
import tempfile
import time
import unittest

from test_e2e_moip import (FakeGmtpB0909Server, FakeMoipServer, _make_shared_ecu_reply,
                           make_gmtp_diag_reply, make_gmtp_fblock_error)

HOST = Path(__file__).resolve().parents[1] / "out/build/host/test_sd_plugin_host"


class Observed:
    def __init__(self):
        super().__init__()
        self.active = 0
        self.reads = []
        self.stall = False

    def _handle_client(self, conn):
        with self.lock:
            self.active += 1
        try:
            if self.stall:
                with conn:
                    conn.settimeout(5)
                    while conn.recv(512):
                        pass
            else:
                super()._handle_client(conn)
        except OSError:
            pass
        finally:
            with self.lock:
                self.active -= 1

    def _read_frame(self, conn):
        f = super()._read_frame(conn)
        if f and len(f) >= 15 and f[2] == 2 and f[8:10] == b"\x00\x50":
            with self.lock:
                self.reads.append((self.accept_count, f[14:]))
        return f

    def stop(self):
        self.stop_ev.set()
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        super().stop()


class Moip(Observed, FakeMoipServer):
    pass


class Gmtp(Observed, FakeGmtpB0909Server):
    pass


class NativeRoute(Gmtp):
    """An mtp03 handshake can succeed even if all ECU reads time out."""
    mode = "silent"

    def _read_frame(self, conn):
        while True:
            f = super()._read_frame(conn)
            if not f or len(f) < 15 or f[2] != 2 or f[8:10] != b"\x00\x50":
                return f
            if self.mode == "normal" or (self.mode == "gateway" and f[13] != 0x12):
                return f
            if self.mode == "f190":
                if f[13] == 0x12 and f[14:] in (b"\x1a\x80", b"\x22\xf1\x50"):
                    continue
                if f[14:] != b"\x22\xf1\x90":
                    return f
                conn.sendall(make_gmtp_diag_reply(0x0100, f[12], f[13],
                                                  bytes.fromhex("62 F1 90") + b"\xab"*17))


class AlternateRoute(Moip):
    silent = False

    def __init__(self):
        super().__init__()
        self.only_fa = self.pending_sent_once = True

    def _make_ecu_reply(self, ecu, req):
        return None if self.silent else super()._make_ecu_reply(ecu, req)


class GmtpRouteFailure(Gmtp):
    """The local CIC keeps responding when both vehicle routes fail."""
    broken = False

    def __init__(self):
        super().__init__()
        self.msv80_real_only = True

    def _read_frame(self, conn):
        while True:
            f = super()._read_frame(conn)
            if not f or len(f) < 15 or f[2] != 2 or f[8:10] != b"\x00\x50":
                return f
            tester, ecu = f[12], f[13]
            if self.broken and self.accept_count == 1 and ecu in (0x12, 0x60):
                conn.sendall(make_gmtp_fblock_error(0x0100, tester))
            elif ecu == 0x60 and f[14:] == b"\x21\x21":
                conn.sendall(make_gmtp_diag_reply(0x0100, tester, ecu,
                                                  b"\x7f\x21\x31"))
            elif ecu == 0x12 and f[14:] == b"\x22\x40\x00" and self.accept_count > 1:
                block = bytearray(_make_shared_ecu_reply(ecu, f[14:]))
                block[19] = 191
                conn.sendall(make_gmtp_diag_reply(0x0100, tester, ecu, bytes(block)))
            else:
                return f


class SharedBlockRoute(Gmtp):
    """#20: one Siemens block feeds all three engine rows while KOMBI stays live."""
    def __init__(self):
        super().__init__()
        self.msv80_real_only = True
        self.responses = []
        self.failures = []

    def _read_frame(self, conn):
        while True:
            f = super()._read_frame(conn)
            if not f or len(f) < 15 or f[2] != 2 or f[8:10] != bytes.fromhex('0050') or f[13] != 0x12:
                return f
            if f[14:] == bytes.fromhex('1A80'):
                ident = bytearray(31)
                ident[:2] = bytes.fromhex('5A80')
                ident[18] = 4
                reply = bytes(ident)
            elif f[14:] == bytes.fromhex('224000'):
                item = self.responses.pop(0) if self.responses else 'ok'
                if item != 'ok':
                    self.failures.append(self.accept_count)
                if item == 'route':
                    conn.sendall(make_gmtp_fblock_error(0x0100, f[12], 4, 12))
                    continue
                if item == 'timeout':
                    continue
                if item == 'ok':
                    # Retain only the three sample fields from the owner's last two groups.
                    block = bytearray(47)
                    block[:3] = bytes.fromhex('624000')
                    rpm, block[19], block[30] = ((875, 138, 128) if self.accept_count == 1
                                                else (1229, 146, 136))
                    block[10:12] = rpm.to_bytes(2, 'big')
                    reply = bytes(block)
                else:
                    reply = bytes([0x7f, 0x22, item])
            else:
                return f
            conn.sendall(make_gmtp_diag_reply(0x0100, f[12], 0x12, reply))


class IntermittentCar(Moip):
    """Only the Siemens block, KOMBI fuel and local CIC voltage work."""
    state = "idle"

    def _make_ecu_reply(self, ecu, req):
        key = req.hex()
        if ecu == 0x63 and key == "22170c":
            return bytes.fromhex("62 17 0C 39 6C")  # Local 14.7 V
        if ecu == 0x12 and key == "1a80":
            ident = bytearray(31)
            ident[:2] = bytes.fromhex("5A80")
            ident[18] = 4
            return bytes(ident)
        if ecu not in (0x12, 0x60) or key == "1a80":
            return super()._make_ecu_reply(ecu, req)
        if self.state == "stuck":
            if self.accept_count == 1:
                return None  # The socket and the CIC voltage service still work.
            self.state = "back"
        if self.state == "engine_silent" and ecu == 0x12:
            return None
        if self.state == "gap":
            return bytes((127, req[0], 0x22))
        if ecu == 0x12 and key == "224000":
            block = bytearray(super()._make_ecu_reply(ecu, req))
            if self.state == "back":
                block[19], block[30] = 191, 186  # 95 C and 91 C
                block[10:12] = bytes.fromhex("06A4")  # 1700 rpm
            return bytes(block)
        if ecu == 0x60 and key == "210a":
            block = bytearray(super()._make_ecu_reply(ecu, req))
            if self.state == "back":
                block[8:10] = bytes.fromhex("0700")  # 14.0 L
            return bytes(block)
        return bytes((127, req[0], 0x31))


class N62(Moip):
    """Issue 11 replay. Only signal bytes, protocol IDs and ECU family retained."""
    family = b"7Q"
    length = 55

    def _make_ecu_reply(self, ecu, req):
        key = req.hex()
        if ecu == 0x60 and key == "2121":
            return bytes.fromhex("612138E4")
        if ecu == 0x60 and key == "210a":
            return bytes.fromhex("610A0000000000001A6D01")
        if ecu != 0x12:
            return super()._make_ecu_reply(ecu, req)
        if key == "1a80":
            ident = bytearray(31)
            ident[:14] = bytes.fromhex("5A8000000760092300220020") + self.family
            ident[18] = 8
            return bytes(ident)
        if key == "224000":
            frame = bytearray(self.length)
            frame[:3] = bytes.fromhex("624000")
            frame[10:12] = bytes.fromhex("08F4")
            frame[17:19] = bytes.fromhex("588A")
            return bytes(frame)
        return bytes((127, req[0], 17))


class Mss60(Moip):
    """#14, E92 M3. Keep only identity fields used for profile selection."""
    ident = bytes.fromhex("5A80 0000 07854317 0000 0000 4A5A 00000000 56") + bytes(12)
    rpm = "2CF0020102580001"
    coolant = "2CF0020102580201"
    oil = "2CF0020102581C01"
    clear_ack = "6CF004"
    define_ack = "6CF00201"
    first_clear = None
    fuel = "1A9B"

    def __init__(self):
        super().__init__()
        # One F0 definition at a time. All three reads have the same 61 F0 prefix.
        self.words = {self.rpm: "0322", self.coolant: "0E3A", self.oil: "0EB2"}
        self.fail = {}
        self.cleared = False
        self.selected = None
        self.reads_by_id = []
        self.bad_sequence = []

    def _make_ecu_reply(self, ecu, req):
        key = req.hex().upper()
        if ecu == 0x60 and key == "2121":
            return bytes.fromhex("61213921")
        if ecu == 0x60 and key == "210A":
            return bytes.fromhex("610A 0FC0 0AB6 1A76 " + self.fuel + " 01")
        if ecu != 0x12:
            return super()._make_ecu_reply(ecu, req)
        if key == "1A80":
            return self.ident
        if key == "2CF004":
            self.selected = None
            self.cleared = key not in self.fail
            ack, self.first_clear = self.first_clear or self.clear_ack, None
            return bytes.fromhex(self.fail.get(key, ack))
        if key in self.words:
            if not self.cleared:
                self.bad_sequence.append(key)
            self.cleared = False
            self.selected = key if key not in self.fail else None
            return bytes.fromhex(self.fail.get(key, self.define_ack))
        if key == "21F0":
            if not self.selected:
                self.bad_sequence.append(key)
                return bytes.fromhex("61F0 0E20")  # Plausible stale word after a failed definition.
            self.reads_by_id.append(self.selected)
            word = self.words[self.selected]
            self.selected = None
            return bytes.fromhex("61F0" + word)
        return bytes((0x7F, req[0], 0x12))


class M57(Moip):
    """#9. Nonidentifying 1A80 fields and the 4000 filler pattern.
    All 2C10 data below are synthetic, not measurements from the car."""
    exact = True
    mode = "normal"

    def _make_ecu_reply(self, ecu, req):
        if ecu == 0x60 and req == bytes.fromhex("2121"):
            return bytes.fromhex("6121320D")
        if ecu == 0x60 and req == bytes.fromhex("210A"):
            return bytes.fromhex("610A03B3000003B302FC01")
        if ecu != 0x12:
            return super()._make_ecu_reply(ecu, req)
        if req == bytes.fromhex("1A80"):
            r = bytearray(60)
            r[:12] = bytes.fromhex("5A8000000781115100060060")
            r[18] = 8
            r[33:37] = bytes.fromhex("04718490")
            if not self.exact:
                r[36] ^= 1
            return bytes(r)
        if req == bytes.fromhex("224000"):
            return bytes.fromhex("624000") + bytes([255])*33 + bytes(10) + b"\xa4"
        frames = {
            "2c10009e0095": "6C10 1680 0E76",  # 720 rpm, 12 C
            "2c10009e": "6C10 1680",
            "2c100095": "6C10 0E76",
            "2c100005": "6C10 0035",
            "2c1000c1": "6C10 1800",           # 53 C
            "2c1000e5": "6C10 0000",           # stationary
        }
        key = req.hex()
        if self.mode == "partial" and key == "2c10009e0095":
            return bytes.fromhex("6C10 1680 FFFF")
        if self.mode == "fallback" and key in ("2c10009e0095", "2c100095"):
            return bytes([127, req[0], 18])
        if self.mode == "invalid" and key in frames:
            return bytes.fromhex("6C10 FFFF FFFF" if len(req) == 6 else "6C10 FFFF")
        if key in frames:
            return bytes.fromhex(frames[key])
        return bytes([127, req[0], 18])


class Dde7Kwp(M57):
    """Synthetic ECU identity. Primary read responses from issue #2."""
    variant = b"XY"
    index = 0x20

    def _make_ecu_reply(self, ecu, req):
        if ecu != 0x12:
            return super()._make_ecu_reply(ecu, req)
        if req == bytes.fromhex("1A80"):
            ident = bytearray(60)
            ident[:2] = bytes.fromhex("5A80")
            ident[11] = self.index
            ident[12:14] = self.variant
            ident[18] = 8
            return bytes(ident)
        frames = {"2c1018810547": "6C10 068B 4516", "2c100458": "6C10 451A", "2c10000d": "6C10 00"}
        if self.mode == "fallback":
            # Synthetic malformed primary pair, alternate block and missing oil channel.
            frames = {"2c1018810547": "6C10 068B 45", "2c10000c0005": "6C10 0CE4 74",
                      "2c100458": "6C10 FFFF", "2c10000d": "6C10 FF"}
        if req.hex() in frames:
            return bytes.fromhex(frames[req.hex()])
        return bytes((127, req[0], 18))


class E90N47(Gmtp):
    """Issue 13 model. Synthetic D71N47C0 identity and engine-off/on frames.
    A stalled route requires a new connection and a fresh identity request.
    The cluster can keep answering throughout the engine outage.
    """
    state = "off"
    stalled_session = 0
    after_reopen = "running"

    def stall_engine(self):
        self.stalled_session = self.accept_count
        self.state = "stalled"

    def _read_frame(self, conn):
        while True:
            f = super()._read_frame(conn)
            if not f or len(f) < 15 or f[2] != 2 or f[8:10] != b"\x00\x50":
                return f
            tester, ecu, req = f[12], f[13], f[14:]
            key = req.hex()
            if ecu == 0x18:  # manual gearbox, no EGS
                continue
            if ecu == 0x60 and key == "2121":
                reply = bytes.fromhex("6121 300C")  # 12.3 V
            elif ecu == 0x60 and key == "210a":
                reply = bytes.fromhex("610A0000000000000ACD01")  # 21.6 L
            elif ecu == 0x12:
                if self.state == "silent":
                    continue
                if self.state == "stalled":
                    if self.accept_count <= self.stalled_session or key != "1a80":
                        continue
                    self.state = self.after_reopen
                if key == "1a80":
                    ident = bytearray(60)
                    ident[:2], ident[11:14], ident[18] = b"\x5a\x80", b"\x40WB", 8
                    if self.state == "different":
                        ident[11] = 0x20  # complete WB/20, not covered by the KWP map
                    reply = bytes(ident[:19] if self.state.startswith("short") else ident)
                elif self.state == "oil_only" and key == "2c100458":
                    continue
                elif self.state == "short_rpm" and key == "22f40c":
                    reply = bytes.fromhex("62 F4 0C 0C80")  # 800 rpm, but no temperatures
                elif self.state.startswith("short") or self.state in ("nrc", "different"):
                    reply = bytes([127, req[0], 0x22])
                elif key == "2c1018810547":
                    reply = bytes.fromhex("6C10 0000 39D0" if self.state == "off" else "6C10 0618 3F48")
                elif key == "2c100458":
                    reply = bytes.fromhex("6C10 3A34" if self.state == "off" else "6C10 3DB8")
                elif key == "2c10000d":
                    reply = bytes.fromhex("6C10 00")
                else:
                    reply = bytes([127, req[0], 0x31])
            else:
                return f
            conn.sendall(make_gmtp_diag_reply(0x0100, tester, ecu, reply))


class FSeriesDiesel(M57):
    """Synthetic UDS DDE. Reject petrol and KWP reads even if they look plausible."""
    diag = "0F17B8"
    standard = True

    def _make_ecu_reply(self, ecu, req):
        if ecu != 0x12:
            return super()._make_ecu_reply(ecu, req)
        key = req.hex()
        if key == "22f150":
            return bytes.fromhex("62F150" + self.diag)
        if key == "224000":
            frame = bytearray(47)
            frame[:3] = bytes.fromhex("624000")
            frame[22] = 160  # Decodes as 72 C on a petrol DME.
            return bytes(frame)
        frames = {"22f405": "62F40572", "22f45c": "62F45C76", "22f40c": "62F40C0CE4",
                  "22f40d": "62F40D00"}
        if self.standard and key in frames:
            return bytes.fromhex(frames[key])
        return bytes((127, req[0], 0x31))


class Unavailable(Moip):
    def _handle_client(self, conn):
        conn.close()


class Exclusive(Moip):
    """A diagnostic service with room for just one client."""
    def _handle_client(self, conn):
        with self.lock:
            if self.active:
                conn.close()
                return
        super()._handle_client(conn)


class Polling(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        self.setting = self.path / "poll_bg.cfg"

    def server(self, cls=Moip):
        srv = cls()
        srv.start()
        self.addCleanup(srv.stop)
        return srv

    @contextmanager
    def plugin(self, srv, other_port=0, native_port=0):
        with subprocess.Popen([str(HOST), "--polling", str(srv.port),
                               str(self.path), str(other_port), str(native_port)],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              text=True, encoding="utf-8") as p:
            def send(cmd="?"):
                p.stdin.write(cmd)
                p.stdin.flush()
                self.assertTrue(select.select([p.stdout], [], [], 3)[0], "UI stalled")
                parts = p.stdout.readline().rstrip("\n").split("|")
                self.assertEqual(len(parts), 4, parts)
                return parts
            try:
                self.wait(lambda: send()[3], "initial UI")
                yield send
            finally:
                if p.poll() is None:
                    try:
                        p.communicate("Q", timeout=4)
                    except subprocess.TimeoutExpired:
                        p.kill()
                        self.fail("destroy blocked")
                self.assertEqual(p.returncode, 0)

    def wait(self, predicate, label, timeout=6):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if predicate():
                return
            time.sleep(0.02)
        self.fail("Timed out waiting for " + label)

    def quiet(self, srv, expected):
        time.sleep(0.52)
        self.assertEqual((srv.accept_count, srv.active), (expected, 0))

    def test_recover_after_lost_readings(self):
        srv = self.server(IntermittentCar)
        (self.path / "top_bar.cfg").write_bytes(b"2\n")
        (self.path / "split_bar.cfg").write_bytes(b"1\n")
        with self.plugin(srv) as send:
            send("F")
            send("R")
            self.wait(lambda: "92 °C" in send()[3] and "14.8 L" in send("D")[3],
                      "initial block and fuel")
            self.assertEqual(send()[1:3], ["88°C", "1"])
            start = len(srv.requests_seen)
            srv.state = "gap"
            # Wait for the two alternate fuel reads after losing the lock.
            self.wait(lambda: srv.requests_seen[start:].count((0x60, "22D10D")) >= 2,
                      "lost locks", 5)
            self.assertIn("14.7 V", send("D")[2])
            self.assertIn("210 km", send("D")[3])
            srv.state = "back"
            self.wait(lambda: "95 °C" in send()[3] and "14.0 L" in send("D")[3],
                      "new coolant and fuel after the interruption", 5)
            oil, rpm, volt, fuel = send("D")
            self.assertIn("91 °C", oil)
            self.assertIn("1700 rpm", rpm)
            self.assertIn("14.7 V", volt)
            self.assertIn("210 km", fuel)
            self.assertEqual(send()[1:3], ["91°C", "1"])
            self.assertEqual(send("S"), ["95", "91", "1700", "14.0"])
            self.assertEqual(srv.accept_count, 1)
            self.assertFalse(srv.forbidden_seen)
            self.assertFalse(any(req == "225805" for _, req in srv.requests_seen))

    def test_recover_silent_session(self):
        srv = self.server(IntermittentCar)
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "92 °C" in send()[3] and "14.8 L" in send("D")[3],
                      "initial connected car")
            srv.state = "stuck"
            self.wait(lambda: "95 °C" in send()[3] and "14.0 L" in send("D")[3],
                      "new session after sustained engine and cluster silence", 12)
            self.assertEqual(srv.accept_count, 2)
            self.assertIn("1700 rpm", send("D")[1])
            self.assertFalse(srv.forbidden_seen)

    def test_recover_gmtp_vehicle_route(self):
        srv = self.server(GmtpRouteFailure)
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "92 °C" in send()[3] and "14.8 L" in send("D")[3],
                      "initial GMTP readings")
            self.assertIn("14.2 V", send("D")[2])
            start = len(srv.reads)
            srv.broken = True
            self.wait(lambda: "95 °C" in send()[3], "new GMTP diagnostic route", 7)
            self.assertEqual(srv.accept_count, 2)
            # A route failure should be handled before ten misses unlock
            # the known MSV80 block and cause another full PID search.
            lost = [r for n, r in srv.reads[start:] if n == 1]
            self.assertLess(lost.count(bytes.fromhex("224000")), 10)
            self.assertIn("reopening diagnostic session", (self.path / "sdata.log").read_text())
            self.assertFalse(srv.forbidden_seen)
            self.assertFalse(srv.bad_ctrl_seen)

    def test_issue20_lost_block_only(self):
        srv = self.server(SharedBlockRoute)
        with self.plugin(srv) as send:
            send('F')
            self.wait(lambda: '55 °C' in send()[3] and '14.8 L' in send('D')[3], 'initial shared sample')
            self.assertIn('48 °C', send('D')[0])
            self.assertIn('875 rpm', send('D')[1])
            srv.responses = ['route', 0x12, 'timeout'] + ['route'] * 16
            self.wait(lambda: srv.accept_count >= 2, 'Siemens block recovery with live cluster', 6)
            self.assertEqual(srv.failures[:3], [1, 1, 1])
            self.assertEqual(srv.failures.count(1), 3)
            srv.responses = []
            self.wait(lambda: '61 °C' in send()[3] and '1229 rpm' in send('D')[1], 'fresh engine values')
            self.assertIn('54 °C', send('D')[0])
            self.assertIn('14.8 L', send('D')[3])
            srv.responses = [0x12] * 5
            self.wait(lambda: not srv.responses, 'second short loss')
            self.wait(lambda: '1229 rpm' in send('D')[1], 'after cooldown')
            self.assertEqual(srv.accept_count, 2)
            self.assertFalse(srv.forbidden_seen or srv.bad_ctrl_seen)

    def test_issue20_brief_errors_keep_route(self):
        srv = self.server(SharedBlockRoute)
        with self.plugin(srv) as send:
            send('F')
            self.wait(lambda: '875 rpm' in send('D')[1], 'initial engine sample')
            srv.responses = ['route', 0x12, 'ok', 0x12, 'route', 'ok', 0x31, 0x31, 0x31, 'ok']
            self.wait(lambda: not srv.responses, 'intermittent replies')
            self.assertEqual(srv.accept_count, 1)
            self.assertIn('14.8 L', send('D')[3])
            self.assertFalse(srv.forbidden_seen or srv.bad_ctrl_seen)

    def test_one_silent_ecu_keeps_other_readings(self):
        srv = self.server(IntermittentCar)
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "92 °C" in send()[3] and "14.8 L" in send("D")[3],
                      "initial connected car")
            start = len(srv.requests_seen)
            srv.state = "engine_silent"
            self.wait(lambda: srv.requests_seen[start:].count((0x60, "210A")) >= 5,
                      "cluster while engine unavailable", 9)
            self.assertIn("14.7 V", send("D")[2])
            self.assertIn("14.8 L", send("D")[3])
            srv.state = "back"
            self.wait(lambda: "95 °C" in send()[3], "resumed on same session")
            self.assertEqual(srv.accept_count, 1)

    def test_issue11_n62(self):
        srv = self.server(N62)
        with self.plugin(srv) as send:
            self.wait(lambda: (0x60, "210A") in srv.requests_seen, "background polling")
            send("F")
            self.wait(lambda: "52.8 L" in send("D")[3], "KOMBI")
            self.assertIn("55 °C", send()[3])
            self.assertIn("Background polling", send()[0])
            oil, rpm, volt, fuel = send("D")
            self.assertIn("--", oil)
            self.assertIn("573 rpm", rpm)
            self.assertIn("14.5 V", volt)
            self.assertIn("52.8 L", fuel)
            self.assertFalse(srv.forbidden_seen)
            self.assertEqual({s for e,s in srv.requests_seen if e == 0x12}, {"1A80", "224000"})
            self.assertIn("背景", send("L")[0])
            self.assertEqual((self.path / "lang.cfg").read_text(), "tw\n")
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "573 rpm" in send("D")[1], "restart")
            self.assertIn("背景", send()[0])

    def test_issue11_russian(self):
        # A fresh N62_TUE2 starts in English. The language is local to Sport Data.
        srv = self.server(N62)
        saved = self.path / "lang.cfg"
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "573 rpm" in send("D")[1], "E70 cold sample")
            self.assertIn("Background polling", send()[0])
            self.assertIn("背景", send("L")[0])
            self.assertIn("Фоновый опрос", send("L")[0])
            self.assertEqual(saved.read_bytes(), b"ru\n")
            self.assertIn("Темп. ОЖ", send()[3])
            self.assertIn("55 °C", send()[3])
            oil, rpm, voltage, fuel = send("D")
            for row, label, value in ((oil, "Темп. масла", "--"), (rpm, "Обороты", "573 об/мин"),
                                      (voltage, "Напряжение", "14.5 В"), (fuel, "Топливо", "52.8 л")):
                self.assertIn(label, row)
                self.assertIn(value, row)
            self.assertIn("Выкл.", send("P")[0])
            self.assertIn("Вкл.", send("P")[0])
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "573 об/мин" in send("D")[1], "Russian after restart")
            self.assertIn("Фоновый опрос", send()[0])
            self.assertIn("后台", send("L")[0])
            self.assertIn("Background polling", send("L")[0])
            self.assertEqual(saved.read_bytes(), b"en\n")
        self.assertEqual({s for e, s in srv.requests_seen if e == 0x12}, {"1A80", "224000"})
        self.assertFalse(srv.forbidden_seen)

    def test_ru_en_only(self):
        class Offline:
            port = 0

        self.setting.write_bytes(b"0\n")
        marker = self.path / "ru_en.on"
        marker.touch()
        saved = self.path / "lang.cfg"
        for key in (None, b"zh", b"zh-TW", b"tw", b"0", b"2", b"ru", b"en", b"1"):
            with self.subTest(config=key):
                if key is None:
                    saved.unlink(missing_ok=True)
                else:
                    saved.write_bytes(key)
                first = "Background polling" if key in (b"en", b"1") else "Фоновый опрос"
                other = "Фоновый опрос" if first == "Background polling" else "Background polling"
                with self.plugin(Offline()) as send:
                    self.assertIn(first, send()[0])
                    self.assertIn(other, send("L")[0])
                    self.assertIn(first, send("L")[0])
                with self.plugin(Offline()) as send:
                    self.assertIn(first, send()[0])
        marker.unlink()
        saved.write_bytes(b"ru")
        with self.plugin(Offline()) as send:
            self.assertIn("后台", send("L")[0])

    def test_russian_language_config(self):
        class Offline:
            port = 0
        self.setting.write_bytes(b"0\n")
        for key in (b"ru", b"RU\r\n", b"\xef\xbb\xbf  ru-RU\n", b"ru_RU", b"3\n"):
            with self.subTest(config=key):
                (self.path / "lang.cfg").write_bytes(key)
                with self.plugin(Offline()) as send:
                    self.assertIn("Фоновый опрос", send()[0])
                    self.assertIn("Выкл.", send()[0])
                    self.assertIn("后台", send("L")[0])

    def test_issue11_guard(self):
        for family, size in ((b"5Q", 55), (b"7Q", 54), (b"7Q", 56)):
            with self.subTest(family=family, size=size):
                srv = self.server(N62)
                srv.family, srv.length = family, size
                with self.plugin(srv) as send:
                    send("F")
                    self.wait(lambda: "52.8 L" in send("D")[3], "KOMBI")
                    self.assertIn("--", send()[3])
                    self.assertIn("--", send("D")[1])
                    if family != b"7Q":
                        self.assertIn("开启", send()[0])
                        self.assertIn((0x12,"225805"), srv.requests_seen)
                    self.assertFalse(srv.forbidden_seen)

    def test_issue11_custom(self):
        srv = self.server(N62)
        custom = b"VOLT=60,2121,2,u16be,1,100,0,90,165,verified,len=4\n"
        (self.path / "pid_map.ini").write_bytes(custom)
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "14.5 V" in send("D")[2], "custom KOMBI")
            self.assertNotIn((0x12, "224000"), srv.requests_seen)
            self.assertIn("--", send("D")[1])
            self.assertEqual((self.path / "pid_map.ini").read_bytes(), custom)

    def test_issue14_warm_replay(self):
        # Actual F0 acknowledgments and measurement words from the #14 warm run.
        # A later photo shows another sample. Do not substitute its readings.
        srv = self.server(Mss60)
        srv.clear_ack = srv.define_ack = "6CF0"
        srv.words = {srv.rpm: "0386", srv.coolant: "0D4B", srv.oil: "0D1C"}
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "902 rpm" in send("D")[1] and "62 °C" in send("D")[0],
                      "recorded MSS60 response words")
            self.assertIn("67 °C", send()[3])
        self.assertFalse(srv.bad_sequence)
        self.assertEqual(srv.reads_by_id[:3], [srv.rpm, srv.coolant, srv.oil])

    def test_issue14_mss60(self):
        root = Path(__file__).resolve().parents[1]
        for source, rpm in (("assets/sdata/pid_map.ini", 802),
                            ("profiles/pid_maps/e9x_m3_e60_m5_s65_s85.ini", 9000)):
            with self.subTest(source=source):
                original = (root / source).read_bytes()
                (self.path / "pid_map.ini").write_bytes(original)
                srv = self.server(Mss60)
                srv.words[srv.rpm] = f"{rpm:04X}"
                with self.plugin(srv) as send:
                    send("F")
                    self.wait(lambda: all(srv.reads_by_id.count(k) >= 2 for k in srv.words),
                              "two independent MSS60 measurements per channel")
                    self.assertIn("91 °C", send()[3])
                    oil, revs, volt, fuel = send("D")
                    self.assertIn("103 °C", oil)
                    self.assertIn(f"{rpm} rpm", revs)
                    self.assertIn("14.6 V", volt)
                    self.assertIn("53.2 L", fuel)
                self.assertFalse(srv.bad_sequence)
                self.assertFalse(srv.forbidden_seen or srv.broadcast_seen)
                self.assertTrue(all(ecu == 0x12 for ecu, q in srv.requests_seen
                                    if q.startswith(("2C", "21F0"))))
                self.assertLessEqual({q for ecu, q in srv.requests_seen if ecu == 0x12},
                                     {"1A80", "22F442", "2CF004", "21F0", *srv.words})
                self.assertEqual((self.path / "pid_map.ini").read_bytes(), original)

    def test_issue14_short_ack(self):
        for ack in ("6CF0", "6CF002"):
            with self.subTest(ack=ack):
                srv = self.server(Mss60)
                srv.first_clear = "7F2C31"  # No F0 definition yet.
                srv.clear_ack, srv.define_ack = "6CF0", ack
                with self.plugin(srv) as send:
                    send("F")
                    self.wait(lambda: "91 °C" in send()[3] and "103 °C" in send("D")[0]
                              and "802 rpm" in send("D")[1], "short acknowledgements")
                steps = [q for ecu, q in srv.requests_seen if ecu == 0x12 and q.startswith(("2CF0", "21F0"))]
                self.assertEqual(steps[0], "2CF004")
                self.assertIn(steps[1], srv.words)
                self.assertEqual(steps[2], "21F0")
                self.assertFalse(srv.bad_sequence)

    def test_issue14_identity_guard(self):
        ident = Mss60.ident
        for label, data in (("short", ident[:-1]), ("long", ident + b"\x00"),
                            ("part", ident[:7] + b"\x18" + ident[8:]),
                            ("variant", ident[:12] + b"JY" + ident[14:]),
                            ("diag", ident[:11] + b"\x01" + ident[12:]),
                            ("vendor", ident[:18] + b"\x55" + ident[19:])):
            with self.subTest(label=label):
                srv = self.server(Mss60)
                srv.ident = data
                with self.plugin(srv) as send:
                    send("F")
                    self.wait(lambda: "53.2 L" in send("D")[3], "KOMBI")
                    self.assertIn("--", send()[3])
                self.assertFalse(any(q.startswith(("2CF0", "21F0")) for _, q in srv.requests_seen))

    def test_issue14_keep_custom(self):
        template = Path(__file__).resolve().parents[1] / "profiles/pid_maps/e9x_m3_e60_m5_s65_s85.ini"
        custom = template.read_bytes().replace(b",9000,", b",8800,")
        (self.path / "pid_map.ini").write_bytes(custom)
        srv = self.server(Mss60)
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "53.2 L" in send("D")[3], "custom map KOMBI")
            self.assertIn("--", send("D")[1])
        self.assertIn((0x12, "22F40C"), srv.requests_seen)
        self.assertFalse(any(q.startswith(("2CF0", "21F0")) for _, q in srv.requests_seen))
        self.assertEqual((self.path / "pid_map.ini").read_bytes(), custom)

    def test_issue14_background_reidentify(self):
        srv = self.server(Mss60)
        with self.plugin(srv) as send:
            self.wait(lambda: srv.oil in srv.reads_by_id, "first background measurements")
            self.wait(lambda: not srv.active, "MSS60 background release", 9)
            start = len(srv.requests_seen)
            srv.ident = Mss60.ident[:2]
            srv.fuel = "1800"
            srv.words[srv.rpm] = "0400"
            self.wait(lambda: (0x60, "210A") in srv.requests_seen[start:], "second background batch")
            send("F")
            self.wait(lambda: "48.0 L" in send("D")[3], "KOMBI despite short identity")
            self.assertIn((0x12, "1A80"), srv.requests_seen[start:])
            self.assertFalse(any(q.startswith(("2CF0", "21F0")) for _, q in srv.requests_seen[start:]))

            # A complete positive identity must precede all F0 queries after the gap.
            start = len(srv.requests_seen)
            srv.ident = Mss60.ident
            self.wait(lambda: "1024 rpm" in send("D")[1], "new value after yield")
            requests = [q for ecu, q in srv.requests_seen[start:] if ecu == 0x12]
            self.assertLess(requests.index("1A80"), requests.index("2CF004"))

            # A different DME after reconnect cannot inherit the previous F0 session.
            send("P")
            send("B")
            self.wait(lambda: not srv.active, "foreground release")
            start = len(srv.requests_seen)
            srv.ident = srv.ident[:7] + b"\x18" + srv.ident[8:]
            send("F")
            self.wait(lambda: (0x60, "210A") in srv.requests_seen[start:], "KOMBI after DME change")
            self.wait(lambda: "--" in send("D")[1], "discarded MSS60 reading")
            self.assertIn((0x12, "1A80"), srv.requests_seen[start:])
            self.assertFalse(any(q.startswith(("2CF0", "21F0")) for _, q in srv.requests_seen[start:]))
            self.assertFalse(srv.bad_sequence)

    def test_issue14_read_timeout(self):
        class Timeout(Mss60):
            def _make_ecu_reply(self, ecu, req):
                if ecu == 0x12 and self.accept_count == 1 and req.hex() == "21f0":
                    return None
                return super()._make_ecu_reply(ecu, req)

        srv = self.server(Timeout)
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "91 °C" in send()[3] and "103 °C" in send("D")[0]
                      and "802 rpm" in send("D")[1], "new session after lost F0 read")
            first = [q.hex() for i, q in srv.reads if i == 1]
            self.assertEqual(first.count("21f0"), 1)
            self.assertIn("210a", first)
            self.assertEqual(srv.accept_count, 2)
            self.assertFalse(srv.bad_sequence)

    def test_issue14_invalid_data(self):
        srv = self.server(Mss60)
        # 9001 rpm, truncated coolant and an oil frame with a valid first word but wrong size.
        srv.words.update({srv.rpm: "2329", srv.coolant: "0E", srv.oil: "0EB2FFFF"})
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: len(srv.reads_by_id) >= 3 and "53.2 L" in send("D")[3], "invalid F0 data")
            self.assertEqual(set(srv.reads_by_id), set(srv.words))
            self.assertIn("--", send()[3])
            oil, rpm, volt, _ = send("D")
            self.assertIn("--", oil)
            self.assertIn("--", rpm)
            self.assertIn("14.6 V", volt)

    def test_issue14_wrong_ack(self):
        for request, reply in (("2CF004", "7F2C12"), (Mss60.oil, "7F2C31"), (Mss60.oil, "6CF00202")):
            with self.subTest(request=request, reply=reply):
                srv = self.server(Mss60)
                srv.fail[request] = reply
                with self.plugin(srv) as send:
                    send("F")
                    self.wait(lambda: (0x12, request) in srv.requests_seen and
                              srv.requests_seen.count((0x60, "210A")) >= 2 and "53.2 L" in send("D")[3],
                              "rejected MSS60 setup and intact KOMBI")
                    self.assertIn("--", send("D")[0])
                self.assertFalse(srv.bad_sequence)
                self.assertNotIn(srv.oil, srv.reads_by_id)

    def test_issue2_e84(self):
        srv = self.server(Dde7Kwp)
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "5.9 L" in send("D")[3], "KOMBI")
            send("R")
            self.assertIn("76 °C", send()[3])
            oil, rpm, volt, fuel = send("D")
            self.assertIn("76 °C", oil)
            self.assertIn("837 rpm", rpm)
            self.assertIn("0 km/h", volt)
            self.assertIn("12.8 V", volt)
            self.assertFalse(srv.forbidden_seen)
            self.assertEqual({s for e, s in srv.requests_seen if e == 0x12},
                             {"1A80", "22F442", "2C1018810547", "2C100458", "2C10000D"})

    def test_issue2_dde7_fallback(self):
        srv = self.server(Dde7Kwp)
        srv.variant, srv.index, srv.mode = b"WD", 0x30, "fallback"
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "5.9 L" in send("D")[3], "KOMBI")
            send("R")
            self.assertIn("76 °C", send()[3])
            oil, rpm, volt, fuel = send("D")
            self.assertIn("--", oil)
            self.assertIn("825 rpm", rpm)
            self.assertNotIn("km/h", volt)
            self.assertIn((0x12, "2C10000C0005"), srv.requests_seen)
            self.assertNotIn((0x12, "224000"), srv.requests_seen)

    def test_issue2_dde7_guard(self):
        for custom in (False, True):
            with self.subTest(custom=custom):
                srv = self.server(Dde7Kwp)
                if custom:
                    (self.path / "pid_map.ini").write_text("VOLT=60,2121,2,u16be,1,100,0,90,165,len=4\n")
                else:
                    srv.variant, srv.index = b"WB", 0x20  # No verified block for D71N47B0.
                with self.plugin(srv) as send:
                    send("F")
                    self.wait(lambda: "12.8 V" in send("D")[2], "KOMBI")
                    self.assertFalse(any(s.startswith("2C10") for _, s in srv.requests_seen))
                    self.assertEqual((0x12, "224000") in srv.requests_seen, not custom)

    def check_n47_running(self, send, timeout):
        self.wait(lambda: "62 °C" in send()[3] and "780 rpm" in send("D")[1]
                  and "58 °C" in send("D")[0],
                  "fresh DDE7 data without a CIC reboot", timeout)
        oil, rpm, volt, fuel = send("D")
        self.assertIn("58 °C", oil)
        self.assertIn("12.3 V", volt)
        self.assertIn("21.6 L", fuel)
        self.assertIn("62°C", send()[1])

    def test_issue13_late_dde_on_native_gateway(self):
        tcp, car = self.server(), self.server(E90N47)
        car.state = "silent"
        with self.plugin(tcp, native_port=car.port) as send:
            send("F")
            send("W")
            self.wait(lambda: "21.6 L" in send("D")[3], "KOMBI only", 9)
            self.assertIn("route=0x40", (self.path / "sdata.log").read_text())
            self.assertIn("--", send()[3])
            start = len(car.reads)
            car.state = "running"
            self.check_n47_running(send, 10)
            requests = [req.hex() for _, req in car.reads[start:]]
            self.assertEqual(requests.count("1a80"), 1)
            self.assertLess(requests.index("1a80"), requests.index("2c1018810547"))
            self.assertNotIn("224000", requests)
            self.assertEqual((tcp.accept_count, car.accept_count), (0, 1))

    def test_issue13_incomplete_identity(self):
        tcp, car = self.server(), self.server(E90N47)
        car.state = "short"
        with self.plugin(tcp, native_port=car.port) as send:
            send("F")
            send("W")
            self.wait(lambda: "21.6 L" in send("D")[3], "KOMBI without full identity")
            self.assertFalse(any(r.startswith(b"\x2c\x10") for _, r in car.reads))
            car.state = "running"
            self.check_n47_running(send, 10)
            self.assertEqual((tcp.accept_count, car.accept_count), (0, 1))

    def test_issue13_partial_generic_read_does_not_hide_late_dde(self):
        tcp, car = self.server(), self.server(E90N47)
        car.state = "short_rpm"
        with self.plugin(tcp, native_port=car.port) as send:
            send("F")
            send("W")
            self.wait(lambda: "800 rpm" in send("D")[1], "generic RPM without temperatures")
            self.assertIn("--", send()[3])
            car.state = "running"
            self.check_n47_running(send, 10)
            self.assertEqual((tcp.accept_count, car.accept_count), (0, 1))

    def test_issue13_conflicting_full_identity_stops_kwp(self):
        tcp, car = self.server(), self.server(E90N47)
        car.after_reopen = "different"
        with self.plugin(tcp, native_port=car.port) as send:
            send("F")
            self.wait(lambda: "48 °C" in send()[3], "valid KWP")
            car.stall_engine()
            self.wait(lambda: sum(n > 1 and q.hex() == "210a" for n, q in car.reads) >= 2,
                      "cluster on the reopened session", 15)
            self.assertFalse(any(n > 1 and q.startswith(b"\x2c\x10") for n, q in car.reads))
            self.assertIn("--", send()[3])
            self.assertIn("21.6 L", send("D")[3])

    def test_issue13_custom_pid_left_alone(self):
        tcp, car = self.server(), self.server(E90N47)
        car.state = "short"
        pid = self.path / "pid_map.ini"
        pid.write_text("VOLT=60,2121,2,u16be,1,100,0,90,165,len=4\n")
        with self.plugin(tcp, native_port=car.port) as send:
            send("F")
            self.wait(lambda: "12.3 V" in send("D")[2], "user map")
            start = len(car.reads)
            car.state = "running"
            time.sleep(5.6)
            self.assertTrue(car.reads[start:])
            self.assertEqual({q.hex() for n, q in car.reads[start:]}, {"2121"})
            self.assertIn("--", send()[3])

    def test_issue13_prolonged_outage_expires_and_limits_reopens(self):
        tcp, car = self.server(), self.server(E90N47)
        with self.plugin(tcp, native_port=car.port) as send:
            send("F")
            send("W")
            self.wait(lambda: "48 °C" in send()[3], "DDE7 at rest")
            car.state = "silent"
            self.wait(lambda: "--" in send()[3] and "--" in send("D")[1], "expired data", 22)
            self.assertIn("--", send("D")[0])
            self.assertIn("21.6 L", send("D")[3])
            self.assertEqual((tcp.accept_count, car.accept_count), (0, 2))
            car.state = "running"
            self.check_n47_running(send, 8)

    def check_n47_stalled_session(self, background):
        tcp, car = self.server(), self.server(E90N47)
        with self.plugin(tcp, native_port=car.port) as send:
            send("F")
            send("W")
            self.wait(lambda: "48 °C" in send()[3] and "49 °C" in send("D")[0], "DDE7 at rest")
            self.assertIn("0 rpm", send("D")[1])
            start = len(car.reads)
            car.stall_engine()
            if background:
                send("B")
                # The hidden RHMI page intentionally stops accepting updates.
                # Inspect the active top bar before returning to that page.
                self.wait(lambda: send()[1] == "62°C", "background top bar recovery", 22)
                self.assertIn("780", send("S")[2])
                send("F")
            self.check_n47_running(send, 15)
            requests = [req.hex() for _, req in car.reads[start:]]
            attempts = requests[:requests.index("1a80")].count("2c1018810547")
            self.assertGreaterEqual(attempts, 3)  # shared RPM/coolant is one read per round
            self.assertLess(attempts, 10)
            self.assertNotIn("224000", requests)
            self.assertEqual(tcp.accept_count, 0)
            if not background:
                self.assertEqual(car.accept_count, 2)

    def test_issue13_engine_only_timeout(self):
        self.check_n47_stalled_session(False)

    def test_issue13_engine_timeout_across_background_batches(self):
        self.check_n47_stalled_session(True)

    def test_issue13_partial_loss_and_nrc_keep_session(self):
        tcp, car = self.server(), self.server(E90N47)
        with self.plugin(tcp, native_port=car.port) as send:
            send("F")
            send("W")
            self.wait(lambda: "48 °C" in send()[3], "DDE7 at rest")
            for state in ("oil_only", "nrc"):
                start = len(car.reads)
                car.state = state
                self.wait(lambda: sum(q.hex() == "210a" for _, q in car.reads[start:]) >= 5,
                          "cluster during " + state, 8)
            car.state = "running"
            self.check_n47_running(send, 5)
            self.assertEqual((tcp.accept_count, car.accept_count), (0, 1))

    def test_f_series_diesel(self):
        for idx, standard in (("0F17B8", True), ("0F1920", False)):
            with self.subTest(idx=idx):
                srv = self.server(FSeriesDiesel)
                srv.diag, srv.standard = idx, standard
                with self.plugin(srv) as send:
                    send("F")
                    self.wait(lambda: "5.9 L" in send("D")[3], "KOMBI")
                    self.assertIn("74 °C" if standard else "--", send()[3])
                    oil, rpm, volt, fuel = send("D")
                    self.assertIn("78 °C" if standard else "--", oil)
                    self.assertIn("825 rpm" if standard else "--", rpm)
                    self.assertIn("12.8 V", volt)
                    if standard:
                        self.assertIn("0 km/h", volt)
                    dme = {s for e, s in srv.requests_seen if e == 0x12}
                    self.assertEqual(dme, {"1A80", "22F150", "22F442", "22F405", "22F45C", "22F40C", "22F40D"})
                    self.assertFalse(srv.forbidden_seen)

    def test_f_series_diesel_bosch_f7(self):
        class BoschF7(FSeriesDiesel):
            standard = False

            def _make_ecu_reply(self, ecu, req):
                if ecu == 0x12 and req.hex() == "1a80":
                    ident = bytearray(31)
                    ident[:2] = bytes.fromhex("5A80")
                    ident[18] = 8
                    return bytes(ident)
                return super()._make_ecu_reply(ecu, req)
        srv = self.server(BoschF7)
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "5.9 L" in send("D")[3], "KOMBI")
            self.assertIn((0x12, "22F150"), srv.requests_seen)
            self.assertNotIn((0x12, "224000"), srv.requests_seen)
            self.assertIn("--", send()[3])

    def test_f_series_diesel_short_ident_on_reconnect(self):
        class ShortIdent(FSeriesDiesel):
            def _make_ecu_reply(self, ecu, req):
                if ecu == 0x12 and self.accept_count > 1:
                    if req.hex() == "1a80":
                        return bytes.fromhex("5A80")
                    if req.hex() == "22f150":
                        return bytes.fromhex("62F1500F17")
                return super()._make_ecu_reply(ecu, req)
        srv = self.server(ShortIdent)
        self.setting.write_bytes(b"0\n")
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "825 rpm" in send("D")[1], "DDE7 identified")
            send("B")
            self.wait(lambda: not srv.active, "release")
            srv.standard = False
            start = len(srv.requests_seen)
            send("F")
            self.wait(lambda: (0x60, "210A") in srv.requests_seen[start:], "second session")
            self.assertNotIn((0x12, "224000"), srv.requests_seen[start:])
            self.assertNotIn("72 °C", send()[3])

    def test_f_series_diesel_most_error(self):
        class UdsOnly(Gmtp):
            def _read_frame(self, conn):
                while True:
                    f = super()._read_frame(conn)
                    if not f or len(f) < 15 or f[2] != 2 or f[13] != 0x12:
                        return f
                    tester, req = f[12], f[14:].hex()
                    if req == "1a80":
                        conn.sendall(make_gmtp_fblock_error(0x0100, tester))
                    elif req == "22f150":
                        conn.sendall(make_gmtp_diag_reply(0x0100, tester, 0x12, bytes.fromhex("62F1500F17B0")))
                    elif req == "22f40c":
                        conn.sendall(make_gmtp_diag_reply(0x0100, tester, 0x12, bytes.fromhex("62F40C0CE4")))
                    else:
                        return f
        srv = self.server(UdsOnly)
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "825 rpm" in send("D")[1], "DDE after MOST error")
            self.assertNotIn(bytes.fromhex("224000"), [q for _, q in srv.reads])

    def test_f10_diesel_over_tcp_fallback(self):
        srv, native = self.server(FSeriesDiesel), self.server(NativeRoute)
        srv.only_fa = True
        with self.plugin(srv, native_port=native.port) as send:
            send("F")
            self.wait(lambda: "825 rpm" in send("D")[1], "F10 DDE over alternate transport")
            self.assertIn("74 °C", send()[3])
            self.assertIn("78 °C", send("D")[0])
            self.assertIn("mtp03 silent", (self.path / "sdata.log").read_text())
            self.assertNotIn((0x12, "224000"), srv.requests_seen)
            self.assertFalse(any(s.startswith("2C") for _, s in srv.requests_seen))
            self.assertFalse(srv.forbidden_seen or native.forbidden_seen)

    def test_f_series_diesel_custom(self):
        srv = self.server(FSeriesDiesel)
        custom = b"VOLT=60,2121,2,u16be,1,100,0,90,165,len=4\n"
        (self.path / "pid_map.ini").write_bytes(custom)
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "12.8 V" in send("D")[2], "custom map")
            self.assertIn("--", send()[3])
            self.assertFalse(any(s.startswith(("2C", "224000", "22F40")) for _, s in srv.requests_seen))
            self.assertEqual((self.path / "pid_map.ini").read_bytes(), custom)

    def test_issue9_log_replay(self):
        class Replay(M57):
            def _make_ecu_reply(self, ecu, req):
                frames = {"2c10009e0095": "6C10 153F 1E22", "2c1000c1": "6C10 1ACE", "2c1000e5": "6C10 0000"}
                if ecu == 0x12 and req.hex() in frames:
                    return bytes.fromhex(frames[req.hex()])
                return super()._make_ecu_reply(ecu, req)
        srv = self.server(Replay)
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "5.9 L" in send("D")[3], "KOMBI")
            self.assertIn("79 °C", send()[3])
            oil, rpm, volt, _ = send("D")
            self.assertIn("65 °C", oil)
            self.assertIn("680 rpm", rpm)
            self.assertIn("0 km/h", volt)
            self.assertNotIn((0x12, "224000"), srv.requests_seen)

    def test_issue9_m57(self):
        srv = self.server(M57)
        default_map = Path(__file__).resolve().parents[1] / "assets/sdata/pid_map.ini"
        (self.path / "pid_map.ini").write_bytes(default_map.read_bytes())
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "5.9 L" in send("D")[3], "KOMBI")
            send("R")
            self.assertIn("12 °C", send()[3])
            oil, rpm, volt, fuel = send("D")
            for text, expected in ((oil, "53 °C"), (rpm, "720 rpm"), (volt, "12.8 V"),
                                   (volt, "0 km/h"), (fuel, "5.9 L")):
                self.assertIn(expected, text)
            reads = [s for e, s in srv.requests_seen if e == 0x12]
            self.assertNotIn("224000", reads)
            self.assertIn("2C10009E0095", reads)
            self.assertNotIn("2C10009E", reads)
            self.assertNotIn("2C100095", reads)
            self.assertFalse(srv.forbidden_seen)

    def test_issue9_partial_pair(self):
        srv = self.server(M57)
        srv.mode = "partial"
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "12 °C" in send()[3], "individual coolant")
            self.assertIn("720 rpm", send("D")[1])
            self.assertIn((0x12, "2C100095"), srv.requests_seen)
            self.assertNotIn((0x12, "2C10009E"), srv.requests_seen)
            self.assertNotIn((0x12, "2C100005"), srv.requests_seen)

    def test_issue9_m57_fallback(self):
        srv = self.server(M57)
        srv.mode = "fallback"
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: (0x12, "2C100005") in srv.requests_seen, "linear coolant")
            self.wait(lambda: "12 °C" in send()[3], "coolant")
            self.assertIn("720 rpm", send("D")[1])

    def test_issue9_invalid(self):
        srv = self.server(M57)
        srv.mode = "invalid"
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "5.9 L" in send("D")[3], "KOMBI")
            send("R")
            self.assertIn("--", send()[3])
            oil, rpm, volt, fuel = send("D")
            self.assertIn("--", oil)
            self.assertIn("--", rpm)
            self.assertIn("12.8 V", volt)
            self.assertIn("5.9 L", fuel)
            self.assertNotIn((0x12, "224000"), srv.requests_seen)

    def test_issue9_other_bosch(self):
        srv = self.server(M57)
        srv.exact = False
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: (0x60, "210A") in srv.requests_seen, "KOMBI")
            send("R")
            self.assertIn("--", send()[3])
            self.assertIn((0x12, "224000"), srv.requests_seen)
            self.assertIn((0x12, "225805"), srv.requests_seen)
            self.assertFalse(any(s.startswith("2C10") for _, s in srv.requests_seen))

    def test_issue9_keep_custom(self):
        srv = self.server(M57)
        custom = b"VOLT=60,2121,2,u16be,1,100,0,90,165,verified,len=4\n"
        (self.path / "pid_map.ini").write_bytes(custom)
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: "12.8 V" in send("D")[2], "custom KOMBI")
            self.assertFalse(any(s.startswith("2C10") for _, s in srv.requests_seen))
            self.assertEqual((self.path / "pid_map.ini").read_bytes(), custom)

    def test_hidden_rhmi_does_not_repaint(self):
        srv = self.server()
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: len(srv.reads) > 6, "first page")
            for overlay in ("1", "0"):
                self.assertEqual(send("B")[2], overlay)
                time.sleep(.15)  # let an already dispatched model finish
                before = send("#")
                for _ in range(8):
                    send("R")  # background range notifications
                time.sleep(.3)
                self.assertEqual(send("#"), before)
                send("F")
                after = send("#")
                self.assertGreater(int(after[0]), int(before[0]))
                self.assertEqual(after[1], "0")  # no navigation
                send("X")

    def test_right_focus_without_rhmi_blur(self):
        srv = self.server()
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: len(srv.reads) > 6, "foreground reads")
            for overlay in ("1", "0"):
                self.assertEqual(send(">")[2], overlay)
                time.sleep(.15)
                before = send("#")
                for _ in range(8):
                    send("R")
                time.sleep(.3)
                self.assertEqual(send("#"), before)
                send("<")
                send("R")
                after = send("#")
                self.assertGreater(int(after[0]), int(before[0]))
                self.assertEqual(after[1], "0")
                send("X")

    def test_first_enable_and_right_during_rhmi_update(self):
        srv = self.server()
        cfg = self.path / "split_bar.cfg"
        cfg.write_bytes(b"0\n")
        with self.plugin(srv) as send:
            self.assertEqual(send("F")[2], "0")
            for overlay in ("0", "1", "0"):
                if send()[2] != overlay:
                    self.assertEqual(send("X")[2], overlay)
                self.assertEqual(send("!")[:2], ["1", "0"])
                send("<")
                self.assertEqual(cfg.read_text().strip(), overlay)
                before = int(send("#")[0])
                send("R")
                self.assertGreater(int(send("#")[0]), before)
            send("B")
            self.assertEqual(send(">")[2], "0")
            self.assertEqual(send("<")[2], "0")
            self.assertEqual(send("#")[1], "0")

    def test_foreground_only(self):
        srv, aux = self.server(), self.server()
        aux.stall = True
        self.setting.write_bytes(b"0\n")
        with self.plugin(srv, aux.port) as send:
            send("R")  # a range notification does not open the page
            self.quiet(srv, 0)
            self.assertEqual(aux.accept_count, 0)
            self.assertIn("关闭", send()[0])
            self.assertEqual(send()[1:3], ["", "0"])
            send("F")
            self.wait(lambda: len(srv.reads) > 6, "foreground diagnostic reads")
            self.assertEqual(send()[2], "1")
            send("B")
            self.wait(lambda: srv.active == 0, "release", 1)
            self.quiet(srv, 1)
            self.assertEqual(send("R")[1:3], ["", "0"])
            self.assertIn("diagnostic session released", (self.path / "sdata.log").read_text())
            send("F")
            self.wait(lambda: srv.reads[-1][0] == 2, "second visit")
            self.assertIn("开启", send("P")[0])
            self.assertEqual(self.setting.read_bytes(), b"1\n")
            self.assertIn("Background polling", send("L")[0])
            self.assertIn("Off", send("P")[0])
            self.assertEqual(self.setting.read_bytes(), b"0\n")
            self.assertIn("背景", send("L")[0])
            self.assertEqual(srv.active, 1)
        with self.plugin(srv):
            self.quiet(srv, 2)
        self.assertFalse(srv.forbidden_seen)

    def test_no_displays(self):
        srv = self.server()
        for f in ("split_bar.cfg", "top_bar.cfg"):
            (self.path / f).write_bytes(b"0\n")
        with self.plugin(srv) as send:
            self.quiet(srv, 0)
            send("F")
            self.wait(lambda: len(srv.reads) > 6, "foreground even without displays")
            send("B")
            self.wait(lambda: srv.active == 0, "no displays", 1)
            self.quiet(srv, 1)
            send("X")
            self.wait(lambda: srv.active == 1, "splitscreen alone")
            send("W")
            send("X")
            self.assertEqual(srv.active, 1)  # top bar alone still needs data
            send("T")
            self.wait(lambda: srv.active == 0, "last display disabled", 1)
            self.quiet(srv, 2)

    def test_cancel_secondary_voltage_session(self):
        srv, aux = self.server(Unavailable), self.server()
        aux.stall = True
        self.setting.write_bytes(b"0\n")
        with self.plugin(srv, aux.port) as send:
            send("F")
            self.wait(lambda: aux.active == 1, "HSFZ voltage fallback")
            send("B")
            self.wait(lambda: not aux.active, "cancel HSFZ receive", 1)
            self.quiet(aux, 1)
            self.quiet(srv, 1)

    def test_second_client_can_connect_on_exit(self):
        srv = self.server(Exclusive)
        self.setting.write_bytes(b"0\n")
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: len(srv.reads) > 6, "Sport Data active")
            addr = ("127.0.0.1", srv.port)
            with socket.create_connection(addr, timeout=1) as other:
                self.assertEqual(other.recv(1), b"")  # busy
            send("B")
            self.wait(lambda: not srv.active, "client handoff", 1)
            with socket.create_connection(addr, timeout=1) as other:
                other.sendall(bytes.fromhex("000806DB00010002"))
                self.assertEqual(srv._read_frame(other), bytes.fromhex("000806DB00010002"))
                send("R")
                time.sleep(.55)
                self.assertEqual((srv.accept_count, srv.active), (3, 1))
            self.wait(lambda: not srv.active, "other client closed")
            send("F")
            self.wait(lambda: srv.reads[-1][0] == 4, "Sport Data returns")

    def test_manual_display_flags(self):
        srv = self.server()
        top = self.path / "nobar.off"
        top.touch()
        (self.path / "nosplit.off").touch()
        with self.plugin(srv):
            self.quiet(srv, 0)
            top.unlink()
            self.wait(lambda: len(srv.reads) > 6, "top bar re-enabled")
            top.touch()
            self.wait(lambda: not srv.active, "disabled via flags", 3)
            self.quiet(srv, 1)

    def test_invalid_setting(self):
        srv = self.server()
        self.setting.write_bytes(b"1oops")
        with self.plugin(srv) as send:
            self.quiet(srv, 0)
            self.assertIn("关闭", send()[0])

    def test_abort_handshake(self):
        srv = self.server()
        srv.stall = True
        self.setting.write_bytes(b"0\n")
        with self.plugin(srv) as send:
            send("F")
            self.wait(lambda: srv.active == 1, "blocked handshake")
            time.sleep(.08)
            send("B")
            self.wait(lambda: srv.active == 0, "cancel handshake", 1)
            self.quiet(srv, 1)
            srv.stall = False
            send("F")
            self.wait(lambda: len(srv.reads) > 6, "resume after cancellation")
            send("B")
            send("F")
            self.wait(lambda: srv.reads[-1][0] == 3, "rapid exit and return")
            send("B")
            self.wait(lambda: srv.active == 0, "second exit", 1)

    def background(self, cls):
        srv = self.server(cls)
        with self.plugin(srv) as send:
            self.wait(lambda: len(srv.reads) > 6, "default background reads")
            self.assertIn("开启", send()[0])
            self.assertEqual(send()[2], "1")
            self.wait(lambda: not srv.active, "background release", 10)
            self.quiet(srv, 1)
            self.wait(lambda: srv.reads[-1][0] == 2, "next background batch")
            self.assertEqual(send()[2], "1")
            send("F")
            n = len(srv.reads)
            self.wait(lambda: len(srv.reads) > n + 5, "live data after yield")
            self.assertEqual(srv.accept_count, 2)
            self.assertFalse(any(i == 2 and req == b"\x1a\x80" for i, req in srv.reads))
            if cls is Moip:
                # A foreground page keeps refreshing through a full batch.
                time.sleep(5.3)
                self.assertEqual((srv.accept_count, srv.active), (2, 1))
            send("P")
            send("B")
            self.wait(lambda: not srv.active, "off after yield", 1)
            self.quiet(srv, 2)
        self.assertFalse(srv.forbidden_seen)
        self.assertFalse(srv.bad_ctrl_seen)

    def test_f10_responding_native_route(self):
        for mode in ("normal", "gateway", "f190"):
            with self.subTest(mode=mode):
                tcp, native = self.server(), self.server(NativeRoute)
                native.mode = mode
                log = self.path / "sdata.log"
                log.write_text("")
                with self.plugin(tcp, native_port=native.port) as send:
                    send("F")
                    marker = "route=0x40" if mode == "gateway" else "route=0x12"
                    self.wait(lambda: marker in log.read_text(), "native route match")
                    if mode == "f190":
                        self.wait(lambda: "92 °C" in send()[3], "F190-only engine")
                        self.assertEqual([q.hex() for _, q in native.reads[:3]],
                                         ["1a80", "22f150", "22f190"])
                        for path in self.path.iterdir():
                            self.assertNotIn(b"AB AB AB AB", path.read_bytes())
                    self.assertEqual(tcp.accept_count, 0)
                    self.assertFalse(native.bad_ctrl_seen or native.forbidden_seen)

    def test_f10_silent_native_and_reconnect(self):
        tcp, native = self.server(AlternateRoute), self.server(NativeRoute)
        self.setting.write_bytes(b"0\n")
        with self.plugin(tcp, native_port=native.port) as send:
            send("F")
            self.wait(lambda: "92 °C" in send()[3], "data via TCP fallback")
            self.assertIn("mtp03 silent", (self.path / "sdata.log").read_text())
            self.assertEqual((tcp.active, native.active), (1, 0))
            send("B")
            self.wait(lambda: not tcp.active, "release alternate transport")
            send("F")
            self.wait(lambda: tcp.accept_count == 2 and "92 °C" in send()[3], "reuse healthy TCP")
            self.assertEqual(native.accept_count, 1)
            send("B")
            self.wait(lambda: not tcp.active, "second release")
            tcp.silent, native.mode = True, "normal"
            send("F")
            self.wait(lambda: native.accept_count >= 2 and "92 °C" in send()[3], "recover mtp03")
            self.assertEqual(tcp.active, 0)
        self.assertFalse(tcp.bad_ctrl_seen or tcp.forbidden_seen)

    def test_f10_two_silent_routes_restore_native(self):
        tcp, native = self.server(AlternateRoute), self.server(NativeRoute)
        tcp.silent = True
        with self.plugin(tcp, native_port=native.port) as send:
            send("F")
            self.wait(lambda: native.accept_count == 2 and not tcp.active, "restore native", 9)
            native.mode = "normal"
            self.wait(lambda: "92 °C" in send()[3], "late native data")
            self.assertNotIn("mtp03 silent", (self.path / "sdata.log").read_text())

    def test_f10_ui_dedup_and_focus(self):
        self.setting.write_bytes(b"0\n")
        with self.plugin(self.server()) as send:
            send("R")
            before = int(send("#")[0])
            for _ in range(5):
                send("R")
            self.assertEqual(int(send("#")[0]), before)
            send("F")
            self.assertGreaterEqual(int(send("#")[0]), before + 9)
            send("L")
            self.assertIn("Background polling", send()[0])

    def test_f10_ui_reordered_updates(self):
        # Stay unfocused with polling off. Only the two RHMI callers can change range.
        class Offline:
            port = 0

        self.setting.write_bytes(b"0\n")
        with self.plugin(Offline()) as send:
            self.wait(lambda: send("D")[3], "initial fuel row")
            newer, late, _, _ = send("A")
            self.assertIn("210 km", newer)
            self.assertIn("200 km", late)
            send("R")  # Same 210 km input must repair the stale model on the next push.
            self.assertEqual(send("D")[3], newer)
            after = send("#")
            send("R")
            self.assertEqual(send("#"), after)

    def test_background_moip(self):
        self.background(Moip)

    def test_background_gmtp(self):
        self.background(Gmtp)


if __name__ == "__main__":
    unittest.main(verbosity=2)
