#!/bin/ksh
# I20T1 @ROLE@ @CORE@
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/usr/bin:/mnt/EFS_RO/sbin:/mnt/EFS_RO/usr/sbin:/mnt/EFS_RO/opt/bin:/proc/boot
export PATH
umask 077
USB="$1"
TMP="$2"
[ "$TMP" = /tmp/sdata_i20 ] && [ -d "$TMP" ] || exit 1
ROLE=@ROLE@
SRC="$USB/$ROLE"
TOOL="$TMP/helper"
HDD=/mnt/hbdebug/sdata
SDP=/mnt/EFS_RO/Hmi/data/ro/Plugins/SDP
CORE=libsportdata_core.so
LIVE="$HDD/$CORE"
ORIG="$HDD/$CORE.pre-I20T1"
STAGE="$HDD/.i20-$$"
OLD=@OLD@
NEW=@CORE@
progress() {
  echo "$1"
  echo "$1" >> "$USB/SD116.TXT" || exit 1
}
fail() {
  echo "$1" > "$USB/DONE"
  progress "$1"
  exit 1
}
regular() {
  [ -f "$1" ] && [ ! -L "$1" ]
}
match() {
  regular "$1" && "$TOOL" check "$1" "$2"
}
finish() {
  progress "$1"
  echo OK > "$USB/DONE" || exit 1
  sync
  exit 0
}

progress "v1.1.11-I20T1 $ROLE"
cp "$SRC/sdata_helper" "$TOOL" && chmod 755 "$TOOL" && "$TOOL" ping && "$TOOL" verify "$SRC/sdata_helper" "$TOOL" || fail FAIL_HELPER
seen=0
for h in /usr/Hmi/bin/HmiMain /mnt/EFS_RO/Hmi/bin/HmiMain /mnt/EFS_RO/usr/Hmi/bin/HmiMain /mnt/hbuser/Hmi/bin/HmiMain /dev/fs0; do
  if build=$("$TOOL" hmi-build "$h"); then
    [ "$build" = B1003-500-0947B-Build51 ] || fail FAIL_HMI
    seen=1
  fi
done
[ "$seen" = 1 ] || fail FAIL_HMI
[ "$("$TOOL" version-id /etc/L6Version.txt)" = I09466A ] || fail FAIL_L6
[ "$("$TOOL" version-id /mnt/hbdata/.version)" = 'LxH_A_E08354A_CL4312|1.11.9' ] || fail FAIL_HBDATA
[ -d "$HDD" ] && [ ! -L "$HDD" ] && [ -d "$SDP" ] && [ ! -L "$SDP" ] || fail FAIL_LAYOUT
for old in /mnt/EFS_RO/Hmi/data/ro/Plugins/SDATA /mnt/hbuser/*/ro/Plugins/SDATA /mnt/hbuser/*/ro/Plugins/SDP; do
  [ ! -d "$old" ] || fail FAIL_LAYOUT
done
for mf in "$SDP"/*.manifest; do [ "$mf" = "$SDP/SDPlugin.manifest" ] || fail FAIL_MANIFEST; done
regular "$SDP/SDPlugin.manifest" && "$TOOL" manifest "$SDP/SDPlugin.manifest" @MANIFEST@ || fail FAIL_MANIFEST
match "$SDP/SDPlugin.so" @SHIM@ || fail FAIL_SHIM
match "$SDP/SDPlugin.xml" @XML@ || fail FAIL_XML
if match "$LIVE" "$OLD"; then
  current="$OLD"
elif match "$LIVE" "$NEW"; then
  current="$NEW"
else
  fail FAIL_CORE
fi
if [ -e "$ORIG" ] || [ -L "$ORIG" ]; then
  match "$ORIG" "$OLD" || fail FAIL_BACKUP
elif [ "$current" = "$NEW" ]; then
  fail FAIL_BACKUP_MISSING
fi
if [ "$ROLE" = I20TEST ]; then
  match "$SRC/$CORE" "$NEW" || fail FAIL_PAYLOAD
  wanted="$NEW"
  source="$SRC/$CORE"
else
  wanted="$OLD"
  source="$ORIG"
fi
progress "MATCHED Build51 I09466A E08354A"
# Distinct folders avoid mixing pre-update logs with post-update logs.
if [ "$current" = "$NEW" ]; then folder=SDATA_EXPORT; else folder=SDATA_BEFORE; fi
exp="$USB/$folder"
[ -d "$exp" ] || mkdir "$exp" || fail FAIL_EXPORT
for f in sdata.log shim.log probe_hits.txt; do
  regular "$HDD/$f" && [ -s "$HDD/$f" ] || continue
  if cp "$HDD/$f" "$exp/$f.new" && "$TOOL" verify "$exp/$f.new" "$HDD/$f" && mv -f "$exp/$f.new" "$exp/$f"; then
    progress "EXPORTED $folder/$f"
  else
    rm -f "$exp/$f.new"
    progress "EXPORT_RETRY $folder/$f"
  fi
done
if [ "$current" = "$wanted" ]; then
  if [ "$ROLE" = I20TEST ]; then "$TOOL" verify "$LIVE" "$source" || fail FAIL_PAYLOAD; fi
  finish UP_TO_DATE_NO_REBOOT
fi
# Stage on the same HDD volume. Never unlink the live core or a prior backup.
mkdir "$STAGE" || fail FAIL_STAGE
trap 'rm -rf "$STAGE"; sync' EXIT
if [ "$ROLE" = I20TEST ]; then
  if [ ! -e "$ORIG" ]; then
    cp "$LIVE" "$STAGE/original" && chmod 755 "$STAGE/original" && match "$STAGE/original" "$OLD" && "$TOOL" verify "$STAGE/original" "$LIVE" || fail FAIL_BACKUP
    sync
    [ ! -e "$ORIG" ] && [ ! -L "$ORIG" ] && mv -f "$STAGE/original" "$ORIG" || fail FAIL_BACKUP
    sync
  fi
  "$TOOL" verify "$ORIG" "$LIVE" || fail FAIL_BACKUP
fi
match "$ORIG" "$OLD" || fail FAIL_BACKUP
cp "$source" "$STAGE/next" && chmod 755 "$STAGE/next" && match "$STAGE/next" "$wanted" && "$TOOL" verify "$STAGE/next" "$source" || fail FAIL_STAGE
sync
match "$LIVE" "$current" && match "$ORIG" "$OLD" || fail FAIL_CHANGED
mv -f "$STAGE/next" "$LIVE" || fail FAIL_RENAME
sync
match "$LIVE" "$wanted" || fail FAIL_VERIFY
if [ -f "$SRC/noreboot.off" ]; then finish NO_REBOOT_FLAG; fi
echo 1 > "$TMP/reboot" || fail FAIL_REBOOT_FLAG
if [ "$ROLE" = I20TEST ]; then finish INSTALLED_REBOOTING; else finish RESTORED_REBOOTING; fi
