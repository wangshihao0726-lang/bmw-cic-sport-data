#!/usr/bin/env python3
"""生成 BMW CIC 手套箱 U 盘只读诊断目录。

严格只读车机文件系统：自动扫描 /fs/usb0 /fs/usb1 /fs/usb2，仅写入 U 盘 E92_MOIP_PROBE/ 与 /tmp（RAM），不挂载可写分区、不删除车机文件、不重启 CIC。
"""
import argparse
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from encdec_sh import transform  # noqa: E402

SCRIPT_PLAIN = (
    "#!/bin/ksh\n"
    "PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/usr/bin:/mnt/EFS_RO/sbin:/mnt/EFS_RO/usr/sbin:/mnt/EFS_RO/opt/bin:/proc/boot\n"
    "export PATH\n"
    "umask 022\n"
    'USB=""\n'
    "for d in /fs/usb0 /fs/usb1 /fs/usb2; do\n"
    '  if [ -d "$d/E92_MOIP_PROBE" ]; then\n'
    '    USB="$d"\n'
    "    break\n"
    "  fi\n"
    "done\n"
    'if [ -z "$USB" ]; then\n'
    "  for d in /fs/usb0 /fs/usb1 /fs/usb2; do\n"
    '    if [ -d "$d" ]; then\n'
    '      USB="$d"\n'
    "      break\n"
    "    fi\n"
    "  done\n"
    "fi\n"
    '[ -n "$USB" ] || exit 1\n'
    'OUT="$USB/E92_MOIP_PROBE"\n'
    'DONE="$OUT/DONE"\n'
    '[ -f "$DONE" ] && exit 0\n'
    'mkdir -p "$OUT" 2>/dev/null\n'
    'LOG="$OUT/sysinfo.log"\n'
    "{\n"
    '  echo "=== E92 B0909 READ-ONLY PROBE (CSA BRIDGE) ==="\n'
    "  uname -a 2>&1\n"
    '  echo "=== /etc/L6Version.txt ==="\n'
    "  cat /etc/L6Version.txt 2>&1\n"
    '  echo "=== /mnt/hbdata/.version ==="\n'
    "  cat /mnt/hbdata/.version 2>&1\n"
    '  echo "=== /dev/name/local ==="\n'
    "  ls -la /dev/name/local 2>&1\n"
    '  echo "=== /mnt/HBpersistence ==="\n'
    "  ls -la /mnt/HBpersistence 2>&1\n"
    '  echo "=== /etc/ipf.conf ==="\n'
    "  cat /etc/ipf.conf 2>&1\n"
    '  echo "=== IFCONFIG ==="\n'
    "  ifconfig -a 2>&1\n"
    "} > \"$LOG\"\n"
    'pidin > "$OUT/pidin.log" 2>&1\n'
    "/bin/sync 2>/dev/null\n"
    "sync 2>/dev/null\n"
    "run_csa_probe() {\n"
    '  PID_ID="$1"\n'
    '  TCP_PORT="$2"\n'
    '  TAG="$3"\n'
    '  /mnt/EFS_RO/usr/bin/ChannelSocketAdapter -v "$PID_ID" > "$OUT/csa_${TAG}.log" 2>&1 &\n'
    "  CSA_PID=$!\n"
    "  sleep 2\n"
    '  /tmp/moip_probe -p "$TCP_PORT" --e92-full-scan --log "$OUT/moip_${TAG}.log" > "$OUT/moip_${TAG}_stdout.log" 2>&1\n'
    "  RC=$?\n"
    '  echo "EXIT=$RC" >> "$OUT/moip_${TAG}_stdout.log"\n'
    '  kill "$CSA_PID" 2>/dev/null\n'
    "  sleep 1\n"
    '  kill -9 "$CSA_PID" 2>/dev/null\n'
    "  /bin/sync 2>/dev/null\n"
    "  sync 2>/dev/null\n"
    '  return "$RC"\n'
    "}\n"
    'if [ -f "$OUT/moip_probe" ]; then\n'
    '  cp "$OUT/moip_probe" /tmp/moip_probe 2>/dev/null\n'
    "  chmod 755 /tmp/moip_probe 2>/dev/null\n"
    "  run_csa_probe 3 10223 p3\n"
    "  P3_RC=$?\n"
    '  if [ "$P3_RC" -ne 0 ]; then\n'
    "    run_csa_probe 1 10221 p1\n"
    "  fi\n"
    "  rm -f /tmp/moip_probe 2>/dev/null\n"
    "else\n"
    '  echo "NO_SH4_MOIP_PROBE_BIN" > "$OUT/moip_p3_stdout.log"\n'
    "fi\n"
    'echo "OK" > "$DONE"\n'
    "/bin/sync 2>/dev/null\n"
    "sync 2>/dev/null\n"
    "exit 0\n"
)

