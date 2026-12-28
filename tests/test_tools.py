#!/usr/bin/env python3
"""Comprehensive regression tests for BMW CIC Sport Data installer/dumper/probe scripts,
offline HmiMain analyzer, SH-4 ELF verifier, WinKit packaging, and license/doc compliance.

Runs completely in isolated temporary directories without touching out/build/.
Optional real-car HmiMain / fs0.img verification can be enabled via env vars:
  SDATA_REAL_HMIMAIN=/path/to/HmiMain SDATA_REAL_FS0=/path/to/fs0.img python3 tests/test_tools.py
"""
import os
import re
import shutil
import socket
import stat
import struct
import subprocess
import sys
import tempfile
import threading
import unittest
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import build as build_mod  # noqa: E402
import encdec_sh  # noqa: E402
import gen_hmi_profile as ghp  # noqa: E402
import make_dump_hmimain_usb as dump_mod  # noqa: E402
import make_f18_diag_usb as f18_diag_mod  # noqa: E402
import make_install_usb as inst_mod  # noqa: E402
import make_probe_usb as probe_mod  # noqa: E402
import pack_win_qnx_kit as winkit_mod  # noqa: E402
import verify_sh4_elf as velf  # noqa: E402


def _extract_ps1_ksh() -> str:
    """Extract the embedded ksh script lines from pack_win_qnx_kit.PS1_SCRIPT."""
    m = re.search(r"\$plain\s*=\s*@\((.*?)\)\s*-join", winkit_mod.PS1_SCRIPT, re.S)
    if not m:
        raise AssertionError("Could not locate $plain array in PS1_SCRIPT")
    lines = []
    for raw_ln in m.group(1).splitlines():
        s = raw_ln.strip()
        if not s:
            continue
        assert s.startswith("'") and s.endswith("'"), f"Unexpected PS1 line: {s!r}"
        lines.append(s[1:-1])
    return "\n".join(lines) + "\n"


def _iter_code_tokens(script_text: str):
    """Yield (line_no, line) for non-comment lines in a shell script."""
    for idx, line in enumerate(script_text.splitlines(), 1):
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        yield idx, line


def _write_exec(path: Path, content: str):
    path.write_bytes(content.replace("\r\n", "\n").encode("utf-8"))
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def _get_host_sdata_helper(sb: Path) -> Path:
    built = ROOT / "out" / "build" / "host" / "sdata_helper"
    if built.is_file() and os.access(built, os.X_OK):
        return built
    cc = shutil.which("clang") or shutil.which("gcc")
    if not cc:
        raise AssertionError("No host C compiler available to build sdata_helper for tests")
    dst = sb / "host_sdata_helper"
    r = subprocess.run(
        [cc, "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror",
         str(ROOT / "tools" / "sdata_helper.c"), "-o", str(dst)],
        capture_output=True, text=True,
    )
    if r.returncode != 0:
        raise AssertionError(f"Failed to compile host sdata_helper:\n{r.stderr}")
    return dst


def _sandbox_install_script(raw_script: str, sb: Path) -> str:
    """Redirect absolute CIC paths in INSTALL_SH / UNINSTALL_SH into a temp sandbox."""
    s = raw_script
    # Allow our stub bin dir to take precedence by removing hardcoded PATH override
    s = re.sub(r"^PATH=.*$", "", s, count=1, flags=re.M)
    s = s.replace("/mnt/EFS_RO", str(sb / "mnt" / "EFS_RO"))
    s = s.replace("/mnt/hbdebug", str(sb / "mnt" / "hbdebug"))
    s = s.replace("/mnt/hbuser", str(sb / "mnt" / "hbuser"))
    s = s.replace("/mnt/hbdata", str(sb / "mnt" / "hbdata"))
    s = re.sub(r"(?<!<file>)/usr/Hmi/data/ro", str(sb / "usr" / "Hmi" / "data" / "ro"), s)
    s = s.replace("/usr/Hmi/data/rw", str(sb / "usr" / "Hmi" / "data" / "rw"))
    s = re.sub(r"(?<!\S)/usr/Hmi/bin/HmiMain", str(sb / "usr/Hmi/bin/HmiMain"), s)
    s = s.replace("/etc/L6Version.txt", str(sb / "etc" / "L6Version.txt"))
    s = re.sub(r"/dev/fs0\b", str(sb / "dev/fs0"), s)
    s = s.replace("/opt/bin/codingtool", str(sb / "bin" / "codingtool"))
    s = s.replace("/tmp/sdata_helper", str(sb / "tmp" / "sdata_helper"))
    s = s.replace("/tmp/sdata_need_reboot", str(sb / "tmp" / "sdata_need_reboot"))
    s = s.replace("/bin/sync", "sync")
    # Invoke our sandbox sleep stub explicitly (ksh93 has a builtin sleep that bypasses PATH)
    s = s.replace("sleep 1", f'"{sb / "bin" / "sleep"}" 1')
    return s


def _sandbox_copie_script(raw_copie: str, sb: Path) -> str:
    """Redirect absolute CIC paths in INSTALL_COPIE / UNINSTALL_COPIE into a temp sandbox."""
    ksh_bin = shutil.which("ksh") or "/bin/ksh"
    s = raw_copie
    s = re.sub(r"^PATH=.*$", "", s, count=1, flags=re.M)
    s = s.replace("/fs/usb0", str(sb / "usb"))
    s = s.replace("/fs/usb1", str(sb / "no_usb1"))
    s = s.replace("/fs/usb2", str(sb / "no_usb2"))
    s = s.replace("/bin/ksh", ksh_bin)
    s = s.replace("/bin/sync", "sync")
    s = s.replace("/tmp/sdata_helper", str(sb / "tmp" / "sdata_helper"))
    s = s.replace("/tmp/sdata_need_reboot", str(sb / "tmp" / "sdata_need_reboot"))
    s = s.replace("sleep 1", f'"{sb / "bin" / "sleep"}" 1')
    s = s.replace("sleep 3", f'"{sb / "bin" / "sleep"}" 3')
    return s


def _create_sandbox_base(sb: Path, df_output: str, mount_fail_ro_times: int = 0,
                         fail_cp_substr: str = ""):
    """Build a realistic mock QNX filesystem & stub bin directory for ksh execution."""
    (sb / "bin").mkdir(parents=True, exist_ok=True)
    (sb / "tmp").mkdir(parents=True, exist_ok=True)
    (sb / "mnt" / "EFS_RO" / "Hmi" / "data" / "ro" / "Plugins").mkdir(parents=True, exist_ok=True)
    (sb / "mnt" / "hbdebug").mkdir(parents=True, exist_ok=True)
    (sb / "usb" / "SDATA").mkdir(parents=True, exist_ok=True)
    (sb / "usb" / "SDATA_UNINSTALL").mkdir(parents=True, exist_ok=True)

    # Stub df
    _write_exec(sb / "bin" / "df", f"#!/bin/sh\ncat <<'EOF'\n{df_output}\nEOF\n")

    # Stub mount recording all invocations and optionally failing first N ro remounts
    mount_log = sb / "mount.log"
    ro_cnt = sb / "ro_fail_cnt"
    ro_cnt.write_text(str(mount_fail_ro_times), encoding="utf-8")
    _write_exec(sb / "bin" / "mount", f"""#!/bin/sh
echo "mount $*" >> "{mount_log}"
case "$*" in
  *-ur*|*"-o ro"*|*"-u -r"*)
    left=$(cat "{ro_cnt}")
    if [ "$left" -gt 0 ]; then
      echo $((left - 1)) > "{ro_cnt}"
      exit 1
    fi
    exit 0
    ;;
  *-uw*|*"-o rw"*|*"-u -w"*)
    exit 0
    ;;
esac
exit 1
""")

    _write_exec(sb / "bin" / "sync", "#!/bin/sh\nexit 0\n")
    _write_exec(sb / "bin" / "sloginfo", "#!/bin/sh\necho 'mock slog'\n")
    _write_exec(sb / "bin" / "codingtool", "#!/bin/sh\necho 'codingtool set gHMI fREMOTE_HMI vAKTIV # 0x1'\n")
    _write_exec(sb / "bin" / "sleep", f"#!/bin/sh\necho \"sleep $*\" >> \"{sb / 'sleep.log'}\"\nexit 0\n")

    if fail_cp_substr:
        real_cp = shutil.which("cp")
        _write_exec(sb / "bin" / "cp", f"""#!/bin/sh
for a in "$@"; do
  case "$a" in
    *{fail_cp_substr}*)
      exit 1
      ;;
  esac
done
exec "{real_cp}" "$@"
""")

    # Populate minimal valid installer payload on mock USB
    pay = sb / "usb" / "SDATA"
    (pay / "SDPlugin.so").write_bytes(b"\x7fELF" + b"\x00" * 64)
    (pay / "libsportdata_core.so").write_bytes(b"\x7fELF" + b"\x00" * 128)
    shutil.copy2(ROOT / "assets" / "sdata" / "SDPlugin.manifest", pay / "SDPlugin.manifest")
    (pay / "SDPlugin_0920E.manifest").write_bytes(
        (pay / "SDPlugin.manifest").read_bytes().replace(b"<id>0</id>", b"<id>17</id>"))
    (pay / "SDPlugin_B1003.manifest").write_bytes(
        (pay / "SDPlugin.manifest").read_bytes().replace(b"<id>0</id>", b"<id>124</id>"))
    shutil.copy2(ROOT / "assets" / "sdata" / "SDPlugin.xml", pay / "SDPlugin.xml")
    shutil.copy2(ROOT / "assets" / "sdata" / "pid_map.ini", pay / "pid_map.ini")
    host_helper = _get_host_sdata_helper(sb)
    for dst in (pay / "sdata_helper", sb / "usb" / "SDATA_UNINSTALL" / "sdata_helper"):
        shutil.copy2(host_helper, dst)
        dst.chmod(0o755)
    return mount_log


class TestKshScriptsAndSyntax(unittest.TestCase):
    def test_compact_installer_keeps_only_two_root_items(self):
        with tempfile.TemporaryDirectory() as td:
            src = Path(td) / "usb"
            (src / "SDATA").mkdir(parents=True)
            payload = ("install.sh", "SDPlugin.so", "SDPlugin.manifest", "SDPlugin_0920E.manifest",
                       "SDPlugin_B1003.manifest", "SDPlugin.xml", "libsportdata_core.so",
                       "sdata_helper", "pid_map.ini")
            for name in ("copie_scr.sh", "LICENSE", "README.txt", "DONE", "SD115.TXT", "SD116.TXT",
                         "SDATA/noreboot.off", "SDATA/hmi_profile.ini", "SDATA_INSTALL.log"):
                (src / name).write_text(name)
            for name in payload:
                (src / "SDATA" / name).write_text(name)
            archive = Path(td) / "compact.zip"
            inst_mod.make_compact_installer(src, archive)
            with zipfile.ZipFile(archive) as z:
                expected = {"copie_scr.sh", "SDATA/LICENSE", "SDATA/README.txt"}
                expected.update("SDATA/" + name for name in payload)
                self.assertEqual(len(z.namelist()), 12)
                self.assertEqual(set(z.namelist()), expected)
                for name in expected:
                    self.assertEqual(z.read(name), Path(name).name.encode())

    def setUp(self):
        self.all_scripts = {
            "INSTALL_COPIE": inst_mod.INSTALL_COPIE,
            "INSTALL_SH": inst_mod.INSTALL_SH,
            "UNINSTALL_COPIE": inst_mod.UNINSTALL_COPIE,
            "UNINSTALL_SH": inst_mod.UNINSTALL_SH,
            "DUMP_COPIE": dump_mod.COPIE_PLAIN,
            "DUMP_SH": dump_mod.DUMP_SH,
            "PROBE_SH": probe_mod.SCRIPT_PLAIN,
            "PS1_EMBEDDED_PROBE_SH": _extract_ps1_ksh(),
        }

    def test_lf_only_and_shell_syntax(self):
        ksh_bin = shutil.which("ksh")
        with tempfile.TemporaryDirectory() as td:
            tdp = Path(td)
            for name, text in self.all_scripts.items():
                self.assertTrue(text.startswith("#!/bin/ksh\n"), f"{name} missing #!/bin/ksh shebang")
                self.assertNotIn("\r", text, f"{name} must use LF line endings only")
                p = tdp / f"{name}.ksh"
                p.write_bytes(text.encode("utf-8"))
                r_sh = subprocess.run(["/bin/sh", "-n", str(p)], capture_output=True, text=True)
                self.assertEqual(r_sh.returncode, 0, f"sh -n failed for {name}: {r_sh.stderr}")
                if ksh_bin:
                    r_ksh = subprocess.run([ksh_bin, "-n", str(p)], capture_output=True, text=True)
                    self.assertEqual(r_ksh.returncode, 0, f"ksh -n failed for {name}: {r_ksh.stderr}")
                    if name in ("INSTALL_COPIE", "INSTALL_SH"):
                        self.assertNotIn("should be quoted", r_ksh.stderr)

    def test_forbidden_commands_and_real_car_compliance(self):
        forbidden_cmd_re = re.compile(r"(?:^|[;|&`(\s])(awk|sed|head|tee|printf|dd)(?:$|\s)")
        for name, text in self.all_scripts.items():
            # Full PATH check
            self.assertIn("/mnt/EFS_RO/usr/bin", text, f"{name} missing /mnt/EFS_RO/usr/bin in PATH")
            self.assertIn("/mnt/EFS_RO/sbin", text, f"{name} missing /mnt/EFS_RO/sbin in PATH")
            self.assertIn("/mnt/EFS_RO/usr/sbin", text, f"{name} missing /mnt/EFS_RO/usr/sbin in PATH")
            if name in ("INSTALL_SH", "UNINSTALL_SH"):
                self.assertIn("mount -uw /mnt/EFS_RO", text, f"{name} missing primary mount -uw")
                self.assertIn("mount -u -w /dev/fs0p3 /mnt/EFS_RO", text, f"{name} missing /dev/fs0p3 rw fallback")
                self.assertIn("mount -u -r /dev/fs0p3 /mnt/EFS_RO", text, f"{name} missing /dev/fs0p3 ro fallback")
                self.assertLess(text.index("mount -uw -o noatime /mnt/EFS_RO"), text.index("/dev/fs0p3"))
            else:
                self.assertNotIn("/dev/fs0p3", text, f"{name} must not hardcode /dev/fs0p3")

            for lineno, line in _iter_code_tokens(text):
                # Strip quoted echo messages so documentation strings do not false-positive
                code_only = re.sub(r'"[^"]*"', '""', line)
                code_only = re.sub(r"'[^']*'", "''", code_only)
                m = forbidden_cmd_re.search(code_only)
                self.assertIsNone(
                    m, f"{name}:{lineno} invokes forbidden non-existent car command {m.group(1) if m else ''!r}: {line}"
                )

        # INSTALL_SH specifics
        self.assertIn("df -kP /mnt/EFS_RO", inst_mod.INSTALL_SH)
        self.assertNotIn("grep -q", inst_mod.INSTALL_SH)
        self.assertNotIn("sloginfo", inst_mod.INSTALL_SH)
        self.assertIn("mount -u -o rw /mnt/EFS_RO", inst_mod.INSTALL_SH)
        self.assertIn("mount -u -o ro /mnt/EFS_RO", inst_mod.INSTALL_SH)
        self.assertIn("/opt/bin/codingtool get gHMI fREMOTE_HMI", inst_mod.INSTALL_SH)
        self.assertIn("IN_CONN", inst_mod.INSTALL_SH)
        self.assertIn("/mnt/hbuser/*/ro/Plugins/*/*.manifest", inst_mod.INSTALL_SH)

        # DUMP_SH specifics
        self.assertIn("/bin/cp /dev/fs0", dump_mod.DUMP_SH)
        self.assertIn("/bin/cat /dev/fs0", dump_mod.DUMP_SH)

        # Probe scripts unified between make_probe_usb.py and pack_win_qnx_kit.py
        self.assertEqual(probe_mod.SCRIPT_PLAIN, _extract_ps1_ksh())
        self.assertIn("for d in /fs/usb0 /fs/usb1 /fs/usb2", probe_mod.SCRIPT_PLAIN)
        self.assertIn('ChannelSocketAdapter -v "$PID_ID"', probe_mod.SCRIPT_PLAIN)
        self.assertNotIn("flush ", probe_mod.SCRIPT_PLAIN)
        self.assertIn("0x100000000", winkit_mod.PS1_SCRIPT)


