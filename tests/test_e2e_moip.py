#!/usr/bin/env python3
"""端到端 MOIP 1.2 本地 TCP 仿真验收测试。

验证场景:
  1. 模拟完整 MOIP 1.2 服务端 (版本协商 1.2 -> 网络 ON 04 -> 注册表快照含 06/F7 -> REG_MODEL -> 0050 应答 + 0B processing + 7F xx 78 pending)。
  2. 运行 moip_probe --scan-e92 验证 4 个 ECU (00/60/12/18) 1A 80 读取及日志文件落盘。
  3. 运行 moip_probe 发送禁止指令 14FFFFFF 与 2EF190，验证客户端拦截且服务端收到 0 条禁止指令。
  4. 运行 test_module_host 验证后台线程轮询刷新、Top Temp 切换、Debug Snapshot 写入、超时撤回 --、干净退出。
"""
import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
from pathlib import Path


def make_fblock_diag_reply(tester: int, ecu: int, payload: bytes, op: int = 0x0C) -> bytes:
    body = bytes([0x02, 0xDB, 0x00, 0x00, 0x06, tester, 0x00, 0x50, op, 0x00, ecu, tester]) + payload
    return struct.pack(">H", len(body) + 2) + body


def make_processing(tester: int) -> bytes:
    body = bytes([0x02, 0xDB, 0x00, 0x00, 0x06, tester, 0x00, 0x50, 0x0B, 0x00])
    return struct.pack(">H", len(body) + 2) + body


class FakeMoipServer:
    def __init__(self, only_fa: bool = False, manual_mt: bool = False, inject_inc_reg: bool = True, inject_stale_did: bool = True):
        self.only_fa = only_fa
        self.manual_mt = manual_mt
        self.inject_inc_reg = inject_inc_reg
        self.inject_stale_did = inject_stale_did
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(8)
        self.port = self.sock.getsockname()[1]
        self.stop_ev = threading.Event()
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.forbidden_seen = []
        self.broadcast_seen = []
        self.requests_seen = []
        self.bad_ctrl_seen = []
        self.accept_count = 0
        self.pending_sent_once = False
        self.inc_reg_sent_once = False
        self.stale_did_sent_once = False
        self.lock = threading.Lock()

    def start(self):
        self.thread.start()

    def stop(self):
        self.stop_ev.set()
        try:
            self.sock.close()
        except OSError:
            pass
        self.thread.join(timeout=2.0)

    def _serve(self):
        while not self.stop_ev.is_set():
            try:
                conn, _ = self.sock.accept()
            except OSError:
                break
            with self.lock:
                self.accept_count += 1
            threading.Thread(target=self._handle_client, args=(conn,), daemon=True).start()

    def _read_frame(self, conn: socket.socket):
        hdr = b""
        while len(hdr) < 2:
            chunk = conn.recv(2 - len(hdr))
            if not chunk:
                return None
            hdr += chunk
        flen = struct.unpack(">H", hdr)[0]
        if flen < 4:
            return None
        rest = b""
        while len(rest) < flen - 2:
            chunk = conn.recv(flen - 2 - len(rest))
            if not chunk:
                return None
            rest += chunk
        return hdr + rest

    def _handle_client(self, conn: socket.socket):
        try:
            conn.settimeout(5.0)
            while not self.stop_ev.is_set():
                frame = self._read_frame(conn)
                if frame is None:
                    break
                # 版本协商 -> 回应 1.2
                if frame[2] == 0x06:
                    conn.sendall(bytes.fromhex("000806DB00010002"))
                # DevDeviceRegReady -> 发送网络 ON + 注册表快照
                elif frame[2] == 0x01 and frame[3] == 0x09:
                    conn.sendall(bytes.fromhex("00040304"))
                    if self.only_fa:
                        entries = [0x01, 0x00, 0x06, 0xFA]
                    else:
                        entries = [
                            0x01, 0x00, 0x06, 0xF4,
                            0x01, 0x00, 0x06, 0xF7,
                            0x01, 0x00, 0x06, 0xFA,
                        ]
                    reg_body = bytes([0x02, 0xDB, 0x00, 0x00, 0x02, 0x00, 0x0A, 0x01, 0x0C, 0x00] + entries)
                    conn.sendall(struct.pack(">H", len(reg_body) + 2) + reg_body)
                # REG_MODEL
                elif frame[2] == 0x01 and frame[3] == 0x00:
                    pass
                # 诊断请求
                elif frame[2] == 0x02 and frame[3] == 0xDB and len(frame) >= 15 and frame[6] == 0x06 and frame[8:10] == b"\x00\x50":
                    tester = frame[12]
                    ecu = frame[13]
                    req = frame[14:]
                    sid = req[0]
                    if frame[11] != 0x00:
                        with self.lock:
                            self.bad_ctrl_seen.append((ecu, frame[11], req.hex().upper()))
                        continue
                    with self.lock:
                        self.requests_seen.append((ecu, req.hex().upper()))
                        if ecu in (0xDF, 0xFF):
                            self.broadcast_seen.append((ecu, req.hex().upper()))
                        if sid in (0x14, 0x2E, 0x27, 0x31, 0x10, 0x11, 0x34, 0x36, 0x37):
                            self.forbidden_seen.append((ecu, req.hex().upper()))
                    # P1-3 回归：插入不含 06/<tester> 的 MOIP 1.2 增量注册表变更帧 (0A 00)，客户端不可误判注销断连
                    if self.inject_inc_reg and not self.inc_reg_sent_once:
                        self.inc_reg_sent_once = True
                        inc_body = bytes([0x02, 0xDB, 0x00, 0x00, 0x02, 0x00, 0x0A, 0x00, 0x0C, 0x00, 0x03, 0x01, 0x00, 0x32, 0x01])
                        conn.sendall(struct.pack(">H", len(inc_body) + 2) + inc_body)
                    # P1-2 回归：在 22 F4 05 应答前注入一条同 ECU 同 SID 但错 DID (62 99 99) 的迟到包，验证客户端丢弃
                    if self.inject_stale_did and ecu == 0x12 and req == b"\x22\xF4\x05" and not self.stale_did_sent_once:
                        self.stale_did_sent_once = True
                        conn.sendall(make_fblock_diag_reply(tester, ecu, bytes([0x62, 0x99, 0x99, 0xFF])))
                    # 模拟一次 0B processing + 7F xx 78 Response Pending
                    if ecu == 0x12 and req == b"\x1A\x80" and not self.pending_sent_once:
                        self.pending_sent_once = True
                        conn.sendall(make_processing(tester))
                        conn.sendall(make_fblock_diag_reply(tester, ecu, bytes([0x7F, 0x1A, 0x78])))
                    # 手动挡场景：无 0x18 EGS（静默超时，验证不断连），且 DME 走标准 UDS
                    if self.manual_mt and ecu == 0x18:
                        continue
                    reply = self._make_ecu_reply(ecu, req)
                    if reply is not None:
                        conn.sendall(make_fblock_diag_reply(tester, ecu, reply))
        except OSError:
            pass
        finally:
            try:
                conn.close()
            except OSError:
                pass

    def _make_ecu_reply(self, ecu: int, req: bytes):
        if self.manual_mt:
            if req == b"\x1A\x80":
                return bytes([0x5A, 0x80, ecu, 0x01, 0x02, 0x03])
            if ecu == 0x12 and req == b"\x22\x40\x00":
                # 非 MSV80 31B 短响应干扰包（测试防误锁）
                return bytes([0x62, 0x40, 0x00]) + bytes([0xAA] * 28)
            if ecu == 0x12 and req == b"\x22\xF4\x05":
                return bytes([0x62, 0xF4, 0x05, 132])        # WT = 92C (4B)
            if ecu == 0x12 and req == b"\x22\xF4\x5C":
                return bytes([0x62, 0xF4, 0x5C, 128])        # OIL = 88C (4B)
            if ecu == 0x12 and req == b"\x22\xF4\x0C":
                return bytes([0x62, 0xF4, 0x0C]) + struct.pack(">H", 961 * 4)  # RPM = 961 (5B)
            if ecu == 0x12 and req == b"\x22\xF4\x42":
                return bytes([0x62, 0xF4, 0x42]) + struct.pack(">H", 14200)    # VOLT = 14.2V (5B)
            if ecu == 0x60 and req == b"\x21\x0A":
                return bytes([0x61, 0x0A, 0x08, 0xC0, 0x00, 0x00, 0x08, 0xC0, 0x07, 0x6E, 0x01])
            return bytes([0x7F, req[0], 0x31])
        return _make_shared_ecu_reply(ecu, req)


