#!/usr/bin/env python3
"""Generate a strictly read-only USB stick to diagnose F-series (F18/F10) CIC
bus transport (UDP 6811 ZGW discovery + TCP 6801 HSFZ) AND dump HmiMain.

Outputs:
  out/usb_f18_diag/
  out/BMW-CIC-F18-Diag-Dump-USB.zip

Safety:
  - 100% READ-ONLY on the head unit (never remounts /mnt/EFS_RO RW, never writes
    persistent files to Flash/HDD, never reboots CIC).
  - All HSFZ requests enforce sdata_diag_allowed() & sdata_ecu_addr_allowed()
    (only read-only 1A / 21 / 22 / 2C / 3E; 0x14 & writes rejected).
  - 22 F1 90 (VIN) and BMWVIN discovery fields are redacted as [VIN_REDACTED].
"""
import shutil
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "out"
MOIP_PROBE_SH4 = OUT / "build" / "sh4_exec" / "moip_probe"
HSFZ_PROBE_SH4 = OUT / "build" / "sh4_exec" / "hsfz_probe"

sys.path.insert(0, str(ROOT / "tools"))
from encdec_sh import transform  # noqa: E402

COPIE_PLAIN = r"""#!/bin/ksh
# BMW CIC Sport Data - F18 strictly read-only diag & firmware dumper
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/usr/bin:/mnt/EFS_RO/sbin:/mnt/EFS_RO/usr/sbin:/mnt/EFS_RO/opt/bin:/proc/boot
export PATH
umask 022
USB=""
for d in /fs/usb0 /fs/usb1 /fs/usb2; do
  if [ -f "$d/F18_DIAG/collect.sh" ]; then
    USB="$d"
    break
  fi
done
[ -n "$USB" ] || exit 1
[ -f "$USB/DONE" ] && exit 0
/bin/ksh "$USB/F18_DIAG/collect.sh" "$USB" > "$USB/F18_DIAG.log" 2>&1
/bin/sync 2>/dev/null
sync 2>/dev/null
exit 0
"""

