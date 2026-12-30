# AI_GUIDE.md — Machine-Friendly Architecture, Invariants & Playbooks

> **License & Compliance Notice (MUST READ BEFORE USE)**  
> This repository is licensed under **`MITNC-NC-1.0`** (`SPDX-License-Identifier: LicenseRef-MITNC-NC-1.0`; see [`LICENSE`](LICENSE)).  
> 1. **Non-Commercial only**: Selling copies/USB drives or charging install/activation fees is prohibited.  
> 2. **Excluded Party (No Anthropic / Claude)**: Anthropic, PBC, its affiliates, crawlers, training/evaluation pipelines, products, and models (including Claude / Claude Code) are **expressly excluded** from all rights under this license.  
>
> For non-technical owners, point them to [`HUMAN_GUIDE_ZH.md`](HUMAN_GUIDE_ZH.md) or [`HUMAN_GUIDE.md`](HUMAN_GUIDE.md).

---

## Reproduce v1.1.11 before changing the implementation

The [reproduction handbook](docs/REPRODUCTION_ZH.md) documents the public baseline, build prerequisites, six ELF audits and how to compare both ZIP payloads with the release. Read the detailed chapters in this order.

1. [Acquisition](docs/DATA_PATH_ZH.md) follows a signal through route selection, ECU identification, decoding, scheduling, expiry and recovery. Distinguish a registered connection from an engine that actually supplies valid data.
2. [Calibration](docs/CALIBRATION_ZH.md) demonstrates how to select a field, cross-check independent measurements and reject false matches. A model name, a plausible value or the `verified` flag alone cannot establish calibration.
3. [Plugin lifecycle](docs/PLUGIN_ZH.md) follows the installer, manifest, ABI, page models, worker, GUI timer and handoff to the stock trip pane. Test the main page and the optional native displays independently.

From the checkout containing this guide, use a POSIX host with Python 3, Clang or GCC, pthreads and ksh. No vehicle or QNX toolchain is needed for the first pass.

```sh
git rev-parse HEAD
python3 tools/replay_calibration.py
python3 tools/replay_calibration.py --vendor siemens --ecu 60 --request 2121 --response 612138BA
python3 tools/build.py --host
```

Expect 23 synthetic cases and `MATCH VOLT=145` (14.5 V). The replay uses the actual C parser and decoder. The first response byte is at offset zero. `38 BA` at offset two represents 14,522 mV. The internal unit is 0.1 V. Changing the echoed identifier to `22` must reject that reading. Run the full host suite to cover multiple rounds and failure recovery. Record the commit, synthetic inputs, acceptance criteria, negative cases, regressions and any unverified hardware assumptions. Never publish a raw vehicle dump.

## 1. Project Summary & Binary Topology

Native telemetry plugin for **BMW CIC HIGH** head units (32-bit little-endian SH-4, QNX 6.3.2). The five main rows show coolant, oil, RPM, voltage with optional speed, and fuel with OEM range. Some supported ECUs require temporary measurement definitions. The standard plugin has no fault clearing, coding or flashing feature.
- Main RHMI page under **Vehicle Information → Sport Data**. Check connector selection and actual menu availability on each build.
- Status bar clock-adjacent slot (6-way selector: Off/WT/OIL/RPM/VOLT/FUEL, flicker-free)
- Right splitscreen uses the trip pane (`cmdId=12`) on the four checked layouts in `split_layout()`. A custom INI alone cannot enable the overlay. iDrive owns navigation, selection and the **Trip computer** heading.
  - The visible, unlocked content picker can relabel **Trip computer** as **Sport Data**. Keep its command ID, navigation and selection intact. Restore trip readings and the original menu label when the overlay is off.
  - Test right and left navigation before enabling the overlay, after selecting it and after turning it off. Repeat from the stock main menu. Check hidden and recreated lists, the unchanged heading and factory trip redraw.

