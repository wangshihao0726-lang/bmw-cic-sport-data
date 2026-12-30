#!/usr/bin/env python3
"""Generate FAT32 glovebox USB installer and clean uninstaller packages for BMW CIC Sport Data.

Outputs:
  out/usb_install/                     Universal installer USB files (unplug after install)
  out/BMW-CIC-SportData-Install.zip    Two-item glovebox USB installer
  out/usb_uninstall/                   Standalone clean uninstaller USB (leaves CarPlay untouched)
  out/BMW-CIC-SportData-Uninstall.zip  Uninstaller archive

Safety:
  - Only writes /mnt/EFS_RO/Hmi/data/ro/Plugins/SDP/ (~20 KB thin shim; 3-letter dir for C1A compatibility)
  - Only writes /mnt/hbdebug/sdata/ (core engine, configs, optional hmi_profile.ini & logs)
  - Checks /mnt/EFS_RO free space before fresh install and migrates legacy Plugins/SDATA only after SDP succeeds
  - Uses MOST connector 17 on B0909-500-0920E Build 84, 124 on B1003-500-0947B Build 51, otherwise 0.
  - Never touches CarPlay Plugins/CPL, Android Auto Plugins/AAP, /mnt/hbdebug/cpl, HmiMain, or dvd_dm642.bin
  - trap ensures sync and remount -ur /mnt/EFS_RO on every exit path
"""
import hashlib
import shutil
import sys
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "out"
ASSETS = ROOT / "assets" / "sdata"
HMI_PROFILES_DIR = ROOT / "profiles" / "hmi_profiles"
SHIM_SO = OUT / "build" / "sh4_sd_shim" / "SDPlugin.so"
CORE_SO = OUT / "build" / "sh4_sd_core" / "libsportdata_core.so"
HELPER_BIN = OUT / "build" / "sh4_exec" / "sdata_helper"

sys.path.insert(0, str(ROOT / "tools"))
from encdec_sh import transform  # noqa: E402

INSTALL_COPIE = r"""#!/bin/ksh
# BMW CIC Sport Data - USB installer SD116
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/usr/bin:/mnt/EFS_RO/sbin:/mnt/EFS_RO/usr/sbin:/mnt/EFS_RO/opt/bin:/proc/boot
export PATH
umask 022
USB=""
for attempt in 1 2 3; do
  candidate=""
  for d in /fs/usb0 /fs/usb1 /fs/usb2; do
    [ -f "$d/copie_scr.sh" ] || continue
    if [ -z "$candidate" ]; then candidate="$d"; else candidate=multiple; fi
    [ -f "$d/SDATA/install.sh" ] || continue
    tag=""
    { read -r first; read -r tag; } < "$d/SDATA/install.sh" 2>/dev/null
    [ "$tag" = "# SD116" ] || continue
    if [ -n "$USB" ]; then
      for dup in "$USB" "$d"; do
        echo "SD116 START FAIL_MULTIPLE_USB" >> "$dup/SD116.TXT"
      done
      sync 2>/dev/null
      exit 1
    fi
    USB="$d"
  done
  [ -n "$USB" ] && break
  [ "$attempt" -eq 3 ] || sleep 1 2>/dev/null
done
if [ -z "$USB" ]; then
  if [ -n "$candidate" ] && [ "$candidate" != multiple ]; then
    echo "SD116 START FAIL_LAYOUT" >> "$candidate/SD116.TXT"
    sync 2>/dev/null
  fi
  exit 1
fi
TRACE="$USB/SD116.TXT"
echo "SD116 START attempt=$attempt" >> "$TRACE" || exit 1
date >> "$TRACE" 2>/dev/null || true
LOG="$USB/SDATA_INSTALL.log"
if ! echo SD116_RUNNING > "$USB/DONE" || ! echo SD116 > "$LOG"; then
  echo FAIL_USB_WRITE >> "$TRACE"
  sync 2>/dev/null
  exit 1
fi
sync 2>/dev/null
rm -f /tmp/sdata_need_reboot 2>/dev/null
/bin/ksh "$USB/SDATA/install.sh" "$USB" >> "$LOG" 2>&1
RC=$?
result=$(cat "$USB/DONE" 2>/dev/null)
if [ "$RC" -ne 0 ] || [ "$result" != OK ]; then
  case "$result" in
    FAIL_*) ;;
    *) result="FAIL_SCRIPT_$RC"
       [ "$RC" -ne 0 ] || result=FAIL_NO_DONE
       echo "$result" > "$USB/DONE" ;;
  esac
  echo "$result" >> "$TRACE"
  sync 2>/dev/null
  [ "$RC" -ne 0 ] || exit 1
  exit "$RC"
fi
/bin/sync 2>/dev/null
sync 2>/dev/null
if [ "$RC" -eq 0 ] && [ -f /tmp/sdata_need_reboot ]; then
  rm -f /tmp/sdata_need_reboot 2>/dev/null
  if [ -x /tmp/sdata_helper ]; then
    /tmp/sdata_helper sysreboot 3 >/dev/null 2>&1
  else
    sleep 3 2>/dev/null
    /bin/sync 2>/dev/null
    sync 2>/dev/null
    shutdown -b 2>/dev/null || reboot 2>/dev/null || true
  fi
fi
exit 0
"""