README_PLAIN = (
    "BMW E92 CIC (B0909-500-0920E) 手套箱 U 盘只读全量扫描说明（第 4 轮 B0909 02 00 实车实证版（一趟扫全））\n"
    "=================================================================================================\n\n"
    "本版已基于实车 CicHighAsnSecond / HmiMain 反汇编完成 B0909 GMTP v1 协议适配：\n"
    "- 自动识别 04DB/0BDB/0701/0500/0Axx 帧格式，自动应答 0004 0501 心跳保活\n"
    "- 完整输出本车 91 项 MOST 注册表 (MOIP_REG_ALL) 与原始帧摘要\n"
    "- 自动选择可用 06/XX 诊断实例完成 JBE/KOMBI/MSV80/GS1912 只读全量扫描\n\n"
    "1. 确保本 U 盘根目录直接包含 copie_scr.sh 与 E92_MOIP_PROBE 文件夹。\n"
    "2. 车辆着车怠速约 1 分钟（等 CIC 完全启动），将 U 盘插入手套箱 USB 口，等待 60–120 秒。\n"
    "3. 拔回 U 盘，把 E92_MOIP_PROBE 目录下的日志文件发回分析：\n"
    "   - sysinfo.log（含 /dev/name/local、/mnt/HBpersistence 与 /etc/ipf.conf）\n"
    "   - csa_p3.log / moip_p3_stdout.log / moip_p3.log（全量注册表与只读扫描原始响应）\n"
    "   - csa_p1.log / moip_p1_stdout.log / moip_p1.log（仅在 p3 失败时自动回退测试 mtp01）\n"
    "   - DONE（出现即代表扫描全部结束）\n\n"
    "安全说明：\n"
    "- 严格只读车机文件系统：仅在内存临时启动原厂 ChannelSocketAdapter，结束后自动 kill 清理，不写 Flash、不建持久标记、不重启 CIC。\n"
    "- 探针内置严格只读白名单（仅允许 1A/21/22/2C 10/2C 01|03(F2xx/F3xx)/3E），永久拒绝 0x14 清码及任何写入/刷写服务。\n"
    "- 如需重新运行一次，先删除 U 盘里的 E92_MOIP_PROBE/DONE 文件即可。\n"
)


def build_usb_dir(out_dir: Path, probe_bin: Path = None) -> Path:
    probe_dir = out_dir / "E92_MOIP_PROBE"
    probe_dir.mkdir(parents=True, exist_ok=True)

    plain_bytes = SCRIPT_PLAIN.replace("\r\n", "\n").encode("ascii")
    if b"\r" in plain_bytes:
        raise RuntimeError("plain script must use LF line endings only")

    plain_path = probe_dir / "copie_scr_plain.ksh"
    encoded_path = out_dir / "copie_scr.sh"

    encoded_bytes = transform(plain_bytes)
    assert transform(encoded_bytes) == plain_bytes, "copie_scr.sh round-trip mismatch"

    plain_path.write_bytes(plain_bytes)
    encoded_path.write_bytes(encoded_bytes)
    (probe_dir / "README.txt").write_text(README_PLAIN, encoding="utf-8")

    if probe_bin is not None:
        if not probe_bin.exists():
            raise SystemExit(f"probe binary not found: {probe_bin}")
        shutil.copy2(probe_bin, probe_dir / "moip_probe")

    return encoded_path


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", type=Path, default=Path("out/usb/E92-MOIP-Check-USB"))
    ap.add_argument("--probe-bin", type=Path, default=None)
    args = ap.parse_args()
    enc = build_usb_dir(args.out, args.probe_bin)
    print(f"OK: generated {enc} (round-trip verified, LF only)")


if __name__ == "__main__":
    main()