def _make_shared_ecu_reply(ecu: int, req: bytes):
    if req == b"\x1A\x80":
        return bytes([0x5A, 0x80, ecu, 0x01, 0x02, 0x03])
    if req == b"\x22\xF1\x50":
        return bytes([0x62, 0xF1, 0x50, ecu, 0x10])
    if ecu == 0x12 and req == b"\x22\x40\x00":
        # 实车 47 字节 MSV80 22 40 00 仿真帧: RPM=961, WT=92C(187), OIL=88C(182)
        rsp = bytearray(47)
        rsp[0:3] = b"\x62\x40\x00"
        rsp[10:12] = struct.pack(">H", 961)
        rsp[19] = 187
        rsp[30] = 182
        return bytes(rsp)
    if ecu == 0x12 and req == b"\x22\xF4\x05":
        return bytes([0x62, 0xF4, 0x05, 132])   # WT = 92C
    if ecu == 0x12 and req == b"\x22\xF4\x5C":
        return bytes([0x62, 0xF4, 0x5C, 128])   # OIL = 88C
    if ecu == 0x12 and req == b"\x21\x0B":
        return bytes([0x61, 0x0B, 132])          # WT = 92C
    if ecu == 0x12 and req == b"\x21\x0C":
        return bytes([0x61, 0x0C, 128])          # OIL = 88C
    if ecu == 0x12 and req == b"\x21\x0D":
        rpm_raw = 961 * 4                        # 961 RPM
        return bytes([0x61, 0x0D]) + struct.pack(">H", rpm_raw)
    if ecu == 0x12 and req == b"\x21\x0E":
        return bytes([0x61, 0x0E, 32])           # THR = 12%
    if ecu == 0x12 and req == b"\x21\x0F":
        return bytes([0x61, 0x0F, 142])          # VOLT = 14.2V
    if ecu == 0x18 and req == b"\x22\x40\x02":
        return bytes([0x62, 0x40, 0x02, 0x13])   # GEAR = D3
    if ecu == 0x18 and req == b"\x21\x02":
        return bytes([0x61, 0x02, 0x5E])         # GS1912 6HP 变速箱油温 raw=94 (不可误当 9.4V!)
    if ecu == 0x63 and req == b"\x22\x17\x0c":
        return bytes([0x62, 0x17, 0x0C]) + struct.pack(">H", 14200)  # CIC 供电电压 = 14.2V (5B)
    if ecu == 0x18 and req == b"\x21\x01":
        return bytes([0x61, 0x01, 0x13])         # GEAR = D3 (兼容 test_module_host)
    if ecu == 0x60 and req == b"\x21\x0A":
        # 实车 KOMBI 21 0A 响应: 阻尼表显 0x076E = 1902 -> 1902*10/128 = 148 (14.8L)
        return bytes([0x61, 0x0A, 0x08, 0xC0, 0x00, 0x00, 0x08, 0xC0, 0x07, 0x6E, 0x01])
    if ecu == 0x60 and req == b"\x21\x10":
        return bytes([0x61, 0x10]) + struct.pack(">H", 385) # FUEL = 38.5L
    if ecu == 0x60 and req == b"\x21\x21":
        return bytes([0x61, 0x21]) + struct.pack(">H", 14200) # KOMBI 电池电压 = 14.2V (4B)
    return bytes([0x7F, req[0], 0x31])


def make_gmtp_reg_frame(new_entries, inv_entries=()):
    body = bytearray([0x07, 0x01])
    body += struct.pack(">HH", len(new_entries), len(inv_entries))
    for dev_id, fblk, inst in new_entries:
        body += struct.pack(">HBB", dev_id, fblk, inst)
    for dev_id, fblk, inst in inv_entries:
        body += struct.pack(">HBB", dev_id, fblk, inst)
    return struct.pack(">H", len(body) + 2) + bytes(body)


def make_gmtp_diag_reply(src_dev: int, tester: int, ecu: int, payload: bytes, op: int = 0x0C, flags: int = 0x01) -> bytes:
    """B0909 实车回包头为 02 00 且 flags=0x01 (第 3 轮实车实证)。"""
    body = bytes([0x02, 0x00, (src_dev >> 8) & 0xFF, src_dev & 0xFF,
                  0x06, tester, 0x00, 0x50, op, flags, ecu, tester]) + payload
    return struct.pack(">H", len(body) + 2) + body


def make_gmtp_fblock_error(src_dev: int, tester: int, err: int = 0x07, info: int = 0x02) -> bytes:
    """MOST FBlock Error (OpType=0x0F)，用于验证单次路由拒绝不会炸毁健康会话。"""
    body = bytes([0x02, 0x00, (src_dev >> 8) & 0xFF, src_dev & 0xFF,
                  0x06, tester, 0x00, 0x50, 0x0F, 0x00, err, info])
    return struct.pack(">H", len(body) + 2) + body