INSTALL_SH = r"""#!/bin/ksh
# SD116
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/usr/bin:/mnt/EFS_RO/sbin:/mnt/EFS_RO/usr/sbin:/mnt/EFS_RO/opt/bin:/proc/boot
export PATH
umask 022

USB="$1"
SRC="$USB/SDATA"
PLUG="/mnt/EFS_RO/Hmi/data/ro/Plugins"
EFS_DIR="$PLUG/SDP"
LEGACY_EFS_DIR="$PLUG/SDATA"
HDD_DIR="/mnt/hbdebug/sdata"
EXPORT_DIR="$USB/SDATA_EXPORT"
HELPER="/tmp/sdata_helper"
REBOOT_FLAG="/tmp/sdata_need_reboot"
CHANGED=0
EFS_RW=0
KEEP_SDP=0

rm -f "$REBOOT_FLAG" "$HELPER" 2>/dev/null || true

flush() {
  /bin/sync 2>/dev/null
  sync 2>/dev/null
}

remount_rw() {
  mount -uw /mnt/EFS_RO 2>/dev/null && return 0
  mount -u -o rw /mnt/EFS_RO 2>/dev/null && return 0
  mount -uw -o noatime /mnt/EFS_RO 2>/dev/null && return 0
  mount -u -w /dev/fs0p3 /mnt/EFS_RO 2>/dev/null && return 0
  return 1
}

remount_ro() {
  mount -ur /mnt/EFS_RO 2>/dev/null && return 0
  mount -u -o ro /mnt/EFS_RO 2>/dev/null && return 0
  mount -ur -o noatime /mnt/EFS_RO 2>/dev/null && return 0
  mount -u -r /dev/fs0p3 /mnt/EFS_RO 2>/dev/null && return 0
  return 1
}

cleanup() {
  flush
  if [ "$EFS_RW" -eq 1 ]; then
    sleep 1 2>/dev/null || true
    if remount_ro; then
      EFS_RW=0
    else
      echo "WARN: cleanup remount_ro failed"
    fi
  fi
  flush
}
trap cleanup EXIT

fail() {
  CODE="$1"
  MSG="$2"
  echo "ERROR: $MSG"
  echo "$CODE" > "$USB/DONE"
  exit 1
}

rollback_efs_and_fail() {
  CODE="$1"
  MSG="$2"
  [ "$KEEP_SDP" -eq 0 ] || fail "$CODE" "$MSG"
  echo "ERROR: $MSG -> rolling back partial $EFS_DIR (Plugins/CPL untouched)"
  if [ "$EFS_RW" -eq 1 ] && [ "$EFS_DIR" = "$PLUG/SDP" ] && [ -d "$EFS_DIR" ]; then
    rm -rf "$EFS_DIR" 2>/dev/null || true
    flush
  fi
  fail "$CODE" "$MSG"
}

has_active_pid_rules() {
  _pf="$1"
  [ -f "$_pf" ] || return 1
  while IFS= read -r _ln || [ -n "$_ln" ]; do
    while :; do
      case "$_ln" in
        " "*|"	"*) _ln="${_ln#?}" ;;
        *) break ;;
      esac
    done
    case "$_ln" in
      ""|"#"*|";"*) continue ;;
      [A-Z]*=*)
        _key="${_ln%%=*}"
        case "$_key" in
          ''|*[!A-Z]*) ;;
          *) return 0 ;;
        esac
        ;;
    esac
  done < "$_pf"
  return 1
}

get_efs_avail_kb() {
  (df -kP /mnt/EFS_RO 2>/dev/null || df -k /mnt/EFS_RO 2>/dev/null) | {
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

files_match() {
  if [ -f "$1" ] && [ -f "$2" ]; then
    "$HELPER" verify "$1" "$2" >/dev/null 2>&1 && return 0
  fi
  return 1
}

inst_file() {
  ISRC="$1"
  IDST="$2"
  IMODE="$3"
  ALLOW_LOWSPACE="$4"

  if files_match "$IDST" "$ISRC"; then
    echo "SAME: $IDST"
    return 0
  fi

  rm -f "$IDST.new"
  if cp "$ISRC" "$IDST.new" && [ -s "$IDST.new" ]; then
    chmod "$IMODE" "$IDST.new" || return 1
    mv -f "$IDST.new" "$IDST" || {
      rm -f "$IDST.new"
      return 1
    }
    [ -s "$IDST" ] || return 1
    "$HELPER" verify "$IDST" "$ISRC" >/dev/null 2>&1 || return 1
    CHANGED=1
    echo "UPDATED: $IDST"
    return 0
  fi
  rm -f "$IDST.new"
  if [ "$ALLOW_LOWSPACE" = "1" ] && [ "$KEEP_SDP" -eq 0 ] && [ -f "$IDST" ]; then
    echo "INFO: low-space fallback replace for $IDST"
    rm -f "$IDST" || return 1
    flush
    cp "$ISRC" "$IDST" || return 1
    chmod "$IMODE" "$IDST" || return 1
    [ -s "$IDST" ] || return 1
    "$HELPER" verify "$IDST" "$ISRC" >/dev/null 2>&1 || return 1
    CHANGED=1
    echo "UPDATED: $IDST"
    return 0
  fi
  return 1
}

progress() {
  echo "$1"
  echo "$1" >> "$USB/SD116.TXT"
}

progress "=== BMW CIC Sport Data v1.1.11 USB Installer SD116 ==="
date 2>/dev/null || true
uname -a 2>/dev/null || true
echo "USB=$USB"

if [ ! -d /mnt/EFS_RO/Hmi/data/ro ]; then
  fail "FAIL_NO_EFS_RO" "/mnt/EFS_RO/Hmi/data/ro not found"
fi
if [ ! -d /mnt/hbdebug ]; then
  fail "FAIL_NO_HBDEBUG" "/mnt/hbdebug not found"
fi

[ -f /etc/L6Version.txt ] && echo "L6Version: $(cat /etc/L6Version.txt)"
[ -f /mnt/hbdata/.version ] && echo "hbdata_version: $(cat /mnt/hbdata/.version)"
if [ -x /opt/bin/codingtool ]; then
  echo "REMOTE_HMI: $(/opt/bin/codingtool get gHMI fREMOTE_HMI 2>&1)"
else
  echo "REMOTE_HMI: (codingtool not found)"
fi
ls -la /usr/Hmi/bin/HmiMain 2>/dev/null || ls -la /mnt/EFS_RO/Hmi/bin/HmiMain 2>/dev/null || echo "(HmiMain path not directly visible)"

echo "--- df before ---"
df -kP /mnt/EFS_RO /mnt/hbdebug 2>/dev/null || df -k /mnt/EFS_RO /mnt/hbdebug 2>/dev/null || df 2>/dev/null || true

# Safety check: on fresh install require >= 40 KB free on /mnt/EFS_RO (pure ksh, no awk)
# Supports both POSIX 2-line (with header) and QNX 1-line (no header) df outputs.
if [ ! -d "$EFS_DIR" ] && [ ! -d "$LEGACY_EFS_DIR" ]; then
  EFS_AVAIL=$(get_efs_avail_kb)
  case "$EFS_AVAIL" in
    ''|*[!0-9]*) echo "WARN: could not parse /mnt/EFS_RO free space" ;;
    *)
      if [ "$EFS_AVAIL" -lt 40 ]; then
        fail "FAIL_LOW_NOR" "/mnt/EFS_RO free space too low (${EFS_AVAIL} KB < 40 KB)"
      fi
      echo "INFO: /mnt/EFS_RO free space = ${EFS_AVAIL} KB"
      ;;
  esac
fi

echo "--- dir state before ---"
ls -la "$PLUG" 2>/dev/null || echo "(Plugins dir does not exist yet)"
ls -la /mnt/hbdebug 2>/dev/null || true

# 1. Validate package integrity
for f in SDPlugin.so SDPlugin.manifest SDPlugin.xml libsportdata_core.so pid_map.ini sdata_helper; do
  if [ ! -s "$SRC/$f" ]; then
    fail "FAIL_MISSING_$f" "missing or empty $SRC/$f"
  fi
done

# Without byte verification every boot would treat an unchanged install as new.
if cp "$SRC/sdata_helper" "$HELPER" 2>/dev/null && chmod 755 "$HELPER" 2>/dev/null && "$HELPER" ping >/dev/null 2>&1 && "$HELPER" verify "$HELPER" "$SRC/sdata_helper" >/dev/null 2>&1; then
  echo "INFO: sdata_helper verified in /tmp"
else
  rm -f "$HELPER" 2>/dev/null || true
  fail "FAIL_HELPER" "sdata_helper copy or self-test failed, no installation attempted"
fi

# 2. Identify the current HMI before any live file changes. Old logs and
# optional status-bar profiles may refer to previous firmware.
progress "HMI_CHECK"
HMI_BUILD=""
HMI_SOURCE="unknown"
B1003="B1003-500-0947B-Build51"
for cand in /usr/Hmi/bin/HmiMain /mnt/EFS_RO/Hmi/bin/HmiMain /mnt/EFS_RO/usr/Hmi/bin/HmiMain /mnt/hbuser/Hmi/bin/HmiMain /dev/fs0; do
  if detected=$("$HELPER" hmi-build "$cand" 2>/dev/null) && [ -n "$detected" ]; then
    # Only the ID 124 exception needs corroboration from all visible HMI copies.
    if [ -n "$HMI_BUILD" ]; then
      [ "$detected" = "$HMI_BUILD" ] || fail FAIL_B1003_BUILD "conflicting build $detected from $cand"
      continue
    fi
    HMI_BUILD="$detected"
    HMI_SOURCE="$cand"
    [ "$HMI_BUILD" = "$B1003" ] || break
  fi
done

# QNX ksh varies in its treatment of CRLF. Distinguish a missing optional
# file from an invalid token so a malformed ID cannot pass as absent.
read_version() {
  [ -e "$1" ] || return 0
  "$HELPER" version-id "$1" || echo INVALID
}
l6=$(read_version /etc/L6Version.txt)
hb=$(read_version /mnt/hbdata/.version)
B1003_HB="LxH_A_I09471A_CL34325_asn|4.6.11"
# The #17 L6 version is accepted only alongside a live Build 51 banner.
# In particular it cannot use the two-file fallback or be silently given ID 0.
if [ "$l6" = I10244A ] && { [ "$HMI_BUILD" != "$B1003" ] || [ "$hb" != "$B1003_HB" ]; }; then
  fail FAIL_B1003_BUILD "I10244A requires a live Build 51 banner and matching hbdata"
fi
if [ -z "$HMI_BUILD" ]; then
  # H09232A alone does not confirm the Build 84 connector on #13.
  if [ "$l6" = H09232A ]; then
    fail FAIL_B0909_BUILD "H09232A requires a live HMI banner"
  fi
  # Do not overwrite a third-party package (#20) if its HMI is hidden.
  if [ "$l6" = I09466A ] && [ "$hb" = "LxH_A_E08354A_CL4312|1.11.9" ]; then
    fail FAIL_B1003_BUILD "unconfirmed Build 51 on nonstandard hbdata"
  fi
  if [ "$l6" = "H09451A" ] && [ "$hb" = "LxH_A_H09252A_CL13681_asn|3.11.3" ]; then
    HMI_BUILD="B0909-500-0920E-Build84"
    HMI_SOURCE="L6Version+hbdata"
  elif [ "$l6" = "I09466A" ] && [ "$hb" = "$B1003_HB" ]; then
    HMI_BUILD="$B1003"
    HMI_SOURCE="L6Version+hbdata"
  else
    HMI_BUILD="unknown"
  fi
fi
case "$HMI_BUILD" in
  B0909-500-0920E-Build84)
    CONNECTOR_ID=17
    MANIFEST_SRC="$SRC/SDPlugin_0920E.manifest"
    ;;
  "$B1003")
    progress "Build 51 L6=[$l6] hbdata=[$hb]"
    if [ -n "$l6" ] && [ "$l6" != "I09466A" ] && [ "$l6" != "I10244A" ]; then
      fail FAIL_B1003_BUILD "unexpected L6Version"
    fi
    if [ -n "$hb" ] && [ "$hb" != "$B1003_HB" ]; then
      fail FAIL_B1003_BUILD "unexpected hbdata version"
    fi
    CONNECTOR_ID=124
    MANIFEST_SRC="$SRC/SDPlugin_B1003.manifest"
    # Only the standard NOR layout has been identified for this firmware.
    for old in "$LEGACY_EFS_DIR" /mnt/hbuser/*/ro/Plugins/SDATA /mnt/hbuser/*/ro/Plugins/SDP; do
      [ ! -d "$old" ] || fail FAIL_B1003_LAYOUT "unexpected legacy or remapped plugin $old"
    done
    if [ -d "$EFS_DIR" ]; then
      case "$(cat "$EFS_DIR/SDPlugin.manifest" 2>/dev/null)" in
        *"<name>SDPlugin</name>"*"<file>/usr/Hmi/data/ro/Plugins/SDP/SDPlugin.so</file>"*) ;;
        *) fail FAIL_B1003_LAYOUT "cannot identify previous SDP plugin" ;;
      esac
      for prior in "$EFS_DIR"/*.manifest; do
        [ ! -f "$prior" ] || [ "$prior" = "$EFS_DIR/SDPlugin.manifest" ] || fail FAIL_B1003_LAYOUT "other manifest in SDP"
      done
      KEEP_SDP=1
    fi
    ;;
  *)
    CONNECTOR_ID=0
    MANIFEST_SRC="$SRC/SDPlugin.manifest"
    ;;
esac
progress "INFO: HMI build=$HMI_BUILD source=$HMI_SOURCE connector id=$CONNECTOR_ID"
case "$(cat "$MANIFEST_SRC" 2>/dev/null)" in
  *"<pluginAppConnector>"*"<pluginAppConnector>"*|*"<id>"*"<id>"*) fail FAIL_MANIFEST_ID "ambiguous manifest" ;;
  *"<plugin>"*"<name>SDPlugin</name>"*"<pluginAppConnector>"*"<type>MOST</type>"*"<id>$CONNECTOR_ID</id>"*"</pluginAppConnector>"*"</plugin>"*) ;;
  *) fail "FAIL_MANIFEST_ID" "missing or wrong connector id in $MANIFEST_SRC" ;;
esac

# Check other plugins before installing the selected manifest.
if [ -d "$PLUG/CPL" ]; then
  echo "INFO: CarPlay Plugins/CPL detected -> keeping untouched"
fi
if [ -d "$PLUG/AAP" ]; then
  echo "INFO: Android Auto Plugins/AAP detected -> keeping untouched"
fi

for mf in "$PLUG"/*/*.manifest /mnt/hbuser/*/ro/Plugins/*/*.manifest; do
  [ -f "$mf" ] || continue
  case "$mf" in
    "$EFS_DIR/SDPlugin.manifest") ;; # protect an installed ID 17 or 124 if identification failed
    *"/SDP/"*|*"/SDATA/"*) continue ;;
  esac
  # Inspect every connector, including compact and multiline XML.
  rest=$(cat "$mf" 2>/dev/null) || continue
  while :; do
    start="${rest#*"<pluginAppConnector>"}"
    [ "$start" != "$rest" ] || break
    rest="${start#*"</pluginAppConnector>"}"
    [ "$start" != "$rest" ] || break
    IN_CONN="${start%%"</pluginAppConnector>"*}"
    id_tail="${IN_CONN#*"<id>"}"
    [ "$id_tail" != "$IN_CONN" ] || continue
    MID="${id_tail%%"</id>"*}"
    [ "$MID" != "$id_tail" ] || continue
    MID="${MID#"${MID%%[![:space:]]*}"}"
    MID="${MID%"${MID##*[![:space:]]}"}"
    case "$MID" in
      ''|*[!0-9]*) continue ;;
    esac
    while [ "${MID#0}" != "$MID" ] && [ "$MID" != 0 ]; do
      MID="${MID#0}"
    done
    if [ "$mf" = "$EFS_DIR/SDPlugin.manifest" ]; then
      if [ "$MID" = 17 ] && [ "$HMI_BUILD" = unknown ]; then
        fail FAIL_B0909_BUILD "cannot confirm firmware for installed ID 17"
      fi
      if [ "$MID" = 124 ] && [ "$CONNECTOR_ID" != 124 ]; then
        fail FAIL_B1003_BUILD "cannot confirm Build 51 for installed ID 124"
      fi
      continue
    fi
    echo "INFO: existing plugin $mf uses connector id=$MID"
    if [ "$CONNECTOR_ID" = 17 ] && [ "$MID" = 17 ]; then
      fail "FAIL_ID17_IN_USE" "connector id=17 already used by $mf"
    fi
    if [ "$CONNECTOR_ID" = 124 ] && [ "$MID" = 124 ] && [ "$mf" != "$PLUG/A4AApp/A4AApp.manifest" ]; then
      fail FAIL_ID124_IN_USE "connector id=124 already used by $mf"
    fi
  done
done

# 3. Back up existing logs/configs only after the build and connector checks.
if [ -d "$HDD_DIR" ]; then
  [ -d "$EXPORT_DIR" ] || mkdir "$EXPORT_DIR" 2>/dev/null || true
  for f in probe_hits.txt sdata.log shim.log native_try.lock top_bar.cfg split_bar.cfg poll_bg.cfg top_temp.cfg lang.cfg pid_map.ini hmi_profile.ini did_scan.done; do
    if [ -f "$HDD_DIR/$f" ]; then
      cp "$HDD_DIR/$f" "$EXPORT_DIR/$f" 2>/dev/null || true
      echo "EXPORTED: $f"
    fi
  done
fi

# 3b. Ensure /usr/Hmi/data/rw/hmigen exists
if [ -d /usr/Hmi/data/rw ] && [ ! -d /usr/Hmi/data/rw/hmigen ]; then
  mkdir /usr/Hmi/data/rw/hmigen && echo "INFO: created /usr/Hmi/data/rw/hmigen" || echo "WARN: cannot create /usr/Hmi/data/rw/hmigen"
fi

# 4. Deploy core engine & configs to HDD (/mnt/hbdebug/sdata)
[ -d "$HDD_DIR" ] || mkdir "$HDD_DIR" || fail "FAIL_MKDIR_HBDEBUG" "cannot create $HDD_DIR"
inst_file "$SRC/libsportdata_core.so" "$HDD_DIR/libsportdata_core.so" 755 0 || fail "FAIL_COPY_CORE" "failed to install libsportdata_core.so"

if [ ! -f "$HDD_DIR/pid_map.ini" ]; then
  inst_file "$SRC/pid_map.ini" "$HDD_DIR/pid_map.ini" 644 0 || fail "FAIL_COPY_PIDMAP" "failed to install pid_map.ini"
  echo "INFO: deployed default universal pid_map.ini"
elif [ "$CONNECTOR_ID" != 124 ] && ! has_active_pid_rules "$HDD_DIR/pid_map.ini"; then
  inst_file "$SRC/pid_map.ini" "$HDD_DIR/pid_map.ini" 644 0 || fail "FAIL_COPY_PIDMAP" "failed to refresh pid_map.ini"
  echo "INFO: refreshed comment-only pid_map.ini"
else
  echo "INFO: preserved customized pid_map.ini"
fi

# Build 51 stays on the main page. Keep its original profile and startup guard.
# (previous copy was already backed up to SDATA_EXPORT/hmi_profile.ini above)
if [ "$CONNECTOR_ID" != 124 ] && [ -s "$SRC/hmi_profile.ini" ]; then
  inst_file "$SRC/hmi_profile.ini" "$HDD_DIR/hmi_profile.ini" 644 0 && echo "INFO: deployed/updated hmi_profile.ini" || echo "WARN: failed to copy hmi_profile.ini"
fi

# Opt in to the two-language menu. An upgrade without the marker keeps the existing choice.
if [ -f "$SRC/ru_en.on" ] && [ ! -f "$HDD_DIR/ru_en.on" ]; then
  : > "$HDD_DIR/ru_en.on" || fail FAIL_COPY_LANG "failed to enable Russian/English menu"
  echo "INFO: Russian/English menu enabled"
fi
# Optional lang.cfg on USB (only on fresh install so user toggle is preserved)
if [ -s "$SRC/lang.cfg" ] && [ ! -f "$HDD_DIR/lang.cfg" ]; then
  inst_file "$SRC/lang.cfg" "$HDD_DIR/lang.cfg" 644 0 && echo "INFO: deployed initial lang.cfg" || echo "WARN: failed to copy lang.cfg"
fi
flush

# 5. Deploy thin shim to NOR Flash (/mnt/EFS_RO/Hmi/data/ro/Plugins/SDP)
NEED_NOR=0
if [ ! -d "$EFS_DIR" ] || [ -d "$LEGACY_EFS_DIR" ]; then
  NEED_NOR=1
elif ! files_match "$EFS_DIR/SDPlugin.so" "$SRC/SDPlugin.so"; then
  NEED_NOR=1
elif ! files_match "$EFS_DIR/SDPlugin.manifest" "$MANIFEST_SRC"; then
  NEED_NOR=1
elif ! files_match "$EFS_DIR/SDPlugin.xml" "$SRC/SDPlugin.xml"; then
  NEED_NOR=1
fi

if [ "$NEED_NOR" -eq 1 ]; then
  remount_rw || fail "FAIL_REMOUNT_RW" "cannot remount /mnt/EFS_RO read-write"
  EFS_RW=1
  [ -d "$PLUG" ] || mkdir "$PLUG" || fail "FAIL_MKDIR_PLUGINS" "cannot create $PLUG"
  [ -d "$EFS_DIR" ] || mkdir "$EFS_DIR" || fail "FAIL_MKDIR_SDP" "cannot create $EFS_DIR"
  inst_file "$SRC/SDPlugin.so" "$EFS_DIR/SDPlugin.so" 555 1 || rollback_efs_and_fail "FAIL_COPY_SHIM_SO" "failed to install SDPlugin.so"
  inst_file "$MANIFEST_SRC" "$EFS_DIR/SDPlugin.manifest" 555 1 || rollback_efs_and_fail "FAIL_COPY_MANIFEST" "failed to install SDPlugin.manifest"
  inst_file "$SRC/SDPlugin.xml" "$EFS_DIR/SDPlugin.xml" 555 1 || rollback_efs_and_fail "FAIL_COPY_XML" "failed to install SDPlugin.xml"
  # Migrate & remove legacy 5-letter Plugins/SDATA only after all SDP files succeeded
  if [ -d "$LEGACY_EFS_DIR" ]; then
    if rm -rf "$LEGACY_EFS_DIR"; then
      CHANGED=1
      echo "INFO: migrated & removed legacy $LEGACY_EFS_DIR"
    else
      echo "WARN: failed to remove legacy $LEGACY_EFS_DIR"
    fi
  fi
  flush
  if remount_ro; then
    EFS_RW=0
  else
    echo "WARN: remount_ro returned non-zero (cleanup will retry)"
  fi
  flush
else
  echo "INFO: NOR Flash Plugins/SDP already up to date -> skipping remount_rw"
fi

# 6. Compatibility sync for custom-remapped region plugin directories (/mnt/hbuser/*/ro/Plugins)
# Note: Stock B0909 HmiMain scans /usr/Hmi/data/ro/Plugins only; this branch only aids remapped setups.
for ALT in /mnt/hbuser/*/ro/Plugins; do
  [ "$CONNECTOR_ID" != 124 ] || break
  [ -d "$ALT" ] || continue
  [ -d "$ALT/SDP" ] || mkdir "$ALT/SDP" || {
    echo "WARN: cannot create $ALT/SDP"
    continue
  }
  ALT_OK=1
  inst_file "$SRC/SDPlugin.xml" "$ALT/SDP/SDPlugin.xml" 644 0 || { echo "WARN: failed to copy $ALT/SDP/SDPlugin.xml"; ALT_OK=0; }
  inst_file "$MANIFEST_SRC" "$ALT/SDP/SDPlugin.manifest" 644 0 || { echo "WARN: failed to copy $ALT/SDP/SDPlugin.manifest"; ALT_OK=0; }
  if [ "$ALT_OK" -eq 1 ]; then
    echo "INFO: synced alt plugin dir $ALT/SDP"
    if [ -d "$ALT/SDATA" ]; then
      if rm -rf "$ALT/SDATA"; then
        CHANGED=1
        echo "INFO: removed legacy $ALT/SDATA"
      else
        echo "WARN: failed to remove legacy $ALT/SDATA"
      fi
    fi
  fi
done
flush

# 7. Final verification
for vf in "$EFS_DIR/SDPlugin.so" "$EFS_DIR/SDPlugin.manifest" "$EFS_DIR/SDPlugin.xml" "$HDD_DIR/libsportdata_core.so" "$HDD_DIR/pid_map.ini"; do
  if [ ! -s "$vf" ]; then
    fail "FAIL_VERIFY" "final verification missing or empty: $vf"
  fi
done

if [ "$EFS_RW" -eq 1 ]; then
  sleep 1 2>/dev/null || true
  if remount_ro; then
    EFS_RW=0
  else
    echo "WARN: remount_ro retry failed before reboot gate"
  fi
fi

if [ "$CHANGED" -eq 1 ] && [ "$CONNECTOR_ID" != 124 ]; then
  rm -f "$HDD_DIR/shim.log" "$HDD_DIR/native_try.lock"
  echo "INFO: cleared old shim.log & native_try.lock for fresh boot (kept user configs)"
fi

echo "--- Plugins dir after ---"
ls -la "$PLUG" 2>/dev/null || true
echo "--- SDP NOR after ---"
ls -la "$EFS_DIR"
echo "--- sdata HDD after ---"
ls -la "$HDD_DIR"
echo "--- df after ---"
df -kP /mnt/EFS_RO /mnt/hbdebug 2>/dev/null || df -k /mnt/EFS_RO /mnt/hbdebug 2>/dev/null || df 2>/dev/null || true

echo "OK" > "$USB/DONE"
flush

if [ -f "$SRC/noreboot.off" ]; then
  progress "NO_REBOOT_FLAG"
  echo "=== INSTALL COMPLETE: noreboot.off detected -> unplug USB and hold volume knob 25s ==="
elif [ "$CHANGED" -eq 0 ]; then
  progress "UP_TO_DATE_NO_REBOOT"
  echo "=== INSTALL COMPLETE: Already up to date -> skipping auto-reboot (safe to unplug USB) ==="
elif [ "$EFS_RW" -ne 0 ]; then
  progress "WARN: /mnt/EFS_RO still RW -> skipping auto-reboot for safety"
  echo "=== INSTALL COMPLETE: Please reboot CIC manually after checking log ==="
else
  echo "1" > "$REBOOT_FLAG"
  flush
  progress "INSTALLED_REBOOTING"
  echo "=== INSTALL COMPLETE: Auto-rebooting CIC in 3s (safe to unplug USB anytime) ==="
fi
"""

