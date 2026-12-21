# Contributing to BMW CIC Sport Data

Thank you for helping make native BMW CIC telemetry free, source-available (non-commercial) for every chassis and firmware version!

## 1. Submitting a New CIC Firmware Profile (`profiles/hmi_profiles/*.ini`)

1. Dump your head unit's `HmiMain` (or automatic `fs0.img` fallback on early CIC builds) using the strictly read-only dumper (`out/BMW-CIC-Dump-HmiMain-USB.zip`). Keep >= 200 MB free on the FAT32 USB drive and wait until the LED stops blinking (~15–30s for direct `HmiMain`, ~60–120s for 128 MB `fs0.img`; confirm `DONE` contains `OK`). **Never commit the `HmiMain` binary or `fs0.img` itself.**
2. Generate the profile with:
   ```bash
   python3 tools/gen_hmi_profile.py CIC_HMIMAIN_DUMP/HmiMain -o profiles/hmi_profiles/<BUILD_ID>.ini
   # or if the dumper fell back to fs0.img:
   python3 tools/gen_hmi_profile.py CIC_HMIMAIN_DUMP/fs0.img -o profiles/hmi_profiles/<BUILD_ID>.ini
   ```
3. Test on your vehicle (confirm `DONE=OK`, main page works, status bar updates without flicker, and splitscreen works or safely downgrades).
4. Open a PR including:
   - Your new `.ini` file in `profiles/hmi_profiles/`
   - Car model, year, region (EU/US/CN/JP/KR), and `L6Version.txt` output
   - Any lines from `sdata.log` mentioning `native: HMI profile matched`

## 2. Submitting a New Engine / Chassis PID Map (`profiles/pid_maps/*.ini`)

1. Capture positive read-only responses using `moip_probe` (or `probe_hits.txt`).
2. Keep **strictly read-only** requests only (`0x1A / 0x21 / 0x22 / 0x2C10 / 0x2C01|03(F2xx/F3xx) / 0x3E`). Any PR introducing write services or `0x14` will be rejected.
3. Mark entries `,verified` **only** if confirmed against real-car reference values (e.g., cluster/INPA/ISTA). Leave untested candidates unmarked.
4. Run `python3 tools/build.py --host` to verify parsing and allowlist compliance.

## 3. Code & SH-4 Safety Rules

- No non-power-of-two `/` or `%` (use `sdata_udiv32` / `sdata_sdiv32` / `sdata_umod32`).
- No `snprintf`, `printf`, `errno`, `fcntl`, `strtoul`, or implicit large struct assignment (use `memcpy`).
- Never hardcode personal filesystem paths, IPs, or credentials.
- Run both:
  - `python3 tools/build.py --host`
  - `python3 tools/build.py --all --qnx-root <path>` (when touching C/SH-4 code)
