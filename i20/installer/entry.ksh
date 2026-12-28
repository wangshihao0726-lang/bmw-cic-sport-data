#!/bin/ksh
# BMW CIC Sport Data v1.1.11-I20T1 @ROLE@
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/usr/bin:/mnt/EFS_RO/sbin:/mnt/EFS_RO/usr/sbin:/mnt/EFS_RO/opt/bin:/proc/boot
export PATH
umask 077
USB=""
for attempt in 1 2 3; do
  for d in /fs/usb0 /fs/usb1 /fs/usb2; do
    [ -f "$d/copie_scr.sh" ] || continue
    if [ -n "$USB" ]; then
      echo "I20T1 FAIL_MULTIPLE_USB" >> "$USB/SD116.TXT"
      echo "I20T1 FAIL_MULTIPLE_USB" >> "$d/SD116.TXT"
      exit 1
    fi
    USB="$d"
  done
  [ -n "$USB" ] && break
  [ "$attempt" -eq 3 ] || sleep 1
done
[ -n "$USB" ] || exit 1
TRACE="$USB/SD116.TXT"
LOG="$USB/SDATA_INSTALL.log"
echo "SD116 START v1.1.11-I20T1 @ROLE@" >> "$TRACE" || exit 1
echo I20T1_RUNNING > "$USB/DONE" || exit 1
SCRIPT="$USB/@ROLE@/install.sh"
tag=""
[ -f "$SCRIPT" ] && { read -r first; read -r tag; } < "$SCRIPT"
if [ "$tag" != "# I20T1 @ROLE@ @CORE@" ] || [ -d "$USB/@OTHER@" ] || [ -d "$USB/SDATA" ] || [ -d "$USB/SDATA_UNINSTALL" ] || [ -d "$USB/CPL" ]; then
  echo FAIL_LAYOUT > "$USB/DONE"
  echo FAIL_LAYOUT >> "$TRACE"
  sync
  exit 1
fi
TMP=/tmp/sdata_i20
if ! mkdir "$TMP"; then
  echo FAIL_BUSY > "$USB/DONE"
  echo FAIL_BUSY >> "$TRACE"
  exit 1
fi
# Only the scratch directory acquired by the successful mkdir above.
trap 'rm -rf "$TMP"; sync' EXIT
/bin/ksh "$SCRIPT" "$USB" "$TMP" > "$LOG" 2>&1
rc=$?
status=$(cat "$USB/DONE" 2>/dev/null)
if [ "$rc" -ne 0 ] || [ "$status" != OK ]; then
  case "$status" in
    FAIL_*) ;;
    *) echo FAIL_SCRIPT > "$USB/DONE"; echo FAIL_SCRIPT >> "$TRACE" ;;
  esac
  exit 1
fi
sync
if [ -f "$TMP/reboot" ] && [ -x "$TMP/helper" ]; then
  "$TMP/helper" sysreboot 3 >> "$LOG" 2>&1
fi
exit 0