@unittest.skipUnless(shutil.which("ksh"), "ksh required for live installer script simulation")
class TestLiveKshInstallerAndDumper(unittest.TestCase):
    def _run_sandboxed(self, script_text: str, sb: Path, extra_path: str = None):
        script_path = sb / "run.ksh"
        _write_exec(script_path, script_text)
        env = os.environ.copy()
        if extra_path is not None:
            env["PATH"] = f"{extra_path}:{sb / 'bin'}:/bin:/usr/bin:/sbin:/usr/sbin"
        else:
            env["PATH"] = f"{sb / 'bin'}:/bin:/usr/bin:/sbin:/usr/sbin"
        return subprocess.run([shutil.which("ksh"), str(script_path), str(sb / "usb")],
                              capture_output=True, text=True, env=env)

    def test_df_40kb_gate_headerless_and_headered(self):
        cases = [
            ("headerless_low", "/dev/fs0p2 32768 32743 25 100% /mnt/EFS_RO", False, "FAIL_LOW_NOR"),
            ("headered_low",
             "Filesystem 1024-blocks Used Available Capacity Mounted on\n/dev/fs0p2 32768 32729 39 100% /mnt/EFS_RO",
             False, "FAIL_LOW_NOR"),
            ("headerless_ok", "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO", True, "OK"),
            ("headered_ok",
             "Filesystem 1024-blocks Used Available Capacity Mounted on\n/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO",
             True, "OK"),
        ]
        for label, df_out, expect_ok, expect_done in cases:
            with self.subTest(case=label), tempfile.TemporaryDirectory() as td:
                sb = Path(td)
                mount_log = _create_sandbox_base(sb, df_out)
                r = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
                done = (sb / "usb" / "DONE").read_text(encoding="utf-8").strip()
                self.assertEqual(done, expect_done, f"{label}: stdout={r.stdout}\nstderr={r.stderr}")
                if expect_ok:
                    self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                    self.assertTrue((sb / "mnt/EFS_RO/Hmi/data/ro/Plugins/SDP/SDPlugin.so").is_file())
                    self.assertIn("REMOTE_HMI: codingtool set gHMI fREMOTE_HMI vAKTIV", r.stdout)
                else:
                    self.assertNotEqual(r.returncode, 0)
                    self.assertFalse(mount_log.exists(), f"{label}: should abort before remount_rw")

    def test_auto_connector_overlay_and_repeat(self):
        with tempfile.TemporaryDirectory() as td:
            sb = Path(td)
            mounts = _create_sandbox_base(sb, "/dev/fs0p3 32768 26830 5938 82% /mnt/EFS_RO")
            alt = sb / "mnt/hbuser/eu/ro/Plugins"
            alt.mkdir(parents=True)
            primary = sb / "mnt/EFS_RO/Hmi/data/ro/Plugins"
            hmi = sb / "usr/Hmi/bin/HmiMain"
            hmi.parent.mkdir(parents=True)
            script = _sandbox_install_script(inst_mod.INSTALL_SH, sb)
            hdd = sb / "mnt/hbdebug/sdata"
            for release, connector, changed in (
                ("", 0, True),
                ("B0909-500-0920E Build 84", 17, True),
                ("B0909-500-0920E Build 84", 17, False),
                ("B1203-490-1215A Build 105", 0, True),
                ("B0909-500-0920E Build 840", 0, False),
                ("B1203-490-1143A Build 84", 0, False),
            ):
                with self.subTest(release=release, changed=changed):
                    if release:
                        hmi.write_bytes(b"\x00" * 4093 + b"CIC_L6_Release " +
                                        release.encode() + b" - Rev:12345\x00")
                    if mounts.exists():
                        mounts.unlink()
                    r = self._run_sandboxed(script, sb)
                    self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                    self.assertIn(f"connector id={connector}", r.stdout)
                    for place in (primary, alt):
                        manifests = list((place / "SDP").glob("*.manifest"))
                        self.assertEqual(manifests, [place / "SDP/SDPlugin.manifest"])
                        self.assertEqual(ET.parse(manifests[0]).findtext(".//pluginAppConnector/id"),
                                         str(connector))
                    self.assertEqual(mounts.exists(), changed)
                    self.assertEqual((sb / "tmp/sdata_need_reboot").exists(), changed)
                    if not release:
                        (hdd / "poll_bg.cfg").write_bytes(b"0\n")
                    self.assertEqual((hdd / "poll_bg.cfg").read_bytes(), b"0\n")

    def test_auto_connector_hidden_hmi_and_version_priority(self):
        for source, expected in (("pair", 17), ("partial", 0), ("different", 0),
                                 ("fs0", 17), ("direct", 0), ("other_fs0", 0)):
            with self.subTest(source=source), tempfile.TemporaryDirectory() as td:
                sb = Path(td)
                _create_sandbox_base(sb, "/dev/fs0p3 32768 26830 5938 82% /mnt/EFS_RO")
                (sb / "etc").mkdir()
                (sb / "etc/L6Version.txt").write_bytes(b" H09451A\r\n")
                if source not in ("partial", "fs0"):
                    (sb / "mnt/hbdata").mkdir()
                    hb = b"LxH_A_H09252A_CL13681_asn|3.11.3"
                    (sb / "mnt/hbdata/.version").write_bytes(
                        hb + (b"0" if source == "different" else b"") + b"\r\n")
                older = b"CIC_L6_Release B0909-500-0920E Build 84 - Rev:29470(+LC)\0"
                newer = b"CIC_L6_1203_Release B1203-490-1143A Build 72 - Rev:66393\0"
                if source in ("fs0", "direct", "other_fs0"):
                    (sb / "dev").mkdir()
                    (sb / "dev/fs0").write_bytes(newer if source == "other_fs0" else older)
                if source == "direct":
                    hmi = sb / "mnt/EFS_RO/usr/Hmi/bin/HmiMain"
                    hmi.parent.mkdir(parents=True)
                    hmi.write_bytes(newer)
                r = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                if source == "pair":
                    self.assertIn("source=L6Version+hbdata connector id=17", r.stdout)
                mf = sb / "mnt/EFS_RO/Hmi/data/ro/Plugins/SDP/SDPlugin.manifest"
                self.assertEqual(ET.parse(mf).findtext(".//pluginAppConnector/id"), str(expected),
                                 r.stdout)

    def test_build84_unconfirmed_id17_does_not_fall_back_to_zero(self):
        for l6, existing, live in ((True, True, False), (False, True, False),
                                   (True, False, False), (True, True, True)):
            with self.subTest(l6=l6, existing=existing, live=live), tempfile.TemporaryDirectory() as td:
                sb = Path(td)
                mounts = _create_sandbox_base(sb, '/dev/fs0p3 32768 26830 5938 82% /mnt/EFS_RO')
                if l6:
                    (sb / 'etc').mkdir()
                    (sb / 'etc/L6Version.txt').write_bytes(b' H09232A\r\n')
                if live:
                    (sb / 'usr/Hmi/bin').mkdir(parents=True)
                    (sb / 'usr/Hmi/bin/HmiMain').write_bytes(b'CIC_L6_Release B0909-500-0920E Build 84\0')
                mf = sb / 'mnt/EFS_RO/Hmi/data/ro/Plugins/SDP/SDPlugin.manifest'
                core = sb / 'mnt/hbdebug/sdata/libsportdata_core.so'
                orig = (sb / 'usb/SDATA/SDPlugin_0920E.manifest').read_bytes()
                if existing:
                    mf.parent.mkdir()
                    mf.write_bytes(orig)
                    core.parent.mkdir()
                    core.write_bytes(b'old core')
                r = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
                if live:
                    self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                    self.assertIn('connector id=17', r.stdout)
                    self.assertEqual(mf.read_bytes(), orig)
                    continue
                self.assertNotEqual(r.returncode, 0, r.stdout)
                self.assertEqual((sb / 'usb/DONE').read_text().strip(), 'FAIL_B0909_BUILD')
                self.assertFalse(mounts.exists())
                self.assertFalse((sb / 'tmp/sdata_need_reboot').exists())
                self.assertEqual(mf.exists(), existing)
                self.assertEqual(core.exists(), existing)
                if existing:
                    self.assertEqual(mf.read_bytes(), orig)
                    self.assertEqual(core.read_bytes(), b'old core')

    def test_b1003_match_and_reinstall(self):
        banner = b"CIC_L6_Release B1003-500-0947B Build 51 - Rev:34870(+LC)\0"
        for source in ("direct", "flash", "pair", "fresh", "partial", "other", "near"):
            with self.subTest(source=source), tempfile.TemporaryDirectory() as td:
                sb = Path(td)
                mounts = _create_sandbox_base(sb, "/dev/fs0p3 32768 26830 5938 82% /mnt/EFS_RO")
                plug, hdd = sb / "mnt/EFS_RO/Hmi/data/ro/Plugins", sb / "mnt/hbdebug/sdata"
                stock = plug / "A4AApp/A4AApp.manifest"
                stock.parent.mkdir()
                a4a = b"<pluginAppConnector><type>MOST</type><id>124</id></pluginAppConnector>"
                stock.write_bytes(a4a)
                alt = sb / "mnt/hbuser/eu/ro/Plugins"
                alt.mkdir(parents=True)
                if source in ("pair", "partial"):
                    (sb / "etc").mkdir()
                    (sb / "etc/L6Version.txt").write_bytes(b" I09466A\r\n")
                    if source == "pair":
                        (sb / "mnt/hbdata").mkdir()
                        (sb / "mnt/hbdata/.version").write_bytes(b"LxH_A_I09471A_CL34325_asn|4.6.11\n")
                else:
                    path = sb / ("dev/fs0" if source == "flash" else "usr/Hmi/bin/HmiMain")
                    path.parent.mkdir(parents=True)
                    raw = banner.replace(b"0947B", b"0947A") if source == "other" else banner
                    if source == "near":
                        raw = banner.replace(b"51 -", b"510 -")
                    path.write_bytes(bytes(4094) + raw)
                target = plug / "SDP/SDPlugin.manifest"
                expected = 0 if source in ("partial", "other", "near") else 124
                saved = {}
                if source in ("direct", "flash", "pair"):
                    target.parent.mkdir()
                    prev = "SDPlugin_B1003.manifest" if source == "pair" else "SDPlugin.manifest"
                    shutil.copy2(sb / "usb/SDATA" / prev, target)
                    hdd.mkdir()
                    saved = {"hmi_profile.ini": b"owner profile\n", "native_try.lock": b"2\n",
                             "pid_map.ini": b"# owner map\n", "lang.cfg": b"zh\n", "poll_bg.cfg": b"0\n",
                             "shim.log": b"GUARD_TRIPPED\n", "split_bar.cfg": b"1\n", "top_bar.cfg": b"3\n"}
                    for name, data in saved.items():
                        (hdd / name).write_bytes(data)
                    (sb / "usb/SDATA/hmi_profile.ini").write_bytes(b"stale USB profile\n")
                for repeat in (False, True):
                    if mounts.exists():
                        mounts.unlink()
                    r = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
                    self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                    self.assertIn("UP_TO_DATE_NO_REBOOT" if repeat else "INSTALLED_REBOOTING", r.stdout)
                    self.assertEqual(mounts.exists(), not repeat)
                    self.assertEqual(ET.parse(target).findtext(".//pluginAppConnector/id"), str(expected))
                    self.assertEqual(stock.read_bytes(), a4a)
                    self.assertEqual((alt / "SDP").exists(), expected == 0)
                    for name, data in saved.items():
                        self.assertEqual((hdd / name).read_bytes(), data)
                        self.assertEqual((sb / "usb/SDATA_EXPORT" / name).read_bytes(), data)

    def test_b1003_exact_version_ids(self):
        banner = b"CIC_L6_Release B1003-500-0947B Build 51 - Rev:34870(+LC)\0"
        hb = b"LxH_A_I09471A_CL34325_asn|4.6.11"
        integrated = b"LxH_A_E08354A_CL4312|1.11.9"
        for l6, data, build, allowed in (
                (b" I09466A\r\n", hb + b"\r\n", banner, True),
                (b"\t I10244A \t\r\n", b" " + hb + b"\t\r\n", banner, True),
                (b"I10244A", hb, None, False),
                (b"I10244A", hb, banner.replace(b"51 ", b"510 "), False),
                (b"I10244A", None, banner, False),
                (b"I10244A", hb + b"0", banner, False),
                (b"I10244A", hb + b"\nextra", banner, False),
                (b"I10244A\nextra", hb, banner, False),
                (b"I10244A\0", hb, banner, False),
                (b"I10244A" + b" " * 110, hb, banner, False),
                (b" I09466A\r\n", integrated, banner, False),
                (b" I09466A\r\n", integrated, None, False)):
            with self.subTest(l6=l6, hb=data, build=build), tempfile.TemporaryDirectory() as td:
                sb = Path(td)
                mounts = _create_sandbox_base(sb, "/dev/fs0p3 46848 44783 2064 96% /mnt/EFS_RO")
                for path, raw in (("etc/L6Version.txt", l6), ("mnt/hbdata/.version", data), ("dev/fs0", build)):
                    if raw is not None:
                        (sb / path).parent.mkdir(parents=True, exist_ok=True)
                        (sb / path).write_bytes(raw)
                plug = sb / "mnt/EFS_RO/Hmi/data/ro/Plugins"
                hdd = sb / "mnt/hbdebug/sdata"
                hdd.mkdir()
                hmi = plug / "SDP/SDPlugin.manifest"
                hmi.parent.mkdir()
                # An installed ID 0 must not hide an unsafe fallback during this test.
                original = (sb / "usb/SDATA/SDPlugin.manifest").read_bytes()
                hmi.write_bytes(original)
                core = hdd / "libsportdata_core.so"
                core.write_bytes(b"existing core")
                (hdd / "native_try.lock").write_bytes(b"2\n")
                script = _sandbox_install_script(inst_mod.INSTALL_SH, sb)
                r = self._run_sandboxed(script, sb)
                self.assertEqual((hdd / "native_try.lock").read_bytes(), b"2\n")
                if allowed:
                    self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                    self.assertEqual(ET.parse(hmi).findtext(".//pluginAppConnector/id"), "124")
                    self.assertIn("UP_TO_DATE_NO_REBOOT", self._run_sandboxed(script, sb).stdout)
                else:
                    self.assertNotEqual(r.returncode, 0, r.stdout)
                    self.assertEqual((sb / "usb/DONE").read_text().strip(), "FAIL_B1003_BUILD")
                    self.assertFalse(mounts.exists())
                    self.assertFalse((sb / "tmp/sdata_need_reboot").exists())
                    self.assertEqual(hmi.read_bytes(), original)
                    self.assertEqual(core.read_bytes(), b"existing core")

    def test_b1003_protect_existing_install_on_mismatch_or_failed_copy(self):
        for cause, error in (("unknown", "FAIL_B1003_BUILD"), ("mixed", "FAIL_B1003_BUILD"),
                             ("conflicting", "FAIL_B1003_BUILD"), ("remap", "FAIL_B1003_LAYOUT"),
                             ("conflict", "FAIL_ID124_IN_USE"), ("wrong", "FAIL_MANIFEST_ID"),
                             ("copy", "FAIL_COPY_MANIFEST")):
            with self.subTest(cause=cause), tempfile.TemporaryDirectory() as td:
                sb = Path(td)
                mounts = _create_sandbox_base(sb, "/dev/fs0p3 32768 26830 5938 82% /mnt/EFS_RO",
                                               fail_cp_substr="SDPlugin.manifest" if cause == "copy" else "")
                stock = sb / "usb/SDATA/SDPlugin.manifest"
                selected = sb / "usb/SDATA/SDPlugin_B1003.manifest"
                target = sb / "mnt/EFS_RO/Hmi/data/ro/Plugins/SDP/SDPlugin.manifest"
                target.parent.mkdir()
                before = (stock if cause == "copy" else selected).read_bytes()
                target.write_bytes(before)
                hdd = sb / "mnt/hbdebug/sdata"
                hdd.mkdir()
                (hdd / "native_try.lock").write_bytes(b"2\n")
                if cause != "unknown":
                    (sb / "usr/Hmi/bin").mkdir(parents=True)
                    (sb / "usr/Hmi/bin/HmiMain").write_bytes(b"CIC_L6_Release B1003-500-0947B Build 51\0")
                if cause == "mixed":
                    (sb / "etc").mkdir()
                    (sb / "etc/L6Version.txt").write_bytes(b"H09451A\n")
                elif cause == "conflicting":
                    (sb / "dev").mkdir()
                    (sb / "dev/fs0").write_bytes(b"CIC_L6_Release B0909-500-0920E Build 84\0")
                elif cause == "remap":
                    (sb / "mnt/hbuser/eu/ro/Plugins/SDP").mkdir(parents=True)
                elif cause == "conflict":
                    other = sb / "mnt/hbuser/eu/ro/Plugins/A4AApp/A4AApp.manifest"
                    other.parent.mkdir(parents=True)
                    other.write_bytes(b"<pluginAppConnector><id>5</id></pluginAppConnector>"
                                      b"<pluginAppConnector><id> 00124\n</id></pluginAppConnector>")
                elif cause == "wrong":
                    shutil.copy2(stock, selected)
                r = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
                self.assertNotEqual(r.returncode, 0, r.stdout)
                self.assertEqual((sb / "usb/DONE").read_text().strip(), error, r.stdout)
                self.assertEqual(target.read_bytes(), before)
                self.assertEqual((hdd / "native_try.lock").read_bytes(), b"2\n")
                self.assertFalse((sb / "tmp/sdata_need_reboot").exists())
                if cause == "copy":
                    self.assertIn("mount -ur", mounts.read_text())
                else:
                    self.assertFalse(mounts.exists())
                    self.assertFalse((hdd / "libsportdata_core.so").exists())

    def test_auto_connector_preflight(self):
        for reason in ("conflict", "second_conflict", "missing", "wrong", "truncated"):
            with self.subTest(reason=reason), tempfile.TemporaryDirectory() as td:
                sb = Path(td)
                mounts = _create_sandbox_base(sb, "/dev/fs0p3 32768 26830 5938 82% /mnt/EFS_RO")
                hmi = sb / "usr/Hmi/bin/HmiMain"
                hmi.parent.mkdir(parents=True)
                hmi.write_bytes(b"CIC_L6_Release B0909-500-0920E Build 84\0")
                mf = sb / "usb/SDATA/SDPlugin_0920E.manifest"
                if reason.endswith("conflict"):
                    other = sb / "mnt/hbuser/us/ro/Plugins/XYZ/Other.manifest"
                    other.parent.mkdir(parents=True)
                    ids = [" 17 "] if reason == "conflict" else ["0", "\n  017\n"]
                    other.write_text("".join("<pluginAppConnector><type>MOST</type>"
                                             f"<id>{mid}</id></pluginAppConnector>" for mid in ids))
                elif reason == "missing":
                    mf.unlink()
                elif reason == "truncated":
                    mf.write_bytes(mf.read_bytes().split(b"</pluginAppConnector>")[0])
                else:
                    shutil.copy2(sb / "usb/SDATA/SDPlugin.manifest", mf)
                r = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
                self.assertNotEqual(r.returncode, 0, r.stdout)
                self.assertEqual((sb / "usb/DONE").read_text().strip(),
                                 "FAIL_ID17_IN_USE" if reason.endswith("conflict") else "FAIL_MANIFEST_ID")
                self.assertFalse(mounts.exists())
                self.assertFalse((sb / "mnt/hbdebug/sdata").exists())
                self.assertFalse((sb / "tmp/sdata_need_reboot").exists())

    def test_connector_id_state_machine_and_hbuser_scan(self):
        with tempfile.TemporaryDirectory() as td:
            sb = Path(td)
            _create_sandbox_base(sb, "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO")
            plug = sb / "mnt/EFS_RO/Hmi/data/ro/Plugins"
            # CarPlay occupies id=0 (C1A coexistence convention)
            (plug / "CPL").mkdir(parents=True)
            (plug / "CPL" / "CPPlugin.manifest").write_text(
                "<plugin><config><dependencies><pluginAppConnector><type>MOST</type><id>0</id></pluginAppConnector></dependencies></config></plugin>\n",
                encoding="utf-8",
            )
            # Legacy 5-letter Plugins/SDATA present on NOR and hbuser alt dir
            (plug / "SDATA").mkdir(parents=True)
            (plug / "SDATA" / "SDPlugin.so").write_bytes(b"old")
            alt = sb / "mnt/hbuser/eu/ro/Plugins"
            (alt / "SDATA").mkdir(parents=True)
            (alt / "SDATA" / "SDPlugin.manifest").write_text("old", encoding="utf-8")
            (alt / "ALT").mkdir(parents=True)
            (alt / "ALT" / "Alt.manifest").write_text(
                "<plugin>\n<pluginAppConnector>\n<id>5</id>\n</pluginAppConnector>\n</plugin>\n",
                encoding="utf-8",
            )

            r = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertEqual((sb / "usb/DONE").read_text(encoding="utf-8").strip(), "OK")
            self.assertIn("REMOTE_HMI: codingtool set gHMI fREMOTE_HMI vAKTIV", r.stdout)
            self.assertIn("uses connector id=0", r.stdout)
            self.assertIn("uses connector id=5", r.stdout)

            inst_mf = plug / "SDP" / "SDPlugin.manifest"
            self.assertTrue(inst_mf.is_file())
            mf_bytes = inst_mf.read_bytes()
            self.assertTrue(all(b < 128 for b in mf_bytes), "Manifest must remain pure ASCII")
            root = ET.fromstring(mf_bytes.decode("ascii"))
            self.assertEqual(root.findtext(".//pluginAppConnector/id"), "0")
            self.assertEqual(root.findtext("file"), "/usr/Hmi/data/ro/Plugins/SDP/SDPlugin.so")
            self.assertEqual(root.findtext(".//parameters/DescFile"), "/usr/Hmi/data/ro/Plugins/SDP/SDPlugin.xml")
            # Legacy 5-letter dirs migrated away after SDP install succeeded
            self.assertFalse((plug / "SDATA").exists(), "Legacy Plugins/SDATA should be removed after SDP install")
            self.assertTrue((alt / "SDP" / "SDPlugin.manifest").is_file())
            self.assertFalse((alt / "SDATA").exists(), "Legacy hbuser SDATA should be removed after SDP sync")
            # CarPlay untouched
            self.assertTrue((plug / "CPL" / "CPPlugin.manifest").is_file())

    def test_hmi_profile_overwrite_and_pid_map_preserve_without_grep(self):
        with tempfile.TemporaryDirectory() as td:
            sb = Path(td)
            _create_sandbox_base(sb, "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO")
            hdd = sb / "mnt/hbdebug/sdata"
            hdd.mkdir(parents=True)
            custom_pid = "# user custom\nWT=12,224000,19,u8,3,4,-48,-40,150,verified\n"
            (hdd / "pid_map.ini").write_text(custom_pid, encoding="utf-8")
            (hdd / "poll_bg.cfg").write_bytes(b"0\n")
            (hdd / "hmi_profile.ini").write_text("[profile:OLD]\nname=OLD\n", encoding="utf-8")
            (sb / "usb/SDATA/hmi_profile.ini").write_text("[profile:NEW]\nname=NEW\n", encoding="utf-8")

            # Build a minimal PATH directory without grep to verify pure-ksh pid_map rule check
            nogrep_bin = sb / "nogrep_bin"
            nogrep_bin.mkdir()
            for tool in ("cp", "mv", "rm", "mkdir", "chmod", "ls", "cat", "uname"):
                src = shutil.which(tool)
                if src:
                    os.symlink(src, nogrep_bin / tool)
            path_no_grep = f"{sb / 'bin'}:{nogrep_bin}"

            r = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb, extra_path=path_no_grep)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertEqual((hdd / "pid_map.ini").read_text(encoding="utf-8"), custom_pid)
            self.assertEqual((hdd / "poll_bg.cfg").read_bytes(), b"0\n")
            self.assertEqual((sb / "usb/SDATA_EXPORT/poll_bg.cfg").read_bytes(), b"0\n")
            self.assertEqual((hdd / "hmi_profile.ini").read_text(encoding="utf-8"), "[profile:NEW]\nname=NEW\n")
            self.assertEqual((sb / "usb/SDATA_EXPORT/hmi_profile.ini").read_text(encoding="utf-8"),
                             "[profile:OLD]\nname=OLD\n")

            # Now test comment-only pid_map.ini gets refreshed
            (hdd / "pid_map.ini").write_text("# comment only\n; another comment\n", encoding="utf-8")
            r2 = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb, extra_path=path_no_grep)
            self.assertEqual(r2.returncode, 0, r2.stdout + r2.stderr)
            self.assertEqual((hdd / "pid_map.ini").read_text(encoding="utf-8"),
                             (ROOT / "assets/sdata/pid_map.ini").read_text(encoding="utf-8"))

    def test_nor_partial_write_rollback_and_cpl_preserved(self):
        with tempfile.TemporaryDirectory() as td:
            sb = Path(td)
            mount_log = _create_sandbox_base(
                sb, "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO", fail_cp_substr="SDPlugin.xml.new"
            )
            plug = sb / "mnt/EFS_RO/Hmi/data/ro/Plugins"
            (plug / "CPL").mkdir(parents=True)
            (plug / "CPL" / "keep.txt").write_text("carplay", encoding="utf-8")

            r = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
            self.assertNotEqual(r.returncode, 0)
            self.assertEqual((sb / "usb/DONE").read_text(encoding="utf-8").strip(), "FAIL_COPY_XML")
            # Partial SDP directory must be cleanly rolled back
            self.assertFalse((plug / "SDP").exists(), "Partial NOR SDP dir should be rolled back")
            # CarPlay must remain intact
            self.assertEqual((plug / "CPL" / "keep.txt").read_text(encoding="utf-8"), "carplay")
            # Cleanup must have remounted RO
            mlog = mount_log.read_text(encoding="utf-8")
            self.assertIn("mount -uw", mlog)
            self.assertIn("mount -ur", mlog)

    def test_remount_ro_retry_on_first_failure_and_uninstall(self):
        with tempfile.TemporaryDirectory() as td:
            sb = Path(td)
            # Fail all 4 commands of the first remount_ro call (incl. /dev/fs0p3 fallback), then succeed on cleanup retry
            mount_log = _create_sandbox_base(sb, "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO",
                                             mount_fail_ro_times=4)
            plug = sb / "mnt/EFS_RO/Hmi/data/ro/Plugins"
            (plug / "CPL").mkdir(parents=True)
            (plug / "CPL" / "keep.txt").write_text("carplay", encoding="utf-8")
            (plug / "AAP").mkdir(parents=True)
            (plug / "AAP" / "keep.txt").write_text("androidauto", encoding="utf-8")
            (sb / "mnt/hbdebug/cpl").mkdir(parents=True)
            (sb / "mnt/hbdebug/cpl/route.lock").write_text("1", encoding="utf-8")

            r = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("remount_ro returned non-zero (cleanup will retry)", r.stdout)
            mlog = mount_log.read_text(encoding="utf-8")
            self.assertIn("/dev/fs0p3", mlog)
            # Should have retried ro mount in cleanup (>= 5 ro mount attempts total)
            ro_calls = [ln for ln in mlog.splitlines() if "-ur" in ln or "-o ro" in ln or "-u -r" in ln]
            self.assertGreaterEqual(len(ro_calls), 5, f"Expected cleanup remount_ro retry, got:\n{mlog}")
            self.assertTrue((sb / "sleep.log").exists(), "Expected sleep before cleanup remount_ro retry")

            # Also plant legacy Plugins/SDATA to verify uninstaller removes both SDP and SDATA
            (plug / "SDATA").mkdir(parents=True)
            (plug / "SDATA" / "old.txt").write_text("legacy", encoding="utf-8")
            # Now test UNINSTALL_SH with first remount_ro failing too
            mount_log.unlink()
            (sb / "ro_fail_cnt").write_text("4", encoding="utf-8")
            (sb / "mnt/hbdebug/sdata/poll_bg.cfg").write_bytes(b"1\n")
            r_un = self._run_sandboxed(_sandbox_install_script(inst_mod.UNINSTALL_SH, sb), sb)
            self.assertEqual((sb / "usb/SDATA_EXPORT/poll_bg.cfg").read_bytes(), b"1\n")
            self.assertEqual(r_un.returncode, 0, r_un.stdout + r_un.stderr)
            self.assertEqual((sb / "usb/DONE").read_text(encoding="utf-8").strip(), "OK")
            self.assertFalse((plug / "SDP").exists())
            self.assertFalse((plug / "SDATA").exists())
            self.assertFalse((sb / "mnt/hbdebug/sdata").exists())
            self.assertEqual((plug / "CPL" / "keep.txt").read_text(encoding="utf-8"), "carplay")
            self.assertEqual((plug / "AAP" / "keep.txt").read_text(encoding="utf-8"), "androidauto")
            self.assertTrue((sb / "mnt/hbdebug/cpl/route.lock").is_file())
            un_mlog = mount_log.read_text(encoding="utf-8")
            self.assertIn("/dev/fs0p3", un_mlog)
            ro_calls_un = [ln for ln in un_mlog.splitlines()
                           if "-ur" in ln or "-o ro" in ln or "-u -r" in ln]
            self.assertGreaterEqual(len(ro_calls_un), 5)

    def test_force_clean_uninstaller_555_ebusy_and_no_reboot_loop(self):
        def _unlock_tree(path: Path):
            if not path.exists():
                return
            for p in sorted(path.rglob("*"), reverse=True):
                try:
                    os.chmod(p, 0o777)
                except OSError:
                    pass
            try:
                os.chmod(path, 0o777)
            except OSError:
                pass

        def _setup_protected(plug: Path, sb: Path):
            for prot in ("CPL", "AAP", "A4AApp", "PIM", "TerminalUIApp"):
                d = plug / prot
                d.mkdir(parents=True, exist_ok=True)
                (d / f"{prot}.manifest").write_text(f"keep {prot}\n", encoding="utf-8")
            hm = sb / "usr/Hmi/data/rw/hmigen"
            hm.mkdir(parents=True, exist_ok=True)
            (hm / "OtherApp.cache").write_text("keep\n", encoding="utf-8")

        def _assert_protected(plug: Path, sb: Path):
            for prot in ("CPL", "AAP", "A4AApp", "PIM", "TerminalUIApp"):
                self.assertTrue((plug / prot / f"{prot}.manifest").is_file(), f"protected dir harmed: {prot}")
            self.assertTrue((sb / "usr/Hmi/data/rw/hmigen/OtherApp.cache").is_file())

        # Scene A: 555 read-only SDP + legacy SDATA + hbdebug/sdata + hmigen cache -> full clean & reboot
        with tempfile.TemporaryDirectory() as td:
            sb = Path(td)
            mount_log = _create_sandbox_base(sb, "/dev/fs0p3 45312 39841 5470 88% /mnt/EFS_RO")
            plug = sb / "mnt/EFS_RO/Hmi/data/ro/Plugins"
            _setup_protected(plug, sb)
            sdp = plug / "SDP"
            sdp.mkdir(parents=True)
            for fn in ("SDPlugin.manifest", "SDPlugin.xml", "SDPlugin.so"):
                fp = sdp / fn
                fp.write_text(fn, encoding="utf-8")
                os.chmod(fp, 0o555)
            os.chmod(sdp, 0o555)
            sdata_leg = plug / "SDATA"
            sdata_leg.mkdir(parents=True)
            (sdata_leg / "SDPlugin.manifest").write_text("<legacy/>", encoding="utf-8")
            os.chmod(sdata_leg / "SDPlugin.manifest", 0o555)
            os.chmod(sdata_leg, 0o555)
            hdd = sb / "mnt/hbdebug/sdata"
            hdd.mkdir(parents=True)
            (hdd / "sdata.log").write_text("hello log\n", encoding="utf-8")
            (hdd / "native_try.lock").write_text("1\n", encoding="utf-8")
            cpl_hdd = sb / "mnt/hbdebug/cpl"
            cpl_hdd.mkdir(parents=True)
            (cpl_hdd / "keep.txt").write_text("keep cpl\n", encoding="utf-8")
            hm = sb / "usr/Hmi/data/rw/hmigen"
            (hm / "SDPlugin.cache").write_text("c", encoding="utf-8")
            (hm / "SportData.bin").write_text("b", encoding="utf-8")
            try:
                r = self._run_sandboxed(_sandbox_install_script(inst_mod.UNINSTALL_SH, sb), sb)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertFalse(sdp.exists())
                self.assertFalse(sdata_leg.exists())
                self.assertFalse(hdd.exists())
                self.assertFalse((hm / "SDPlugin.cache").exists())
                self.assertFalse((hm / "SportData.bin").exists())
                self.assertTrue((sb / "usb/SDATA_EXPORT/sdata.log").is_file())
                self.assertTrue((sb / "usb/SDATA_EXPORT/native_try.lock").is_file())
                self.assertTrue((cpl_hdd / "keep.txt").is_file())
                self.assertEqual((sb / "usb/DONE").read_text(encoding="utf-8").strip(), "OK")
                self.assertTrue((sb / "tmp/sdata_need_reboot").is_file())
                self.assertIn("UNINSTALLED_REBOOTING", r.stdout)
                mlog = mount_log.read_text(encoding="utf-8")
                self.assertIn("-uw", mlog)
                self.assertIn("-ur", mlog)
                _assert_protected(plug, sb)
            finally:
                _unlock_tree(sb)

        # Scene B/C/D: Core missing + EBUSY on SDPlugin.so -> manifest/xml deleted & reboot -> 2nd plug clears .so -> 3rd plug no reboot
        with tempfile.TemporaryDirectory() as td:
            sb = Path(td)
            _create_sandbox_base(sb, "/dev/fs0p3 45312 39841 5470 88% /mnt/EFS_RO")
            plug = sb / "mnt/EFS_RO/Hmi/data/ro/Plugins"
            _setup_protected(plug, sb)
            sdp = plug / "SDP"
            sdp.mkdir(parents=True)
            for fn in ("SDPlugin.manifest", "SDPlugin.xml", "SDPlugin.so"):
                fp = sdp / fn
                fp.write_text(fn, encoding="utf-8")
                os.chmod(fp, 0o555)
            os.chmod(sdp, 0o555)
            busy_bin = sb / "busy_bin"
            busy_bin.mkdir()
            real_rm = shutil.which("rm")
            _write_exec(busy_bin / "rm", f"""#!/bin/sh
for arg in "$@"; do
  case "$arg" in
    */SDPlugin.so)
      echo "rm: $arg: Device busy" >&2
      exit 1
      ;;
  esac
done
exec "{real_rm}" "$@"
""")
            flag = sb / "tmp/sdata_need_reboot"
            try:
                rb = self._run_sandboxed(_sandbox_install_script(inst_mod.UNINSTALL_SH, sb), sb, extra_path=str(busy_bin))
                self.assertEqual(rb.returncode, 0, rb.stdout + rb.stderr)
                self.assertFalse((sdp / "SDPlugin.manifest").exists())
                self.assertFalse((sdp / "SDPlugin.xml").exists())
                self.assertIn("SDPlugin.so busy", rb.stdout)
                self.assertEqual((sb / "usb/DONE").read_text(encoding="utf-8").strip(), "OK")
                self.assertTrue(flag.is_file())
                _assert_protected(plug, sb)

                flag.unlink()
                rc = self._run_sandboxed(_sandbox_install_script(inst_mod.UNINSTALL_SH, sb), sb)
                self.assertEqual(rc.returncode, 0, rc.stdout + rc.stderr)
                self.assertFalse(sdp.exists())
                self.assertEqual((sb / "usb/DONE").read_text(encoding="utf-8").strip(), "OK")
                self.assertTrue(flag.is_file())
                _assert_protected(plug, sb)

                flag.unlink()
                rd = self._run_sandboxed(_sandbox_install_script(inst_mod.UNINSTALL_SH, sb), sb)
                self.assertEqual(rd.returncode, 0, rd.stdout + rd.stderr)
                self.assertEqual((sb / "usb/DONE").read_text(encoding="utf-8").strip(), "OK")
                self.assertFalse(flag.exists())
                self.assertIn("ALREADY_CLEAN_NO_REBOOT", rd.stdout)
                _assert_protected(plug, sb)
            finally:
                _unlock_tree(sb)

    def test_dump_sh_fs0_fallback_cp_and_cat(self):
        for fail_cp in (False, True):
            with self.subTest(fail_cp=fail_cp), tempfile.TemporaryDirectory() as td:
                sb = Path(td)
                (sb / "bin").mkdir()
                (sb / "dev").mkdir()
                (sb / "usb").mkdir()
                fake_fs0 = sb / "dev" / "fs0"
                fake_fs0.write_bytes(b"FAKE_FS0_PAYLOAD_1234567890")
                _write_exec(sb / "bin" / "sync", "#!/bin/sh\nexit 0\n")
                real_cp = shutil.which("cp")
                real_cat = shutil.which("cat")
                if fail_cp:
                    _write_exec(sb / "bin" / "cp", "#!/bin/sh\nexit 1\n")
                else:
                    os.symlink(real_cp, sb / "bin" / "cp")
                os.symlink(real_cat, sb / "bin" / "cat")

                s = dump_mod.DUMP_SH
                s = re.sub(r"^PATH=.*$", "", s, count=1, flags=re.M)
                s = s.replace("/usr/Hmi/bin/HmiMain", str(sb / "missing1"))
                s = s.replace("/mnt/EFS_RO/Hmi/bin/HmiMain", str(sb / "missing2"))
                s = s.replace("/mnt/EFS_RO/usr/Hmi/bin/HmiMain", str(sb / "missing3"))
                s = s.replace("/mnt/hbuser/Hmi/bin/HmiMain", str(sb / "missing4"))
                s = s.replace("/dev/fs0", str(fake_fs0))
                s = s.replace("/bin/cp", str(sb / "bin" / "cp"))
                s = s.replace("/bin/cat", str(sb / "bin" / "cat"))
                s = s.replace("/bin/sync", "sync")

                r = self._run_sandboxed(s, sb)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertEqual((sb / "usb/DONE").read_text(encoding="utf-8").strip(), "OK")
                dumped = sb / "usb/CIC_HMIMAIN_DUMP/fs0.img"
                self.assertEqual(dumped.read_bytes(), b"FAKE_FS0_PAYLOAD_1234567890")

    def test_sdata_helper_verify_and_host_dry_run_sysreboot(self):
        with tempfile.TemporaryDirectory() as td:
            sb = Path(td)
            helper = _get_host_sdata_helper(sb)

            r_ping = subprocess.run([str(helper), "ping"], capture_output=True, text=True)
            self.assertEqual(r_ping.returncode, 0, r_ping.stdout + r_ping.stderr)
            self.assertIn("SDATA_HELPER_OK", r_ping.stdout)

            # Identical >4096B multi-chunk files
            big_a = sb / "big_a.bin"
            big_b = sb / "big_b.bin"
            big_diff = sb / "big_diff.bin"
            big_short = sb / "big_short.bin"
            empty_a = sb / "empty_a.bin"
            empty_b = sb / "empty_b.bin"
            payload = (b"BMW_CIC_SDATA_BLOCK_" * 400) + b"TAIL"
            self.assertGreater(len(payload), 4096)
            big_a.write_bytes(payload)
            big_b.write_bytes(payload)
            big_diff.write_bytes(payload[:-1] + b"X")
            big_short.write_bytes(payload[:-1])
            empty_a.write_bytes(b"")
            empty_b.write_bytes(b"")

            self.assertEqual(subprocess.run([str(helper), "verify", str(big_a), str(big_b)]).returncode, 0)
            self.assertEqual(subprocess.run([str(helper), "verify", str(big_a), str(big_diff)]).returncode, 1)
            self.assertEqual(subprocess.run([str(helper), "verify", str(big_a), str(big_short)]).returncode, 1)
            self.assertEqual(subprocess.run([str(helper), "verify", str(empty_a), str(empty_b)]).returncode, 1)
            self.assertEqual(subprocess.run([str(helper), "verify", str(big_a), str(sb / "missing.bin")]).returncode, 1)

            r_reb = subprocess.run([str(helper), "sysreboot", "0"], capture_output=True, text=True)
            self.assertEqual(r_reb.returncode, 0, r_reb.stdout + r_reb.stderr)
            self.assertIn("HOST_DRY_RUN_SYSREBOOT", r_reb.stdout)

    def test_auto_reboot_gate_idempotent_loop_guard_and_noreboot_flag(self):
        with tempfile.TemporaryDirectory() as td:
            sb = Path(td)
            mount_log = _create_sandbox_base(sb, "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO")
            flag = sb / "tmp" / "sdata_need_reboot"
            lock_f = sb / "mnt" / "hbdebug" / "sdata" / "native_try.lock"

            # 1. Fresh install -> DONE=OK, reboot flag created
            r1 = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
            self.assertEqual(r1.returncode, 0, r1.stdout + r1.stderr)
            self.assertEqual((sb / "usb/DONE").read_text(encoding="utf-8").strip(), "OK")
            self.assertTrue(flag.is_file(), "Fresh install must set sdata_need_reboot")
            self.assertIn("INSTALLED_REBOOTING", r1.stdout)

            # 2. Immediate repeat with identical USB (simulates USB left plugged in after reboot)
            flag.unlink()
            if mount_log.exists():
                mount_log.unlink()
            lock_f.write_text("1", encoding="utf-8")
            r2 = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
            self.assertEqual(r2.returncode, 0, r2.stdout + r2.stderr)
            self.assertEqual((sb / "usb/DONE").read_text(encoding="utf-8").strip(), "OK")
            self.assertFalse(flag.exists(), "Idempotent re-run must NOT set reboot flag")
            self.assertIn("UP_TO_DATE_NO_REBOOT", r2.stdout)
            self.assertFalse(mount_log.exists(), "Identical NOR files must skip remount_rw")
            self.assertTrue(lock_f.is_file(), "No-op scan must preserve 65s native_try.lock")

            # 3. Core-only update -> skips NOR remount_rw, still triggers auto-reboot
            (sb / "usb/SDATA/libsportdata_core.so").write_bytes(b"\x7fELF" + b"\x01" * 160)
            r3 = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
            self.assertEqual(r3.returncode, 0, r3.stdout + r3.stderr)
            self.assertTrue(flag.is_file(), "Core-only update must set sdata_need_reboot")
            self.assertIn("INSTALLED_REBOOTING", r3.stdout)
            self.assertFalse(mount_log.exists(), "Core-only update must skip NOR remount_rw")
            self.assertFalse(lock_f.exists(), "Actual update must clear native_try.lock for fresh boot")

            # 4. noreboot.off disables auto-reboot even when files change
            flag.unlink()
            (sb / "usb/SDATA/noreboot.off").write_text("", encoding="utf-8")
            (sb / "usb/SDATA/libsportdata_core.so").write_bytes(b"\x7fELF" + b"\x02" * 180)
            r4 = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
            self.assertEqual(r4.returncode, 0, r4.stdout + r4.stderr)
            self.assertEqual((sb / "usb/DONE").read_text(encoding="utf-8").strip(), "OK")
            self.assertFalse(flag.exists(), "noreboot.off must suppress sdata_need_reboot")
            self.assertIn("NO_REBOOT_FLAG", r4.stdout)

            # 5. Uninstall: first removes files and triggers auto-reboot; second is no-op without reboot
            r_un1 = self._run_sandboxed(_sandbox_install_script(inst_mod.UNINSTALL_SH, sb), sb)
            self.assertEqual(r_un1.returncode, 0, r_un1.stdout + r_un1.stderr)
            self.assertTrue(flag.is_file(), "First uninstall must set sdata_need_reboot")
            self.assertIn("UNINSTALLED_REBOOTING", r_un1.stdout)
            flag.unlink()
            r_un2 = self._run_sandboxed(_sandbox_install_script(inst_mod.UNINSTALL_SH, sb), sb)
            self.assertEqual(r_un2.returncode, 0, r_un2.stdout + r_un2.stderr)
            self.assertFalse(flag.exists(), "Second empty uninstall must NOT set sdata_need_reboot")
            self.assertIn("ALREADY_CLEAN_NO_REBOOT", r_un2.stdout)

        # 6. If /mnt/EFS_RO stays RW after all retries, never auto-reboot
        with tempfile.TemporaryDirectory() as td:
            sb = Path(td)
            _create_sandbox_base(sb, "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO",
                                 mount_fail_ro_times=99)
            r_rw = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
            self.assertEqual(r_rw.returncode, 0, r_rw.stdout + r_rw.stderr)
            self.assertFalse((sb / "tmp" / "sdata_need_reboot").exists(),
                             "Must never auto-reboot when /mnt/EFS_RO is still RW")
            self.assertIn("still RW -> skipping auto-reboot", r_rw.stdout)

    def test_install_damaged_helper_stops_before_any_live_update(self):
        for issue in ("missing", "bad_ping", "bad_verify"):
            with self.subTest(issue=issue), tempfile.TemporaryDirectory() as td:
                sb = Path(td)
                mounts = _create_sandbox_base(sb, "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO")
                usb = sb / "usb"
                helper = usb / "SDATA/sdata_helper"
                helper.unlink()
                if issue == "bad_ping":
                    _write_exec(helper, "#!/bin/sh\nexit 1\n")
                if issue == "bad_verify":
                    _write_exec(helper, '#!/bin/sh\n[ "$1" = ping ]\n')
                hdd = sb / "mnt/hbdebug/sdata"
                hdd.mkdir()
                (hdd / "libsportdata_core.so").write_bytes(b"existing core")
                script = _sandbox_install_script(inst_mod.INSTALL_SH, sb)
                r = self._run_sandboxed(script, sb)
                self.assertNotEqual(r.returncode, 0)
                code = "FAIL_MISSING_sdata_helper" if issue == "missing" else "FAIL_HELPER"
                self.assertEqual((usb / "DONE").read_text().strip(), code)
                self.assertEqual((hdd / "libsportdata_core.so").read_bytes(), b"existing core")
                self.assertFalse(mounts.exists())
                self.assertFalse((sb / "tmp/sdata_need_reboot").exists())

    def test_usb_status_missing_or_mixed_payload(self):
        for error in ("missing", "mixed", "mixed_115", "bad_script", "incomplete"):
            with self.subTest(error=error), tempfile.TemporaryDirectory() as td:
                sb = Path(td)
                mounts = _create_sandbox_base(sb, "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO")
                usb = sb / "usb"
                (usb / "copie_scr.sh").write_bytes(encdec_sh.transform(inst_mod.INSTALL_COPIE.encode()))
                (usb / "DONE").write_text("OK\n")
                script = usb / "SDATA/install.sh"
                if error == "mixed":
                    script.write_text("#!/bin/ksh\n# SD113R2\nexit 0\n")
                elif error == "mixed_115":
                    script.write_text("#!/bin/ksh\n# SD115\nexit 0\n")
                elif error == "bad_script":
                    script.write_text("#!/bin/ksh\n# SD116\nexit 7\n")
                elif error == "incomplete":
                    script.write_text(_sandbox_install_script(inst_mod.INSTALL_SH, sb))
                    (usb / "SDATA/SDPlugin.xml").unlink()
                r = self._run_sandboxed(_sandbox_copie_script(inst_mod.INSTALL_COPIE, sb), sb)
                self.assertNotEqual(r.returncode, 0)
                trace = (usb / "SD116.TXT").read_text()
                expected = {"missing": "FAIL_LAYOUT", "mixed": "FAIL_LAYOUT", "mixed_115": "FAIL_LAYOUT",
                            "bad_script": "FAIL_SCRIPT_7", "incomplete": "FAIL_MISSING_SDPlugin.xml"}
                self.assertIn(expected[error], trace)
                self.assertFalse(mounts.exists())
                self.assertFalse((sb / "mnt/hbdebug/sdata").exists())
                self.assertFalse((sb / "tmp/sdata_need_reboot").exists())

    def test_usb_status_finds_current_payload_on_second_drive(self):
        with tempfile.TemporaryDirectory() as td:
            sb = Path(td)
            _create_sandbox_base(sb, "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO")
            first = sb / "usb"
            second = sb / "no_usb1"
            first.rename(second)
            (first / "SDATA").mkdir(parents=True)
            (first / "copie_scr.sh").write_bytes(b"other")
            (first / "SDATA/install.sh").write_text("#!/bin/ksh\n# old\necho wrong-drive\n")
            (second / "copie_scr.sh").write_bytes(encdec_sh.transform(inst_mod.INSTALL_COPIE.encode()))
            (second / "SDATA/install.sh").write_text(_sandbox_install_script(inst_mod.INSTALL_SH, sb))
            (second / "SDATA/noreboot.off").touch()
            r = self._run_sandboxed(_sandbox_copie_script(inst_mod.INSTALL_COPIE, sb), sb)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertFalse((first / "SDATA_INSTALL.log").exists())
            self.assertFalse((first / "SD116.TXT").exists())
            self.assertIn("NO_REBOOT_FLAG", (second / "SD116.TXT").read_text())
            self.assertEqual((second / "DONE").read_text().strip(), "OK")
            self.assertFalse((sb / "tmp/sdata_need_reboot").exists())

    def test_usb_status_retries_detection_before_install(self):
        with tempfile.TemporaryDirectory() as td:
            sb = Path(td)
            _create_sandbox_base(sb, "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO")
            usb = sb / "usb"
            (usb / "copie_scr.sh").write_bytes(encdec_sh.transform(inst_mod.INSTALL_COPIE.encode()))
            (usb / "SDATA/install.sh").write_text(_sandbox_install_script(inst_mod.INSTALL_SH, sb))
            (usb / "SDATA/noreboot.off").touch()
            (usb / "SDATA").rename(sb / "waiting")
            _write_exec(sb / "bin/sleep", f'#!/bin/sh\nmv "{sb}/waiting" "{usb}/SDATA"\n')
            r = self._run_sandboxed(_sandbox_copie_script(inst_mod.INSTALL_COPIE, sb), sb)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            trace = (usb / "SD116.TXT").read_text()
            self.assertEqual(trace.count("SD116 START"), 1)
            self.assertIn("NO_REBOOT_FLAG", trace)
            self.assertNotIn("FAIL_", trace)

    def test_usb_status_rejects_ambiguous_drives_or_unwritable_output(self):
        for error in ("duplicate", "orphan", "status", "done", "log"):
            with self.subTest(error=error), tempfile.TemporaryDirectory() as td:
                sb = Path(td)
                mounts = _create_sandbox_base(sb, "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO")
                usb = sb / "usb"
                (usb / "copie_scr.sh").write_bytes(encdec_sh.transform(inst_mod.INSTALL_COPIE.encode()))
                (usb / "SDATA/install.sh").write_text(_sandbox_install_script(inst_mod.INSTALL_SH, sb))
                if error == "duplicate":
                    shutil.copytree(usb, sb / "no_usb1")
                elif error == "orphan":
                    (sb / "no_usb1").mkdir()
                    (usb / "SDATA").rename(sb / "no_usb1/SDATA")
                else:
                    name = {"status": "SD116.TXT", "done": "DONE", "log": "SDATA_INSTALL.log"}[error]
                    (usb / name).mkdir()
                r = self._run_sandboxed(_sandbox_copie_script(inst_mod.INSTALL_COPIE, sb), sb)
                self.assertNotEqual(r.returncode, 0)
                if error != "status":
                    expected = {"duplicate": "FAIL_MULTIPLE_USB", "orphan": "FAIL_LAYOUT",
                                "done": "FAIL_USB_WRITE", "log": "FAIL_USB_WRITE"}
                    self.assertIn(expected[error], (usb / "SD116.TXT").read_text())
                self.assertFalse(mounts.exists())
                self.assertFalse((sb / "mnt/hbdebug/sdata").exists())
                self.assertFalse((sb / "tmp/sdata_need_reboot").exists())

    def test_copie_wrapper_triggers_helper_reboot_only_when_flagged(self):
        with tempfile.TemporaryDirectory() as td:
            sb = Path(td)
            _create_sandbox_base(sb, "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO")
            real_helper = _get_host_sdata_helper(sb)
            reboot_log = sb / "reboot_called.log"
            # Wrapper forwards ping/verify to real host helper, logs sysreboot without rebooting
            _write_exec(sb / "usb" / "SDATA" / "sdata_helper", f"""#!/bin/sh
if [ "$1" = "sysreboot" ]; then
  echo "$*" >> "{reboot_log}"
  exit 0
fi
exec "{real_helper}" "$@"
""")
            _write_exec(sb / "usb" / "SDATA" / "install.sh",
                        _sandbox_install_script(inst_mod.INSTALL_SH, sb))
            (sb / "usb/copie_scr.sh").write_bytes(encdec_sh.transform(inst_mod.INSTALL_COPIE.encode()))
            copie_text = _sandbox_copie_script(inst_mod.INSTALL_COPIE, sb)

            # A reused USB may still carry the v1.1.5 status and completion marker.
            prior_trace = sb / "usb/SD115.TXT"
            prior_trace.write_text("SD115 START attempt=1\nUP_TO_DATE_NO_REBOOT\n")
            (sb / "usb/DONE").write_text("OK\n")
            (sb / "usb/SDATA_INSTALL.log").write_text("SD115\n")
            # First run: installs & calls sysreboot 3 exactly once, consumes flag
            r1 = self._run_sandboxed(copie_text, sb)
            self.assertEqual(r1.returncode, 0, r1.stdout + r1.stderr)
            inst_log1 = (sb / "usb" / "SDATA_INSTALL.log").read_text(encoding="utf-8")
            self.assertTrue(inst_log1.startswith("SD116\n"))
            self.assertIn("v1.1.11 USB Installer SD116", inst_log1)
            self.assertIn("INSTALLED_REBOOTING", inst_log1)
            trace = sb / "usb/SD116.TXT"
            self.assertIn("SD116 START", trace.read_text())
            self.assertIn("INSTALLED_REBOOTING", trace.read_text())
            self.assertTrue(reboot_log.is_file(), "INSTALL_COPIE should invoke sdata_helper sysreboot 3")
            self.assertEqual(reboot_log.read_text(encoding="utf-8").splitlines(), ["sysreboot 3"])
            self.assertFalse((sb / "tmp" / "sdata_need_reboot").exists())

            # Second run with same USB: UP_TO_DATE_NO_REBOOT, no second reboot
            r2 = self._run_sandboxed(copie_text, sb)
            self.assertEqual(r2.returncode, 0, r2.stdout + r2.stderr)
            inst_log2 = (sb / "usb" / "SDATA_INSTALL.log").read_text(encoding="utf-8")
            self.assertIn("UP_TO_DATE_NO_REBOOT", inst_log2)
            self.assertEqual(trace.read_text().count("SD116 START"), 2)
            self.assertEqual(prior_trace.read_text(), "SD115 START attempt=1\nUP_TO_DATE_NO_REBOOT\n")
            self.assertIn("UP_TO_DATE_NO_REBOOT", trace.read_text())
            self.assertIn("INSTALLED_REBOOTING", trace.read_text())
            self.assertEqual(reboot_log.read_text(encoding="utf-8").splitlines(), ["sysreboot 3"])