COLLECT_SH = r"""#!/bin/ksh
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/usr/bin:/mnt/EFS_RO/sbin:/mnt/EFS_RO/usr/sbin:/mnt/EFS_RO/opt/bin:/proc/boot
export PATH
umask 022

USB="$1"
SRC="$USB/F18_DIAG"
OUT="$USB/F18_DIAG_OUT"
[ -d "$OUT" ] || mkdir "$OUT" 2>/dev/null || exit 1

flush() {
  /bin/sync 2>/dev/null
  sync 2>/dev/null
}

run_with_timeout() {
  _secs="$1"
  shift
  "$@" &
  _pid=$!
  _i=0
  while [ "$_i" -lt "$_secs" ]; do
    kill -0 "$_pid" 2>/dev/null || break
    sleep 1
    _i=$((_i + 1))
  done
  if kill -0 "$_pid" 2>/dev/null; then
    echo "WARN: timeout (${_secs}s) killing pid=$_pid: $1"
    kill "$_pid" 2>/dev/null || true
    sleep 1
    kill -9 "$_pid" 2>/dev/null || true
    return 124
  fi
  wait "$_pid" 2>/dev/null
  return $?
}

get_usb_avail_kb() {
  (df -kP "$USB" 2>/dev/null || df -k "$USB" 2>/dev/null) | {
    _found=""
    while read _c1 _c2 _c3 _c4 _rest; do
      case "$_c2" in ''|*[!0-9]*) _ok2=0 ;; *) _ok2=1 ;; esac
      case "$_c3" in ''|*[!0-9]*) _ok3=0 ;; *) _ok3=1 ;; esac
      case "$_c4" in ''|*[!0-9]*) _ok4=0 ;; *) _ok4=1 ;; esac
      if [ "$_ok2" -eq 1 ] && [ "$_ok3" -eq 1 ] && [ "$_ok4" -eq 1 ]; then
        _found="$_c4"
        break
      fi
      case "$_c1" in ''|*[!0-9]*) _ok1=0 ;; *) _ok1=1 ;; esac
      if [ "$_ok1" -eq 1 ] && [ "$_ok2" -eq 1 ] && [ "$_ok3" -eq 1 ]; then
        _found="$_c3"
        break
      fi
    done
    echo "$_found"
  }
}

echo "=== BMW F18 CIC Read-Only Fast Diagnostic & HmiMain Collector ==="
echo "USB=$USB"

# ------------------------------------------------------------------
# Stage 1 (~5s): Grab M12293B HmiMain immediately if visible
# ------------------------------------------------------------------
echo "[Stage 1] Checking direct HmiMain path..."
NEED_FS0=0
FOUND=""
for cand in /usr/Hmi/bin/HmiMain /mnt/EFS_RO/Hmi/bin/HmiMain /mnt/EFS_RO/usr/Hmi/bin/HmiMain /mnt/hbuser/Hmi/bin/HmiMain; do
  if [ -s "$cand" ]; then
    FOUND="$cand"
    break
  fi
done

if [ -n "$FOUND" ]; then
  echo "Found HmiMain: $FOUND"
  ls -la "$FOUND"
  if /bin/cp "$FOUND" "$OUT/HmiMain"; then
    echo "STAGE1_HMIMAIN_OK" > "$OUT/STAGE.txt"
    echo "INFO: HmiMain saved ($FOUND)"
  else
    echo "STAGE1_HMIMAIN_COPY_FAIL" > "$OUT/STAGE.txt"
    NEED_FS0=1
  fi
else
  echo "STAGE1_HMIMAIN_NOT_VISIBLE" > "$OUT/STAGE.txt"
  NEED_FS0=1
fi
flush

# ------------------------------------------------------------------
# Stage 2 (~3s): System, network & sloginfo snapshot (pure QNX cmds)
# ------------------------------------------------------------------
echo "[Stage 2] Collecting sysinfo / network / sloginfo..."
uname -a > "$OUT/uname.txt" 2>&1
cat "$OUT/uname.txt" 2>/dev/null || true
[ -f /etc/L6Version.txt ] && cp /etc/L6Version.txt "$OUT/L6Version.txt" 2>/dev/null || true
[ -f /mnt/hbdata/.version ] && cp /mnt/hbdata/.version "$OUT/hbdata_version.txt" 2>/dev/null || true

{
  echo "=== uname -a ==="
  uname -a 2>&1
  echo "=== /etc/L6Version.txt ==="
  cat /etc/L6Version.txt 2>&1
  echo "=== /mnt/hbdata/.version ==="
  cat /mnt/hbdata/.version 2>&1
  echo "=== ifconfig -a ==="
  ifconfig -a 2>&1
  echo "=== netstat -rn ==="
  netstat -rn 2>&1
  echo "=== netstat -an ==="
  netstat -an 2>&1
  echo "=== /etc/ipf.conf ==="
  cat /etc/ipf.conf 2>&1
  echo "=== /etc/hosts ==="
  cat /etc/hosts 2>&1
  echo "=== ls -la /dev/name/local ==="
  ls -la /dev/name/local 2>&1
} > "$OUT/sysinfo_net.log" 2>&1

if command -v sloginfo >/dev/null 2>&1; then
  sloginfo > "$OUT/sloginfo.log" 2>&1 || true
fi
echo "STAGE2_SYSINFO_OK" >> "$OUT/STAGE.txt"
flush

# ------------------------------------------------------------------
# Stage 3 (~15-35s): UDP 6811 ZGW discovery + TCP 6801 HSFZ probe
# ------------------------------------------------------------------
echo "[Stage 3] Running UDP 6811 ZGW discovery & TCP 6801 HSFZ probe..."
if [ -f "$SRC/hsfz_probe" ]; then
  cp "$SRC/hsfz_probe" /tmp/hsfz_probe 2>/dev/null
  chmod 755 /tmp/hsfz_probe 2>/dev/null

  : > "$OUT/hsfz_discover.log"
  run_with_timeout 6 /tmp/hsfz_probe --discover --bind 169.254.199.99 --dst 169.254.255.255 --port 6811 --wait 2500 --log "$OUT/hsfz_discover.log"
  run_with_timeout 5 /tmp/hsfz_probe --discover --bind 0.0.0.0 --dst 255.255.255.255 --port 6811 --wait 2000 --log "$OUT/hsfz_discover.log"
  run_with_timeout 5 /tmp/hsfz_probe --discover --bind 160.48.199.99 --dst 160.48.199.127 --port 6811 --wait 1500 --log "$OUT/hsfz_discover.log"
  flush

  DISC_IPS=""
  while IFS= read -r _ln || [ -n "$_ln" ]; do
    case "$_ln" in
      "HSFZ_DISC ip="*)
        _rest="${_ln#HSFZ_DISC ip=}"
        _dip="${_rest%% *}"
        case "$_dip" in
          ""|"127.0.0.1"|"169.254.199.99"|"160.48.199.99") continue ;;
        esac
        case " $DISC_IPS " in
          *" $_dip "*) continue ;;
        esac
        DISC_IPS="$DISC_IPS $_dip"
        ;;
    esac
  done < "$OUT/hsfz_discover.log"

  CAND_IPS="$DISC_IPS"
  for _extra in 127.0.0.1 169.254.199.98; do
    case " $CAND_IPS " in
      *" $_extra "*) continue ;;
    esac
    CAND_IPS="$CAND_IPS $_extra"
  done
  echo "CAND_IPS=$CAND_IPS" > "$OUT/hsfz_ping.log"

  for _ip in $CAND_IPS; do
    _ping_tmp="/tmp/hsfz_ping_one.log"
    rm -f "$_ping_tmp" 2>/dev/null || true
    run_with_timeout 6 /tmp/hsfz_probe "$_ip" 6801 --ping --log "$_ping_tmp" >> "$OUT/hsfz_ping.log" 2>&1
    if [ -f "$_ping_tmp" ] && grep "HSFZ_REACHABLE=1" "$_ping_tmp" >/dev/null 2>&1; then
      echo ">>> HSFZ hit at $_ip:6801 -> running --scan-f" >> "$OUT/hsfz_ping.log"
      _scan_log="$OUT/hsfz_scan_${_ip}.log"
      run_with_timeout 35 /tmp/hsfz_probe "$_ip" 6801 --scan-f --log "$_scan_log" > "$OUT/hsfz_scan_${_ip}_stdout.log" 2>&1
      echo "EXIT_F4=$?" >> "$OUT/hsfz_scan_${_ip}_stdout.log"
      if [ -f "$_scan_log" ] && grep "ok=0 nrc=0" "$_scan_log" >/dev/null 2>&1 && ! grep "nack=0 " "$_scan_log" >/dev/null 2>&1; then
        echo ">>> Retrying $_ip:6801 with tester 0xF5" >> "$OUT/hsfz_ping.log"
        run_with_timeout 35 /tmp/hsfz_probe "$_ip" 6801 -t F5 --scan-f --log "$OUT/hsfz_scan_${_ip}_f5.log" > "$OUT/hsfz_scan_${_ip}_f5_stdout.log" 2>&1
        echo "EXIT_F5=$?" >> "$OUT/hsfz_scan_${_ip}_f5_stdout.log"
      fi
    fi
    rm -f "$_ping_tmp" 2>/dev/null || true
  done
  rm -f /tmp/hsfz_probe 2>/dev/null || true
else
  echo "SKIP: hsfz_probe unavailable" > "$OUT/hsfz_ping.log"
fi
echo "STAGE3_HSFZ_OK" >> "$OUT/STAGE.txt"
flush

# ------------------------------------------------------------------
# Stage 4: Fallback /dev/fs0 only if direct HmiMain was not found
# ------------------------------------------------------------------
if [ "$NEED_FS0" -eq 1 ] && [ -e /dev/fs0 ]; then
  AVAIL_KB=$(get_usb_avail_kb)
  echo "INFO: USB free space = ${AVAIL_KB:-unknown} KB"
  if [ -n "$AVAIL_KB" ] && [ "$AVAIL_KB" -lt 150000 ]; then
    echo "WARN_LOW_USB_SPACE: need >= 150000 KB for fs0.img (have ${AVAIL_KB} KB)"
    echo "WARN_LOW_USB_SPACE" >> "$OUT/STAGE.txt"
    echo "OK_NO_FS0" > "$USB/DONE"
  else
    echo "Falling back to read-only /dev/fs0 dump (~60-120s)..."
    if ! /bin/cp /dev/fs0 "$OUT/fs0.img" 2>/dev/null; then
      /bin/cat /dev/fs0 > "$OUT/fs0.img" || {
        echo "ERROR: /dev/fs0 read-only dump failed"
        echo "FAIL_DUMP_FS0" > "$USB/DONE"
        flush
        exit 1
      }
    fi
    echo "OK" > "$USB/DONE"
  fi
else
  echo "OK" > "$USB/DONE"
fi

echo "STAGE4_DONE" >> "$OUT/STAGE.txt"
flush
ls -la "$OUT"
echo "=== DONE: Safe to unplug USB and send F18_DIAG_OUT + F18_DIAG.log + DONE ==="
"""