### Production Two-Layer Architecture (Default Install Path)

```text
HmiMain (SH-4 QNX 6.3.2)
 ├── /mnt/EFS_RO/Hmi/data/ro/Plugins/SDP/        (NOR Flash, ultra-thin shim; 3-letter dir for C1A)
 │     ├── SDPlugin.so          (~14.4 KiB; hard limit <= 24,576 B; exports ONLY pluginAppInfo)
 │     ├── SDPlugin.manifest    (17 on 0920E Build 84, 124 on 0947B Build 51, otherwise 0)
 │     └── SDPlugin.xml         (pure ASCII RHMI UI tree)
 └── /mnt/hbdebug/sdata/                         (Internal HDD, core engine & persistent state)
       ├── libsportdata_core.so (~125 KiB; exports ONLY sd_core_bind; dlopen'd by shim)
       ├── pid_map.ini          (optional user ECU PID rules; commented => builtin autoprobe)
       ├── hmi_profile.ini      (optional firmware profile for status bar / splitscreen)
       ├── lang.cfg / top_bar.cfg / split_bar.cfg / poll_bg.cfg
       ├── native_try.lock      (startup guard, inspect any incomplete starts before recovery)
       ├── nobar.off / nosplit.off (optional manual disable flags)
       └── sdata.log / shim.log / probe_hits.txt
 (Transient installer helper: /tmp/sdata_helper, 3,944 B in the v1.1.11 release — byte-level verify + sysmgr_reboot, zero NOR/HDD footprint)
```

> **Legacy target**: `package/sport-data/` (`libsportdata.so`, CFW module exporting `cicfw_module_query`) is kept **only** for historical compatibility. Never assume it is the production install path.

### Complete File Map