UNINSTALL_COPIE = r"""#!/bin/ksh
# BMW CIC Sport Data - force-clean uninstaller (keeps CarPlay and stock files)
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/usr/bin:/mnt/EFS_RO/sbin:/mnt/EFS_RO/usr/sbin:/mnt/EFS_RO/opt/bin:/proc/boot
export PATH
umask 022
USB=""
for d in /fs/usb0 /fs/usb1 /fs/usb2 /fs/usb3 /fs/usb4 /mnt/umass*; do
  if [ -f "$d/SDATA_UNINSTALL/uninstall.sh" ]; then
    USB="$d"
    break
  fi
done
[ -n "$USB" ] || exit 1
rm -f /tmp/sdata_need_reboot 2>/dev/null
/bin/ksh "$USB/SDATA_UNINSTALL/uninstall.sh" "$USB" > "$USB/SDATA_UNINSTALL.log" 2>&1
RC=$?
/bin/sync 2>/dev/null
sync 2>/dev/null
if [ "$RC" -eq 0 ] && [ -f /tmp/sdata_need_reboot ]; then
  rm -f /tmp/sdata_need_reboot 2>/dev/null
  if [ -x /tmp/sdata_helper ]; then
    /tmp/sdata_helper sysreboot 3 >/dev/null 2>&1
  else
    sleep 3 2>/dev/null
    /bin/sync 2>/dev/null
    sync 2>/dev/null
    shutdown -b 2>/dev/null || reboot 2>/dev/null || true
  fi
fi
exit 0
"""

