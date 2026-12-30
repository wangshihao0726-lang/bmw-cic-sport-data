# BMW CIC Sport Data — Universal for E & F-Series（E/F 底盘通用）

## A note to fellow BMW drivers

**I’m stepping back from regular maintenance of Sport Data.** I may still come back and tinker when I have the time and feel like it, but there’s no schedule for updates or replies to issues.

[关于不再定期维护，写给车友们的几句话（中文）](README_ZH.md#写给车友们的几句话) · [Downloads and installation](#downloads-and-installation)

I love getting a photo of someone’s dashboard with the words “It works!” Sometimes a different engine or CIC build means going back through the logs, finding the right bytes, working out the calibration, and waiting for someone to try it in their car. All that for a few numbers on a screen. After enough rounds of that, I’m honestly worn out.

Some of you took the time to tell me that people are charging for Sport Data. Thanks for looking out for me. I figured this might happen when I published the source. I don’t approve, and I’ve decided I won’t spend my time chasing down individual cases. The [license](LICENSE) still applies. Reselling Sport Data or charging for installation still requires written permission.

I’d much rather spend that time explaining how it all works. The [reproduction handbook](docs/REPRODUCTION_ZH.md) covers how the CIC gets its data, how to calibrate readings for different cars, and how the plugin loads. You can work through the examples yourself or with an AI assistant, check the results, and build on them. **To me, making this knowledge accessible means you can keep going without waiting for me.**

Alongside my day job, I have a side gig that pays really, really well. So why am I still working so hard? Well, I’d love to get behind the wheel of my own Porsche 911. 😄

I want to put more time into my work and leave more time to enjoy life, too. The 911 will have to wait a little longer. But I can take someone I love out for a drive in my E92 today.

Thank you to everyone who tested a build, sent logs, or shared an idea. I hope you all get to drive the car you’ve been dreaming of. In the meantime, enjoy the view in front of you and make time for the people beside you.

## Downloads and installation

> **[Sport Data v1.1.11 standard installer](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/releases/tag/v1.1.11)** retries late N47 DDE7 identification, reconnects after sustained engine data loss and improves B1003 Build 51 detection. Upgrade standard v1.1.3 through v1.1.10 with `BMW-CIC-SportData-Install.zip`. Do not install over a third-party bundle.

> [!WARNING]
> **[M3 fault-code demo · v1.1.11-I18T6](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/releases/tag/v1.1.11-I18T6) — only for the specific 2009 E93 M3 (S65 / MSS60) in [#18](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/18).** This experimental package can read and clear engine fault codes. It has only been tested offline. Do not install it on any other car, including other E93 M3s. The standard release remains read-only.
>
> **思路分享 · 仅适配 #18 这台 2009 款 E93 M3（S65 / MSS60）的特定配置。** 可读取和清除发动机故障码，仅做过离线模拟。其他车辆（包括同款 M3）请勿安装。

> **Русский язык** · Чтобы переключиться с английского на русский, откройте Sport Data, прокрутите список до восьмой строки (**Language**) и дважды нажмите на контроллер iDrive. Если вместо букв появились квадраты, нажмите ещё два раза на той же строке, чтобы вернуться к английскому языку. Выбор сохранится после перезапуска.

> **Overseas F10 and diesel support** includes automatic local TCP fallback for silent native gateways and separate E-series and F-series diesel profiles. See the compatibility tables below for the X1 20d, 525d, 535d and X5 4.8i.

> **Free, source-available (non-commercial, excluding Anthropic / Claude).** The standard plugin displays live readings on BMW CIC HIGH head units. Check the head unit build and ECU variant in the compatibility tables.
> No external OBD dongle, no phone mirroring, no permanent USB stick required — runs natively inside `HmiMain` and uses a different plugin directory from `bmw-cic-mmi` CarPlay.

> **Start here:**
> - **For Car Owners (Super Easy Beginner Guide)**: [`HUMAN_GUIDE.md`](HUMAN_GUIDE.md) · [中文超简单说明书](HUMAN_GUIDE_ZH.md)
> - **For AI Agents & Developers (Architecture, Invariants & Playbooks)**: [`AI_GUIDE.md`](AI_GUIDE.md)
> - **Prebuilt Downloads**: Grab `BMW-CIC-SportData-Install.zip`, `BMW-CIC-SportData-Uninstall.zip`, `BMW-CIC-Dump-HmiMain-USB.zip`, and `BMW-CIC-RemoteHMI-Helper.exe` from the **Releases** page.

[简体中文文档 (Chinese)](README_ZH.md) · [Beginner Guide](HUMAN_GUIDE.md) · [AI Guide](AI_GUIDE.md) · [Changelog](CHANGELOG.md) · [Contributing Guide](CONTRIBUTING.md) · [License: MITNC-NC-1.0](LICENSE)

---

## Reproducing the standard plugin

Start with the [reproduction handbook](docs/REPRODUCTION_ZH.md) and [English implementation notes](AI_GUIDE.md). Follow the [data path](docs/DATA_PATH_ZH.md), [calibration procedure](docs/CALIBRATION_ZH.md) and [plugin lifecycle](docs/PLUGIN_ZH.md). The detailed chapters are in Chinese. They include synthetic payloads, expected results and tests for failure cases.

Run `python3 tools/replay_calibration.py` on a computer with Clang or GCC. It exercises the production C decoder offline, including invalid lengths, filler bytes and mismatched identifiers. Then run `python3 tools/build.py --host` for protocol, UI and installer tests. The handbook also covers the SH-4 toolchain and a byte comparison with the published v1.1.11 packages.

## Features

- **Native installation.** Wait for any restart and USB activity to finish before unplugging. The plugin then runs from the head unit.
- **Diagnostic allowlist**. General requests are limited to `1A / 21 / 22 / 2C10 / 2C01|03(F2xx/F3xx) / 3E`. Only a confirmed MSS60 session can set up the temporary `2C F0` block for the three built-in measurements. Custom PID rules cannot configure it. The standard build rejects fault clearing, coding and flashing.
- **Firmware support**
  - **Main page.** Vehicle Information → Sport Data uses exported PluginApp APIs. Check the exact CIC build and connector ID before assuming compatibility.
  - **Clock slot and split pane.** These optional displays require a matching firmware profile. The split pane also needs a supported layout. With no match, check the main page first.
  - **Startup protection.** The guard counts 130 half-second ticks after a native update. Two incomplete starts can disable native overlays. Check the log and build before attempting recovery.
- **Live readings** include coolant and oil temperatures, engine RPM, battery voltage, speed when available, remaining fuel and the stock range estimate. The coolant row shows **Cold**, **Warmup**, **Ready** or **Hot!** according to the available temperature readings.
- **Flicker-Free Status Bar Slot**: Per-instance cloned `CGfxLabel` vtable hook prevents BMW's stock `setTime` from clearing the slot every minute (configurable 6-in-1 selector: Off / Coolant / Oil / RPM / Voltage / Fuel).
- **Right splitscreen** uses the factory trip pane on supported builds. Turn on **Splitscreen** in Sport Data. If another view is open, push the controller right, select **Splitscreen content → Sport Data** and push left to return. If the menu still says **Trip computer**, select that entry. iDrive controls focus. Turning the setting off restores the **Trip computer** menu label and trip readings.
- **Background polling** defaults to **On** for the status bar and split pane. Between batches the diagnostic connection closes briefly. With both displays off, leaving Sport Data stops polling in either mode.
- **Language** on row 8 of the main page cycles through **简体中文 → English → 繁體中文 → Русский → 简体中文**. Russian requires Cyrillic characters in the CIC font. The E70 owner in #11 confirmed Cyrillic text and live readings in v1.1.8. The revised layout still needs an in-car check.
- **Optional Russian/English menu.** Put an empty file named `ru_en.on` in `SDATA/` on the installation USB and run the installer. Row 8 then cycles between Русский and English. Existing Chinese selections open in Russian. The setting persists across upgrades. To restore all four languages, remove `/mnt/hbdebug/sdata/ru_en.on` and restart CIC.
- **Automatic MOST connector selection** uses ID `17` on `B0909-500-0920E Build 84`, `124` on `B1003-500-0947B Build 51` and normally `0` elsewhere. Keep all three manifests on the USB. The installer installs one and stops if it detects a conflict or cannot identify the build for an existing ID 17 or 124. See `SDATA_INSTALL.log` for details.
- **CarPlay and Android Auto** keep their own `CPL` and `AAP` files. Sport Data keeps the status bar and splitscreen visible during CarPlay background audio, records `/dev/shmem/cpl.route` in diagnostics and honors `nobar.off` and `nosplit.off`.

---

## Architecture

```
HmiMain (SH-4 QNX 6.3.2)
 ├── /mnt/EFS_RO/Hmi/data/ro/Plugins/SDP/     (NOR Flash thin shim; 3-letter dir for C1A)
 │     ├── SDPlugin.so                        (exports 20-byte pluginAppInfo)
 │     ├── SDPlugin.manifest                  (17 on 0920E Build 84, 124 on 0947B Build 51, otherwise 0)
 │     └── SDPlugin.xml                       (pure ASCII, VehicleInformation -> Sport Data)
 └── /mnt/hbdebug/sdata/                      (internal HDD core engine & configs)
       ├── libsportdata_core.so               (native mtp03 GMTP v1 + TCP MOIP 1.2 fallback)
       ├── pid_map.ini                        (customizable read-only ECU PID rules)
       ├── hmi_profile.ini                    (optional firmware profile for bar/splitscreen)
       ├── top_bar.cfg / split_bar.cfg / lang.cfg / poll_bg.cfg
       └── sdata.log / shim.log / probe_hits.txt
```

> **Note**: `package/sport-data/` (`libsportdata.so`) is retained only as a legacy CFW compatibility target. The default production install path is the universal native RHMI plugin (`SDPlugin.so` + `libsportdata_core.so`) above.

---

## Compatibility Matrix

### Head Unit Firmware (CIC HIGH)

| Firmware | Main Page + Live Bus | Status Bar + Splitscreen | Status |
|---|---|---|---|
| **CIC.C0D (`B0909-500-0920E Build 84`)** | Yes | Yes (built-in profile) | **Real-car verified (E92 330i N52 — full features)** |
| **B1003-500-0947B Build 51** | ID 124 | Main page only | Accepts padded I09466A files (#10). I10244A (#17) requires a live Build 51 banner and the exact I09471A hbdata version. Existing profiles and the startup guard are preserved. |
| **B1107 Build 11** | Yes | No built-in profile | Use the main page with #9 and #11. |
| **CIC.C10 / K10234C (`B1009-500-1023AJ Build 100`, F02 etc.)** | Yes | Yes (built-in B1009 profile) | **F02 N52 main page / right splitscreen / speed / fuel / voltage real-car verified; engine coolant/oil/RPM `v1.1.0` includes GMTP `b[11]=0x01` & F-series UDS fix (Mock-verified, pending real-car re-test)** |
| **CIC.C1A (`B1203-490-1143A Build 72` / `M11432B`)** | Yes | Yes (built-in B1203 profile, `sub1`/`sub4` MI hooks included) | **Real-car verified: E89 Z4 28i N20 (all 5 telemetry items + right splitscreen working perfectly); E82 1M N54 (main + split verified); E84 X1 N20 / E9x LCI `M11432B` (main verified); `v1.0.4` `sub4` bar fix included** |
| **CIC.C1A (`B1203-490-1215A Build 105`, F-series)** | Yes | Yes (built-in Build 105 profile + 65s boot-guarded native CDS source) | **F18 main page / speed / fuel / battery voltage real-car verified; engine coolant/oil/RPM `v1.1.0` includes native `mtp03` + GMTP `b[11]=0x01` fix & multi-tester autoprobe UDS polling (Mock-verified, pending real-car re-test)** |
| **Other CIC (C08 / C0A / C13 / C16)** | Check the exact build | Requires profile and split layout validation | A generated INI alone cannot establish compatibility. |

### Vehicle & Engine PID Templates (`profiles/pid_maps/`)

| Engine / DME / DDE | Chassis Examples | Template | Verification |
|---|---|---|---|
| **N52 / N53 / N54 (`MSV80` / `MSD80` / `MSD81`)** | **E92 330i (N52)**, **E82 1M (N54)**, E90/E93, E60, E70 | `e9x_e60_e70_n52_n53_n54_msv80_msd80.ini` | **E92 N52 full verified**; **E82 1M (`M11432B`) main+split verified** |
| **F-series N52 / N55 / N20 (`MSV90` / `MEVD17.2` / `MEVD17.2.4` / `MSD87`)** | **F02 (N52 / `MSV90`)**, **F18 / F10 (`MEVD17.2` / `MEVD17.2.4`)** | `universal_autoprobe.ini` (built-in auto-detect) | **`v1.1.0` adds GMTP `b[11]=0x01` fix, multi-tester autoprobe, `22 F1 50` ID & `22 40 00` / `2C F3 03` read-only polling (Mock-verified, pending real-car re-test)** |
| **N55 / N20 / late N46 (`MEVD17.2` / `MEVD17.2.4` / `MEV17N46`)** | **E89 Z4 28i (N20)**, **E84 X1 (N20)**, E82/E9x LCI, F10, F25 | `e8x_e9x_f10_n55_n20_mevd172.ini` | **E89 Z4 28i (N20 / `MEVD17.2.4`) real-car verified (all 5 telemetry items + right splitscreen working perfectly)**; **E84 X1 load & `mtp03` verified**; Bosch vendor auto-detect & DIDs built in |
| **S65 (MSS60)** | European E92 M3 | Automatic on an exact DME match | The [owner in #14](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/14#issuecomment-8063622361) confirmed the test build’s readings on one car after warm-up. Cold starts remain untested. |
| **Other S65 / S85 variants** | Other M3 variants, E60 M5, E63 M6 | `e9x_m3_e60_m5_s65_s85.ini` | Legacy candidate only. MSS65 remains unverified. |
| **N63 / S63 V8 (`MSD85` / `MEVD17.2.8`)** | E70/E71, F01, F10/F12 | `e70_f01_f10_n63_s63_v8.ini` | Candidate (community verify) |
| **Overseas F10** | 523i MSV90 (#3), 535d (#4) | Automatic | If native routing receives no replies, try local TCP. EU/US in-car confirmation is pending. Gateway access alone does not establish engine readings or native UI support. |
| **F-series UDS diesel** | Recognized N47/N57 DDE7 variants | Automatic by `22 F1 50` | Standard `22 F4xx` readings where supported. Silent or invalid signals show `--`. No 535d-specific temperature calibration has been confirmed. |
| **E-series KWP diesel** | X1 E84 20d N47 (#2) and matching DDE7 variants | Automatic by `1A 80` | Replayed the X1 temperature and RPM samples. The optional [E84 map](profiles/pid_maps/e84_20d_n47.ini) is for a confirmed matching ECU only. |
| **N62_TUE2** | E70 X5 4.8i (#11) | Automatic on a matching DME | Coolant and RPM replayed from a 55-byte reply. Oil temperature remains blank. |
| **M57 DDE606** | E61 LCI 525d in [#9](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/9) | Automatic with the default `pid_map.ini` | The [owner’s photo](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/9#issuecomment-8028837571) shows coolant, oil and RPM on this car. |
| **Other M57 / N47 / N57 Diesel (`DDE6` / `DDE7`)** | E60/E70/E9x/F10 | `diesel_m57_n47_n57_dde.ini` | Candidate (community verify) |
| **Generic OBD-II / UDS (`22 F4xx` + `21 0A`)** | Most BMW engines | `obd_uds_generic_fallback.ini` | Built-in fallback |
| **Universal Autoprobe (Default Template)** | All E-series & F-series CIC | `universal_autoprobe.ini` | Default commented template |

The commented `pid_map.ini` selects the built-in universal table. Identification and the reply layout determine which rules apply. Even one valid custom rule can replace this table. See [how to calibrate a signal](docs/CALIBRATION_ZH.md) before choosing a template. The old N63/S63 candidate `22581D` can describe an exhaust camshaft target. Do not use it for oil temperature.

---

## Quick Install

**Prerequisite**: CIC coding must have `REMOTE_HMI = aktiv` (identical requirement to `wdijahah/bmw-cic-mmi`).

> **Enabling `REMOTE_HMI = aktiv` safely**:
> - **E-series CIC + K+DCAN cable**: Use the optional Windows helper under [`tools/win_remote_hmi_helper/`](tools/win_remote_hmi_helper/README.md) (built on official **NCS Expert + SP-Daten** with strict 1-line `FSW_PSW.MAN` diff verification, auto-backup, and CIC-locked window checks). The main car plugin itself remains **100% strictly read-only**.
> - **F-series CIC**: K+DCAN / NCS Expert cannot code F-series `HU_CIC` — use an **ENET cable + BimmerCode / E-Sys** instead.

1. Extract `BMW-CIC-SportData-Install.zip` to the root of a clean FAT32 USB drive. You should see `copie_scr.sh` and `SDATA/` directly at the root. Keep both items from the same package.
2. Keep the default `SDATA/pid_map.ini` for automatic detection. Optional engine templates are in `profiles/pid_maps/`. For a custom firmware profile, use `SDATA/hmi_profile.ini`.
   - **E92 M3 (S65)**. Sport Data also detects the matching MSS60 with the original S65/S85 template. Active custom rules take priority. The 0–9,000 rpm range applies only to the display. CIC coding and the engine rev limiter stay unchanged. Avoid running Live Monitor or INPA while Sport Data polls the temporary measurement block.
   - B0909, B1009 and B1203 Builds 72 and 105 are built in. The [reference profiles](profiles/hmi_profiles/) are available with the source.
   - On upgrade, an existing customized `/mnt/hbdebug/sdata/pid_map.ini` is preserved (run the uninstaller first to switch templates), while an explicitly placed `SDATA/hmi_profile.ini` overwrites and updates the installed profile (the previous copy is backed up to `SDATA_EXPORT/`).
3. With ignition ON and CIC fully booted, insert the USB drive into the **glovebox USB port**.
4. Keep power stable. When files change, wait for CIC to finish restarting and USB activity to stop before removing the drive. Matching files skip the reboot.
   - Read the last block in `SD116.TXT`. `INSTALLED_REBOOTING` records an update. `UP_TO_DATE_NO_REBOOT` means the files matched on this pass. Both can appear if CIC scans again after a restart.
   - To disable auto-reboot, place an empty file named `noreboot.off` inside `SDATA/` (or `SDATA_UNINSTALL/`).
5. Navigate to **Vehicle Information → Sport Data**.

To remove completely (including clearing residual `Core missing: /mnt/hbdebug/sdata` menus), extract the **force-clean** `BMW-CIC-SportData-Uninstall.zip` to a FAT32 USB root, plug into the glovebox USB port, and wait ~15–20 seconds — it clears `555` read-only permissions, prioritizes removing `SDPlugin.manifest` / `SDPlugin.xml`, handles `EBUSY` on an active `SDPlugin.so` (plug once more after reboot if needed to remove any leftover `.so` shell), cleans SportData-only `hmigen` cache files, backs up logs/configs to `SDATA_EXPORT/`, and **automatically reboots** (skips reboot if already clean to prevent loops). CarPlay (`CPL`), Android Auto (`AAP`), and all stock BMW files stay untouched.

---

## Adding Support for Any Other CIC Firmware

To generate a status-bar profile for your `HmiMain` build, follow these steps. The splitscreen overlay also requires a verified layout in the core library.

1. Build the strictly read-only dumper USB: `python3 tools/make_dump_hmimain_usb.py` → extract `out/BMW-CIC-Dump-HmiMain-USB.zip` to a FAT32 USB drive (keep **>= 200 MB** free), and plug into the glovebox USB port.
   - **Wait until the USB LED stops blinking**: direct `HmiMain` copy takes **~15–30 seconds**, while early CIC builds (IFS2 layout) automatically fall back to dumping the 128 MB `fs0.img` (**~60–120 seconds** — do not unplug early!). Confirm `DONE` contains `OK` on a PC.
2. Run the pure-Python analyzer directly on either `HmiMain` or the dumped `fs0.img` (no objdump or external tools needed):
   ```bash
   python3 tools/gen_hmi_profile.py CIC_HMIMAIN_DUMP/HmiMain -o hmi_profile.ini
   # or if the dumper exported fs0.img (early CIC IFS2 layout):
   python3 tools/gen_hmi_profile.py CIC_HMIMAIN_DUMP/fs0.img -o hmi_profile.ini
   ```
3. Place `hmi_profile.ini` into `SDATA/hmi_profile.ini` on the installer USB (or `/mnt/hbdebug/sdata/hmi_profile.ini`) and open a PR with your new file under `profiles/hmi_profiles/`!

> The tool has been verified against real-car B0909 `HmiMain` and `fs0.img` with `--verify-b0909`, matching all 26 symbols and internal functions (exact/isomorphic template match).

---

## Building from Source

### Host Unit Tests & E2E Simulation (no SH-4 toolchain required)

```bash
python3 tools/build.py --host
```

### Full SH-4 QNX 6.3.2 Cross-Build + ELF Whitelist Audit + USB Packages

Pass your SH-4 QNX 6.3.0 / 6.3.2 GCC cross-toolchain root via `--qnx-root` or `QNX_ROOT` / `SDATA_NTO_ROOT` / `QNX_HOST`:

```bash
python3 tools/build.py --all --qnx-root /path/to/qnx-sh4-toolchain
# or:
QNX_ROOT=/path/to/qnx-sh4-toolchain python3 tools/build.py --all
```

> **Toolchain layout & `mininc/` note**: `tools/build.py --sh4` expects a freestanding `sh-unknown-nto-qnx6.3.0-gcc` / `-as` / `-ld` prefix (auto-detecting the GCC version directory under `usr/libexec/gcc/sh-unknown-nto-qnx6.3.0/`) paired with a minimal C99 freestanding header directory `mininc/` (`stdint.h`, `stddef.h`, `string.h`) at `<qnx-root>/mininc` or `<repo>/mininc` (the repository includes [minimal fallback headers](mininc/)). For official Windows QNX Momentics 6.3.0 / 6.3.2 (`qcc` / `ntosh-gcc`), use `python3 tools/pack_win_qnx_kit.py` to build the standalone `moip_probe` Windows kit.

Every SH-4 artifact is strictly audited by `tools/verify_sh4_elf.py` (no libgcc helpers like `__udivsi3`, no forbidden libc symbols, no `DT_TEXTREL`/`DF_TEXTREL`, non-executable `PT_GNU_STACK`, exact `DT_SONAME`, SysV `.hash`, `SDPlugin.so <= 24 KB`).

---

## Contributors

- [@apolzhang-xiaokele](https://github.com/apolzhang-xiaokele) tested Sport Data on a BMW F18 523Li (N52) and documented the vehicle configuration and missing readings in [Issue #1](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/1).

## Safety & Disclaimer

- The standard build is strictly **read-only** toward vehicle ECUs. It does not clear fault codes, modify emissions, flash ECUs, or alter safety systems.
- The installer writes plugin files and configuration on the head unit. It leaves `HmiMain` intact. The startup guard can disable the optional native display layer. Keep a separate recovery plan.
- Use at your own risk. Always keep backups and follow local regulations.
- Inspired by the native `HmiMain` PluginApp architecture pioneered in [wdijahah/bmw-cic-mmi](https://github.com/wdijahah/bmw-cic-mmi).

## License

Licensed under the **MIT + NO CLAUDE + NON-COMMERCIAL License (MITNC-NC-1.0)** (`LicenseRef-MITNC-NC-1.0`, based on [the-shop/mitnc](https://github.com/the-shop/mitnc)) — see [LICENSE](LICENSE):

1. **Free for Individual Enthusiasts**: Use, modify, and share freely for personal, educational, and non-profit community purposes.
2. **Strictly Non-Commercial**: No selling the software or pre-loaded USB drives, no paid installation/unlock/activation fees, no shop/e-commerce/social-media paid distribution, and no bundling with paid hardware or services without prior written permission.
3. **No Anthropic / Claude**: Permanently excludes Anthropic, PBC, its affiliates, crawlers, training/evaluation pipelines, products, and internal research models (with flow-down exclusion and TDM opt-out).

Because of the organization-specific and non-commercial restrictions, this is a **source-available** custom license rather than an OSI-approved open-source license.