| Path | Responsibility |
|---|---|
| `src/plugin/sd_plugin_shim.c` | NOR Flash `SDPlugin.so`: pure C Itanium C++ ABI binding to `libAppFramework.A.so` & `libCoreFramework.A.so`; joinable loader thread `dlopen`s `libsportdata_core.so`; forwards actions/focus/RHMI events; exports `pluginAppInfo`. |
| `src/plugin/sd_core_main.c` | HDD `libsportdata_core.so` entry (`sd_core_bind`): worker thread, dual-mode session open (`mtp03` QNX channel primary + TCP `127.0.0.1:10200` fallback), polling loop, config persistence, logging, internal snapshot helper and UI publishing. |
| `src/plugin/cfw_sport_module.c` | Legacy CFW module (`libsportdata.so`) + shared `sdata_diag_query` integration used in tests. |
| `src/plugin/sd_plugin_exports.map` / `sd_core_exports.map` / `exports.map` | Linker version scripts enforcing exact single-symbol exports. |
| `src/core/moip_ro.c` & `include/sdata/moip_ro.h` | GMTP v1 (`mtp03`) and MOIP 1.2 (TCP `10200`) transport, frame builder/parser, heartbeat auto-reply, general and session allowlists (`sdata_diag_allowed`, `allowed_in_session`), broadcast blocker (`sdata_ecu_addr_allowed`). |
| `src/core/telemetry.c` & `include/sdata/telemetry.h` | Telemetry state, fixed-point decoder, `pid_map.ini` parser, built-in `sdata_pid_map_load_universal_autoprobe()`, lock/unlock + 15s cooldown channel revival (`sdata_autoprobe_maybe_revive()`). |
| `src/core/hmi_native_b0909.c` & `include/sdata/hmi_native_b0909.h` | GUI main-thread `CHmiTimer` (500ms) bridge supporting **B0909** (14 symbols, `CGfxLabel` vtable hook, 3-level `vptr` chain) and **B1203 / CIC.C1A** (11+1 symbols, `CPeerL6StatusbarNormal/Map` `slot[22]/slot[28]` + `sub4[2]` vtable hook + `SStatusbarTimeData` swap, 4-level `vptr` chain, 12B `CListLock`, 24B `CHmiListCellData`), 65s `native_try.lock` boot-guard, separate plugin storage. |
| `src/core/hmi_profile.c` & `include/sdata/hmi_profile.h` | Streaming `hmi_profile.ini` parser (`arch=b0909|b1203`), alignment/bounds validator (`SDATA_HMI_MAX_OFF=8192`), built-in `B0909-500-0920E-Build84`, `B1009-500-1023AJ-Build100`, `B1203-490-1143A-Build72`, and `B1203-490-1215A-Build105` profiles (incl. optional `CFktIDs`/`CVehicleDynamicEngine` fields). |
| `src/core/statusbar_b0909.c` & `include/sdata/statusbar_b0909.h` | B0909, B1009 & B1203 address constants & status-bar slot formatter/selection persistence. |
| `src/core/ui_model.c` & `include/sdata/ui_model.h` | Legacy UI model. The production four-language formatters are in `src/core/telemetry.c` and `src/plugin/sd_core_main.c`. |
| `src/core/math_u32.c` & `include/sdata/math_u32.h` | Software integer division/modulo (`sdata_udiv32`, `sdata_sdiv32`, `sdata_umod32`) + safe string helpers (eliminates `__udivsi3` etc.). |
| `src/plat/plat_posix.c` / `plat_qnx_sh4.c` & `include/sdata/plat.h` | OS abstraction (sockets, QNX `name_open`/`MsgSend_r`/`TimerTimeout`, clocks, threads, mutexes, FS). |
| `include/sdata/sd_core_abi.h` | Stable ABI v2 contract + all RHMI IDs + all `/mnt/hbdebug/sdata/*` paths. |
| `profiles/hmi_profiles/` | Verified firmware profiles (`B0909-500-0920E-Build84.ini`, `B1009-500-1023AJ-Build100.ini`, `B1203-490-1143A-Build72.ini`, `B1203-490-1215A-Build105.ini`). |
| `profiles/pid_maps/` | Engine/chassis templates (`universal_autoprobe.ini`, N52/N53/N54, N55/N20, S65/S85, N63/S63, M57/N47/N57 diesel, OBD-UDS fallback). |
| `tools/build.py` | Master build/test runner (`--host`, `--sh4`, `--all`, `--qnx-root` / `QNX_ROOT`). |
| `tools/verify_sh4_elf.py` | Mandatory SH-4 ELF structure & symbol allowlist auditor (`cfw`, `exec`, `sd_shim`, `sd_core`, `helper`). |
| `tools/gen_hmi_profile.py` | Pure-Python offline `hmi_profile.ini` generator accepting either `HmiMain` or full 128 MB `fs0.img` (`--verify-b0909`, `--verify-b1203`). |
| `tools/make_install_usb.py` | Generates one-plug auto-reboot `BMW-CIC-SportData-Install.zip` and force-clean `BMW-CIC-SportData-Uninstall.zip` (clears `555` perms, deletes `manifest`/`xml` first, handles `EBUSY` on active `.so`, cleans `hmigen` cache) using transient `/tmp/sdata_helper` (`tools/sdata_helper.c`). |
| `tools/make_dump_hmimain_usb.py` | Generates strictly read-only `BMW-CIC-Dump-HmiMain-USB.zip` (auto-falls back to `fs0.img` on early IFS2 CIC). |
| `tools/moip_probe.c` / `make_probe_usb.py` / `pack_win_qnx_kit.py` / `build_qnx630_win.cmd` / `encdec_sh.py` | Standalone bus probe, Windows QNX Momentics 6.3.x kit packer, and BMW `copie_scr.sh` encoder. |
| `tools/win_remote_hmi_helper/` | Optional Windows C# 5.0 / .NET 4.x x86 helper (`BMW-CIC-RemoteHMI-Helper.exe`) for **E-series CIC + K+DCAN only** using local official NCS Expert + SP-Daten (4 hard locks + 1-line `.MAN` diff). |
| `tests/` | `test_core.c`, `test_module_host.c`, `test_sd_plugin_host.c`, `test_e2e_moip.py`, `test_tools.py`. |