UNINSTALL_SH = r"""#!/bin/ksh
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/bin:/mnt/EFS_RO/usr/bin:/mnt/EFS_RO/sbin:/mnt/EFS_RO/usr/sbin:/mnt/EFS_RO/opt/bin:/proc/boot
export PATH
umask 022

USB="$1"
SRC="$USB/SDATA_UNINSTALL"
EFS_MNT="/mnt/EFS_RO"
HDD_DIR="/mnt/hbdebug/sdata"
EXPORT_DIR="$USB/SDATA_EXPORT"
HELPER="/tmp/sdata_helper"
REBOOT_FLAG="/tmp/sdata_need_reboot"
HAS_HELPER=0
CHANGED=0
EFS_RW=0

rm -f "$REBOOT_FLAG" "$HELPER" 2>/dev/null || true

flush() {
  /bin/sync 2>/dev/null || true
  sync 2>/dev/null || true
}

get_efs_dev_from_mount() {
  _mnt_out=$(mount 2>/dev/null || true)
  _dev=""
  _orig_ifs="$IFS"
  IFS='
'
  for _line in $_mnt_out; do
    case "$_line" in
      *" on /mnt/EFS_RO "*|*" on /mnt/EFS_RO"|*" on ${EFS_MNT} "*|*" on ${EFS_MNT}")
        _cand="${_line%% on *}"
        if [ -n "$_cand" ]; then
          _dev="$_cand"
          break
        fi
        ;;
      *" /mnt/EFS_RO "*|*" /mnt/EFS_RO"|*" ${EFS_MNT} "*|*" ${EFS_MNT}")
        IFS="$_orig_ifs"
        for _tok in $_line; do
          case "$_tok" in
            /dev/*) _dev="$_tok"; break ;;
          esac
        done
        IFS='
'
        [ -n "$_dev" ] && break
        ;;
    esac
  done
  IFS="$_orig_ifs"
  echo "$_dev"
}

remount_rw() {
  if [ "$EFS_RW" -eq 1 ]; then
    return 0
  fi
  echo "INFO: attempting remount_rw on $EFS_MNT"
  _err=$(mount -uw /mnt/EFS_RO 2>&1) && { EFS_RW=1; echo "INFO: remount_rw OK (mount -uw $EFS_MNT)"; return 0; }
  echo "WARN: mount -uw $EFS_MNT failed: $_err"
  _err=$(mount -u -o rw /mnt/EFS_RO 2>&1) && { EFS_RW=1; echo "INFO: remount_rw OK (mount -u -o rw $EFS_MNT)"; return 0; }
  echo "WARN: mount -u -o rw $EFS_MNT failed: $_err"
  _err=$(mount -uw -o noatime /mnt/EFS_RO 2>&1) && { EFS_RW=1; echo "INFO: remount_rw OK (mount -uw -o noatime $EFS_MNT)"; return 0; }
  echo "WARN: mount -uw -o noatime $EFS_MNT failed: $_err"
  _err=$(mount -u -w /dev/fs0p3 /mnt/EFS_RO 2>&1) && { EFS_RW=1; echo "INFO: remount_rw OK (mount -u -w /dev/fs0p3 $EFS_MNT)"; return 0; }
  echo "WARN: mount -u -w /dev/fs0p3 $EFS_MNT failed: $_err"
  _efs_dev=$(get_efs_dev_from_mount)
  if [ -n "$_efs_dev" ]; then
    echo "INFO: parsed EFS device from mount: $_efs_dev"
    _err=$(mount -u -w "$_efs_dev" /mnt/EFS_RO 2>&1) && { EFS_RW=1; echo "INFO: remount_rw OK (mount -u -w $_efs_dev $EFS_MNT)"; return 0; }
    echo "WARN: mount -u -w $_efs_dev $EFS_MNT failed: $_err"
  else
    echo "WARN: could not parse EFS device from mount output"
  fi
  return 1
}

remount_ro() {
  if [ "$EFS_RW" -eq 0 ]; then
    return 0
  fi
  echo "INFO: attempting remount_ro on $EFS_MNT"
  _err=$(mount -ur /mnt/EFS_RO 2>&1) && { EFS_RW=0; echo "INFO: remount_ro OK (mount -ur $EFS_MNT)"; return 0; }
  echo "WARN: mount -ur $EFS_MNT failed: $_err"
  _err=$(mount -u -o ro /mnt/EFS_RO 2>&1) && { EFS_RW=0; echo "INFO: remount_ro OK (mount -u -o ro $EFS_MNT)"; return 0; }
  echo "WARN: mount -u -o ro $EFS_MNT failed: $_err"
  _err=$(mount -ur -o noatime /mnt/EFS_RO 2>&1) && { EFS_RW=0; echo "INFO: remount_ro OK (mount -ur -o noatime $EFS_MNT)"; return 0; }
  echo "WARN: mount -ur -o noatime $EFS_MNT failed: $_err"
  _err=$(mount -u -r /dev/fs0p3 /mnt/EFS_RO 2>&1) && { EFS_RW=0; echo "INFO: remount_ro OK (mount -u -r /dev/fs0p3 $EFS_MNT)"; return 0; }
  echo "WARN: mount -u -r /dev/fs0p3 $EFS_MNT failed: $_err"
  _efs_dev=$(get_efs_dev_from_mount)
  if [ -n "$_efs_dev" ]; then
    _err=$(mount -u -r "$_efs_dev" /mnt/EFS_RO 2>&1) && { EFS_RW=0; echo "INFO: remount_ro OK (mount -u -r $_efs_dev $EFS_MNT)"; return 0; }
    echo "WARN: mount -u -r $_efs_dev $EFS_MNT failed: $_err"
  fi
  return 1
}

cleanup() {
  flush
  if [ "$EFS_RW" -eq 1 ]; then
    sleep 1 2>/dev/null || true
    if remount_ro; then
      echo "INFO: cleanup restored $EFS_MNT to RO"
    else
      echo "WARN: cleanup remount_ro failed"
    fi
  fi
  flush
}
trap cleanup EXIT

fail() {
  CODE="$1"
  MSG="$2"
  echo "ERROR: $MSG"
  echo "$CODE" > "$USB/DONE"
  exit 1
}

is_protected_name() {
  case "$1" in
    CPL|AAP|A4AApp|PIM|TerminalUIApp) return 0 ;;
    *) return 1 ;;
  esac
}

is_sportdata_dir() {
  _d="$1"
  _b="$2"
  case "$_b" in
    SDP|SDATA|SportData) return 0 ;;
  esac
  if [ -e "$_d/SDPlugin.manifest" ] || [ -e "$_d/SDPlugin.so" ] || [ -e "$_d/SDPlugin.xml" ]; then
    return 0
  fi
  return 1
}

safe_remove_plugin_dir() {
  _dir="$1"
  [ -d "$_dir" ] || return 0
  _base="${_dir##*/}"

  if is_protected_name "$_base"; then
    echo "PROTECTED: skipping $_dir"
    return 0
  fi

  is_sportdata_dir "$_dir" "$_base" || return 0

  echo "FOUND SportData plugin dir: $_dir"
  ls -la "$_dir" 2>/dev/null || true

  case "$_dir" in
    "/mnt/EFS_RO/"*|"/usr/Hmi/data/ro/Plugins/"*)
      if [ "$EFS_RW" -eq 0 ] && [ -d "$EFS_MNT" ]; then
        remount_rw || {
          echo "ERROR: cannot remount $EFS_MNT RW for $_dir"
          return 1
        }
      fi
      ;;
  esac

  # Step 1: clear read-only 555 permissions on dir and children
  chmod 777 "$_dir" 2>/dev/null || true
  for _item in "$_dir"/* "$_dir"/.*; do
    _ib="${_item##*/}"
    case "$_ib" in
      "."|".."|"*") continue ;;
    esac
    [ -e "$_item" ] || continue
    chmod 666 "$_item" 2>/dev/null || true
  done

  # Step 2: prioritize deleting manifest and xml (never mmap-locked by HmiMain)
  for _pri in SDPlugin.manifest SDPlugin.xml; do
    if [ -e "$_dir/$_pri" ]; then
      rm -f "$_dir/$_pri" 2>/dev/null || true
      if [ ! -e "$_dir/$_pri" ]; then
        CHANGED=1
        echo "REMOVED: $_dir/$_pri"
      else
        echo "WARN: failed to remove $_dir/$_pri"
      fi
    fi
  done

  # Step 3: remove SDPlugin.so and remaining files (handle EBUSY gracefully)
  _so_busy=0
  for _item in "$_dir"/* "$_dir"/.*; do
    _ib="${_item##*/}"
    case "$_ib" in
      "."|".."|"*") continue ;;
    esac
    [ -e "$_item" ] || [ -L "$_item" ] || continue
    if [ -d "$_item" ] && [ ! -L "$_item" ]; then
      rm -rf "$_item" 2>/dev/null || true
      if [ ! -e "$_item" ]; then
        CHANGED=1
        echo "REMOVED_SUBDIR: $_item"
      else
        echo "WARN: failed to remove subdir $_item"
      fi
      continue
    fi
    _rm_err=$(rm -f "$_item" 2>&1) || true
    if [ ! -e "$_item" ] && [ ! -L "$_item" ]; then
      CHANGED=1
      echo "REMOVED: $_item"
    else
      if [ "$_ib" = "SDPlugin.so" ]; then
        _so_busy=1
        echo "WARN: rm -f $_item busy/failed: $_rm_err"
        if mv -f "$_item" "$_dir/.SDPlugin.so.del" 2>/dev/null; then
          CHANGED=1
          echo "MOVED: $_item -> $_dir/.SDPlugin.so.del"
        fi
        echo "WARN: SDPlugin.so busy (manifest removed; reboot clears menu; plug USB once more to remove leftover .so)"
      else
        echo "WARN: rm -f $_item failed: $_rm_err"
      fi
    fi
  done

  # Step 4: remove directory shell if possible
  if rmdir "$_dir" 2>/dev/null; then
    CHANGED=1
    echo "REMOVED_DIR: $_dir"
  elif [ "$_so_busy" -eq 0 ]; then
    rm -rf "$_dir" 2>/dev/null || true
    if [ ! -d "$_dir" ]; then
      CHANGED=1
      echo "REMOVED_DIR: $_dir"
    else
      echo "WARN: leftover dir remains: $_dir"
      ls -la "$_dir" 2>/dev/null || true
    fi
  else
    echo "INFO: leftover shell kept for busy .so (safe to reboot): $_dir"
    ls -la "$_dir" 2>/dev/null || true
  fi
  return 0
}

echo "=== BMW CIC Sport Data Force-Clean Uninstaller ==="
date 2>/dev/null || true
uname -a 2>/dev/null || true
echo "USB=$USB"
echo "--- mount ---"
mount 2>/dev/null || true
echo "--- df -k ---"
df -k 2>/dev/null || df 2>/dev/null || true
echo "--- diag: /usr/Hmi/data/ro/Plugins ---"
ls -la /usr/Hmi/data/ro/Plugins 2>/dev/null || echo "(not present)"
echo "--- diag: /mnt/EFS_RO/Hmi/data/ro/Plugins ---"
ls -la /mnt/EFS_RO/Hmi/data/ro/Plugins 2>/dev/null || echo "(not present)"
echo "--- diag: /mnt/hbdebug ---"
ls -la /mnt/hbdebug 2>/dev/null || echo "(not present)"

if [ -s "$SRC/sdata_helper" ]; then
  if cp "$SRC/sdata_helper" "$HELPER" 2>/dev/null && chmod 755 "$HELPER" 2>/dev/null && "$HELPER" ping >/dev/null 2>&1 && "$HELPER" verify "$HELPER" "$SRC/sdata_helper" >/dev/null 2>&1; then
    HAS_HELPER=1
    echo "INFO: sdata_helper verified in /tmp"
  else
    rm -f "$HELPER" 2>/dev/null || true
    echo "WARN: sdata_helper self-test failed, continuing"
  fi
fi

# 1. Backup logs & configs to USB before removing
if [ -d "$HDD_DIR" ]; then
  [ -d "$EXPORT_DIR" ] || mkdir "$EXPORT_DIR" 2>/dev/null || true
  for f in probe_hits.txt sdata.log shim.log native_try.lock top_bar.cfg split_bar.cfg poll_bg.cfg top_temp.cfg lang.cfg pid_map.ini hmi_profile.ini; do
    if [ -f "$HDD_DIR/$f" ]; then
      cp "$HDD_DIR/$f" "$EXPORT_DIR/$f" 2>/dev/null || true
      echo "EXPORTED: $f"
    fi
  done
fi

# 2. Scan all known plugin roots and safely remove SportData dirs
REMOUNT_FAILED=0
for ROOT_PLUG in \
  /mnt/EFS_RO/Hmi/data/ro/Plugins \
  /usr/Hmi/data/ro/Plugins \
  /mnt/hbuser/*/ro/Plugins \
  /mnt/hbuser/Hmi/data/ro/Plugins \
  /mnt/hbdata/Hmi/data/ro/Plugins; do
  [ -d "$ROOT_PLUG" ] || continue
  for CAND in "$ROOT_PLUG"/*; do
    [ -d "$CAND" ] || continue
    safe_remove_plugin_dir "$CAND" || REMOUNT_FAILED=1
  done
done

# 3. Restore EFS_RO to read-only promptly after plugin cleanup
flush
if [ "$EFS_RW" -eq 1 ]; then
  remount_ro || echo "WARN: remount_ro returned non-zero (cleanup will retry)"
fi

# 4. Remove /mnt/hbdebug/sdata (never touches /mnt/hbdebug/cpl)
if [ -d "$HDD_DIR" ]; then
  chmod 777 "$HDD_DIR" 2>/dev/null || true
  for _item in "$HDD_DIR"/* "$HDD_DIR"/.*; do
    _ib="${_item##*/}"
    case "$_ib" in
      "."|".."|"*") continue ;;
    esac
    [ -e "$_item" ] || continue
    chmod 666 "$_item" 2>/dev/null || true
  done
  rm -rf "$HDD_DIR" || echo "WARN: failed to remove $HDD_DIR"
  if [ ! -d "$HDD_DIR" ]; then
    CHANGED=1
    echo "REMOVED: $HDD_DIR"
  fi
fi

# 5. Remove SportData-only cache files in /usr/Hmi/data/rw/hmigen
HMIGEN_DIR="/usr/Hmi/data/rw/hmigen"
if [ -d "$HMIGEN_DIR" ]; then
  for _cf in "$HMIGEN_DIR"/*SDPlugin* "$HMIGEN_DIR"/*SportData*; do
    [ -e "$_cf" ] || [ -L "$_cf" ] || continue
    rm -f "$_cf" 2>/dev/null || true
    if [ ! -e "$_cf" ] && [ ! -L "$_cf" ]; then
      CHANGED=1
      echo "REMOVED_CACHE: $_cf"
    else
      echo "WARN: failed to remove cache $_cf"
    fi
  done
fi

# 6. Final RO check and protected plugin verification
if [ "$EFS_RW" -eq 1 ]; then
  sleep 1 2>/dev/null || true
  remount_ro || echo "WARN: remount_ro retry failed before reboot gate"
fi

if [ -d /mnt/EFS_RO/Hmi/data/ro/Plugins/CPL ] || [ -d /usr/Hmi/data/ro/Plugins/CPL ]; then
  echo "VERIFIED: CarPlay Plugins/CPL untouched"
fi
if [ -d /mnt/EFS_RO/Hmi/data/ro/Plugins/AAP ] || [ -d /usr/Hmi/data/ro/Plugins/AAP ]; then
  echo "VERIFIED: Android Auto Plugins/AAP untouched"
fi

if [ "$REMOUNT_FAILED" -eq 1 ] && [ "$CHANGED" -eq 0 ]; then
  fail "FAIL_REMOUNT_RW" "cannot remount /mnt/EFS_RO read-write; please send SDATA_UNINSTALL.log"
fi

echo "OK" > "$USB/DONE"
flush

if [ -f "$SRC/noreboot.off" ]; then
  echo "NO_REBOOT_FLAG"
  echo "=== UNINSTALL COMPLETE: noreboot.off detected -> unplug USB and hold volume knob 25s ==="
elif [ "$CHANGED" -eq 0 ]; then
  echo "ALREADY_CLEAN_NO_REBOOT"
  echo "=== UNINSTALL COMPLETE: Already clean -> skipping auto-reboot (safe to unplug USB) ==="
elif [ "$EFS_RW" -ne 0 ]; then
  echo "WARN: /mnt/EFS_RO still RW -> skipping auto-reboot for safety"
  echo "=== UNINSTALL COMPLETE: Please reboot CIC manually after checking log ==="
else
  echo "1" > "$REBOOT_FLAG"
  flush
  echo "UNINSTALLED_REBOOTING"
  echo "=== UNINSTALL COMPLETE: Auto-rebooting CIC in 3s (safe to unplug USB anytime) ==="
fi
"""