class TestGenHmiProfileAndVerifyElf(unittest.TestCase):
    def _make_fake_elf_obj(self, text_va: int, text_bytes: bytes):
        elf = object.__new__(ghp.HmiElf)
        elf.text_va = text_va
        elf.text_off = 0
        elf.text_sz = len(text_bytes)
        elf.text = text_bytes
        elf.data = text_bytes
        elf.loads = [(text_va, 0, len(text_bytes), len(text_bytes), 5)]
        return elf

    def test_find_func_start_rejects_literal_pool_fffb_false_push(self):
        # Layout matching real-car B0909 0x08a6f130:
        # +0x00: 503c fffb  (previous literal pool 0xfffb503c -> high halfword 0xfffb!)
        # +0x04: 2fc6 2fe6 4f22 6ef3 0009 4f26 6ef6 000b 6cf6 0009
        words = [
            0x503c, 0xfffb,
            0x2fc6, 0x2fe6, 0x4f22, 0x6ef3, 0x0009,
            0x4f26, 0x6ef6, 0x000b, 0x6cf6, 0x0009,
        ]
        raw = struct.pack(f"<{len(words)}H", *words)
        elf = self._make_fake_elf_obj(0x08a6f130, raw)
        got = elf.find_func_start(0x08a6f13a)
        self.assertEqual(got, 0x08a6f134, "Must not step back into literal pool 0xfffb")

    def test_find_func_start_accepts_symmetric_fpr_push(self):
        # Genuine function pushing r12, r14, fr12 (ffcb) with matching fcf9 pop
        words = [
            0x0009, 0x0009,
            0x2fc6, 0x2fe6, 0xffcb, 0x4f22, 0x6ef3, 0x0009,
            0x4f26, 0xfcf9, 0x6ef6, 0x000b, 0x6cf6, 0x0009,
        ]
        raw = struct.pack(f"<{len(words)}H", *words)
        elf = self._make_fake_elf_obj(0x08100000, raw)
        got = elf.find_func_start(0x0810000c)
        self.assertEqual(got, 0x08100004)

    def test_extract_calls_clobber_invalidation_and_early_rts(self):
        # Construct function at 0x08200000:
        # +0x00: 4f22 (sts.l pr, @-r15)
        # +0x02: d108 (mov.l @(pc_aligned+4+32)=0x08200024, r1 -> rel=+0x30)
        # +0x04: e100 (mov #0, r1 -> CLOBBERS r1! Subsequent bsrf r1 must NOT use stale literal)
        # +0x06: 0103 (bsrf r1 -> must be ignored because r1 was clobbered)
        # +0x08: 0009 (nop)
        # +0x0a: 8903 (bt +6 -> jumps to 0x0820000a+4+6 = 0x08200014, past early rts!)
        # +0x0c: 4f26 (lds.l @r15+, pr)
        # +0x0e: 000b (early rts)
        # +0x10: 0009 (nop)
        # +0x12: 0009 (nop)
        # +0x14: b008 (bsr +16 -> tgt = 0x08200014+4+16 = 0x08200028, MUST be found!)
        # +0x16: 0009 (nop)
        # +0x18: 4f26 (lds.l @r15+, pr)
        # +0x1a: 000b (final rts)
        # +0x1c: 0009 (nop)
        # +0x1e: 0009 (nop)
        # +0x20: 0009 0009
        # +0x24: rel=0x00000030 (pool)
        # +0x28: target func (0x000b 0x0009)
        words = [
            0x4f22, 0xd108, 0xe100, 0x0103,
            0x0009, 0x8903, 0x4f26, 0x000b,
            0x0009, 0x0009, 0xb008, 0x0009,
            0x4f26, 0x000b, 0x0009, 0x0009,
            0x0009, 0x0009,
        ]
        raw = struct.pack(f"<{len(words)}H", *words) + struct.pack("<i", 0x30) + struct.pack("<2H", 0x000b, 0x0009) + b"\x00" * 64
        elf = self._make_fake_elf_obj(0x08200000, raw)
        calls = elf.extract_calls(0x08200000, 128)
        self.assertEqual(calls, [(0x08200014, 0x08200028, "bsr")])

    def test_corrupt_elf_fails_cleanly_without_typeerror(self):
        # ELF32-LE EM_SH with a single non-executable PT_LOAD (pflags=4, PF_R only) + PT_DYNAMIC
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "bad.elf"
            ehdr = bytearray(52)
            ehdr[0:4] = b"\x7fELF"
            ehdr[4] = 1
            ehdr[5] = 1
            struct.pack_into("<HHIIIIIHHHHHH", ehdr, 16, 2, 42, 1, 0x08040000, 52, 0, 0, 52, 32, 2, 0, 0, 0)
            ph0 = struct.pack("<8I", 1, 0, 0x08040000, 0x08040000, 128, 128, 4, 0x1000)  # PF_R only (no PF_X!)
            ph1 = struct.pack("<8I", 2, 116, 0x08040074, 0x08040074, 16, 16, 6, 4)
            p.write_bytes(bytes(ehdr) + ph0 + ph1 + b"\x00" * 32)
            with self.assertRaises(SystemExit) as cm:
                ghp.HmiElf(p)
            self.assertIn("PF_X", str(cm.exception))

    def test_optional_real_car_b0909_verification(self):
        for env_key in ("SDATA_REAL_HMIMAIN", "SDATA_REAL_FS0"):
            val = os.environ.get(env_key)
            if not val:
                continue
            p = Path(val)
            self.assertTrue(p.exists(), f"{env_key} does not exist: {p}")
            with tempfile.TemporaryDirectory() as td:
                build = subprocess.run([_get_host_sdata_helper(Path(td)), "hmi-build", p],
                                       capture_output=True, text=True, check=True)
                self.assertEqual(build.stdout.strip(), "B0909-500-0920E-Build84")
                out_ini = Path(td) / "out.ini"
                r = subprocess.run(
                    [sys.executable, str(ROOT / "tools/gen_hmi_profile.py"),
                     str(p), "--verify-b0909", "-o", str(out_ini)],
                    capture_output=True, text=True,
                )
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertIn("PASS: 100% exact/isomorphic match on all 26 B0909", r.stdout)

    def test_verify_sh4_elf_profiles_and_negative_checks(self):
        self.assertIn("pthread_join", velf.PROFILES["sd_shim"]["imports"])
        self.assertEqual(velf.PROFILES["sd_shim"]["soname"], "SDPlugin.so")
        self.assertEqual(velf.PROFILES["sd_core"]["soname"], "libsportdata_core.so")
        self.assertEqual(velf.PROFILES["cfw"]["soname"], "libsportdata.so")
        self.assertIn("htons", build_mod.SH4_STUBS["libc.so.2"])
        self.assertNotIn("htons", build_mod.SH4_STUBS["libsocket.so.2"])
        self.assertEqual(velf.PROFILES["helper"]["needed"], {"libc.so.2"})
        self.assertTrue(velf.PROFILES["helper"]["exec"])
        self.assertIn("sysmgr_reboot", velf.PROFILES["helper"]["imports"])
        self.assertIn("sync", velf.PROFILES["helper"]["imports"])
        for other in ("cfw", "exec", "sd_shim", "sd_core"):
            self.assertNotIn("sysmgr_reboot", velf.PROFILES[other]["imports"])
            self.assertNotIn("sync", velf.PROFILES[other]["imports"])

        sample_helper = ROOT / "out/build/sh4_exec/sdata_helper"
        if sample_helper.exists():
            rh_ok = subprocess.run([sys.executable, str(ROOT / "tools/verify_sh4_elf.py"),
                                    "--profile", "helper", str(sample_helper)], capture_output=True, text=True)
            self.assertEqual(rh_ok.returncode, 0, rh_ok.stdout + rh_ok.stderr)
            rh_bad = subprocess.run([sys.executable, str(ROOT / "tools/verify_sh4_elf.py"),
                                     "--profile", "sd_shim", str(sample_helper)], capture_output=True, text=True)
            self.assertNotEqual(rh_bad.returncode, 0)

        # Negative test: mutate copies of existing SH-4 SDPlugin.so if present
        sample_so = ROOT / "out/build/sh4_sd_shim/SDPlugin.so"
        if sample_so.exists():
            orig = bytearray(sample_so.read_bytes())
            e_phoff = struct.unpack_from("<I", orig, 28)[0]
            e_phentsize, e_phnum = struct.unpack_from("<HH", orig, 42)
            with tempfile.TemporaryDirectory() as td:
                # 1. Flip PT_GNU_STACK to executable (PF_X=1)
                bad_stack = bytearray(orig)
                flipped = False
                for i in range(e_phnum):
                    off = e_phoff + i * e_phentsize
                    pt = struct.unpack_from("<I", bad_stack, off)[0]
                    if pt == 0x6474e551:
                        flags = struct.unpack_from("<I", bad_stack, off + 24)[0]
                        struct.pack_into("<I", bad_stack, off + 24, flags | 1)
                        flipped = True
                self.assertTrue(flipped, "Sample SO should have PT_GNU_STACK")
                p1 = Path(td) / "bad_stack.so"
                p1.write_bytes(bad_stack)
                r1 = subprocess.run([sys.executable, str(ROOT / "tools/verify_sh4_elf.py"),
                                     "--profile", "sd_shim", str(p1)], capture_output=True, text=True)
                self.assertNotEqual(r1.returncode, 0)
                self.assertIn("PT_GNU_STACK is executable", r1.stdout)

                # 2. Check wrong profile SONAME rejection
                r2 = subprocess.run([sys.executable, str(ROOT / "tools/verify_sh4_elf.py"),
                                     "--profile", "sd_core", str(sample_so)], capture_output=True, text=True)
                self.assertNotEqual(r2.returncode, 0)
                self.assertIn("DT_SONAME", r2.stdout)