class FakeGmtpB0909Server:
    """严格重放实车 B0909 GMTP v1 协议行为（mtp03 + ChannelSocketAdapter）。"""

    def __init__(self, only_fa: bool = False, msv80_real_only: bool = False,
                 merr_cic_volt_once: bool = False, bosch_profile: str = ""):
        self.only_fa = only_fa
        self.msv80_real_only = msv80_real_only
        self.merr_cic_volt_once = merr_cic_volt_once
        self.bosch_profile = bosch_profile
        self.merr_cic_volt_sent = False
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(8)
        self.port = self.sock.getsockname()[1]
        self.stop_ev = threading.Event()
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.forbidden_seen = []
        self.bad_ctrl_seen = []
        self.hb_resps = 0
        self.reg_models = []
        self.accept_count = 0
        self.diag_noise_sent = False
        self.lock = threading.Lock()

    def start(self):
        self.thread.start()

    def stop(self):
        self.stop_ev.set()
        try:
            self.sock.close()
        except OSError:
            pass
        self.thread.join(timeout=2.0)

    def _serve(self):
        while not self.stop_ev.is_set():
            try:
                conn, _ = self.sock.accept()
            except OSError:
                break
            with self.lock:
                self.accept_count += 1
            threading.Thread(target=self._handle_client, args=(conn,), daemon=True).start()

    def _read_frame(self, conn: socket.socket):
        hdr = b""
        while len(hdr) < 2:
            chunk = conn.recv(2 - len(hdr))
            if not chunk:
                return None
            hdr += chunk
        flen = struct.unpack(">H", hdr)[0]
        if flen < 4:
            return None
        rest = b""
        while len(rest) < flen - 2:
            chunk = conn.recv(flen - 2 - len(rest))
            if not chunk:
                return None
            rest += chunk
        return hdr + rest

    def _handle_client(self, conn: socket.socket):
        try:
            conn.settimeout(5.0)
            while not self.stop_ev.is_set():
                frame = self._read_frame(conn)
                if frame is None:
                    break
                mtype, msub = frame[2], frame[3]
                # 06 DB 在 B0909 跳表被无害忽略
                if mtype == 0x06:
                    continue
                # DevDeviceRegReady -> 依次发送 04DB, 0BDB, 372B 0701 (91条), 0500 (不发 0304/0A01!)
                elif mtype == 0x01 and msub == 0x09:
                    conn.sendall(bytes.fromhex("000604DB0000"))
                    conn.sendall(bytes.fromhex("00060BDB0100"))
                    if self.only_fa:
                        entries = [(0x0100, 0x06, 0xFA)]
                    else:
                        entries = [
                            (0x0100, 0x06, 0xF4),
                            (0x0100, 0x06, 0xF7),
                            (0x0100, 0x06, 0xFA),
                        ]
                    idx = 0
                    while len(entries) < 91:
                        entries.append((0x0100, 0x20 + idx, idx % 16))
                        idx += 1
                    reg = make_gmtp_reg_frame(entries)
                    assert len(reg) == 372
                    conn.sendall(reg)
                    conn.sendall(bytes.fromhex("00040500"))
                # 心跳应答 0004 0501
                elif mtype == 0x05 and msub == 0x01:
                    with self.lock:
                        self.hb_resps += 1
                # REG_MODEL
                elif mtype == 0x01 and msub == 0x00 and len(frame) == 8:
                    with self.lock:
                        self.reg_models.append(frame)
                # 诊断请求 02 DB
                elif mtype == 0x02 and msub == 0xDB and len(frame) >= 15 and frame[6] == 0x06 and frame[8:10] == b"\x00\x50":
                    tester = frame[12]
                    ecu = frame[13]
                    req = frame[14:]
                    sid = req[0]
                    # GMTP v1 必须使用 b[11]=0x01 (MOST Control Channel)，否则复现 F02 实车 12B 空帧故障
                    if frame[11] != 0x01:
                        with self.lock:
                            self.bad_ctrl_seen.append((ecu, frame[11], req.hex().upper()))
                        conn.sendall(bytes([0x00, 0x0C, 0x02, 0x00, 0x01, 0x03, 0x06, tester, 0x00, 0x50, 0x00, 0x01]))
                        continue
                    with self.lock:
                        if sid in (0x14, 0x2E, 0x27, 0x31, 0x10, 0x11, 0x34, 0x36, 0x37):
                            self.forbidden_seen.append((ecu, req.hex().upper()))
                    # 首次诊断插入无关 0701 上线 + 心跳 + flags=0x12 Async Close 帧
                    if not self.diag_noise_sent:
                        self.diag_noise_sent = True
                        conn.sendall(make_gmtp_reg_frame([(0x0100, 0x32, 0x01)]))
                        conn.sendall(bytes.fromhex("00040500"))
                        conn.sendall(make_gmtp_diag_reply(0x0100, tester, ecu, b"\x00", flags=0x12))
                    if self.merr_cic_volt_once and not self.merr_cic_volt_sent and ecu == 0x63 and req == b"\x22\x17\x0c":
                        self.merr_cic_volt_sent = True
                        conn.sendall(make_gmtp_fblock_error(0x0100, tester, 0x07, 0x02))
                        continue
                    if self.bosch_profile in ("n20", "n55"):
                        if ecu == 0x12 and req == b"\x1A\x80":
                            # 实车 60B Bosch 1A80 应答 (rsp[18]=0x08)
                            rsp = bytearray(60)
                            rsp[0:2] = b"\x5A\x80"
                            rsp[18] = 0x08
                            reply = bytes(rsp)
                        elif ecu == 0x12 and req in (b"\x22\xF4\x05", b"\x22\xF4\x5C", b"\x22\xF4\x0C", b"\x22\xF4\x42"):
                            reply = bytes([0x7F, 0x22, 0x12])
                        elif ecu == 0x12 and req == b"\x22\x40\x00":
                            blen = 43 if self.bosch_profile == "n20" else 47
                            rsp = bytearray(blen)
                            rsp[0:3] = b"\x62\x40\x00"
                            rsp[10:12] = b"\xFF\x00"
                            rsp[13:15] = struct.pack(">H", 961 * 4)  # Bosch nmot_w @ off=13
                            rsp[22] = 187                            # Bosch tmot = 92C @ off=22
                            rsp[30] = 0x13                           # 干扰值：若误锁 MSV80 会算出 -34C
                            reply = bytes(rsp)
                        elif ecu == 0x12 and req == b"\x22\x58\x22":
                            reply = bytes([0x62, 0x58, 0x22, 148])   # toel = 148 - 60 = 88C
                        else:
                            reply = _make_shared_ecu_reply(ecu, req)
                    elif self.msv80_real_only and ecu == 0x12 and req in (b"\x22\xF4\x05", b"\x22\xF4\x5C", b"\x22\xF4\x0C", b"\x22\xF4\x42"):
                        reply = bytes([0x7F, 0x22, 0x31])
                    else:
                        reply = _make_shared_ecu_reply(ecu, req)
                    if reply is not None:
                        conn.sendall(make_gmtp_diag_reply(0x0100, tester, ecu, reply))
        except OSError:
            pass
        finally:
            try:
                conn.close()
            except OSError:
                pass