README_INSTALL = """BMW CIC Sport Data v1.1.11
Standard package only. Keep third-party bundles on their original installation path.
For #13 this version retries DDE7 identification and reconnects after a sustained dropout.
On standard installations it also retries the session when a previously working Siemens 224000 block
fails for three rounds while the cluster remains responsive. No PID changes are needed.
Only one recovery attempt is allowed per 30 seconds. These fixes were simulated offline.

仅供标准安装。第三方整合版请勿覆盖。DDE7 启动识别迟到时重新识别。仪表仍有应答时，
此前正常的 DDE7 读数或 Siemens 224000 三项读数连续丢失会触发受限重连。无需改 PID。
每 30 秒最多尝试一次这类恢复。已做离线模拟，仍需实车验证。
==========================

[B1003-500-0947B Build 51 · #10 / #17]
修正版本文件首尾空白和 CRLF 换行导致的识别失败。I09466A 沿用已有匹配规则。
I10244A 还需同时确认实机 Build 51 和 hbdata LxH_A_I09471A_CL34325_asn|4.6.11。
本机型沿用 ID 124，仅支持主页。遇到 FAIL_B1003_BUILD 请保留日志，不要强改版本或 ID。
第三方整合包请先向其维护者确认兼容性，不要直接覆盖。

The installer now handles padding and CRLF in version files. Existing I09466A rules
stay in place. I10244A needs both a live Build 51 banner and the exact hbdata version
above. Build 51 uses ID 124 for the main page only. If you see FAIL_B1003_BUILD,
keep the logs and leave the IDs alone. Check compatibility with your maintainer
before updating a third-party integration.

[Русский · 8,8″ · #11]
На главном экране сокращены четыре строки. Статус прогрева и запас хода теперь
занимают меньше места. «Нет проф.» означает, что для верхней строки и разделённого
экрана нет подходящего профиля. На B1107 Build 11 показания доступны на главном экране.
Обновление с v1.1.8 или v1.1.9 не требует удаления. Выбранный язык сохранится.

俄语主页为水温状态和续航留出更多空间，缩短了顶栏和分屏缺少配置时的提示。
v1.1.8 和 v1.1.9 可直接覆盖，保留语言选择。B1107 Build 11 默认只使用主页。
The Russian main page uses shorter rows for coolant, range and both profile notices.
Upgrade directly from v1.1.8 or v1.1.9 to keep your language setting.

[E92 M3 · S65 / MSS60]
保留 #14 车主实测的转速、水温和机油温度读法。匹配该发动机电脑后自动启用。
可从 v1.1.8 和 v1.1.8-I14T1 直接覆盖，保留默认 pid_map.ini 即可。原 S65/S85 候选模板也能自动切换。
手动修改的有效规则优先。不要同时用 Live Monitor、INPA 等软件采集，以免争用临时测量块。
车主已验证暖机工况，冷启动和其他 MSS60 版本尚待确认。S85/MSS65 仍使用原有候选规则。

The matching E92 M3 now reads RPM, coolant temperature and engine oil temperature automatically.
Upgrade in place from v1.1.8 or v1.1.8-I14T1. Keep the default pid_map.ini or the unmodified
S65/S85 template. Edited active rules take priority. Stop other diagnostic clients such as
Live Monitor and INPA before polling. The owner tested a warm engine. Cold starts, other
MSS60 variants and S85/MSS65 remain unconfirmed.

[Русский]
Откройте «Информация об автомобиле» → Sport Data. Выберите восьмую строку и нажимайте
на контроллер iDrive, пока не появится «Русский». Если сейчас выбран English, нажмите
дважды. Даже если вместо букв видны квадраты, выберите ту же строку ещё раз.
Выбор сохраняется после перезапуска. Язык самого CIC менять не нужно.

Для установки скопируйте copie_scr.sh и папку SDATA целиком в корень чистой флешки
FAT32. Припаркуйтесь, обеспечьте стабильное питание, дождитесь полной загрузки CIC
и вставьте флешку в USB-разъём в бардачке. Дождитесь перезапуска и извлеките флешку.
Можно обновиться с v1.1.8, v1.1.8-I14T1 или Test1 для E70 N62_TUE2 без предварительного удаления.
Для отображения русских букв нужна поддержка кириллицы в CIC.

第 8 行可切换俄语，重启后保留选择。车机需支持西里尔字母。原车系统语言不变。
Select row 8 to cycle through the languages. From English, press twice for Русский.
Your choice survives restarts. The CIC font must support Cyrillic.

开启 Sport Data 的右侧分屏后，支持改名的原车「分屏显示内容」菜单会把「旅程电脑」
这一项显示为 Sport Data。右侧标题保留原车「旅程电脑」。首次打开或菜单仍显示原名时，
直接选「旅程电脑」即可。左推旋钮返回左侧查看五项读数。关闭叠加后恢复原车旅程数据，
下次打开菜单时恢复原名。右推、左推和内容选择仍由 iDrive 控制。

With the overlay on, supported CIC units show Sport Data in place of Trip computer
in the stock splitscreen selection menu. The heading stays Trip computer. On first
use, or if the menu still shows Trip computer, select that item. Move left to see the
five readings. Turn the overlay off to restore the trip data and the original name
when you next open the menu. iDrive still controls focus and content selection.

保留 v1.1.5 Hotfix 1 的分屏读数稳定和断线重试修复。曾经读到的数据中断后会重试，
发动机和仪表连续多轮同时失联时会尝试重连。过期数据仍显示 --。

The v1.1.5 Hotfix 1 fixes remain in place. Factory trip updates no longer overwrite
the five pinned readings. Sport Data retries previously working readings after a
dropout and attempts to reconnect after sustained loss of both engine and cluster
data. Expired readings still show --.

海外 F10（#3、#4）在原生诊断通道无应答时尝试本机 TCP。已识别的 F 系柴油电脑
采用标准只读数据。匹配的 E 系 DDE7（含 X1 E84 20d）使用独立测量表。保留转速。
E70 X5 4.8i 的匹配版本 N62_TUE2 支持水温、转速，机油温度显示 --。
若文字是方块，可在第 8 行切换英文。缺少支持的车机布局时请使用主页。

For overseas F10s (#3 and #4), a silent native connection now triggers a local TCP
retry. Recognized F-series diesels use standard readouts. Supported E-series DDE7
variants, including X1 E84 20d, use their own measurement blocks. RPM stays on screen.
Matching E70 X5 4.8i N62_TUE2 units report coolant and RPM. Oil stays blank.
If the text looks like boxes, select Русский or English on row 8. Use the main page on
firmware without a supported native layout. Active custom PID rules take priority.

E61 525d（#9）使用默认设置即可自动匹配相应的 M57 DDE606 硬件。
此车的 B1107 Build 11 请在「车辆信息 -> Sport Data」主页查看。车主已反馈能看到水温、油温和转速。
请保留默认 pid_map.ini。自行启用的标定优先。无法取得有效读数时显示 --。

For the E61 525d in #9, leave pid_map.ini at its default. The matching M57 DDE606
uses the built-in profile. A custom active map takes priority. On B1107 Build 11,
check Vehicle Information -> Sport Data. The owner reported coolant, oil and RPM readings.
Missing readings show --. If needed, export sdata.log and probe_hits.txt after the update.

将同一包的 copie_scr.sh 和整个 SDATA 文件夹直接复制到空白 FAT32 U 盘根目录。
停好车并等 CIC 完全启动，再插入手套箱 USB 口。保持供电，等写入和重启完成再拔盘。
可从通用版 v1.1.3 至 v1.1.10（含 v1.1.5 Hotfix 1）、v1.1.8-I14T1、E70 N62_TUE2 Test1 以及 RightFocus-Test3 或 Recovery-Test1/2 直接覆盖升级。
v1.1.11 会在 U 盘根目录的 SD116.TXT 追加每次运行记录。
请从最后一段 SD116 START 看起。
  INSTALLED_REBOOTING    文件已更新，准备重启。重启后检查分屏。
  UP_TO_DATE_NO_REBOOT   本次检查文件一致，无需重启。上一段可能记录了刚完成的更新。
  NO_REBOOT_FLAG         检测到 SDATA/noreboot.off，已按设置跳过重启。
  FAIL_LAYOUT            同盘缺少匹配的 SDATA/install.sh，请重新完整解压。
  FAIL_MULTIPLE_USB      同时发现多个 SD116 安装盘，请只接一个。
  FAIL_USB_WRITE         请检查 U 盘是否可写及剩余空间。
  FAIL_MISSING_*         文件缺失或为空，请重新完整解压。
  FAIL_HELPER            校验程序复制或自检失败，已停止更新。
  其他 FAIL 或 WARN       保留 SD116.TXT、SDATA_INSTALL.log 和 DONE 排查。
没有新记录时，检查根目录、U 盘格式、可写性和手套箱 USB 口。

Install directly over standard v1.1.3 through v1.1.10 (including v1.1.5 Hotfix 1),
v1.1.8-I14T1, E70 N62_TUE2 Test1, RightFocus-Test3 or Recovery-Test1/2. Use the complete package from one ZIP.
Check the last SD116 START block in SD116.TXT. INSTALLED_REBOOTING means an update was
applied. UP_TO_DATE_NO_REBOOT means the files already matched on this pass. Check earlier
blocks after a restart. For a failure, keep SD116.TXT, SDATA_INSTALL.log and DONE if present.
If no new record appears, check the USB root, format, write access and glovebox port.

[English]
- Persistent native HmiMain PluginApp (Vehicle Information -> Sport Data).
  Unplug the USB after install to keep your glovebox USB free for CarPlay!
- Prerequisite: CIC coding must have REMOTE_HMI = aktiv (same as bmw-cic-mmi CarPlay).
- Universal across CIC firmware versions (C08..C1A):
  * Copy all three manifests. The installer selects MOST ID 17 on B0909-500-0920E Build 84,
    ID 124 on B1003-500-0947B Build 51 and normally ID 0 on other builds.
    If the build is unknown with H09232A or an existing ID 17, the installer stops
    with FAIL_B0909_BUILD. Keep the log and leave the connector unchanged.
    Build 51 uses the Sport Data main page only. Its stock clock and split pane stay in place.
    Upgrades on this build preserve hmi_profile.ini and native_try.lock.
  * Status-bar clock slot & Splitscreen auto-match hmi_profile.ini (built-in: B0909/CIC.C0D, B1009/K10234C, B1203 Build 72 & Build 105).
    Unknown firmware keeps the stock clock and split pane.
  * Oil temperature, RPM and speed show live values. Coolant status including Ready remains.
    To use another diagnostic app, set Sport Data -> Background polling -> Off and leave the page.
    On (default) leaves short gaps between background batches. With both displays off, polling stops on exit.
    Your preference survives a reboot. Tested in simulation, pending F10 535d verification.
  * Enable the factory split screen and turn on Sport Data -> Splitscreen. If Trip computer is
    already selected, the readings appear without opening the menu. To switch from another view,
    move right, press the controller and choose Splitscreen content -> Sport Data. If the item
    still reads Trip computer, select it instead. Move left to return to the main pane.
    Only the menu item changes on supported units. The overlay requires one of the four built-in
    layouts. Other builds retain the factory split screen.
  * To prepare a status-bar profile for another firmware, dump HmiMain using the
    read-only dumper USB and run tools/gen_hmi_profile.py -> place hmi_profile.ini in SDATA/.
  * The four profiles are built in. Reference files are available under profiles/hmi_profiles/ in the source repository.
- Upgrade behavior:
  * Existing customized pid_map.ini on CIC is preserved on upgrade (uninstall first to switch templates).
  * Except on the Build 51 above, SDATA/hmi_profile.ini on the USB replaces the existing profile
    after a backup attempt to SDATA_EXPORT/.
- Strictly read-only diagnostic allowlist (1A / 21 / 22 / 2C10 / 2C01|03(F2xx/F3xx) / 3E only). 0x14 & writes blocked.
- Only the selected manifest is installed in Plugins/SDP. The installer leaves CPL and AAP files untouched.
  Check SDATA_INSTALL.log for the HMI build, detection source and connector id.
  FAIL_ID17_IN_USE or FAIL_ID124_IN_USE indicates a connector conflict. FAIL_MANIFEST_ID means
  the selected file is missing or incorrect. FAIL_B1003_BUILD indicates inconsistent firmware data
  or an unconfirmed ID 124 upgrade. FAIL_B1003_LAYOUT indicates a nonstandard plugin layout.
  These checks stop installation before changing any installed plugin.
- Language toggle (简体中文 / English / 繁體中文 / Русский) built into the main page (persists to lang.cfg).

Install steps:
1. Copy copie_scr.sh and the complete SDATA directory to the root of a clean FAT32 USB drive.
2. Turn ignition ON, let CIC finish booting, plug into the GLOVEBOX USB port.
3. Keep power stable while the installer checks the firmware. Reading flash can take extra time.
   If files changed, wait for CIC to restart and USB activity to stop before unplugging. Identical files skip the reboot.
   * Built-in byte-level check skips reboot if the USB stays plugged in (no reboot loop).
   * To disable auto-reboot, place an empty file named noreboot.off inside SDATA/.
4. Open iDrive -> Vehicle Information -> Sport Data!

[简体中文]
- 直接写入 CIC 内部持久运行（装完即可拔掉 U 盘，把原车手套箱 USB 口空出来接 CarPlay）。
- 前置条件：CIC 编码需为 REMOTE_HMI = aktiv（与 bmw-cic-mmi CarPlay 相同）。
- 全系 CIC 通用（C08~C1A）：
  * 请将三份 manifest 一起复制到 U 盘。安装时自动匹配 MOST 连接器。B0909-500-0920E Build 84 用 17，
    B1003-500-0947B Build 51 用 124，其余通常用 0。
    H09232A 或已有 ID 17 且无法确认主机版本时，安装会停在 FAIL_B0909_BUILD，请保留日志。
    该 Build 51 仅启用 Sport Data 主页面，保留原车顶栏和分屏，升级时保留 hmi_profile.ini 和 native_try.lock。
  * 顶部时间旁框与右侧分屏通过 11 符号指纹动态匹配 hmi_profile.ini（内置实车已验 B0909/CIC.C0D、B1009/K10234C、B1203 Build 72 与 Build 105）。
    无法匹配固件时保留原车顶栏和分屏。
  * 油温、转速、车速只显示实时值，保留水温旁的就绪等状态提示。
    使用其他诊断应用前，把 Sport Data -> 后台数据采集切到关闭，再退出页面。
    默认开启时，后台分批采集，批次之间会短暂断开。两个显示都关闭时退出页面会停止采集。
    重启后保留设置。已完成模拟测试，F10 535d 实车待验证。
  * 保持原车分屏开启，在 Sport Data 中打开「右侧分屏」。若原来选的是「旅程电脑」，
    会直接显示五项读数，无需重选。若右侧是地图等其他内容，右推并按下旋钮，
    在「分屏显示内容」里选择 Sport Data。仍显示原名时选「旅程电脑」，再左推返回。
    仅在支持改名的车机上更改菜单项。分屏叠加支持四种内置布局，其他固件保留原车分屏。
  * 如需在其他固件适配顶栏，用只读提取盘导出 HmiMain（或 fs0.img）并运行 tools/gen_hmi_profile.py，
    将生成的 hmi_profile.ini 放入 SDATA/ 目录即可。
  * 四套配置均已内置，参考文件见源码仓库的 profiles/hmi_profiles/。
- 升级说明：
  * 升级时默认保留车机上已自定义的 pid_map.ini（如需更换模板请先用卸载盘清理）。
  * 除上述 Build 51 外，手动放入 SDATA/hmi_profile.ini 会覆盖更新车机配置，更新前尝试备份到 SDATA_EXPORT/。
- 严格只读诊断白名单（仅 1A/21/22/2C10/2C01|03(F2xx/F3xx)/3E），永久禁绝 0x14 清码与一切写/刷写服务。
- 只把选中的配置装进 Plugins/SDP，不改动 CarPlay 和 Android Auto 文件。
  在 SDATA_INSTALL.log 里查 HMI build、source 和 connector id 可确认识别结果。
  FAIL_ID17_IN_USE 或 FAIL_ID124_IN_USE 表示连接器冲突，FAIL_MANIFEST_ID 表示所选配置缺失或 ID 不符。
  FAIL_B1003_BUILD 表示版本信息冲突或无法确认原有 ID 124 适用，FAIL_B1003_LAYOUT 表示插件目录结构不兼容。
  遇到这些情况，安装器都会在改动车机插件前停止。
- 主页面内置「界面语言」按钮，支持简体中文 / English / 繁體中文 / Русский 四语一键循环切换并持久化。

安装步骤：
1. 将 copie_scr.sh 和整个 SDATA 文件夹复制到 FAT32 格式 U 盘根目录。
2. 车辆通电启动 CIC 后，插入手套箱 USB 口。
3. 识别固件期间保持供电，读取闪存时可能稍久。安装有变化时会自动重启，等重启完成、U 盘停止读写后再拔盘。内容一致会跳过重启。
   * 重启后若再次扫描，安装器会逐字节比对文件。内容一致时会跳过重启。
   * 如希望关闭自动重启，可在 SDATA/ 目录下放一个空文件 noreboot.off。
4. 在 iDrive 进入「车辆信息 -> Sport Data」即可使用！

License: MITNC-NC-1.0 (Non-Commercial, see LICENSE)
"""