README_TXT = """BMW F18 CIC Read-Only Fast Diagnostic & HmiMain Collector / F18 极速只读探测与固件采集工具
==========================================================================================

[中文说明]
本 U 盘为 100% 严格只读采集工具（全程仅需约 30~60 秒）：
- 绝不修改车机任何文件、绝不挂载可写分区、绝不重启 CIC；
- 绝不发送 0x14 清码或任何写入/刷写指令（所有探针内置只读白名单）；
- 22 F1 90 与 BMWVIN 响应自动脱敏为 [VIN_REDACTED]，不记录明文车架号。

使用步骤：
1. 准备一个 FAT32 格式 U 盘，把本压缩包所有文件解压到 U 盘根目录（直接看到 copie_scr.sh 和 F18_DIAG 文件夹）。
   （若之前跑过旧版，请先删除 U 盘上原有的 DONE 文件及 F18_DIAG_OUT 文件夹后再替换！）
2. 启动发动机怠速，等 CIC 完全启动进入主界面。
3. 插入副驾驶手套箱 USB 口，等待约 30~60 秒直到 U 盘灯完全停止闪烁。
4. 拔出 U 盘插回电脑，确认根目录生成了 DONE（内容为 OK），
   把 F18_DIAG_OUT 文件夹 + F18_DIAG.log + DONE 打包发回即可！

[EN]
100% strictly read-only fast collector for BMW F18/F10 CIC (~30-60 seconds):
1. Remove any old DONE / F18_DIAG_OUT on your FAT32 USB stick, then extract all files to root.
2. Start the engine and wait until CIC finishes booting.
3. Plug into the GLOVEBOX USB port and wait ~30-60 seconds until USB LED stops blinking.
4. Confirm DONE (OK) on a PC and send back F18_DIAG_OUT/, F18_DIAG.log, and DONE.

License: MITNC-NC-1.0 (Non-Commercial, see LICENSE)
"""


