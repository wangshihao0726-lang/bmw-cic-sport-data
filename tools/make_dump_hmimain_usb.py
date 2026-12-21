#!/usr/bin/env python3
"""Generate a strictly read-only USB stick to dump CIC HmiMain for profile generation.

Outputs:
  out/usb_dump_hmimain/
  out/BMW-CIC-Dump-HmiMain-USB.zip

Safety:
  - Strictly READ-ONLY on the head unit (never remounts /mnt/EFS_RO RW, never writes to Flash/HDD).
  - Only copies HmiMain and version text files to the USB stick ($USB/CIC_HMIMAIN_DUMP/).
"""
import shutil
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "out"

sys.path.insert(0, str(ROOT / "tools"))
from encdec_sh import transform  # noqa: E402

COPIE_PLAIN = r"""#!/bin/ksh
# BMW CIC Sport Data - read-only HmiMain dumper
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/usr/bin:/mnt/EFS_RO/sbin:/mnt/EFS_RO/usr/sbin:/mnt/EFS_RO/opt/bin:/proc/boot
export PATH
umask 022
USB=""
for d in /fs/usb0 /fs/usb1 /fs/usb2; do
  if [ -f "$d/CIC_DUMP_HMIMAIN/dump.sh" ]; then
    USB="$d"
    break
  fi
done
[ -n "$USB" ] || exit 1
/bin/ksh "$USB/CIC_DUMP_HMIMAIN/dump.sh" "$USB" > "$USB/DUMP_HMIMAIN.log" 2>&1
/bin/sync 2>/dev/null
sync 2>/dev/null
exit 0
"""

DUMP_SH = r"""#!/bin/ksh
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/usr/bin:/mnt/EFS_RO/sbin:/mnt/EFS_RO/usr/sbin:/mnt/EFS_RO/opt/bin:/proc/boot
export PATH
umask 022

USB="$1"
DST="$USB/CIC_HMIMAIN_DUMP"
[ -d "$DST" ] || mkdir "$DST" 2>/dev/null || exit 1

echo "=== BMW CIC Read-Only HmiMain / fs0 Dumper ==="
uname -a > "$DST/uname.txt" 2>&1
cat "$DST/uname.txt" 2>/dev/null || true
[ -f /etc/L6Version.txt ] && cp /etc/L6Version.txt "$DST/L6Version.txt" 2>/dev/null || true
[ -f /mnt/hbdata/.version ] && cp /mnt/hbdata/.version "$DST/hbdata_version.txt" 2>/dev/null || true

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
  /bin/cp "$FOUND" "$DST/HmiMain" || {
    echo "ERROR: copy HmiMain failed"
    echo "FAIL_COPY" > "$USB/DONE"
    exit 1
  }
elif [ -e /dev/fs0 ]; then
  echo "HmiMain not directly visible (IFS2 image layout) -> falling back to read-only /dev/fs0 dump"
  echo "This copies 128 MB and may take 60-120 seconds (ensure >= 200 MB free on USB)..."
  if ! /bin/cp /dev/fs0 "$DST/fs0.img" 2>/dev/null; then
    echo "WARN: /bin/cp /dev/fs0 failed -> trying /bin/cat fallback"
    /bin/cat /dev/fs0 > "$DST/fs0.img" || {
      echo "ERROR: /dev/fs0 read-only dump failed"
      echo "FAIL_DUMP_FS0" > "$USB/DONE"
      exit 1
    }
  fi
  if [ ! -s "$DST/fs0.img" ]; then
    echo "ERROR: dumped fs0.img is empty"
    echo "FAIL_DUMP_FS0" > "$USB/DONE"
    exit 1
  fi
else
  echo "ERROR: neither HmiMain nor /dev/fs0 found"
  echo "FAIL_NOT_FOUND" > "$USB/DONE"
  exit 1
fi

/bin/sync 2>/dev/null
sync 2>/dev/null
ls -la "$DST"
echo "OK" > "$USB/DONE"
echo "=== DONE: Safe to unplug USB and run tools/gen_hmi_profile.py on HmiMain or fs0.img ==="
"""

