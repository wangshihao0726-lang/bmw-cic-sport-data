#!/usr/bin/env python3
"""Verify #8 against the actual core and local diagnostic servers."""
from contextlib import contextmanager
from pathlib import Path
import select
import socket
import subprocess
import sys
import tempfile
import time
import unittest

from test_e2e_moip import FakeGmtpB0909Server, FakeMoipServer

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
    def plugin(self, srv, other_port=0):
        with subprocess.Popen([str(HOST), "--polling", str(srv.port),
                               str(self.path), str(other_port)],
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

    def test_background_moip(self):
        self.background(Moip)

    def test_background_gmtp(self):
        self.background(Gmtp)


if __name__ == "__main__":
    unittest.main(verbosity=2)