def build_f18_diag_usb():
    if not MOIP_PROBE_SH4.is_file():
        raise SystemExit(f"Missing SH-4 moip_probe: {MOIP_PROBE_SH4} (run `python3 tools/build.py --sh4` first)")
    if not HSFZ_PROBE_SH4.is_file():
        raise SystemExit(f"Missing SH-4 hsfz_probe: {HSFZ_PROBE_SH4} (run `python3 tools/build.py --sh4` first)")

    out_dir = OUT / "usb_f18_diag"
    if out_dir.exists():
        shutil.rmtree(out_dir)
    pay = out_dir / "F18_DIAG"
    pay.mkdir(parents=True, exist_ok=True)

    (pay / "collect.sh").write_bytes(COLLECT_SH.replace("\r\n", "\n").encode("utf-8"))
    lf = COPIE_PLAIN.replace("\r\n", "\n").encode("utf-8")
    (pay / "copie_scr_plain.ksh").write_bytes(lf)
    enc = transform(lf)
    assert transform(enc) == lf, "copie_scr.sh round-trip mismatch"
    (out_dir / "copie_scr.sh").write_bytes(enc)

    shutil.copy2(MOIP_PROBE_SH4, pay / "moip_probe")
    shutil.copy2(HSFZ_PROBE_SH4, pay / "hsfz_probe")

    (out_dir / "README.txt").write_bytes(README_TXT.replace("\r\n", "\n").encode("utf-8"))
    lic = ROOT / "LICENSE"
    if not lic.exists():
        raise SystemExit(f"Missing repository LICENSE file: {lic}")
    shutil.copy2(lic, out_dir / "LICENSE")

    zip_path = OUT / "BMW-CIC-F18-Diag-Dump-USB.zip"
    if zip_path.exists():
        zip_path.unlink()
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as z:
        for p in sorted(out_dir.rglob("*")):
            if p.is_file():
                z.write(p, p.relative_to(out_dir))
    print(f"OK: generated {out_dir} and {zip_path} ({zip_path.stat().st_size} B)")


if __name__ == "__main__":
    build_f18_diag_usb()