README_TXT = """BMW CIC Sport Data - Read-Only HmiMain Dumper / 只读提取 HmiMain 工具
====================================================================

[EN]
1. Copy all files in this folder to the root of a FAT32 USB drive (keep >= 200 MB free
   in case early CIC falls back to dumping the 128 MB fs0.img).
2. Turn ignition ON, wait for CIC to finish booting, insert into the GLOVEBOX USB port.
3. Wait until the USB activity LED stops blinking:
   - Direct HmiMain copy: ~15-30 seconds.
   - Early CIC fallback (128 MB fs0.img): ~60-120 seconds. Do NOT unplug early!
   Confirm DONE (containing OK) on a PC afterwards.
4. On your computer run:
     python3 tools/gen_hmi_profile.py CIC_HMIMAIN_DUMP/HmiMain -o hmi_profile.ini
   (or if fs0.img was dumped instead):
     python3 tools/gen_hmi_profile.py CIC_HMIMAIN_DUMP/fs0.img -o hmi_profile.ini
5. Place hmi_profile.ini into SDATA/ on the Sport Data installer USB (or /mnt/hbdebug/sdata/).
   Safety: 100% read-only on CIC (never remounts flash RW, never modifies or deletes any car file).

[中文]
1. 将本目录下所有文件拷贝到 FAT32 格式 U 盘根目录（建议预留 >= 200 MB 空闲空间，
   以防早期 CIC 自动回退导出 128 MB 的 fs0.img）。
2. 车辆通电等待 CIC 完全启动后，插入手套箱 USB 口。
3. 请耐心等待至 U 盘指示灯完全停止闪烁后再拔盘：
   - 直接拷贝 HmiMain：约 15~30 秒。
   - 早期 CIC 自动回退导出 128 MB fs0.img：约 60~120 秒，请勿提前拔盘！
   拔盘后可在电脑确认 U 盘根目录生成 DONE 且内容为 OK。
4. 在电脑上运行：
     python3 tools/gen_hmi_profile.py CIC_HMIMAIN_DUMP/HmiMain -o hmi_profile.ini
   （若导出的是 fs0.img，则直接传入 fs0.img）：
     python3 tools/gen_hmi_profile.py CIC_HMIMAIN_DUMP/fs0.img -o hmi_profile.ini
5. 将生成的 hmi_profile.ini 放入安装 U 盘的 SDATA/ 目录即可开启顶栏与右侧分屏！
   安全保证：对车机 100% 只读，不挂载任何可写分区，不修改任何原车文件。

License: MITNC-NC-1.0 (Non-Commercial, see LICENSE)
"""


def build_dump_usb():
    out_dir = OUT / "usb_dump_hmimain"
    if out_dir.exists():
        shutil.rmtree(out_dir)
    pay = out_dir / "CIC_DUMP_HMIMAIN"
    pay.mkdir(parents=True, exist_ok=True)
    (pay / "dump.sh").write_bytes(DUMP_SH.replace("\r\n", "\n").encode("utf-8"))
    lf = COPIE_PLAIN.replace("\r\n", "\n").encode("utf-8")
    (pay / "copie_scr_plain.ksh").write_bytes(lf)
    enc = transform(lf)
    assert transform(enc) == lf, "copie_scr.sh round-trip mismatch"
    (out_dir / "copie_scr.sh").write_bytes(enc)
    (out_dir / "README.txt").write_bytes(README_TXT.replace("\r\n", "\n").encode("utf-8"))
    lic = ROOT / "LICENSE"
    if not lic.exists():
        raise SystemExit(f"Missing repository LICENSE file: {lic}")
    shutil.copy2(lic, out_dir / "LICENSE")

    zip_path = OUT / "BMW-CIC-Dump-HmiMain-USB.zip"
    if zip_path.exists():
        zip_path.unlink()
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as z:
        for p in sorted(out_dir.rglob("*")):
            if p.is_file():
                z.write(p, p.relative_to(out_dir))
    print(f"OK: generated {out_dir} and {zip_path} ({zip_path.stat().st_size} B)")


if __name__ == "__main__":
    build_dump_usb()