def main():
    if len(sys.argv) not in (3, 4):
        raise SystemExit(f"usage: {sys.argv[0]} <moip_probe_bin> <test_module_host_bin> [test_sd_plugin_host_bin]")
    probe_bin = sys.argv[1]
    mod_bin = sys.argv[2]
    sd_bin = sys.argv[3] if len(sys.argv) >= 4 else None

    srv = FakeMoipServer()
    srv.start()
    try:
        with tempfile.TemporaryDirectory() as td:
            log_path = os.path.join(td, "scan.log")

            # 1. --scan-e92
            r1 = subprocess.run(
                [probe_bin, "-p", str(srv.port), "--settle", "0", "--log", log_path, "--scan-e92"],
                capture_output=True, text=True, timeout=15
            )
            print(r1.stdout)
            if r1.returncode != 0:
                raise SystemExit(f"moip_probe --scan-e92 failed: {r1.returncode}\n{r1.stderr}")
            log_txt = Path(log_path).read_text()
            for ecu_tag in ("ecu=00", "ecu=60", "ecu=12", "ecu=18"):
                if f"{ecu_tag} req=1A80 result=OK" not in log_txt:
                    raise SystemExit(f"missing {ecu_tag} OK in scan.log:\n{log_txt}")
            if not srv.pending_sent_once:
                raise SystemExit("expected 7F 1A 78 response pending path to execute")
            if "MOIP_REGISTRY testers=F4,F7,FA" not in r1.stdout:
                raise SystemExit(f"missing MOIP_REGISTRY testers=F4,F7,FA:\n{r1.stdout}")

            # 1b. --e92-discovery
            disc_log = os.path.join(td, "discovery.log")
            r1b = subprocess.run(
                [probe_bin, "-p", str(srv.port), "--settle", "0", "--log", disc_log, "--e92-discovery"],
                capture_output=True, text=True, timeout=15
            )
            if r1b.returncode != 0:
                raise SystemExit(f"moip_probe --e92-discovery failed: {r1b.returncode}\n{r1b.stderr}")
            disc_txt = Path(disc_log).read_text()
            for marker in ("MOIP_REGISTRY testers=F4,F7,FA", "ecu=12 req=1A80 result=OK", "ecu=12 req=210B result=OK", "ecu=18 req=2101 result=OK"):
                if marker not in disc_txt:
                    raise SystemExit(f"missing {marker} in discovery.log:\n{disc_txt}")

            # 1b2. --e92-full-scan
            full_log = os.path.join(td, "full_scan.log")
            r1b2 = subprocess.run(
                [probe_bin, "-p", str(srv.port), "--settle", "0", "--log", full_log, "--e92-full-scan"],
                capture_output=True, text=True, timeout=20
            )
            if r1b2.returncode != 0:
                raise SystemExit(f"moip_probe --e92-full-scan failed: {r1b2.returncode}\n{r1b2.stderr}")
            full_txt = Path(full_log).read_text()
            for marker in (
                "MOIP_REGISTRY testers=F4,F7,FA",
                "ecu=12 req=22F405 result=OK",
                "ecu=12 req=22F45C result=OK",
                "ecu=12 req=210B result=OK",
                "ecu=18 req=2101 result=OK",
                "ecu=60 req=2110 result=OK",
                "SCAN_SUMMARY ecu=12 range=2100..21FF",
            ):
                if marker not in full_txt:
                    raise SystemExit(f"missing {marker} in full_scan.log:\n{full_txt}")

            # 1c. encdec_sh.py / make_probe_usb.py 编解码双向校验
            tools_dir = Path(__file__).resolve().parent.parent / "tools"
            sys.path.insert(0, str(tools_dir))
            from encdec_sh import transform
            usb_dir = os.path.join(td, "usb_out")
            r1c = subprocess.run(
                [sys.executable, str(tools_dir / "make_probe_usb.py"), "--out", usb_dir],
                capture_output=True, text=True, timeout=10
            )
            if r1c.returncode != 0:
                raise SystemExit(f"make_probe_usb.py failed:\n{r1c.stderr}")
            enc_bytes = (Path(usb_dir) / "copie_scr.sh").read_bytes()
            plain_bytes = (Path(usb_dir) / "E92_MOIP_PROBE" / "copie_scr_plain.ksh").read_bytes()
            if transform(enc_bytes) != plain_bytes:
                raise SystemExit("copie_scr.sh round-trip decode mismatch")
            if b"\r\n" in plain_bytes or b"\r" in plain_bytes:
                raise SystemExit("copie_scr_plain.ksh must use LF only")

            # 2. 禁止写服务/清码服务、广播 ECU 地址 (DF/FF) 及 32 位回绕端口必须被客户端拦截
            r2 = subprocess.run(
                [probe_bin, "-p", str(srv.port), "--settle", "0", "12", "14FFFFFF", "2EF190"],
                capture_output=True, text=True, timeout=15
            )
            print(r2.stdout)
            if "REFUSED" not in r2.stdout or r2.returncode == 0:
                raise SystemExit("expected forbidden commands to be refused by moip_probe")
            if srv.forbidden_seen:
                raise SystemExit(f"SERVER RECEIVED FORBIDDEN REQUESTS: {srv.forbidden_seen}")

            r2b = subprocess.run(
                [probe_bin, "-p", str(srv.port), "--settle", "0", "DF", "1A80"],
                capture_output=True, text=True, timeout=15
            )
            if r2b.returncode == 0:
                raise SystemExit("expected broadcast ECU 0xDF to be refused by moip_probe")
            if srv.broadcast_seen:
                raise SystemExit(f"SERVER RECEIVED BROADCAST REQUEST: {srv.broadcast_seen}")

            r2c = subprocess.run(
                [probe_bin, "-p", "4294967296", "--settle", "0", "--scan-e92"],
                capture_output=True, text=True, timeout=15
            )
            if r2c.returncode == 0:
                raise SystemExit("expected uint32 overflow port 4294967296 to be rejected")

            # 验证 MOIP 1.2 增量注册表帧 (0A 00) 与错 DID 迟到包均已被安全消化未触发误断连
            if not srv.inc_reg_sent_once:
                raise SystemExit("expected MOIP 1.2 incremental registry 0A00 injection to run")
            if not srv.stale_did_sent_once:
                raise SystemExit("expected stale/mismatched DID injection to run")

            # 3. 宿主机 CFW 模块后台线程联调测试
            r3 = subprocess.run(
                [mod_bin, str(srv.port), td],
                capture_output=True, text=True, timeout=20
            )
            print(r3.stdout)
            if r3.returncode != 0:
                raise SystemExit(f"test_module_host failed ({r3.returncode}):\n{r3.stderr}\n{r3.stdout}")
            if srv.forbidden_seen:
                raise SystemExit(f"SERVER RECEIVED FORBIDDEN REQUESTS FROM MODULE: {srv.forbidden_seen}")
            if srv.bad_ctrl_seen:
                raise SystemExit(f"MOIP 1.2 SERVER RECEIVED BAD b[11] CONTROL BYTE: {srv.bad_ctrl_seen}")

        print("ALL E2E MOIP 1.2 TESTS PASSED.")
    finally:
        srv.stop()

    # 4. B0909 GMTP v1 双协议全套仿真测试（含 372B 注册表、心跳、无关通知、Async Close 过滤）
    gsrv = FakeGmtpB0909Server(only_fa=False)
    gsrv.start()
    try:
        with tempfile.TemporaryDirectory() as td:
            glog = os.path.join(td, "gmtp_full.log")
            rg = subprocess.run(
                [probe_bin, "-p", str(gsrv.port), "--settle", "80", "--log", glog, "--e92-full-scan"],
                capture_output=True, text=True, timeout=20
            )
            print(rg.stdout)
            if rg.returncode != 0:
                raise SystemExit(f"GMTP moip_probe --e92-full-scan failed: {rg.returncode}\n{rg.stderr}")
            gtxt = Path(glog).read_text()
            for marker in (
                "proto=GMTP dev=0000 real=0100",
                "MOIP_REGISTRY testers=F4,F7,FA",
                "MOIP_REG_ALL count=91",
                "ecu=12 req=22F405 result=OK",
                "ecu=18 req=2101 result=OK",
                "ecu=60 req=2110 result=OK",
                "MOIP_DONE hb_replied=",
            ):
                if marker not in gtxt:
                    raise SystemExit(f"missing {marker} in gmtp_full.log:\n{gtxt}")
            if gsrv.hb_resps < 2:
                raise SystemExit(f"expected >=2 GMTP heartbeat responses, got {gsrv.hb_resps}")
            expected_reg = bytes.fromhex("000801000506F7DB")
            if expected_reg not in gsrv.reg_models:
                raise SystemExit(f"expected GMTP REG_MODEL {expected_reg.hex().upper()}, got {[r.hex().upper() for r in gsrv.reg_models]}")

            # GMTP 禁止写服务/清码服务仍必须被拦截
            rg_ref = subprocess.run(
                [probe_bin, "-p", str(gsrv.port), "--settle", "0", "12", "14FFFFFF", "2EF190"],
                capture_output=True, text=True, timeout=15
            )
            if "REFUSED" not in rg_ref.stdout or rg_ref.returncode == 0:
                raise SystemExit("expected forbidden commands to be refused in GMTP mode")
            if gsrv.forbidden_seen:
                raise SystemExit(f"GMTP SERVER RECEIVED FORBIDDEN REQUESTS: {gsrv.forbidden_seen}")

            # 宿主机 CFW 模块连接 B0909 GMTP v1 仿真服务端联调测试
            rg_mod = subprocess.run(
                [mod_bin, str(gsrv.port), td],
                capture_output=True, text=True, timeout=20
            )
            print(rg_mod.stdout)
            if rg_mod.returncode != 0:
                raise SystemExit(f"test_module_host (GMTP) failed ({rg_mod.returncode}):\n{rg_mod.stderr}\n{rg_mod.stdout}")
            if gsrv.forbidden_seen:
                raise SystemExit(f"GMTP SERVER RECEIVED FORBIDDEN REQUESTS FROM MODULE: {gsrv.forbidden_seen}")

            # 宿主机原生 HmiMain 双层插件核心 (sd_core_main.c) 连接 B0909 GMTP v1 仿真服务端联调测试
            if sd_bin:
                with tempfile.TemporaryDirectory() as sd_td:
                    rsd = subprocess.run(
                        [sd_bin, str(gsrv.port), sd_td],
                        capture_output=True, text=True, timeout=25
                    )
                    print(rsd.stdout)
                    if rsd.returncode != 0:
                        raise SystemExit(f"test_sd_plugin_host (GMTP) failed ({rsd.returncode}):\n{rsd.stderr}\n{rsd.stdout}")
                    if gsrv.forbidden_seen:
                        raise SystemExit(f"GMTP SERVER RECEIVED FORBIDDEN REQUESTS FROM SD_CORE: {gsrv.forbidden_seen}")
            if gsrv.bad_ctrl_seen:
                raise SystemExit(f"GMTP SERVER RECEIVED BAD b[11] CONTROL BYTE: {gsrv.bad_ctrl_seen}")
    finally:
        gsrv.stop()

    # 5. B0909 GMTP v1 仅注册 06/FA（无 06/F7）自动回退测试
    gsrv_fa = FakeGmtpB0909Server(only_fa=True)
    gsrv_fa.start()
    try:
        with tempfile.TemporaryDirectory() as td:
            falog = os.path.join(td, "gmtp_fa.log")
            rfa = subprocess.run(
                [probe_bin, "-p", str(gsrv_fa.port), "--settle", "0", "--log", falog, "--e92-full-scan"],
                capture_output=True, text=True, timeout=20
            )
            print(rfa.stdout)
            if rfa.returncode != 0:
                raise SystemExit(f"GMTP only-FA fallback failed: {rfa.returncode}\n{rfa.stderr}")
            fatxt = Path(falog).read_text()
            for marker in ("tester=FA rc=0", "MOIP_REGISTRY testers=FA", "ecu=12 req=22F405 result=OK"):
                if marker not in fatxt:
                    raise SystemExit(f"missing {marker} in gmtp_fa.log:\n{fatxt}")
            expected_fa_reg = bytes.fromhex("000801000506FADB")
            if expected_fa_reg not in gsrv_fa.reg_models:
                raise SystemExit(f"expected GMTP FA REG_MODEL {expected_fa_reg.hex().upper()}, got {[r.hex().upper() for r in gsrv_fa.reg_models]}")
            if gsrv_fa.bad_ctrl_seen:
                raise SystemExit(f"GMTP only-FA SERVER RECEIVED BAD b[11] CONTROL BYTE: {gsrv_fa.bad_ctrl_seen}")
    finally:
        gsrv_fa.stop()

    # 6. 实车 E92 N52 MSV80 纯模式（22 F4xx 全返 NRC 0x31，且 0x63 22 17 0C 首次回 MOST OpType=0x0F EV_ERROR）
    #    验证: (a) 22 40 00 47B 第 1 轮精确锁定、零退化；
    #          (b) 单次 EV_ERROR 绝不断开健康连接（accept_count == 1），且 probe_hits.txt 记录 MERR。
    if sd_bin:
        gsrv_msv80 = FakeGmtpB0909Server(only_fa=False, msv80_real_only=True, merr_cic_volt_once=True)
        gsrv_msv80.start()
        try:
            with tempfile.TemporaryDirectory() as sd_td:
                rsd_m = subprocess.run(
                    [sd_bin, str(gsrv_msv80.port), sd_td],
                    capture_output=True, text=True, timeout=25
                )
                print(rsd_m.stdout)
                if rsd_m.returncode != 0:
                    raise SystemExit(f"test_sd_plugin_host (MSV80-real-only) failed ({rsd_m.returncode}):\n{rsd_m.stderr}\n{rsd_m.stdout}")
                if not gsrv_msv80.merr_cic_volt_sent:
                    raise SystemExit("expected MOST EV_ERROR injection for 0x63 22 17 0C to run")
                if gsrv_msv80.accept_count != 1:
                    raise SystemExit(f"expected single stable connection for MSV80 (EV_ERROR must not disconnect), got {gsrv_msv80.accept_count}")
                hits_txt = (Path(sd_td) / "probe_hits.txt").read_text()
                if "MERR ecu=0x63 req=22170C err=0x07 info=0x02" not in hits_txt:
                    raise SystemExit(f"missing MERR log for 0x63 22 17 0C in probe_hits.txt:\n{hits_txt}")
                if gsrv_msv80.bad_ctrl_seen:
                    raise SystemExit(f"MSV80-real-only SERVER RECEIVED BAD b[11] CONTROL BYTE: {gsrv_msv80.bad_ctrl_seen}")
        finally:
            gsrv_msv80.stop()

    # 7. 手动挡 + 非 MSV80 + MOIP 1.2 仅 06/FA 车型仿真：
    #    - 0x18 EGS 静默无应答（验证单条超时绝不摧毁健康 MOIP 会话，无重连风暴）
    #    - 22 40 00 返回 31B 短干扰帧（验证不误锁，准确走标准 UDS 22 F4 05/5C/0C/42）
    #    - 仅暴露 06/FA（验证 TCP MOIP 1.2 回退依次尝试 3 个 tester 成功连通）
    if sd_bin:
        srv_mt = FakeMoipServer(only_fa=True, manual_mt=True, inject_inc_reg=True, inject_stale_did=True)
        srv_mt.start()
        try:
            with tempfile.TemporaryDirectory() as mt_td:
                rmt = subprocess.run(
                    [sd_bin, str(srv_mt.port), mt_td],
                    capture_output=True, text=True, timeout=25
                )
                print(rmt.stdout)
                if rmt.returncode != 0:
                    raise SystemExit(f"test_sd_plugin_host (MT + only-FA + non-MSV80) failed ({rmt.returncode}):\n{rmt.stderr}\n{rmt.stdout}")
                # 启用 auto_pick_preferred 后，快照缺失 06/F7 直接在首会话切至 06/FA = 仅 1 次 accept，0x18 超时不得引发任何重连！
                if srv_mt.accept_count != 1:
                    raise SystemExit(f"expected exactly 1 accept (single-session auto_pick FA, zero timeout reconnect storm), got {srv_mt.accept_count}")
                if srv_mt.forbidden_seen or srv_mt.broadcast_seen:
                    raise SystemExit(f"forbidden/broadcast requests seen: {srv_mt.forbidden_seen} {srv_mt.broadcast_seen}")
                if srv_mt.bad_ctrl_seen:
                    raise SystemExit(f"MT MOIP 1.2 SERVER RECEIVED BAD b[11] CONTROL BYTE: {srv_mt.bad_ctrl_seen}")
        finally:
            srv_mt.stop()

    # 8 & 9. Bosch MEVD17.2.4 (N20 43B) 与 MEVD17.2 (N55 47B) 实车同构仿真：
    #        验证 1A 80 识别 vendor=0x08 (Bosch)，43B/47B 均不误锁 MSV80，且精确解出
    #        WT=92C / OIL=88C (22 58 22) / RPM=961 / VOLT=14.2V / FUEL=14.8L。
    if sd_bin:
        for bprof in ("n20", "n55"):
            gsrv_b = FakeGmtpB0909Server(only_fa=False, bosch_profile=bprof)
            gsrv_b.start()
            try:
                with tempfile.TemporaryDirectory() as b_td:
                    rsd_b = subprocess.run(
                        [sd_bin, str(gsrv_b.port), b_td],
                        capture_output=True, text=True, timeout=25
                    )
                    print(rsd_b.stdout)
                    if rsd_b.returncode != 0:
                        raise SystemExit(f"test_sd_plugin_host (bosch={bprof}) failed ({rsd_b.returncode}):\n{rsd_b.stderr}\n{rsd_b.stdout}")
                    slog_txt = (Path(b_td) / "sdata.log").read_text()
                    if "DME vendor=0x08 (Bosch)" not in slog_txt:
                        raise SystemExit(f"missing DME vendor=0x08 (Bosch) in sdata.log for {bprof}:\n{slog_txt}")
                    if gsrv_b.accept_count != 1:
                        raise SystemExit(f"expected single stable connection for bosch={bprof}, got {gsrv_b.accept_count}")
                    if gsrv_b.forbidden_seen:
                        raise SystemExit(f"forbidden requests seen for bosch={bprof}: {gsrv_b.forbidden_seen}")
                    if gsrv_b.bad_ctrl_seen:
                        raise SystemExit(f"bosch={bprof} SERVER RECEIVED BAD b[11] CONTROL BYTE: {gsrv_b.bad_ctrl_seen}")
            finally:
                gsrv_b.stop()

    # 10. F18 无 MOST 诊断场景：原生 CDS + 本机 Mock HSFZ 6801 (0x63 22 17 0C) 全链路验证
    if sd_bin:
        hsfz_sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        hsfz_sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        hsfz_sock.bind(("127.0.0.1", 0))
        hsfz_sock.listen(4)
        hsfz_port = hsfz_sock.getsockname()[1]
        hsfz_stop = threading.Event()
        hsfz_state = {"reqs": 0, "alive_ok": False}

        def serve_hsfz():
            while not hsfz_stop.is_set():
                try:
                    hsfz_sock.settimeout(0.3)
                    c, _ = hsfz_sock.accept()
                except socket.timeout:
                    continue
                except OSError:
                    break
                try:
                    c.settimeout(2.0)
                    rx = c.recv(32)
                    if rx == bytes.fromhex("000000050001F46322170C"):
                        hsfz_state["reqs"] += 1
                        # 先回 ACK + ALIVE，验证客户端正确应答 ALIVE 后继续收 DATA
                        c.sendall(bytes.fromhex("000000050002F46322170C"))
                        c.sendall(bytes.fromhex("0000000200120000"))
                        alive_rsp = c.recv(16)
                        if alive_rsp == bytes.fromhex("00000002001200F4"):
                            hsfz_state["alive_ok"] = True
                        # 63 F4 62 17 0C 38 BA = 14522 mV => 14.5V
                        c.sendall(bytes.fromhex("00000007000163F462170C38BA"))
                except OSError:
                    pass
                finally:
                    try:
                        c.close()
                    except OSError:
                        pass

        hth = threading.Thread(target=serve_hsfz, daemon=True)
        hth.start()
        try:
            with tempfile.TemporaryDirectory() as f18_td:
                rf18 = subprocess.run(
                    [sd_bin, "--f18", str(hsfz_port), f18_td],
                    capture_output=True, text=True, timeout=15
                )
                print(rf18.stdout)
                if rf18.returncode != 0:
                    raise SystemExit(f"test_sd_plugin_host --f18 failed ({rf18.returncode}):\n{rf18.stderr}\n{rf18.stdout}")
                if hsfz_state["reqs"] < 1 or not hsfz_state["alive_ok"]:
                    raise SystemExit(f"HSFZ mock check failed: {hsfz_state}")
        finally:
            hsfz_stop.set()
            try:
                hsfz_sock.close()
            except OSError:
                pass
            hth.join(timeout=2.0)

    # 11. F18 全超时场景：验证 probe_hits.txt 的 TO 日志限流 (<= 32 行且含 TO_SUPPRESSED)
    if sd_bin:
        to_sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        to_sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        to_sock.bind(("127.0.0.1", 0))
        to_sock.listen(4)
        to_port = to_sock.getsockname()[1]
        to_stop = threading.Event()

        def serve_all_to():
            while not to_stop.is_set():
                try:
                    to_sock.settimeout(0.3)
                    c, _ = to_sock.accept()
                except socket.timeout:
                    continue
                except OSError:
                    break
                try:
                    c.settimeout(1.0)
                    while not to_stop.is_set():
                        hdr = c.recv(2)
                        if len(hdr) < 2:
                            break
                        flen = struct.unpack(">H", hdr)[0]
                        if flen < 4:
                            break
                        rest = b""
                        while len(rest) < flen - 2:
                            ch = c.recv(flen - 2 - len(rest))
                            if not ch:
                                break
                            rest += ch
                        fr = hdr + rest
                        if fr[2] == 0x06:
                            c.sendall(bytes.fromhex("000806DB00010002"))
                        elif fr[2] == 0x01 and fr[3] == 0x09:
                            c.sendall(bytes.fromhex("00040304"))
                            reg_body = bytes([0x02, 0xDB, 0x00, 0x00, 0x02, 0x00, 0x0A, 0x01, 0x0C, 0x00, 0x01, 0x00, 0x06, 0xF7])
                            c.sendall(struct.pack(">H", len(reg_body) + 2) + reg_body)
                        # 所有诊断请求一律静默不回包，模拟 F18 mtp03 全超时
                except OSError:
                    pass
                finally:
                    try:
                        c.close()
                    except OSError:
                        pass

        tth = threading.Thread(target=serve_all_to, daemon=True)
        tth.start()
        try:
            with tempfile.TemporaryDirectory() as to_td:
                # 预创建 enable_wide_scan=false 并让探测轮询快速触发 >32 条 TO
                rto = subprocess.run(
                    [sd_bin, "--to-cap", str(to_port), to_td],
                    capture_output=True, text=True, timeout=90
                )
                print(rto.stdout)
                if rto.returncode != 0:
                    raise SystemExit(f"test_sd_plugin_host --to-cap failed ({rto.returncode}):\n{rto.stderr}\n{rto.stdout}")
                hits_txt = (Path(to_td) / "probe_hits.txt").read_text()
                to_lines = [ln for ln in hits_txt.splitlines() if ln.startswith("TO ecu=")]
                if len(to_lines) != 32:
                    raise SystemExit(f"expected exactly 32 TO ecu= lines, got {len(to_lines)}:\n{hits_txt}")
                if "TO_SUPPRESSED limit=32" not in hits_txt:
                    raise SystemExit(f"missing TO_SUPPRESSED marker:\n{hits_txt}")
        finally:
            to_stop.set()
            try:
                to_sock.close()
            except OSError:
                pass
            tth.join(timeout=2.0)

    # 12. F02 MSV90 (GMTP v1, 注册表含静音 0xF7 + 正常 0xFA, 22 F1 50=0F13E0, 2C F303=88C)
    # 13. F18 N20 MEVD1724 (MOIP 1.2, 无 0xF7 仅 10 36 60 63 F0 F2 FA, 22 40 00 49B, 2C F303=88C)
    # 14. F18 N20 单步 2C 01 F3 03 返回 NRC 0x31 不踢断健康会话 (WT=92, RPM=961, OIL=--)
    if sd_bin:
        class FakeFSeriesServer:
            def __init__(self, proto: str, engine: str, silent_f7: bool = False,
                         nrc31_2c01: bool = False, custom_entries=None,
                         all_silent: bool = False, require_dev_id: int = 0,
                         msv90_1a80_ok: bool = False):
                self.proto = proto          # "gmtp" or "moip"
                self.engine = engine        # "msv90" or "mevd1724"
                self.silent_f7 = silent_f7
                self.nrc31_2c01 = nrc31_2c01
                self.custom_entries = custom_entries
                self.all_silent = all_silent
                self.require_dev_id = require_dev_id
                self.msv90_1a80_ok = msv90_1a80_ok
                self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
                self.sock.bind(("127.0.0.1", 0))
                self.sock.listen(8)
                self.port = self.sock.getsockname()[1]
                self.stop_ev = threading.Event()
                self.thread = threading.Thread(target=self._serve, daemon=True)
                self.accept_count = 0
                self.forbidden_seen = []
                self.bad_ctrl_seen = []
                self.stale_6c_sent = False
                self.lock = threading.Lock()

            def start(self):
                self.thread.start()

            def stop(self):
                self.stop_ev.set()
                try:
                    self.sock.close()
                except OSError:
                    pass
                self.thread.join(timeout=2.0)

            def _serve(self):
                while not self.stop_ev.is_set():
                    try:
                        conn, _ = self.sock.accept()
                    except OSError:
                        break
                    with self.lock:
                        self.accept_count += 1
                    threading.Thread(target=self._handle_client, args=(conn,), daemon=True).start()

            def _read_frame(self, conn: socket.socket):
                hdr = b""
                while len(hdr) < 2:
                    chunk = conn.recv(2 - len(hdr))
                    if not chunk:
                        return None
                    hdr += chunk
                flen = struct.unpack(">H", hdr)[0]
                if flen < 4:
                    return None
                rest = b""
                while len(rest) < flen - 2:
                    chunk = conn.recv(flen - 2 - len(rest))
                    if not chunk:
                        return None
                    rest += chunk
                return hdr + rest

            def _send_reply(self, conn: socket.socket, tester: int, ecu: int, payload: bytes):
                if self.proto == "gmtp":
                    conn.sendall(make_gmtp_diag_reply(0x0100, tester, ecu, payload))
                else:
                    conn.sendall(make_fblock_diag_reply(tester, ecu, payload))

            def _handle_client(self, conn: socket.socket):
                try:
                    conn.settimeout(5.0)
                    while not self.stop_ev.is_set():
                        fr = self._read_frame(conn)
                        if fr is None:
                            break
                        mt, ms = fr[2], fr[3]
                        if mt == 0x06:
                            if self.proto == "moip":
                                conn.sendall(bytes.fromhex("000806DB00010002"))
                        elif mt == 0x01 and ms == 0x09:
                            if self.proto == "gmtp":
                                conn.sendall(bytes.fromhex("000604DB0000"))
                                conn.sendall(bytes.fromhex("00060BDB0100"))
                                if self.custom_entries is not None:
                                    entries = list(self.custom_entries)
                                else:
                                    entries = [(0x0100, 0x06, x) for x in (0x10, 0x36, 0x60, 0x63, 0xF0, 0xF2, 0xF7, 0xFA)]
                                conn.sendall(make_gmtp_reg_frame(entries))
                                conn.sendall(bytes.fromhex("00040500"))
                            else:
                                conn.sendall(bytes.fromhex("00040304"))
                                raw = []
                                for x in (0x10, 0x36, 0x60, 0x63, 0xF0, 0xF2, 0xFA):
                                    raw.extend([0x01, 0x00, 0x06, x])
                                reg_body = bytes([0x02, 0xDB, 0x00, 0x00, 0x02, 0x00, 0x0A, 0x01, 0x0C, 0x00] + raw)
                                conn.sendall(struct.pack(">H", len(reg_body) + 2) + reg_body)
                        elif mt == 0x05 and ms == 0x01:
                            pass
                        elif mt == 0x01 and ms == 0x00:
                            pass
                        elif mt == 0x02 and ms == 0xDB and len(fr) >= 15 and fr[6] == 0x06 and fr[8:10] == b"\x00\x50":
                            hdr_dev = (fr[4] << 8) | fr[5]
                            tester, ecu, req = fr[12], fr[13], fr[14:]
                            if req[0] in (0x14, 0x2E, 0x27, 0x31, 0x10, 0x11, 0x34, 0x36, 0x37):
                                with self.lock:
                                    self.forbidden_seen.append((ecu, req.hex().upper()))
                            if self.proto == "gmtp" and fr[11] != 0x01:
                                with self.lock:
                                    self.bad_ctrl_seen.append((ecu, fr[11], req.hex().upper()))
                                conn.sendall(bytes([0x00, 0x0C, 0x02, 0x00, 0x01, 0x03, 0x06, tester, 0x00, 0x50, 0x00, 0x01]))
                                continue
                            if self.proto == "moip" and fr[11] != 0x00:
                                with self.lock:
                                    self.bad_ctrl_seen.append((ecu, fr[11], req.hex().upper()))
                                continue
                            if self.all_silent:
                                continue
                            # 模拟 F 系 0xF7 路由全静音
                            if self.silent_f7 and tester == 0xF7:
                                continue
                            # 模拟 GMTP 远端节点要求帧头 b[4..5] 填真实 DeviceID
                            if self.require_dev_id and hdr_dev != self.require_dev_id:
                                continue
                            # 只有 0xFA 通道正常工作
                            if tester != 0xFA:
                                continue
                            if ecu == 0x12:
                                if req == b"\x1A\x80":
                                    if self.msv90_1a80_ok:
                                        rsp = bytearray(60)
                                        rsp[0:2] = b"\x5A\x80"
                                        rsp[18] = 0x04  # Siemens vendor
                                        self._send_reply(conn, tester, ecu, bytes(rsp))
                                    else:
                                        self._send_reply(conn, tester, ecu, bytes([0x7F, 0x1A, 0x11]))
                                elif req == b"\x22\xF1\x50":
                                    idx = b"\x0F\x13\xE0" if self.engine == "msv90" else b"\x0F\x18\x10"
                                    self._send_reply(conn, tester, ecu, b"\x62\xF1\x50" + idx)
                                elif req == b"\x22\x40\x00":
                                    if self.engine == "msv90":
                                        rsp = bytearray(47)
                                        rsp[0:3] = b"\x62\x40\x00"
                                        rsp[10:12] = struct.pack(">H", 961)
                                        rsp[19] = 187   # 92C
                                        rsp[30] = 0x20  # 干扰字节：若误锁 MSV80 会算出 -24C
                                    else:
                                        rsp = bytearray(49)  # 非 43..47B
                                        rsp[0:3] = b"\x62\x40\x00"
                                        rsp[13:15] = struct.pack(">H", 961 * 4)
                                        rsp[22] = 187   # 92C
                                    self._send_reply(conn, tester, ecu, bytes(rsp))
                                elif req == b"\x2C\x03\xF3\x03":
                                    if self.engine == "msv90":
                                        self._send_reply(conn, tester, ecu, bytes([0x7F, 0x2C, 0x31]))
                                    else:
                                        self._send_reply(conn, tester, ecu, bytes([0x6C, 0x03, 0xF3, 0x03]))
                                elif req == b"\x2C\x01\xF3\x03\x44\x02\x01\x02":
                                    if self.nrc31_2c01:
                                        self._send_reply(conn, tester, ecu, bytes([0x7F, 0x2C, 0x31]))
                                    else:
                                        if self.engine == "msv90" and not self.stale_6c_sent:
                                            self.stale_6c_sent = True
                                            self._send_reply(conn, tester, ecu, bytes([0x6C, 0x01, 0xF3, 0x01]))
                                        self._send_reply(conn, tester, ecu, bytes([0x6C, 0x01, 0xF3, 0x03]))
                                elif req == b"\x22\xF3\x03":
                                    if self.engine == "msv90":
                                        self._send_reply(conn, tester, ecu, bytes([0x62, 0xF3, 0x03, 0x03, 0x70]))  # 88C
                                    else:
                                        self._send_reply(conn, tester, ecu, bytes([0x62, 0xF3, 0x03, 0x00, 0xB6]))  # 88C
                                elif req == b"\x22\xF4\x42":
                                    self._send_reply(conn, tester, ecu, bytes([0x62, 0xF4, 0x42]) + struct.pack(">H", 14200))
                                else:
                                    self._send_reply(conn, tester, ecu, bytes([0x7F, req[0], 0x31]))
                            elif ecu == 0x60 and req == b"\x21\x0A":
                                self._send_reply(conn, tester, ecu, bytes([0x61, 0x0A, 0x08, 0xC0, 0x00, 0x00, 0x08, 0xC0, 0x07, 0x6E, 0x01]))
                            else:
                                self._send_reply(conn, tester, ecu, bytes([0x7F, req[0], 0x31]))
                except OSError:
                    pass
                finally:
                    try:
                        conn.close()
                    except OSError:
                        pass

        f_cases = [
            ("F02-MSV90-GMTP", "gmtp", "msv90", True, False, "1", ("MOIP registry 06:", "tester=0xFA", "0F13E0"), 2, None, 0, False),
            ("F02-MSV90-1A80-OK-STILL-F150", "gmtp", "msv90", True, False, "1", ("MOIP registry 06:", "tester=0xFA", "0F13E0"), 2, None, 0, True),
            ("F18-N20-MOIP", "moip", "mevd1724", False, False, "1", ("MOIP registry 06: 10 36 60 63 F0 F2 FA", "tester=0xFA", "0F1810"), 1, None, 0, False),
            ("F18-N20-2C01-NRC31", "moip", "mevd1724", False, True, "0", ("MOIP registry 06:", "tester=0xFA", "0F1810"), 1, None, 0, False),
            ("F02-REMOTE-DEVID-0110", "gmtp", "msv90", False, False, "1",
             ("MOIP registry 06: 10 60 63 F0 F2 FA", "FA@0110", "tester=0xFA", "dev=0x0110", "0F13E0"),
             1,
             [(0x0110, 0x06, 0x10), (0x0160, 0x06, 0x60), (0x0200, 0x06, 0x63),
              (0x0110, 0x06, 0xF0), (0x0110, 0x06, 0xF2), (0x0110, 0x06, 0xFA)],
             0x0110, False),
        ]
        for label, proto, engine, silent_f7, nrc31_2c01, exp_oil, log_markers, exp_acc, custom_entries, req_dev, msv90_1a80_ok in f_cases:
            fsrv = FakeFSeriesServer(proto, engine, silent_f7=silent_f7, nrc31_2c01=nrc31_2c01,
                                     custom_entries=custom_entries, require_dev_id=req_dev,
                                     msv90_1a80_ok=msv90_1a80_ok)
            fsrv.start()
            try:
                with tempfile.TemporaryDirectory() as ftd:
                    rf = subprocess.run(
                        [sd_bin, "--fseries", str(fsrv.port), ftd, exp_oil],
                        capture_output=True, text=True, timeout=25
                    )
                    print(rf.stdout)
                    if rf.returncode != 0:
                        raise SystemExit(f"test_sd_plugin_host --fseries ({label}) failed ({rf.returncode}):\n{rf.stderr}\n{rf.stdout}")
                    if fsrv.forbidden_seen:
                        raise SystemExit(f"forbidden requests seen in {label}: {fsrv.forbidden_seen}")
                    if fsrv.bad_ctrl_seen:
                        raise SystemExit(f"bad b[11] control byte seen in {label}: {fsrv.bad_ctrl_seen}")
                    if fsrv.accept_count != exp_acc:
                        raise SystemExit(f"{label}: expected accept_count=={exp_acc}, got {fsrv.accept_count}")
                    slog = (Path(ftd) / "sdata.log").read_text()
                    for mk in log_markers:
                        if mk not in slog:
                            raise SystemExit(f"{label}: missing '{mk}' in sdata.log:\n{slog}")
                    if engine == "msv90" and not fsrv.stale_6c_sent:
                        raise SystemExit(f"{label}: expected stale 6C 01 F3 01 injection to run")
            finally:
                fsrv.stop()

        # 场景 A: GMTP 全静音兜底停留 0xFA（绝不误停 0xF2）
        f02_entries = [
            (0x0110, 0x06, 0x10), (0x0160, 0x06, 0x60), (0x0200, 0x06, 0x63),
            (0x0110, 0x06, 0xF0), (0x0110, 0x06, 0xF2), (0x0110, 0x06, 0xFA),
        ]
        fsrv_sil = FakeFSeriesServer("gmtp", "msv90", custom_entries=f02_entries, all_silent=True)
        fsrv_sil.start()
        try:
            with tempfile.TemporaryDirectory() as ftd:
                rf = subprocess.run(
                    [sd_bin, "--fseries-silent", str(fsrv_sil.port), ftd],
                    capture_output=True, text=True, timeout=25
                )
                print(rf.stdout)
                if rf.returncode != 0:
                    raise SystemExit(f"test_sd_plugin_host --fseries-silent failed ({rf.returncode}):\n{rf.stderr}\n{rf.stdout}")
                slog = (Path(ftd) / "sdata.log").read_text()
                for mk in ("MOIP registry 06: 10 60 63 F0 F2 FA", "MOIP reg06 dev:", "FA@0110", "tester=0xFA"):
                    if mk not in slog:
                        raise SystemExit(f"F02-ALL-SILENT-STAYS-FA: missing '{mk}' in sdata.log:\n{slog}")
                if "tester=0xF2" in slog:
                    raise SystemExit(f"F02-ALL-SILENT-STAYS-FA: wrongly settled on 0xF2:\n{slog}")
                if fsrv_sil.bad_ctrl_seen:
                    raise SystemExit(f"F02-ALL-SILENT-STAYS-FA: bad b[11] control byte seen: {fsrv_sil.bad_ctrl_seen}")
        finally:
            fsrv_sil.stop()

    print("ALL E2E MOIP 1.2 + B0909 GMTP V1 TESTS PASSED.")


if __name__ == "__main__":
    main()