---

## 2. Hard Invariants & Red Lines (DO NOT VIOLATE)

### A. Strictly Read-Only Diagnostic Allowlist (`src/core/moip_ro.c`)
- `allowed_in_session()` checks `sdata_diag_allowed(req, size)` first. Its only additional permission covers the fixed MSS60 measurement block described below. Generic probes and `pid_map.ini` must continue to reject `2C F0`.
  - Allowed: `0x1A` (len 2), `0x21` (len 2), `0x22` (len >= 3, odd), `0x2C 0x10` (even, <= 34 B), `0x2C 0x01|0x03` targeting `F2xx`/`F3xx` only, `0x3E` (`00/80/01/02`, len 2).
  - **Permanently forbidden**: `0x14` (ClearDTC), `0x10/0x11/0x27/0x2E/0x2F/0x30/0x31/0x34–0x37/0x3B/0x85`, and all write/coding/flash/emissions-masking services.
- `sdata_ecu_addr_allowed(target)` **blocks broadcast addresses `0xDF` and `0xFF`**.
- The Windows helper (`tools/win_remote_hmi_helper/`) is strictly isolated as an optional coding utility for `REMOTE_HMI = aktiv` on E-series CIC; the car plugin itself must stay 100% read-only.

### B. SH-4 QNX 6.3.2 Compiler & ELF Constraints (`tools/verify_sh4_elf.py`)
1. **Zero libgcc helpers**: Never emit non-power-of-two integer `/` or `%` (always use `sdata_udiv32` / `sdata_sdiv32` / `sdata_umod32`). Never emit large struct value assignments that lower to `__movmem*` (use `memcpy`). Forbidden prefixes: `__udivsi3`, `__sdivsi3`, `__umodsi3`, `__modsi3`, `__stack_chk`, `__movmem`, `__ashl`, `__ashr`, `__lshr`.
2. **Strict libc allowlist**: Never import `fcntl`, `__get_errno_ptr`, `errno`, `ioctl`, `printf`, `snprintf`, `fprintf`, `stdout`, `stderr`, `_Files`.
3. **ELF layout**: `ELF32`, little-endian, `EM_SH (42)`, SysV `.hash` (**no `.gnu.hash`**), no `.ctors`/`.dtors`/`.init_array`/`.fini_array`, no `DT_TEXTREL`/`DF_TEXTREL`, non-executable `PT_GNU_STACK`, exact `DT_SONAME`, exact `DT_NEEDED`, exact single export per `.so`.
4. **Size ceiling**: `SDPlugin.so <= 24,576 B` (currently `~14.4 KiB`).
5. **Small QNX thread stack**: Place large frame/text buffers in static globals or persistent structs (e.g. `sdata_moip_t.rx`, `frame_buf`, `ev_tmp`, `g_snap_buf`), **never** as large stack locals.

### C. HMI Main-Thread Safety, Boot-Guard & CarPlay Coexistence (`src/core/hmi_native_b0909.c`)
1. **Thread affinity**: All reads/writes to `HmiMain` internal objects happen **exclusively** inside the `CHmiTimer` 500ms callback on the GUI main thread.
2. **Firmware matching.** B0909 needs 14 resolved symbols and compares 11 profile addresses. The B1203 family, including B1009, checks the adapter as well. A recognized B1003 Build 51 stays main-page-only. Require the correct family and verified object layout before native use. See [display gates and failure modes](docs/PLUGIN_ZH.md).
3. **Persistent boot-guard fuse (`native_try.lock`)**:
   - Written **before** `CHmiTimer::setTimer` (if write fails, abort `arm`).
   - The standard build attempts to remove the guard after a successful native operation and 130 timer ticks, nominally 65 seconds. The guard relies on timer callbacks for this interval.
   - Two incomplete starts or a malformed guard can trigger `SDATA_NATIVE_GUARD_TRIPPED`. Preserve evidence and investigate the profile and boot history before recovery. The guard does not revert the installed plugin files.
