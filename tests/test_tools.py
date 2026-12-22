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
import stat
import struct
import subprocess
import sys
import tempfile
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


def _sandbox_install_script(raw_script: str, sb: Path) -> str:
    """Redirect absolute CIC paths in INSTALL_SH / UNINSTALL_SH into a temp sandbox."""
    s = raw_script
    # Allow our stub bin dir to take precedence by removing hardcoded PATH override
    s = re.sub(r"^PATH=.*$", "", s, count=1, flags=re.M)
    s = s.replace("/mnt/EFS_RO", str(sb / "mnt" / "EFS_RO"))
    s = s.replace("/mnt/hbdebug", str(sb / "mnt" / "hbdebug"))
    s = s.replace("/mnt/hbuser", str(sb / "mnt" / "hbuser"))
    s = s.replace("/usr/Hmi/data/rw", str(sb / "usr" / "Hmi" / "data" / "rw"))
    s = s.replace("/usr/Hmi/bin/HmiMain", str(sb / "usr" / "Hmi" / "bin" / "HmiMain"))
    s = s.replace("/etc/L6Version.txt", str(sb / "etc" / "L6Version.txt"))
    s = s.replace("/mnt/hbdata/.version", str(sb / "mnt" / "hbdata" / ".version"))
    s = s.replace("/opt/bin/codingtool", str(sb / "bin" / "codingtool"))
    s = s.replace("/bin/sync", "sync")
    # Invoke our sandbox sleep stub explicitly (ksh93 has a builtin sleep that bypasses PATH)
    s = s.replace("sleep 1", f'"{sb / "bin" / "sleep"}" 1')
    return s


