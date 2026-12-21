#!/usr/bin/env python3
"""打包 Windows QNX Momentics 6.3.0 一键编译工具包 (E92-MOIP-Probe-QNX630-WinKit.zip)。"""
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

PS1_SCRIPT = """param(
    [string]$OutDir = "USB_OUT",
    [string]$ProbeBin = ""
)
$ErrorActionPreference = "Stop"

function Invoke-EncDecSH([byte[]]$Data) {
    $script:sdataSeed = [uint64]0x001BE3AC
    [uint64]$mask = [uint64]0xFFFFFFFF
    function Next-Rand {
        [uint64]$prev = $script:sdataSeed
        [uint64]$r1 = (($script:sdataSeed -shr 1) -bor (($script:sdataSeed -shl 31) -band $mask)) -band $mask
        [uint64]$r3 = (((($r1 -shr 16) -band [uint64]0xFF) + $r1) -band $mask)
        [uint64]$r1b = ((($r3 -shr 8) -band [uint64]0xFF) -shl 16) -band $mask
        $script:sdataSeed = (([uint64]0x100000000 + $r3) - $r1b) -band $mask
        return $prev
    }
    $null = Next-Rand
    $out = New-Object byte[] $Data.Length
    for ($i = 0; $i -lt $Data.Length; $i++) {
        $k = [byte]((Next-Rand) -band [uint64]0xFF)
        $out[$i] = $Data[$i] -bxor $k
    }
    return ,$out
}

$probeDir = Join-Path $OutDir "E92_MOIP_PROBE"
New-Item -ItemType Directory -Force -Path $probeDir | Out-Null

$plain = @(
    '#!/bin/ksh'
    'PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/usr/bin:/mnt/EFS_RO/sbin:/mnt/EFS_RO/usr/sbin:/mnt/EFS_RO/opt/bin:/proc/boot'
    'export PATH'
    'umask 022'
    'USB=""'
    'for d in /fs/usb0 /fs/usb1 /fs/usb2; do'
    '  if [ -d "$d/E92_MOIP_PROBE" ]; then'
    '    USB="$d"'
    '    break'
    '  fi'
    'done'
    'if [ -z "$USB" ]; then'
    '  for d in /fs/usb0 /fs/usb1 /fs/usb2; do'
    '    if [ -d "$d" ]; then'
    '      USB="$d"'
    '      break'
    '    fi'
    '  done'
    'fi'
    '[ -n "$USB" ] || exit 1'
    'OUT="$USB/E92_MOIP_PROBE"'
    'DONE="$OUT/DONE"'
    '[ -f "$DONE" ] && exit 0'
    'mkdir -p "$OUT" 2>/dev/null'
    'LOG="$OUT/sysinfo.log"'
    '{'
    '  echo "=== E92 B0909 READ-ONLY PROBE (CSA BRIDGE) ==="'
    '  uname -a 2>&1'
    '  echo "=== /etc/L6Version.txt ==="'
    '  cat /etc/L6Version.txt 2>&1'
    '  echo "=== /mnt/hbdata/.version ==="'
    '  cat /mnt/hbdata/.version 2>&1'
    '  echo "=== /dev/name/local ==="'
    '  ls -la /dev/name/local 2>&1'
    '  echo "=== /mnt/HBpersistence ==="'
    '  ls -la /mnt/HBpersistence 2>&1'
    '  echo "=== /etc/ipf.conf ==="'
    '  cat /etc/ipf.conf 2>&1'
    '  echo "=== IFCONFIG ==="'
    '  ifconfig -a 2>&1'
    '} > "$LOG"'
    'pidin > "$OUT/pidin.log" 2>&1'
    '/bin/sync 2>/dev/null'
    'sync 2>/dev/null'
    'run_csa_probe() {'
    '  PID_ID="$1"'
    '  TCP_PORT="$2"'
    '  TAG="$3"'
    '  /mnt/EFS_RO/usr/bin/ChannelSocketAdapter -v "$PID_ID" > "$OUT/csa_${TAG}.log" 2>&1 &'
    '  CSA_PID=$!'
    '  sleep 2'
    '  /tmp/moip_probe -p "$TCP_PORT" --e92-full-scan --log "$OUT/moip_${TAG}.log" > "$OUT/moip_${TAG}_stdout.log" 2>&1'
    '  RC=$?'
    '  echo "EXIT=$RC" >> "$OUT/moip_${TAG}_stdout.log"'
    '  kill "$CSA_PID" 2>/dev/null'
    '  sleep 1'
    '  kill -9 "$CSA_PID" 2>/dev/null'
    '  /bin/sync 2>/dev/null'
    '  sync 2>/dev/null'
    '  return "$RC"'
    '}'
    'if [ -f "$OUT/moip_probe" ]; then'
    '  cp "$OUT/moip_probe" /tmp/moip_probe 2>/dev/null'
    '  chmod 755 /tmp/moip_probe 2>/dev/null'
    '  run_csa_probe 3 10223 p3'
    '  P3_RC=$?'
    '  if [ "$P3_RC" -ne 0 ]; then'
    '    run_csa_probe 1 10221 p1'
    '  fi'
    '  rm -f /tmp/moip_probe 2>/dev/null'
    'else'
    '  echo "NO_SH4_MOIP_PROBE_BIN" > "$OUT/moip_p3_stdout.log"'
    'fi'
    'echo "OK" > "$DONE"'
    '/bin/sync 2>/dev/null'
    'sync 2>/dev/null'
    'exit 0'
) -join "`n"
$plain = $plain + "`n"
[byte[]]$plainBytes = [System.Text.Encoding]::ASCII.GetBytes($plain)
[byte[]]$encBytes = Invoke-EncDecSH $plainBytes
[byte[]]$chkBytes = Invoke-EncDecSH $encBytes
if ([System.Convert]::ToBase64String($chkBytes) -ne [System.Convert]::ToBase64String($plainBytes)) {
    throw "copie_scr.sh round-trip verification failed!"
}

[System.IO.File]::WriteAllBytes((Join-Path $probeDir "copie_scr_plain.ksh"), $plainBytes)
[System.IO.File]::WriteAllBytes((Join-Path $OutDir "copie_scr.sh"), $encBytes)

if ($ProbeBin -and (Test-Path $ProbeBin)) {
    Copy-Item -Force $ProbeBin (Join-Path $probeDir "moip_probe")
}
Write-Host "OK: generated $OutDir\copie_scr.sh (round-trip verified, LF only)"
"""