README_UNINSTALL = """BMW CIC Sport Data - Force-Clean Uninstaller / 超强效一键无损卸载包
================================================================

[EN]
Force-clean uninstaller that also removes residual "Core missing: /mnt/hbdebug/sdata" menus:
1. Copy all files in this folder to the root of a FAT32 USB drive.
2. Turn ignition ON, let CIC boot, insert into the GLOVEBOX USB port (~15 seconds).
3. Clears read-only 555 permissions, prioritizes removing SDPlugin.manifest and SDPlugin.xml,
   handles EBUSY on SDPlugin.so held open by HmiMain (manifest removed so the menu disappears
   after reboot; plug the USB once more after reboot to clear any leftover .so shell), removes
   /mnt/hbdebug/sdata and SportData-only hmigen cache files, backs up logs/configs to
   SDATA_EXPORT/, writes DONE (OK), and automatically reboots CIC (skips reboot when already
   clean to prevent loops; place noreboot.off in SDATA_UNINSTALL/ to disable).
4. Never touches CarPlay (CPL), Android Auto (AAP), A4AApp, PIM, TerminalUIApp, or stock files.

[中文]
超强效一键无损卸载包（专治旧版卸载或误删硬盘后出现的「Core missing: /mnt/hbdebug/sdata」残留菜单）：
1. 将本目录下所有文件解压拷贝到 FAT32 格式 U 盘根目录。
2. 车辆通电启动 CIC 后插入手套箱 USB 口，等待约 15 秒。
3. 自动解除 555 只读权限位，优先删除 SDPlugin.manifest 与 SDPlugin.xml（重启后残留菜单立即消失）；
   若运行中的 HmiMain 正在占用 SDPlugin.so（报 EBUSY），绝不中断，会先删 manifest 并尝试重命名残留 .so，
   自动重启后再插一次同一个 U 盘即可把残留空壳彻底清净；同时清理 /mnt/hbdebug/sdata 与 hmigen 缓存。
4. 原日志与配置自动备份至 SDATA_EXPORT/、写入 DONE (OK) 后 CIC 会自动重启（已卸载干净时自动跳过重启防循环；
   可在 SDATA_UNINSTALL/ 放置空文件 noreboot.off 关闭自动重启），绝不触碰 CarPlay (CPL)、Android Auto (AAP)、
   A4AApp、PIM、TerminalUIApp 或任何原厂文件。
5. 若重启后仍有异常，请将 U 盘根目录生成的 SDATA_UNINSTALL.log 发回排查（含完整 mount/df/Plugins 诊断）。

License: MITNC-NC-1.0 (Non-Commercial, see LICENSE)
"""