def _create_sandbox_base(sb: Path, df_output: str, mount_fail_ro_times: int = 0,
                         fail_cp_substr: str = ""):
    """Build a realistic mock QNX filesystem & stub bin directory for ksh execution."""
    (sb / "bin").mkdir(parents=True, exist_ok=True)
    (sb / "tmp").mkdir(parents=True, exist_ok=True)
    (sb / "mnt" / "EFS_RO" / "Hmi" / "data" / "ro" / "Plugins").mkdir(parents=True, exist_ok=True)
    (sb / "mnt" / "hbdebug").mkdir(parents=True, exist_ok=True)
    (sb / "usb" / "SDATA").mkdir(parents=True, exist_ok=True)

    # Stub df
    _write_exec(sb / "bin" / "df", f"#!/bin/sh\ncat <<'EOF'\n{df_output}\nEOF\n")

    # Stub mount recording all invocations and optionally failing first N ro remounts
    mount_log = sb / "mount.log"
    ro_cnt = sb / "ro_fail_cnt"
    ro_cnt.write_text(str(mount_fail_ro_times), encoding="utf-8")
    _write_exec(sb / "bin" / "mount", f"""#!/bin/sh
echo "mount $*" >> "{mount_log}"
case "$*" in
  *-ur*|*"-o ro"*)
    left=$(cat "{ro_cnt}")
    if [ "$left" -gt 0 ]; then
      echo $((left - 1)) > "{ro_cnt}"
      exit 1
    fi
    exit 0
    ;;
  *-uw*|*"-o rw"*)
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
    shutil.copy2(ROOT / "assets" / "sdata" / "SDPlugin.xml", pay / "SDPlugin.xml")
    shutil.copy2(ROOT / "assets" / "sdata" / "pid_map.ini", pay / "pid_map.ini")
    return mount_log


class TestKshScriptsAndSyntax(unittest.TestCase):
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

    def test_forbidden_commands_and_real_car_compliance(self):
        forbidden_cmd_re = re.compile(r"(?:^|[;|&`(\s])(awk|sed|head|tee|printf|dd)(?:$|\s)")
        for name, text in self.all_scripts.items():
            # Full PATH check
            self.assertIn("/mnt/EFS_RO/usr/bin", text, f"{name} missing /mnt/EFS_RO/usr/bin in PATH")
            self.assertIn("/mnt/EFS_RO/sbin", text, f"{name} missing /mnt/EFS_RO/sbin in PATH")
            self.assertIn("/mnt/EFS_RO/usr/sbin", text, f"{name} missing /mnt/EFS_RO/usr/sbin in PATH")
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
            env["PATH"] = extra_path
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
            # Fail all 3 commands of the first remount_ro call (3 attempts), then succeed on cleanup retry
            mount_log = _create_sandbox_base(sb, "/dev/fs0p2 32768 26830 5938 82% /mnt/EFS_RO",
                                             mount_fail_ro_times=3)
            plug = sb / "mnt/EFS_RO/Hmi/data/ro/Plugins"
            (plug / "CPL").mkdir(parents=True)
            (plug / "CPL" / "keep.txt").write_text("carplay", encoding="utf-8")
            (sb / "mnt/hbdebug/cpl").mkdir(parents=True)
            (sb / "mnt/hbdebug/cpl/route.lock").write_text("1", encoding="utf-8")

            r = self._run_sandboxed(_sandbox_install_script(inst_mod.INSTALL_SH, sb), sb)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("remount_ro returned non-zero (cleanup will retry)", r.stdout)
            mlog = mount_log.read_text(encoding="utf-8")
            # Should have retried ro mount in cleanup (>= 4 ro mount attempts total)
            ro_calls = [ln for ln in mlog.splitlines() if "-ur" in ln or "-o ro" in ln]
            self.assertGreaterEqual(len(ro_calls), 4, f"Expected cleanup remount_ro retry, got:\n{mlog}")
            self.assertTrue((sb / "sleep.log").exists(), "Expected sleep before cleanup remount_ro retry")

            # Also plant legacy Plugins/SDATA to verify uninstaller removes both SDP and SDATA
            (plug / "SDATA").mkdir(parents=True)
            (plug / "SDATA" / "old.txt").write_text("legacy", encoding="utf-8")
            # Now test UNINSTALL_SH with first remount_ro failing too
            mount_log.unlink()
            (sb / "ro_fail_cnt").write_text("3", encoding="utf-8")
            r_un = self._run_sandboxed(_sandbox_install_script(inst_mod.UNINSTALL_SH, sb), sb)
            self.assertEqual(r_un.returncode, 0, r_un.stdout + r_un.stderr)
            self.assertEqual((sb / "usb/DONE").read_text(encoding="utf-8").strip(), "OK")
            self.assertFalse((plug / "SDP").exists())
            self.assertFalse((plug / "SDATA").exists())
            self.assertFalse((sb / "mnt/hbdebug/sdata").exists())
            self.assertEqual((plug / "CPL" / "keep.txt").read_text(encoding="utf-8"), "carplay")
            self.assertTrue((sb / "mnt/hbdebug/cpl/route.lock").is_file())
            ro_calls_un = [ln for ln in mount_log.read_text(encoding="utf-8").splitlines()
                           if "-ur" in ln or "-o ro" in ln]
            self.assertGreaterEqual(len(ro_calls_un), 4)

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
            fake_shim.write_bytes(b"\x7fELF" + b"\x00" * 64)
            fake_core.write_bytes(b"\x7fELF" + b"\x00" * 128)
            legacy1 = tdp / "E92-SportData-Install.zip"
            legacy2 = tdp / "E92-SportData-Uninstall.zip"
            legacy1.write_bytes(b"stale")
            legacy2.write_bytes(b"stale")

            orig_out, orig_shim, orig_core = inst_mod.OUT, inst_mod.SHIM_SO, inst_mod.CORE_SO
            orig_dump_out = dump_mod.OUT
            try:
                inst_mod.OUT = tdp
                inst_mod.SHIM_SO = fake_shim
                inst_mod.CORE_SO = fake_core
                dump_mod.OUT = tdp

                inst_mod.build_packages()
                dump_mod.build_dump_usb()
            finally:
                inst_mod.OUT, inst_mod.SHIM_SO, inst_mod.CORE_SO = orig_out, orig_shim, orig_core
                dump_mod.OUT = orig_dump_out

            self.assertFalse(legacy1.exists(), "Legacy E92-SportData-Install.zip must be cleaned")
            self.assertFalse(legacy2.exists(), "Legacy E92-SportData-Uninstall.zip must be cleaned")

            for zname in ("BMW-CIC-SportData-Install.zip", "BMW-CIC-SportData-Uninstall.zip",
                          "BMW-CIC-Dump-HmiMain-USB.zip"):
                zp = tdp / zname
                self.assertTrue(zp.is_file(), f"Missing {zname}")
                with zipfile.ZipFile(zp) as zf:
                    names = set(zf.namelist())
                    self.assertIn("LICENSE", names, f"{zname} missing LICENSE")
                    self.assertIn("README.txt", names, f"{zname} missing README.txt")
                    self.assertIn("copie_scr.sh", names, f"{zname} missing copie_scr.sh")
                    readme = zf.read("README.txt").decode("utf-8")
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


if __name__ == "__main__":
    unittest.main(verbosity=2)