README_TXT = """BMW CIC (B0909-500-0920E) 手套箱 U 盘只读探针编译工具包
========================================================

适用环境:
  已安装 QNX Momentics 6.3.0（或 6.3.2）的 Windows 电脑（无需安装 Python）。

使用步骤:
  1. 将本压缩包完整解压到一个不含中文/空格的路径（例如 C:\\E92MoipKit）。
  2. 双击运行 tools\\build_qnx630_win.cmd（使用实车零禁令符号平台层 src\\plat\\plat_qnx_sh4.c 与 -std=c99 编译）。
  3. 成功后会在当前目录下生成 USB_OUT\\ 文件夹，内含：
       - USB_OUT\\copie_scr.sh               （已加密、纯 LF 换行）
       - USB_OUT\\E92_MOIP_PROBE\\moip_probe  （QNX SH-4 实车可执行探针）
       - USB_OUT\\E92_MOIP_PROBE\\copie_scr_plain.ksh
  4. 将 USB_OUT\\ 里面的所有内容复制到一张 FAT32 格式 U 盘的根目录。
  5. 车辆通电（IGN ON 或着车怠速，建议等待 CIC 完全启动约 1 分钟），将 U 盘插入手套箱 USB 口。
  6. 等待约 60-120 秒（脚本严格只读车机文件系统、不修改 Flash、不重启 CIC）。
  7. 拔回 U 盘，把 E92_MOIP_PROBE\\ 目录下的以下日志发回分析：
       - sysinfo.log
       - pidin.log
       - csa_p3.log / moip_p3_stdout.log / moip_p3.log
       - csa_p1.log / moip_p1_stdout.log / moip_p1.log（仅在 p3 失败时自动回退生成）
       - DONE（出现即代表脚本执行完毕）

安全声明:
  - 探针内置严格只读白名单（仅允许 1A/21/22/2C 10/2C 01|03(F2xx/F3xx)/3E）。
  - 永久拒绝 0x14 (ClearDTC) 与所有写入、安全访问、复位、刷写服务。
  - copie_scr.sh 自动扫描 /fs/usb0 /fs/usb1 /fs/usb2，只写入 U 盘 E92_MOIP_PROBE/ 与 /tmp（内存），不执行 mount -uw。

License: MITNC-NC-1.0 (Non-Commercial, see LICENSE)
"""


def build_zip(out_zip: Path) -> Path:
    out_zip.parent.mkdir(parents=True, exist_ok=True)
    include_files = [
        "LICENSE",
        "include/cicfw/module.h",
        "include/sdata/math_u32.h",
        "include/sdata/plat.h",
        "include/sdata/moip_ro.h",
        "include/sdata/telemetry.h",
        "include/sdata/statusbar_b0909.h",
        "include/sdata/hmi_native_b0909.h",
        "include/sdata/hmi_profile.h",
        "include/sdata/ui_model.h",
        "src/core/math_u32.c",
        "src/core/moip_ro.c",
        "src/core/telemetry.c",
        "src/core/statusbar_b0909.c",
        "src/core/ui_model.c",
        "src/plat/plat_qnx_sh4.c",
        "src/plat/plat_posix.c",
        "tools/moip_probe.c",
        "tools/encdec_sh.py",
        "tools/make_probe_usb.py",
        "tools/verify_sh4_elf.py",
        "tools/build_qnx630_win.cmd",
    ]
    with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for rel in include_files:
            p = ROOT / rel
            if not p.exists():
                raise SystemExit(f"missing file for WinKit: {p}")
            if rel.endswith(".cmd"):
                # 确保批处理文件为 CRLF
                data = p.read_bytes().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
                zf.writestr(rel, data)
            else:
                zf.write(p, arcname=rel)
        zf.writestr("tools/make_probe_usb.ps1", PS1_SCRIPT.replace("\r\n", "\n").replace("\n", "\r\n").encode("ascii"))
        zf.writestr("README_WIN_QNX630.txt", README_TXT.replace("\r\n", "\n").replace("\n", "\r\n").encode("utf-8"))
    return out_zip


def main() -> None:
    out_zip = ROOT / "out" / "E92-MOIP-Probe-QNX630-WinKit.zip"
    build_zip(out_zip)
    print(f"OK: built {out_zip} ({out_zip.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