def sha256_file(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def verify_xml_and_ids():
    manifest_p = ASSETS / "SDPlugin.manifest"
    xml_p = ASSETS / "SDPlugin.xml"
    manifest_raw = manifest_p.read_bytes()
    xml_raw = xml_p.read_bytes()
    if not all(b < 128 for b in manifest_raw):
        raise SystemExit("SDPlugin.manifest must contain pure ASCII bytes only")
    if not all(b < 128 for b in xml_raw):
        raise SystemExit("SDPlugin.xml must contain pure ASCII bytes only")
    m_root = ET.fromstring(manifest_raw.decode("ascii"))
    conn_id = m_root.findtext(".//pluginAppConnector/id")
    if conn_id != "0":
        raise SystemExit(f"manifest default connector id must be 0, got {conn_id!r}")
    so_path = m_root.findtext("file")
    if so_path != "/usr/Hmi/data/ro/Plugins/SDP/SDPlugin.so":
        raise SystemExit(f"manifest <file> must use 3-letter Plugins/SDP path, got {so_path!r}")
    desc_path = m_root.findtext(".//parameters/DescFile")
    if desc_path != "/usr/Hmi/data/ro/Plugins/SDP/SDPlugin.xml":
        raise SystemExit(f"manifest <DescFile> must use 3-letter Plugins/SDP path, got {desc_path!r}")
    x_root = ET.fromstring(xml_raw.decode("ascii"))
    app = x_root.find("pluginApp")
    if app is None or app.attrib.get("applicationType") != "VehicleInformation":
        raise SystemExit("SDPlugin.xml must mount under VehicleInformation")
    states = {el.attrib.get("id"): el for el in x_root.findall(".//hmiStates/hmiState")}
    if "50" not in states or "70" not in states or len(states) != 2:
        raise SystemExit(f"SDPlugin.xml must have hmiState 50 and 70, got {sorted(states.keys())!r}")
    main_labels = states["50"].findall(".//components/label")
    main_buttons = states["50"].findall(".//components/button")
    if len(main_labels) != 5 or len(main_buttons) != 4:
        raise SystemExit(f"hmiState 50 must have 5 labels and 4 buttons, got labels={len(main_labels)} buttons={len(main_buttons)}")
    if states["50"].find("./components/button[@id='68'][@action='581'][@model='598']") is None:
        raise SystemExit("Background polling must use button 68, action 581 and model 598")
    sub_labels = states["70"].findall(".//components/label")
    sub_buttons = states["70"].findall(".//components/button")
    if len(sub_labels) != 1 or len(sub_buttons) != 6:
        raise SystemExit(f"hmiState 70 must have 6 buttons and 1 label, got labels={len(sub_labels)} buttons={len(sub_buttons)}")
    req_models = {(el.attrib.get("id"), el.attrib.get("modelType")) for el in x_root.findall(".//models/raDataRequestModel")}
    if any(mt == "vehicle.speed" for _, mt in req_models):
        raise SystemExit(f"vehicle.speed must be removed in SDPlugin.xml, got {req_models!r}")
    if ("531", "vehicle.tankrange") not in req_models:
        raise SystemExit(f"missing vehicle.tankrange raDataRequestModel in SDPlugin.xml, got {req_models!r}")
    hmi_actions = {(el.attrib.get("id"), el.attrib.get("target")) for el in x_root.findall(".//actions/hmiAction")}
    for pair in (("503", "50"), ("504", "70")):
        if pair not in hmi_actions:
            raise SystemExit(f"missing hmiAction {pair} in SDPlugin.xml")
    events = {(el.attrib.get("id"), el.attrib.get("action")) for el in x_root.findall(".//events/actionEvent")}
    for pair in (("506", "503"), ("507", "504")):
        if pair not in events:
            raise SystemExit(f"missing actionEvent {pair} in SDPlugin.xml")
    seen_ids = {}
    for el in x_root.iter():
        eid = el.attrib.get("id")
        if eid is not None:
            if eid in seen_ids:
                raise SystemExit(f"Duplicate XML id={eid!r} between <{seen_ids[eid]}> and <{el.tag}>")
            seen_ids[eid] = el.tag
    ra_actions = {el.attrib.get("id") for el in x_root.findall(".//actions/raAction")}
    for req_a in ("572", "573", "574", "575", "576", "577", "578", "579", "580", "581"):
        if req_a not in ra_actions:
            raise SystemExit(f"missing raAction id {req_a} in SDPlugin.xml")
    mdl_ids = {el.attrib["id"] for el in x_root.findall(".//models/raDataModel")}
    for req_m in ("590", "591", "592", "593", "594", "595", "596", "597", "598", "560", "561", "562", "563", "564", "565", "566"):
        if req_m not in mdl_ids:
            raise SystemExit(f"missing raDataModel id {req_m} in SDPlugin.xml")
    print(f"PASS: universal XML schema, ASCII-only & global ID uniqueness ({len(seen_ids)} unique IDs) verified.")


def write_encoded_script(dst_dir: Path, plain_text: str, plain_backup: Path):
    lf = plain_text.replace("\r\n", "\n").encode("utf-8")
    plain_backup.write_bytes(lf)
    enc = transform(lf)
    if transform(enc) != lf:
        raise SystemExit(f"copie_scr.sh round-trip mismatch for {dst_dir}")
    (dst_dir / "copie_scr.sh").write_bytes(enc)


def make_zip(src_dir: Path, zip_path: Path):
    if zip_path.exists():
        zip_path.unlink()
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as z:
        for p in sorted(src_dir.rglob("*")):
            if p.is_file():
                z.write(p, p.relative_to(src_dir))


def make_compact_installer(src: Path, archive: Path):
    """Ship only the installer pair and required files, never old status or user overrides."""
    payload = ("install.sh", "SDPlugin.so", "SDPlugin.manifest", "SDPlugin_0920E.manifest",
               "SDPlugin_B1003.manifest", "SDPlugin.xml", "libsportdata_core.so",
               "sdata_helper", "pid_map.ini")
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as z:
        z.write(src / "copie_scr.sh", "copie_scr.sh")
        for name in payload:
            z.write(src / "SDATA" / name, "SDATA/" + name)
        for name in ("LICENSE", "README.txt"):
            z.write(src / name, "SDATA/" + name)


def build_packages():
    if not SHIM_SO.exists() or not CORE_SO.exists() or not HELPER_BIN.exists():
        raise SystemExit("Missing SH-4 binaries. Run `python3 tools/build.py --all` first.")
    verify_xml_and_ids()
    lic = ROOT / "LICENSE"
    if not lic.exists():
        raise SystemExit(f"Missing repository LICENSE file: {lic}")

    # Remove legacy E92-named archives if present so stale releases cannot be uploaded by mistake
    for legacy_name in ("E92-SportData-Install.zip", "E92-SportData-Uninstall.zip"):
        legacy_p = OUT / legacy_name
        if legacy_p.exists():
            legacy_p.unlink()
            print(f"INFO: removed legacy archive {legacy_p.name}")

    # 1. Universal installer USB
    usb_inst = OUT / "usb_install"
    if usb_inst.exists():
        shutil.rmtree(usb_inst)
    pay = usb_inst / "SDATA"
    pay.mkdir(parents=True, exist_ok=True)
    shutil.copy2(SHIM_SO, pay / "SDPlugin.so")
    shutil.copy2(CORE_SO, pay / "libsportdata_core.so")
    shutil.copy2(HELPER_BIN, pay / "sdata_helper")
    shutil.copy2(ASSETS / "SDPlugin.manifest", pay / "SDPlugin.manifest")
    manifest = (pay / "SDPlugin.manifest").read_bytes()
    if manifest.count(b"<id>0</id>") != 1:
        raise SystemExit("Expected exactly one default MOST connector in SDPlugin.manifest")
    (pay / "SDPlugin_0920E.manifest").write_bytes(manifest.replace(b"<id>0</id>", b"<id>17</id>"))
    (pay / "SDPlugin_B1003.manifest").write_bytes(manifest.replace(b"<id>0</id>", b"<id>124</id>"))
    shutil.copy2(ASSETS / "SDPlugin.xml", pay / "SDPlugin.xml")
    shutil.copy2(ASSETS / "pid_map.ini", pay / "pid_map.ini")
    if HMI_PROFILES_DIR.exists():
        ref_dir = usb_inst / "OPTIONAL_HMI_PROFILES"
        ref_dir.mkdir(parents=True, exist_ok=True)
        for ini in sorted(HMI_PROFILES_DIR.glob("*.ini")):
            shutil.copy2(ini, ref_dir / ini.name)
    (pay / "install.sh").write_bytes(INSTALL_SH.replace("\r\n", "\n").encode("utf-8"))
    write_encoded_script(usb_inst, INSTALL_COPIE, pay / "copie_scr_plain.ksh")
    (usb_inst / "README.txt").write_bytes(README_INSTALL.replace("\r\n", "\n").encode("utf-8"))
    shutil.copy2(lic, usb_inst / "LICENSE")

    inst_zip = OUT / "BMW-CIC-SportData-Install.zip"
    make_compact_installer(usb_inst, inst_zip)

    # 2. Clean uninstaller USB
    usb_uninst = OUT / "usb_uninstall"
    if usb_uninst.exists():
        shutil.rmtree(usb_uninst)
    upay = usb_uninst / "SDATA_UNINSTALL"
    upay.mkdir(parents=True, exist_ok=True)
    shutil.copy2(HELPER_BIN, upay / "sdata_helper")
    (upay / "uninstall.sh").write_bytes(UNINSTALL_SH.replace("\r\n", "\n").encode("utf-8"))
    write_encoded_script(usb_uninst, UNINSTALL_COPIE, upay / "copie_scr_plain.ksh")
    (usb_uninst / "README.txt").write_bytes(README_UNINSTALL.replace("\r\n", "\n").encode("utf-8"))
    shutil.copy2(lic, usb_uninst / "LICENSE")

    uninst_zip = OUT / "BMW-CIC-SportData-Uninstall.zip"
    make_zip(usb_uninst, uninst_zip)

    sums = [
        f"{sha256_file(pay / 'SDPlugin.so')}  SDATA/SDPlugin.so ({(pay / 'SDPlugin.so').stat().st_size} B)",
        f"{sha256_file(pay / 'libsportdata_core.so')}  SDATA/libsportdata_core.so ({(pay / 'libsportdata_core.so').stat().st_size} B)",
        f"{sha256_file(pay / 'sdata_helper')}  SDATA/sdata_helper ({(pay / 'sdata_helper').stat().st_size} B)",
        f"{sha256_file(usb_inst / 'copie_scr.sh')}  usb_install/copie_scr.sh",
        f"{sha256_file(inst_zip)}  BMW-CIC-SportData-Install.zip ({inst_zip.stat().st_size} B)",
        f"{sha256_file(usb_uninst / 'copie_scr.sh')}  usb_uninstall/copie_scr.sh",
        f"{sha256_file(uninst_zip)}  BMW-CIC-SportData-Uninstall.zip ({uninst_zip.stat().st_size} B)",
    ]
    (OUT / "INSTALL_SHA256SUMS.txt").write_text("\n".join(sums) + "\n")
    print("=== USB Install & Uninstall Packages Built ===")
    for s in sums:
        print(" ", s)
    nor_total = sum((pay / fn).stat().st_size for fn in ("SDPlugin.so", "SDPlugin_B1003.manifest", "SDPlugin.xml"))
    print(f"Max NOR Flash footprint (/mnt/EFS_RO/Hmi/data/ro/Plugins/SDP): {nor_total} bytes")


if __name__ == "__main__":
    build_packages()