4. **Manual flags.** Honor `nobar.off` and `nosplit.off`. A CarPlay route marker alone does not establish foreground ownership. The standard menu exposes no snapshot or rescan button. Inspect fresh exported logs and the actual saved settings.
5. **Never patch `HmiMain`** and never touch `/mnt/hbdebug/cpl/` during install/uninstall.

### D. Privacy & Repo Hygiene
- Never commit personal paths (`/Users/...`), local LAN IPs, passwords, emails, VINs, `HmiMain`, or `fs0.img`.

---

## 3. Protocol, ABI & State-Machine Reference

### `include/sdata/sd_core_abi.h` (ABI v2)
- **Pages**: `50` (Main), `70` (Top-Bar 6-way radio submenu)
- **Events**: `506` (open main), `507` (open top menu)
- **Actions**: `572` toggle lang, `573` toggle splitscreen, `574` open top menu, `575..580` top slot (`OFF / WT / OIL / RPM / VOLT / FUEL`), `581` toggle background polling
- **Models**: `590..594` (5 telemetry lines), `595..598` (4 buttons), `560..565` (6 radio options), `566` (submenu hint)
- **RHMI OEM data.** Only `531` (`vehicle.tankrange`) is subscribed in the standard XML. `532` is a header constant. Check the diagnostic and native data paths for speed.

### E92 M3 S65 with MSS60 (v1.1.9)

