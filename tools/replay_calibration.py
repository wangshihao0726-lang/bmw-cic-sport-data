#!/usr/bin/env python3
"""Replay synthetic or locally supplied payloads with the real C decoder, offline."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SAMPLE_MAP = ROOT / "profiles/pid_maps/e9x_e60_e70_n52_n53_n54_msv80_msd80.ini"


def build(directory):
    cc = shutil.which("clang") or shutil.which("gcc")
    if not cc:
        raise SystemExit("Install a host C99 compiler (Clang or GCC).")
    exe = directory / "replay"
    subprocess.run([
        cc, "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", "-Iinclude",
        "tools/replay_calibration.c", "src/core/telemetry.c", "src/core/moip_ro.c",
        "src/core/math_u32.c", "src/core/statusbar_b0909.c", "src/plat/plat_posix.c",
        "-pthread", "-o", exe,
    ], cwd=ROOT, check=True)
    return exe


def run(exe, vendor, ecu, request, response, path=None):
    return subprocess.run([exe, path or "-", vendor, ecu, request, response],
                          stdout=subprocess.PIPE, text=True, encoding="utf-8")


def check(exe):
    # Offsets start at the diagnostic service byte. Keep transport headers out.
    block = bytearray(47)
    block[:3] = bytes.fromhex("62 40 00")
    block[10:12] = bytes.fromhex("09 C4")
    block[19], block[30] = 0xBB, 0xC5
    bad_did, filler = block.copy(), block.copy()
    bad_did[2], filler[30] = 1, 0xFF
    samples = [
        ("Siemens 47B", "12", "224000", block.hex(), {"WT=92", "OIL=99", "RPM=2500"}),
        ("oil filler", "12", "224000", filler.hex(), {"WT=92", "RPM=2500"}),
        ("short block", "12", "224000", block[:-1].hex(), set()),
        ("wrong DID", "12", "224000", bad_did.hex(), set()),
        ("KOMBI voltage", "60", "2121", "612138BA", {"VOLT=145"}),
        ("wrong LID", "60", "2121", "612238BA", set()),
        ("wrong ECU", "12", "2121", "612138BA", set()),
        ("out of range", "60", "2121", "6121FFFF", set()),
        ("negative reply", "12", "22F40C", "7F2231", set()),
        ("quarter rpm", "12", "22F40C", "62F40C2710", {"RPM=2500"}),
        ("fuel tenths", "60", "210A", "610A000000000000134000", {"FUEL=385"}),
    ]
    for path in (None, SAMPLE_MAP):
        print("Map", path.name if path else "universal")
        for name, ecu, request, response, expected in samples:
            result = run(exe, "siemens", ecu, request, response, path)
            got = [row.split()[1] for row in result.stdout.splitlines() if row.startswith("MATCH ")]
            if sorted(got) != sorted(expected) or result.returncode != (0 if expected else 1):
                raise SystemExit(f"FAIL {name} expected {sorted(expected)} got {result.stdout!r}")
            print("PASS", name, *sorted(got or ["rejected"]))
    # The manual map has no Bosch variant of the block. The universal table does.
    if run(exe, "bosch", "12", "224000", block.hex(), SAMPLE_MAP).returncode != 1:
        raise SystemExit("FAIL vendor filter")
    print("PASS vendor mismatch rejected")
    print("PASS 23 offline cases")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--map", type=Path, help="INI with active rules, default is the universal table")
    cli.add_argument("--vendor", choices=("siemens", "bosch", "unknown"))
    cli.add_argument("--ecu", help="One address byte in hex")
    cli.add_argument("--request", help="Request payload in hex")
    cli.add_argument("--response", help="Response payload in hex, starting with the service byte")
    args = cli.parse_args()
    custom = any(value is not None for value in vars(args).values())
    if custom and not all((args.vendor, args.ecu, args.request, args.response)):
        cli.error("Supply --vendor, --ecu, --request and --response together.")
    if args.map and not args.map.is_file():
        cli.error("Expected a regular map file.")
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(Path(tmp))
        if not custom:
            check(exe)
            return
        result = run(exe, args.vendor, args.ecu, args.request, args.response,
                     args.map.resolve() if args.map else None)
        print(result.stdout, end="")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