class TestPackagingAndCompliance(unittest.TestCase):
    def test_xml_schema_and_packaging_with_license_and_legacy_cleanup(self):
        inst_mod.verify_xml_and_ids()
        with tempfile.TemporaryDirectory() as td:
            tdp = Path(td)
            # Create fake SH-4 binaries & stale legacy archives in isolated OUT
            fake_shim = tdp / "SDPlugin.so"
            fake_core = tdp / "libsportdata_core.so"
            fake_helper = tdp / "sdata_helper"
            fake_shim.write_bytes(b"\x7fELF" + b"\x00" * 64)
            fake_core.write_bytes(b"\x7fELF" + b"\x00" * 128)
            fake_helper.write_bytes(b"\x7fELF" + b"\x00" * 96)
            legacy1 = tdp / "E92-SportData-Install.zip"
            legacy2 = tdp / "E92-SportData-Uninstall.zip"
            legacy1.write_bytes(b"stale")
            legacy2.write_bytes(b"stale")

            orig_out, orig_shim, orig_core, orig_helper = (
                inst_mod.OUT, inst_mod.SHIM_SO, inst_mod.CORE_SO, inst_mod.HELPER_BIN
            )
            orig_dump_out = dump_mod.OUT
            try:
                inst_mod.OUT = tdp
                inst_mod.SHIM_SO = fake_shim
                inst_mod.CORE_SO = fake_core
                inst_mod.HELPER_BIN = fake_helper
                dump_mod.OUT = tdp

                inst_mod.build_packages()
                dump_mod.build_dump_usb()
            finally:
                inst_mod.OUT, inst_mod.SHIM_SO, inst_mod.CORE_SO, inst_mod.HELPER_BIN = (
                    orig_out, orig_shim, orig_core, orig_helper
                )
                dump_mod.OUT = orig_dump_out

            self.assertFalse(legacy1.exists(), "Legacy E92-SportData-Install.zip must be cleaned")
            self.assertFalse(legacy2.exists(), "Legacy E92-SportData-Uninstall.zip must be cleaned")

            for zname in ("BMW-CIC-SportData-Install.zip", "BMW-CIC-SportData-Uninstall.zip",
                          "BMW-CIC-Dump-HmiMain-USB.zip"):
                zp = tdp / zname
                self.assertTrue(zp.is_file(), f"Missing {zname}")
                with zipfile.ZipFile(zp) as zf:
                    names = set(zf.namelist())
                    prefix = "SDATA/" if zname == "BMW-CIC-SportData-Install.zip" else ""
                    self.assertEqual(zf.read(prefix + "LICENSE"), (ROOT / "LICENSE").read_bytes())
                    self.assertIn(prefix + "README.txt", names, f"{zname} missing README.txt")
                    self.assertIn("copie_scr.sh", names, f"{zname} missing copie_scr.sh")
                    if zname == "BMW-CIC-SportData-Install.zip":
                        self.assertEqual({name.split("/")[0] for name in names}, {"copie_scr.sh", "SDATA"})
                        self.assertEqual(len(names), len(zf.namelist()))
                        self.assertEqual(zf.read("SDATA/install.sh"), inst_mod.INSTALL_SH.encode())
                        self.assertEqual(encdec_sh.transform(zf.read("copie_scr.sh")), inst_mod.INSTALL_COPIE.encode())
                        for item in ("SDATA/README.txt", "SDATA/install.sh"):
                            self.assertIn(b"v1.1.11", zf.read(item))
                        guide = zf.read("SDATA/README.txt").decode()
                        self.assertIn("S65 / MSS60", guide)
                        self.assertIn("v1.1.8-I14T1", guide)
                        self.assertIn("右侧标题保留原车「旅程电脑」", guide)
                        self.assertIn("简体中文 / English / 繁體中文 / Русский", guide)
                        self.assertIn("Splitscreen content -> Sport Data", guide)
                        self.assertIn("The heading stays Trip computer", guide)
                        self.assertNotIn("The stock title and menu entry both stay", guide)
                        self.assertNotIn("标题和菜单名称均保留", guide)
                        for script in (inst_mod.INSTALL_COPIE, inst_mod.INSTALL_SH, inst_mod.README_INSTALL):
                            self.assertIn("SD116.TXT", script)
                            self.assertNotIn("SD113R2", script)
                            self.assertNotIn("SD114", script)
                            self.assertNotIn("SD115", script)
                        self.assertIn("SDATA/sdata_helper", names)
                        default = zf.read("SDATA/SDPlugin.manifest")
                        self.assertEqual(default.count(b"<id>0</id>"), 1)
                        self.assertEqual(zf.read("SDATA/SDPlugin_0920E.manifest"),
                                         default.replace(b"<id>0</id>", b"<id>17</id>"))
                        self.assertEqual(zf.read("SDATA/SDPlugin_B1003.manifest"),
                                         default.replace(b"<id>0</id>", b"<id>124</id>"))
                    elif zname == "BMW-CIC-SportData-Uninstall.zip":
                        self.assertIn("SDATA_UNINSTALL/sdata_helper", names)
                    readme = zf.read(prefix + "README.txt").decode("utf-8")
                    self.assertIn("MITNC-NC-1.0", readme)
                    enc = zf.read("copie_scr.sh")
                    dec = encdec_sh.transform(enc)
                    self.assertTrue(dec.startswith(b"#!/bin/ksh\n"))
                    self.assertEqual(encdec_sh.transform(dec), enc)

    def test_winkit_contents_and_c99_compile_check(self):
        cc = shutil.which("clang") or shutil.which("gcc")
        with tempfile.TemporaryDirectory() as td:
            tdp = Path(td)
            zp = winkit_mod.build_zip(tdp / "winkit.zip")
            extract_dir = tdp / "extracted"
            with zipfile.ZipFile(zp) as zf:
                names = set(zf.namelist())
                for req in (
                    "LICENSE",
                    "README_WIN_QNX630.txt",
                    "include/sdata/hmi_native_b0909.h",
                    "src/plat/plat_qnx_sh4.c",
                    "tools/build_qnx630_win.cmd",
                    "tools/make_probe_usb.ps1",
                    "tools/verify_sh4_elf.py",
                ):
                    self.assertIn(req, names, f"WinKit missing {req}")
                readme = zf.read("README_WIN_QNX630.txt").decode("utf-8")
                self.assertIn("moip_p3.log", readme)
                self.assertIn("csa_p3.log", readme)
                self.assertNotIn("moip_discovery.log", readme)
                self.assertIn("MITNC-NC-1.0", readme)
                cmd = zf.read("tools/build_qnx630_win.cmd").decode("utf-8")
                self.assertIn("plat_qnx_sh4.c", cmd)
                self.assertIn("-std=c99", cmd)
                zf.extractall(extract_dir)

            if cc:
                # Compile every C source listed in build_qnx630_win.cmd to verify zero missing headers / warnings
                srcs = [
                    "src/core/math_u32.c",
                    "src/core/moip_ro.c",
                    "src/core/telemetry.c",
                    "src/core/statusbar_b0909.c",
                    "src/core/ui_model.c",
                    "src/plat/plat_qnx_sh4.c",
                    "tools/moip_probe.c",
                ]
                obj_dir = tdp / "objs"
                obj_dir.mkdir()
                for rel in srcs:
                    out_o = obj_dir / (Path(rel).stem + ".o")
                    r = subprocess.run(
                        [cc, "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin",
                         "-DSDATA_NO_THREADS", "-I" + str(extract_dir / "include"),
                         "-c", str(extract_dir / rel), "-o", str(out_o)],
                        capture_output=True, text=True,
                    )
                    self.assertEqual(r.returncode, 0, f"WinKit compile failed on {rel}:\n{r.stderr}")

    def test_docs_and_license_compliance(self):
        lic = (ROOT / "LICENSE").read_text(encoding="utf-8")
        self.assertIn("MITNC-NC-1.0", lic)
        self.assertIn("Anthropic, PBC", lic)
        self.assertIn("NON-COMMERCIAL RESTRICTION", lic)
        self.assertIn("30 days of written notice", lic.split("3. NON-COMMERCIAL RESTRICTION.")[1])
        self.assertIn("demonstrations, tutorials, or review", lic)

        readme = (ROOT / "README.md").read_text(encoding="utf-8")
        self.assertIn("Free, source-available (non-commercial, excluding Anthropic / Claude)", readme)
        self.assertNotIn("Free, open-source", readme)
        self.assertNotIn("snapshot.txt", readme)
        self.assertIn("universal_autoprobe.ini", readme)
        self.assertIn("mininc", readme)
        self.assertIn("60–120 seconds", readme)

        readme_zh = (ROOT / "README_ZH.md").read_text(encoding="utf-8")
        self.assertIn("免费、源代码公开（非商业用途，Anthropic / Claude 除外）", readme_zh)
        self.assertNotIn("免费开源", readme_zh)
        self.assertNotIn("社区开源分享", readme_zh)
        self.assertIn("universal_autoprobe.ini", readme_zh)
        self.assertIn("mininc", readme_zh)
        self.assertIn("60~120 秒", readme_zh)

        contrib = (ROOT / "CONTRIBUTING.md").read_text(encoding="utf-8")
        self.assertIn("free, source-available (non-commercial)", contrib)
        self.assertNotIn("free and open-source", contrib)
        self.assertIn("2C01|03(F2xx/F3xx)", contrib)
        self.assertIn("fs0.img", contrib)

        guide = (ROOT / "docs/B0909_REAL_CAR_GUIDE.md").read_text(encoding="utf-8")
        head = "\n".join(guide.splitlines()[:10])
        self.assertIn("历史 CFW 兼容参考", head)
        self.assertIn("RHMI", head)

        self.assertFalse((ROOT / "out/E92-SportData-Install.zip").exists())
        self.assertFalse((ROOT / "out/E92-SportData-Uninstall.zip").exists())

    def test_win_remote_hmi_helper_sources_and_csharp5_compat(self):
        helper_dir = ROOT / "tools" / "win_remote_hmi_helper"
        required = [
            "Program.cs",
            "TracePatcher.cs",
            "EnvManager.cs",
            "NcsAutomator.cs",
            "MainForm.cs",
            "SelfTests.cs",
            "build_win.bat",
            "README.md",
        ]
        for name in required:
            p = helper_dir / name
            self.assertTrue(p.is_file(), f"Missing helper file: {p}")

        # Forbidden C# 6+ syntax tokens for .NET Framework 4.x csc.exe (C# 5.0)
        cs_files = [helper_dir / n for n in required if n.endswith(".cs")]
        # Check generically for local paths, private LAN IPs, and personal emails without hardcoding secrets
        privacy_patterns = [
            r"/[U]sers/[A-Za-z0-9._-]+",
            r"C:\\[U]sers\\[A-Za-z0-9._-]+",
            r"\b192\.168\.\d{1,3}\.\d{1,3}\b",
            r"\b[A-Za-z0-9._%+-]+@gmail\.com\b",
        ]
        for p in cs_files:
            text = p.read_text(encoding="utf-8")
            self.assertNotIn("nameof(", text, f"Forbidden C# 6 nameof() in {p.name}")
            self.assertNotIn("?.", text, f"Forbidden C# 6 null-conditional '?.' in {p.name}")
            self.assertNotIn("?[", text, f"Forbidden C# 6 null-conditional '?[' in {p.name}")
            self.assertNotRegex(text, r"\bout\s+var\b",
                                f"Forbidden C# 7 inline 'out var' in {p.name}")
            for line in text.splitlines():
                stripped = line.strip()
                # Check for C# 6 interpolated string prefix $"... (ignoring regex end-of-line anchors like ^COM(\d+)$")
                if "Regex." not in line and not stripped.startswith("//"):
                    self.assertNotRegex(line, r'(^|[\s(=,\[+:\?])\$"',
                                        f"Forbidden C# 6 string interpolation in {p.name}: {stripped}")
                # Skip C# method declarations; check call sites for C# 7 inline 'out <type> <name>'
                if re.match(r"^(public|private|internal|protected)\b", stripped):
                    continue
                self.assertNotRegex(line, r"\bout\s+(int|string|bool|uint)\s+[A-Za-z_]",
                                    f"Forbidden C# 7 inline out type in {p.name}: {stripped}")
            self.assertNotRegex(text, r"\)\s*=>\s*",
                                f"Avoid expression-bodied / lambda '=>' syntax for strict C# 5.0 check in {p.name}")
            for pat in privacy_patterns:
                self.assertNotRegex(text, pat, f"Privacy pattern {pat!r} matched in {p.name}")

        for name in ("build_win.bat", "README.md"):
            text = (helper_dir / name).read_text(encoding="utf-8")
            for pat in privacy_patterns:
                self.assertNotRegex(text, pat, f"Privacy pattern {pat!r} matched in {name}")

    def test_b1203_hmi_profile_present_and_clean(self):
        prof = ROOT / "profiles" / "hmi_profiles" / "B1203-490-1143A-Build72.ini"
        self.assertTrue(prof.is_file(), f"Missing B1203 profile: {prof}")
        text = prof.read_text(encoding="utf-8")
        for tok in (
            "[profile:B1203-490-1143A-Build72]",
            "arch=b1203",
            "ztv_statusbar_ctrl=0x091f5844",
            "ztv_comm_adapter=0x09248db4",
            "fn_hmistr_assign_utf16=0x08200cb4",
            "fn_bar_normal_upd_time=0x08a64a34",
            "fn_bar_map_upd_time=0x08a687cc",
            "fn_bar_trigger_upd=0x08ad070c",
            "off_bar_timedata=0x278",
            "off_map_ampm_cache=0x14f0",
        ):
            self.assertIn(tok, text)
        for pat in (
            r"/[U]sers/[A-Za-z0-9._-]+",
            r"C:\\[U]sers\\[A-Za-z0-9._-]+",
            r"\b[A-Za-z0-9._%+-]+@gmail\.com\b",
        ):
            self.assertNotRegex(text, pat)

        real_fs0 = os.environ.get("SDATA_REAL_C1A_FS0")
        if real_fs0 and Path(real_fs0).is_file():
            with tempfile.TemporaryDirectory() as td:
                out_ini = Path(td) / "b1203.ini"
                r = subprocess.run(
                    [sys.executable, str(ROOT / "tools" / "gen_hmi_profile.py"),
                     real_fs0, "-o", str(out_ini), "--verify-b1203"],
                    capture_output=True, text=True,
                )
                self.assertEqual(r.returncode, 0, f"--verify-b1203 failed:\n{r.stdout}\n{r.stderr}")
                self.assertIn("PASS: 100%", r.stdout)