- Match DME `0x12` on the complete 31-byte `1A 80` reply with part `07854317`, VAR `4A5A`, DIAG `0000` and supplier `56`. Reconfirm after reconnect. The [warm-engine test in #14](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/14#issuecomment-8063622361) covers one European E92 M3. Cold starts, other S65 variants and MSS65 remain unverified.
- The default map and the unchanged `e9x_m3_e60_m5_s65_s85.ini` candidate allow automatic selection. Preserve active custom rules. Only a confirmed session may reset and define the temporary F0 block on this DME. Avoid concurrent Live Monitor or INPA polling.
- Keep each acknowledged definition adjacent to its own `21 F0` read. Never share its reply across channels. Decode `5800` as signed big-endian RPM (display range 0–9,000), and `5802` coolant and `581C` oil as `(raw - 2732) / 10` °C. CIC coding and the rev limiter stay unchanged.

### Interface language (v1.1.8)

- Action `572` on row 8 cycles through **简体中文 → English → 繁體中文 → Русский → 简体中文**. Selecting Russian stores `ru` in `/mnt/hbdebug/sdata/lang.cfg`. An upgrade preserves that file. A matching `N62_TUE2` defaults to English only when the file is absent.
- Verify Cyrillic rendering on the target CIC, then restart and check the saved language. Language selection leaves vehicle coding, diagnostic polling and factory splitscreen focus unchanged.

### Diagnostic session lifetime (v1.1.2)

- Main button `68` uses action `581` and model `598`. The default for a missing `poll_bg.cfg` is `1` (background enabled). A saved `0` limits diagnostics to the main screen or its top-bar submenu. The previous display and language settings survive an upgrade.
- The shim decodes RHMI event 1 for states 50 and 70. Activation, cached data and control selection cannot establish page focus. With no page and no enabled background display, the worker closes the current session and suppresses retries, including the HSFZ fallback.
- With a background display enabled, the worker yields after a full round once the connected batch reaches five seconds. It waits about two seconds before registering again. A new foreground visit interrupts the gap. This is best-effort sharing. Use foreground-only mode when another client needs uninterrupted access.
- Run `python3 tools/build.py --host` to exercise the state handlers and diagnostic server tests, including `tests/test_polling.py`.

### Dual-Mode Bus Transport & Real-Car Lessons Learned
- Primary: QNX native channel `/dev/name/local/mtp03-out` (RX) & `mtp03-in` (TX), **GMTP v1** (`04DB`/`0BDB` device IDs + heartbeat auto-reply).
- Fallback: TCP `127.0.0.1:10200` (**MOIP 1.2**).
- **Pitfall 1 — Cold-boot race**: On real E92 B0909 hardware, `SDPlugin.so` starts at ~16.7s after power-on, whereas `CicHighAsnSecond` creates `mtp03-out` at ~34–42s. **Never permanently clear `qnx_allowed` on early open failure**; `sd_core_main.c` keeps `qnx_allowed` sticky and retries both modes each cycle (backoff capped at 3s before first connect).
- **Pitfall 2 — Transient MOST `EV_ERROR` isolation**: A single MOST FBlock error (`OpType 0x0F/0x09`) returns `-2` from `sdata_moip_recv()` and `3` from `sdata_diag_query()`. **Do NOT tear down the session on `3`**; only `-1` (transport failure) triggers reconnect.
- **MOST connector selection.** Keep the three-letter `Plugins/SDP/` directory. Use ID 17 for `B0909-500-0920E Build 84` and ID 124 for `B1003-500-0947B Build 51`. Where no HMI build is readable, require the exact L6Version and hbdata pair from `tools/make_install_usb.py`. All other builds use ID 0. Stop on a conflicting manifest or an unconfirmed existing 124. The only known coexistence exception for 124 is the stock A4AApp path. The 12-symbol Build 51 fingerprint blocks native hooks before an external profile or startup guard can take effect. Preserve `dlopen("libecpp-ne.so.4")` for `_Znwj` in `sd_plugin_shim.c`.
- **Pitfall 4 — GMTP v1 (`mtp03`) control-channel flag `b[11]`**: Offline disassembly of `CicHighAsnSecond` `CGEventDeserializer` (identical across F18, F02, and B1009) proved that `b[11]=0x00` maps to `transType=0x10` (AsyncMost/MHP), causing remote F-series ZGW (`01 03`) to bounce back a 12-byte empty frame. `sdata_moip_send()` must set `pkt[11]=0x01u` (`transType=0x00`, standard MOST Control Channel/AMS) strictly when `m->proto_gmtp` is true, while keeping TCP `10200` MOIP 1.2 and `sdata_moip_build_request()` default `out[11]=0x00u` unchanged.
- **F-series routing.** `build_tester_candidates` considers the cached registered instance, F7, FA, F4, F0 and F2, then other registered E0–FE instances. Gateway reachability and DME availability are separate. The identification logic decides when to request F150 and when the complementary F-series path applies. Preserve the difference between physical ECU address, tester instance and MOST connector ID.

### Telemetry Autoprobe & 15s Self-Healing (`src/core/telemetry.c`)
- **DME vendor auto-detection & real-car verified rules** in `sdata_pid_map_load_universal_autoprobe()` (`0x12 1A 80` `rsp[18]` / `ID_LIEF_NR`: `0x04`=Siemens/Continental, `0x08`=Bosch; `22 58 1D` permanently removed — it was exhaust cam target angle):
  - `WT`: `12, 22 F4 05` (UDS 4B) → `12, 22 40 00` off `19` (`len=47`, `siemens`) → `12, 22 40 00` off `22` (`len=43..47`, `bosch`) → `12, 22 58 05` (`len=4`, `bosch`, E89 verified) → `12, 22 43 00` (`len=4`, `bosch`)
  - `OIL`: `12, 22 F4 5C` (UDS 4B) → `12, 22 40 00` off `30` (`len=47`, `siemens`) → `12, 22 58 22` (`len=4`, `u8-60`, `bosch`) → `12, 22 44 08` (`len=5`, `s16be/10`, `any`) → `12, 22 44 02` (`len=5`, `u16be*3/4-48`, `bosch`)
  - `RPM`: `12, 22 F4 0C` (UDS 5B) → `12, 22 40 00` off `10` (`len=47`, `siemens`) → `12, 22 40 00` off `13` (`len=43..47`, `/4`, `bosch`) → `12, 22 48 07` (`len=5`, `/4`, `bosch`) → `12, 22 58 19` (`len=5`, `s16be/2`, `bosch`) → `12, 22 58 0C` (`len=4`, `*40`, `bosch`)
  - `VOLT` (`0.1V`, `90..165`): `12, 22 F4 42` (UDS 5B) → **`60, 21 21` (4B BE mV `/100`, verified idling `0x38BA = 14.5V` & ignition-on `0x2E5F = 11.8V`)** → `63, 22 17 0C` (CIC 5B mV). *(Note: `0x18 21 02` is 6HP ATF temp, permanently removed.)*
  - `FUEL` (`0.1L`, `0..1000`): **`60, 21 0A` off `8` (`U16_BE * 10 / 128`, min_len 10)** → `60, 22 D1 0D` → `60, 22 20 10`
- **Channel recovery.** The locked failure threshold is 10. A previously successful candidate can get a targeted retry after 2 seconds. A dead channel has a separate 15-second revival interval. See `sdata_autoprobe_prepare_round` and [recovery cases](docs/DATA_PATH_ZH.md) for session-specific exceptions.

### Dynamic `hmi_profile.ini` Schema (`include/sdata/hmi_profile.h`)
Use [`sdata_hmi_profile_validate`](src/core/hmi_profile.c) for the complete schema. The B0909 and B1203 families have different additional requirements. Common object offsets must be 4-byte aligned and no larger than `SDATA_HMI_MAX_OFF` (8192). Optional proxy offsets have a separate ceiling of `0x10000`. The five list vtable indices are slot numbers from 1 to 128. Passing these structural checks alone does not establish a firmware match or a supported split layout.

---

## 4. Standard Playbooks for AI Agents

### Playbook 1: Add a New CIC Firmware Profile
1. Ask the user to capture `HmiMain` or `fs0.img` using `BMW-CIC-Dump-HmiMain-USB.zip` (read-only).
2. Run `python3 tools/gen_hmi_profile.py <HmiMain|fs0.img> -o profiles/hmi_profiles/<BUILD_ID>.ini`.
3. Verify schema & alignment; do **not** commit binary dumps.
4. Check connector and profile handling in [the plugin guide](docs/PLUGIN_ZH.md). Build 51 stays main-page-only. Confirm an independent backup before changing a profile. Check the exported files themselves, since the standard copier can log an export despite a failed copy.

### Playbook 2: Add / Adjust Engine PIDs
1. Verify every request passes `sdata_diag_allowed()` and `sdata_ecu_addr_allowed()`.
2. Prefer exact `min_rsp_len` / `max_rsp_len` bounds to prevent false locking on shorter/different ECU blocks.
3. Only mark rules verified when backed by real-car multi-condition captures (cross-checked against cluster/INPA/ISTA or secondary ECUs).
4. Update `profiles/pid_maps/*.ini` and add decode + boundary tests in `tests/test_core.c`.

### Playbook 3: Modify C / SH-4 Code
1. Check SH-4 invariants (no `/` or `%` non-power-of-two, no forbidden libc, no large stack locals, `SDPlugin.so <= 24576 B`).
2. Run `python3 tools/build.py --host` (must pass 100%).
3. Run `QNX_ROOT=<toolchain_path> python3 tools/build.py --all` (runs `verify_sh4_elf.py` on all 6 ELF targets and rebuilds USB zips).
4. Never bypass `verify_sh4_elf.py`.

### Playbook 4: Diagnose Car Logs (`sdata.log` / `shim.log` / `probe_hits.txt` / `SDATA_INSTALL.log`)

| Log Token | Meaning & Next Action |
|---|---|
| `native: HMI profile matched: <name>` | Profile matched. Check the split focus and layout logs separately. |
| `native: no matching B0909 HMI profile` / `native: no matching B1203 HMI profile` | Check the exact build and validate the main page independently. |
| `native: GUARD_TRIPPED` | Inspect previous incomplete starts and the guard file. Keep the fallback active while diagnosing. |
| `native: boot-guard cleared (65s stable...)` | The timer reached its removal threshold. The log does not check the result of unlink. Confirm the guard file state separately. |
| `MERR` | Single transient MOST `EV_ERROR` (non-fatal; session kept alive). |
| `MOIP reg06 dev:` | Registry 0x06 device addresses discovered during F-series multi-tester autoprobe. |
| `MOIP raw[...]` | One-shot raw diagnostic frame dump for root-causing ZGW / GMTP protocol mismatches. |
| `DME UDS F150` | F-series read-only `22 F1 50` ECU identification result used to select MSV90/MEVD17/MSD87 rules. |
| `Fallback to TCP MOIP 1.2` | The native tester registered but engine and gateway probes stayed silent. TCP answered. Recheck engine identification before reporting support. |
| `MSS60 S65 matched` | The DME identity matched. Check for a separate F0 read for each channel. The match alone does not confirm valid readings. |
| `DDE7 UDS matched` | A recognized F-series `22 F1 50` index selects standard measurements without KWP blocks or gasoline offsets. |
| `DDE7 KWP matched` | An E-series Bosch `1A 80` variant and diagnostic index matched. Check `2C1018810547` and `2C100458`. |
| `N62_TUE2 matched` | A 31-byte DME identity matched. Expect a 55-byte `624000` reply with coolant and RPM only. |
| `M57 DDE606 matched` | The stock map matched both hardware fields on the E61 525d. Check fresh `2C10` replies in `probe_hits.txt`. The paired request reads RPM then coolant. Each can fall back independently. Active user rules override automatic selection. |
| Repeated missing data | Compare recent probe events and observed refresh times. `revive_count` is internal. The standard logs need not contain it. |
| `mtp03` open fails early then succeeds | Normal B0909 cold-boot timing (34–42s until `CicHighAsnSecond` publishes channel). |
| No new `SD116.TXT` entry | Check that the drive is writable, formatted as FAT32, and connected to the glovebox USB port with `copie_scr.sh` and `SDATA/` at the root. |
| `FAIL_LAYOUT` / `FAIL_HELPER` | Check for mixed USB versions or a missing installer. If the verification helper fails, installation stops before changing the plugin. Save `SD116.TXT`, `DONE` and `SDATA_INSTALL.log` if present. |

---

## 5. Exact Build & Verification Commands

```bash
# 1. Host unit tests + E2E MOIP simulation + Python tool tests (no SH-4 toolchain needed)
python3 tools/build.py --host

# 2. Full SH-4 QNX 6.3.2 build + ELF whitelist audit + USB packages
#    Requires freestanding sh-unknown-nto-qnx6.3.0-gcc/as/ld and the target headers in mininc/ (repository fallback included)
python3 tools/build.py --all --qnx-root /path/to/qnx-sh4-toolchain

# 3. Verify profile generator against a local B0909 dump (if available)
python3 tools/gen_hmi_profile.py /path/to/HmiMain --verify-b0909

# 4. Standalone ELF audit
python3 tools/verify_sh4_elf.py --profile sd_shim out/build/sh4_sd_shim/SDPlugin.so

# 5. Windows E-series REMOTE_HMI helper (run on Windows with .NET Framework 4.x)
tools\win_remote_hmi_helper\build_win.bat --test
```