class TestHsFzAndF18Diag(unittest.TestCase):
    @staticmethod
    def _build_hsfz(ctrl: int, payload: bytes) -> bytes:
        return struct.pack(">IH", len(payload), ctrl) + payload

    def _start_mock_hsfz(self, allow_tester: int = 0xF4):
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind(("127.0.0.1", 0))
        srv.listen(4)
        port = srv.getsockname()[1]
        stop_ev = threading.Event()
        alive_replies = []
        seen_reqs = []

        def recv_exact(conn, n):
            buf = b""
            while len(buf) < n:
                chunk = conn.recv(n - len(buf))
                if not chunk:
                    return None
                buf += chunk
            return buf

        def serve():
            srv.settimeout(0.2)
            while not stop_ev.is_set():
                try:
                    conn, _ = srv.accept()
                except socket.timeout:
                    continue
                except OSError:
                    break
                conn.settimeout(1.0)
                try:
                    sent_alive = False
                    while not stop_ev.is_set():
                        hdr = recv_exact(conn, 6)
                        if not hdr:
                            break
                        plen, ctrl = struct.unpack(">IH", hdr)
                        payload = recv_exact(conn, plen) if plen else b""
                        if payload is None:
                            break
                        if ctrl == 0x0012:
                            alive_replies.append(payload)
                            continue
                        if ctrl != 0x0001 or len(payload) < 3:
                            continue
                        tester, target = payload[0], payload[1]
                        req = payload[2:]
                        seen_reqs.append((tester, target, req))
                        if tester != allow_tester:
                            conn.sendall(self._build_hsfz(0x0010, b""))
                            continue
                        # Always send ACK first
                        conn.sendall(self._build_hsfz(0x0002, bytes([tester, target]) + req))
                        # Send one Alive Check on first request
                        if not sent_alive:
                            sent_alive = True
                            conn.sendall(self._build_hsfz(0x0012, b"\x00\x00"))
                        if req == b"\x22\xf1\x90":
                            # ResponsePending then positive VIN response
                            conn.sendall(self._build_hsfz(0x0001, bytes([target, tester, 0x7F, 0x22, 0x78])))
                            vin_rsp = b"\x62\xf1\x90WBA1234567890TEST"
                            conn.sendall(self._build_hsfz(0x0001, bytes([target, tester]) + vin_rsp))
                        elif target == 0x12 and req == b"\x22\xf4\x05":
                            conn.sendall(self._build_hsfz(0x0001, bytes([target, tester, 0x62, 0xF4, 0x05, 0x82])))
                        elif target == 0x12 and req == b"\x22\xf4\x42":
                            conn.sendall(self._build_hsfz(0x0001, bytes([target, tester, 0x62, 0xF4, 0x42, 0x37, 0x78])))
                        elif target == 0x60 and req == b"\x22\xd1\x0d":
                            conn.sendall(self._build_hsfz(0x0001, bytes([target, tester, 0x62, 0xD1, 0x0D, 0x01, 0x90])))
                        else:
                            conn.sendall(self._build_hsfz(0x0001, bytes([target, tester, 0x7F, req[0], 0x31])))
                except OSError:
                    pass
                finally:
                    conn.close()
            srv.close()

        th = threading.Thread(target=serve, daemon=True)
        th.start()
        return port, stop_ev, th, alive_replies, seen_reqs

    def _get_hsfz_probe_bin(self) -> Path:
        p = ROOT / "out" / "build" / "host" / "hsfz_probe"
        if p.is_file():
            return p
        self.skipTest("host hsfz_probe not built yet (run python3 tools/build.py --host)")

    def test_hsfz_probe_ping_scan_redact_and_nack_retry(self):
        probe_bin = self._get_hsfz_probe_bin()
        port, stop_ev, th, alive_replies, seen_reqs = self._start_mock_hsfz(allow_tester=0xF5)
        try:
            with tempfile.TemporaryDirectory() as td:
                ping_log = Path(td) / "ping.log"
                r_ping = subprocess.run(
                    [str(probe_bin), "127.0.0.1", str(port), "--ping", "--log", str(ping_log)],
                    capture_output=True, text=True, timeout=10,
                )
                self.assertEqual(r_ping.returncode, 0, r_ping.stdout)
                ptxt = ping_log.read_text(encoding="utf-8")
                self.assertIn("HSFZ_REACHABLE=1", ptxt)
                self.assertIn("HSFZ_REPLY=1", ptxt)
                self.assertIn("RX_FRAME ctrl=0x0010", ptxt)

                ping_f5_log = Path(td) / "ping_f5.log"
                r_ping_f5 = subprocess.run(
                    [str(probe_bin), "127.0.0.1", str(port), "-t", "F5", "--ping", "--log", str(ping_f5_log)],
                    capture_output=True, text=True, timeout=10,
                )
                self.assertEqual(r_ping_f5.returncode, 0, r_ping_f5.stdout)
                pf5txt = ping_f5_log.read_text(encoding="utf-8")
                self.assertIn("RX_FRAME ctrl=0x0002", pf5txt)
                self.assertIn("RX_FRAME ctrl=0x0012", pf5txt)
                self.assertIn("[VIN_REDACTED]", pf5txt)
                self.assertNotIn("WBA1234567890TEST", pf5txt)

                scan_f4 = Path(td) / "scan_f4.log"
                r_f4 = subprocess.run(
                    [str(probe_bin), "127.0.0.1", str(port), "-t", "F4", "--scan-f", "--log", str(scan_f4)],
                    capture_output=True, text=True, timeout=15,
                )
                self.assertEqual(r_f4.returncode, 2, r_f4.stdout)
                f4txt = scan_f4.read_text(encoding="utf-8")
                self.assertIn("HSFZ_SCAN_EARLY_STOP reason=NO_ECU_ALIVE", f4txt)
                self.assertIn("HSFZ_SCAN_DONE ok=0 nrc=0 nack=", f4txt)
                self.assertNotIn("nack=0 ", f4txt)

                scan_f5 = Path(td) / "scan_f5.log"
                r_f5 = subprocess.run(
                    [str(probe_bin), "127.0.0.1", str(port), "-t", "F5", "--scan-f", "--log", str(scan_f5)],
                    capture_output=True, text=True, timeout=15,
                )
                self.assertEqual(r_f5.returncode, 0, r_f5.stdout)
                self.assertTrue(len(alive_replies) >= 1, "Client must respond to Alive Check 0x0012")
                self.assertEqual(alive_replies[0], b"\x00\xF5")
                f5txt = scan_f5.read_text(encoding="utf-8")
                self.assertIn("hdr=62 F1 90 [VIN_REDACTED]", f5txt)
                self.assertNotIn("WBA1234567890TEST", f5txt)
                self.assertIn("OK ecu=0x12 req=22F405 len=4 hex=62 F4 05 82", f5txt)
                self.assertIn("OK ecu=0x12 req=22F442 len=5 hex=62 F4 42 37 78", f5txt)
                self.assertIn("OK ecu=0x60 req=22D10D len=5 hex=62 D1 0D 01 90", f5txt)
                # Ensure zero write/clearDTC requests ever emitted
                for _t, _e, req in seen_reqs:
                    self.assertIn(req[0], (0x1A, 0x21, 0x22, 0x2C, 0x3E))
        finally:
            stop_ev.set()
            th.join(timeout=2)

    def test_hsfz_probe_udp_discover_and_vin_redaction(self):
        probe_bin = self._get_hsfz_probe_bin()
        udp_srv = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        udp_srv.bind(("127.0.0.1", 0))
        udp_port = udp_srv.getsockname()[1]
        udp_srv.settimeout(2.0)
        got_req = []

        def serve_udp():
            try:
                data, addr = udp_srv.recvfrom(256)
                got_req.append(data)
                if data == b"\x00\x00\x00\x00\x00\x11":
                    reply = b"DIAGADR10BMWMAC001122334455BMWVINWBA1234567890TEST"
                    udp_srv.sendto(reply, addr)
            except OSError:
                pass
            finally:
                udp_srv.close()

        th = threading.Thread(target=serve_udp, daemon=True)
        th.start()
        try:
            with tempfile.TemporaryDirectory() as td:
                dlog = Path(td) / "disc.log"
                r = subprocess.run(
                    [str(probe_bin), "--discover", "--bind", "127.0.0.1", "--dst", "127.0.0.1",
                     "--port", str(udp_port), "--wait", "800", "--log", str(dlog)],
                    capture_output=True, text=True, timeout=10,
                )
                self.assertEqual(r.returncode, 0, r.stdout)
                self.assertEqual(got_req, [b"\x00\x00\x00\x00\x00\x11"])
                txt = dlog.read_text(encoding="utf-8")
                self.assertIn("HSFZ_DISC ip=127.0.0.1", txt)
                self.assertIn("DIAGADR10BMWMAC001122334455BMWVIN[VIN_REDACTED]", txt)
                self.assertNotIn("WBA1234567890TEST", txt)
                self.assertNotIn("57 42 41 31 32 33", txt)
                self.assertIn("HSFZ_DISC_DONE count=1", txt)
        finally:
            th.join(timeout=2)

    def test_f18_diag_usb_packaging_and_readonly_guarantees(self):
        with tempfile.TemporaryDirectory() as td:
            tdp = Path(td)
            fake_moip = tdp / "moip_probe"
            fake_hsfz = tdp / "hsfz_probe"
            fake_moip.write_bytes(b"\x7fELF" + b"\x00" * 64)
            fake_hsfz.write_bytes(b"\x7fELF" + b"\x00" * 64)
            orig_out = f18_diag_mod.OUT
            orig_moip = f18_diag_mod.MOIP_PROBE_SH4
            orig_hsfz = f18_diag_mod.HSFZ_PROBE_SH4
            try:
                f18_diag_mod.OUT = tdp
                f18_diag_mod.MOIP_PROBE_SH4 = fake_moip
                f18_diag_mod.HSFZ_PROBE_SH4 = fake_hsfz
                f18_diag_mod.build_f18_diag_usb()
            finally:
                f18_diag_mod.OUT = orig_out
                f18_diag_mod.MOIP_PROBE_SH4 = orig_moip
                f18_diag_mod.HSFZ_PROBE_SH4 = orig_hsfz

            zp = tdp / "BMW-CIC-F18-Diag-Dump-USB.zip"
            self.assertTrue(zp.is_file())
            with zipfile.ZipFile(zp) as zf:
                names = set(zf.namelist())
                for req in (
                    "LICENSE",
                    "README.txt",
                    "copie_scr.sh",
                    "F18_DIAG/collect.sh",
                    "F18_DIAG/copie_scr_plain.ksh",
                    "F18_DIAG/moip_probe",
                    "F18_DIAG/hsfz_probe",
                ):
                    self.assertIn(req, names, f"F18 diag zip missing {req}")
                enc = zf.read("copie_scr.sh")
                dec = encdec_sh.transform(enc)
                self.assertTrue(dec.startswith(b"#!/bin/ksh\n"))
                self.assertNotIn(b"\r", dec)
                self.assertEqual(encdec_sh.transform(dec), enc)
                collect = zf.read("F18_DIAG/collect.sh").decode("utf-8")
                self.assertNotIn("\r", collect)
                self.assertNotIn("mount -uw", collect)
                self.assertNotIn("mount -u -w", collect)
                self.assertNotIn("remount_rw", collect)
                self.assertNotIn("rm -rf /mnt", collect)
                self.assertNotRegex(collect, r"(^|\s|\|)(tr|tail|arp)\s")
                self.assertIn("STAGE1_HMIMAIN_OK", collect)
                self.assertIn("--discover", collect)
                self.assertIn("OK_NO_FS0", collect)

    def test_b1203_profiles_have_cds_hooks_and_no_private_paths(self):
        expected_cds_keys = (
            "fn_pxy_veh_get=",
            "fn_pxy_kombi_get=",
            "fn_engtemp_get=",
            "fn_engspeed_get=",
            "fn_fuel_get=",
            "off_pxy_engtemp=",
            "off_pxy_engspeed=",
            "off_pxy_fuel=",
        )
        for fname in (
            "B1203-490-1143A-Build72.ini",
            "B1203-490-1215A-Build105.ini",
            "B1009-500-1023AJ-Build100.ini",
        ):
            p = ROOT / "profiles" / "hmi_profiles" / fname
            self.assertTrue(p.is_file(), f"Missing profile {p}")
            txt = p.read_text(encoding="utf-8")
            for k in expected_cds_keys:
                self.assertIn(k, txt, f"{fname} missing {k}")
            self.assertNotIn("/Users/", txt)
            self.assertNotIn("WeChat", txt)
            self.assertNotIn("WBA", txt)


if __name__ == "__main__":
    unittest.main(verbosity=2)
