# BMW CIC Sport Data — Super Easy Beginner Guide (Universal for E & F-Series)

> **What this does in one sentence:**  
> It puts **5 hidden live car numbers** — **Coolant Temp, Oil Temp, Engine RPM, Battery Voltage, and Exact Fuel Level (+ stock range)** — straight onto your factory BMW CIC screen!  
> **No** OBD Bluetooth dongle, **no** phone mirroring, **no** permanent USB stick — unplug the USB drive when you're done and keep your USB port free for CarPlay.

Looking for the technical docs? → [English Technical README](README.md) · [中文超简单说明书](HUMAN_GUIDE_ZH.md) · [AI Developer Guide](AI_GUIDE.md)

---

## 1. Check 3 Quick Things First (30 Seconds)

### ① Do I have a BMW **CIC** head unit?

Look at your dashboard:
- **Wide screen** with a vertical grey menu on the left side when booted.
- **7 buttons** around the iDrive knob: `MENU`, `CD`, `RADIO`, `TEL`, `NAV`, `BACK`, `OPTION`.
- Usually **2009–2014** models (e.g., late E90/E92/E93, late E60, E70/E71, early F01/F10/F25).
- **Currently tested vehicles**: **E92 330i (N52)**, **E82 1M (N54, `M11432B`)**, **E89 Z4 28i (N20 — all 5 gauges & splitscreen real-car verified)**, **E84 X1 (N20)**, **E9x LCI / upgraded `M11432B` CIC**, **F02 (N52 / `B1009` — main page, splitscreen, speed, fuel & voltage verified)**, and **F18 (`B1203 Build 105` — main page, speed, fuel & voltage verified; `v1.1.0` engine telemetry fix pending real-car re-test)**; other E-series & F-series CIC head units are supported out of the box (main page safe mode).

### ② Will this break or brick my car?

**No!** It has **4 built-in safety shields**:

1. **Read-only only**: Like looking through glass at your gauges — it **only reads** numbers and **never writes** to your engine computer, never clears fault codes, and never flashes anything.
2. **Never modifies BMW's `HmiMain`**: The factory head unit program stays 100% untouched. This plugin lives safely inside the standard `Plugins/` folder.
3. **65-second anti-bootloop fuse**: The status-bar and splitscreen features only mark themselves "safe" after running smoothly for **65 seconds** (crossing a full minute clock tick). If anything ever crashes twice in a row on boot, the next startup automatically switches to **Safe Mode** (main page only) — **zero chance of an endless reboot loop**.
4. **15-second clean uninstall**: A separate uninstall USB package removes everything cleanly without touching CarPlay or BMW files.

### ③ The one prerequisite: `REMOTE_HMI = aktiv`

Think of this as **unlocking a little door so the head unit allows plugins to load**.

- **Already installed `bmw-cic-mmi` CarPlay?** That door is **already open**! Jump straight to **Section 2**.
- **Haven't enabled it yet?**
  - **E-series BMW**: Use a **K+DCAN cable** (for **post-03/2007 cars**, flip the switch to **disconnect pins 7 & 8**) plus the optional Windows helper `BMW-CIC-RemoteHMI-Helper.exe` in **Releases** (see [helper guide](tools/win_remote_hmi_helper/README.md)).
  - **F-series BMW**: K+DCAN cannot code F-series `HU_CIC`. Use an **ENET cable + BimmerCode or E-Sys** to set `REMOTE_HMI = aktiv`.

---

## 2. Prepare a FAT32 USB Drive

Grab a regular USB stick (**8 GB – 32 GB** works best; back up anything important because formatting wipes it) and format it as **FAT32** (NOT NTFS and NOT exFAT!):

- **Windows**: Open *This PC* → right-click the USB drive → **Format...** → choose **FAT32** → **Start**.
- **Mac**: Open **Disk Utility** (`Cmd + Space`, type *Disk Utility*) → select your USB drive on the left → click **Erase** → choose **MS-DOS (FAT)** (Scheme: *Master Boot Record*) → **Erase**.

---

## 3. Install in 5 Super Easy Steps

### Step 1: Download and **unzip directly onto the USB root**

Open **Releases** on the right side of this GitHub page and download **`BMW-CIC-SportData-Install.zip`**.  
You can upgrade directly to v1.1.11 from standard v1.1.3 through v1.1.10 (including v1.1.5 Hotfix 1), RightFocus Test3 or v1.1.8-I14T1. Copy `copie_scr.sh` and the entire `SDATA/` folder from the same ZIP to the root of the USB drive.

```text
✅ RIGHT (you see copie_scr.sh and SDATA as soon as you open the USB):
USB_ROOT/
├── copie_scr.sh
└── SDATA/

❌ WRONG #1 (do NOT wrap them in an extra folder):
USB_ROOT/
└── BMW-CIC-SportData-Install/
    ├── copie_scr.sh
    └── SDATA/

❌ WRONG #2 (do NOT copy the .zip file without unzipping):
USB_ROOT/
└── BMW-CIC-SportData-Install.zip
```

### Step 2: Turn ignition ON and wait for the main menu

Wait until your BMW screen has **completely finished booting** to the normal main menu before plugging anything in.

### Step 3: Plug into the **GLOVEBOX** USB port

> **Very important!** Use the USB port **inside the passenger glovebox** — **NOT** the USB port in the center armrest!

### Step 4. Wait for firmware detection and installation

Nothing scary pops up on screen — that's normal.  
Keep power stable. Some early systems take longer to identify the firmware. The CIC reboots if files changed and skips the reboot if the installation is already up to date.

- Wait for the restart to finish and USB activity to stop before removing the drive.
- In `SD116.TXT` at the root of the drive, find the last `SD116 START`. `INSTALLED_REBOOTING` means an update was written. `UP_TO_DATE_NO_REBOOT` means the files matched on that pass. Both can appear after a second scan.
- If there is no new record, check the USB root, format, write access and glovebox port. `FAIL_LAYOUT` means the matching `SDATA/install.sh` is missing. `FAIL_HELPER` means verification could not start. Extract the same complete ZIP to a clean drive and try again.
- Check the USB drive on a computer. `OK` in `DONE` confirms the file checks passed. Confirm the menu entry on the CIC.
- Look for `HMI build=` in `SDATA_INSTALL.log`. Expect `connector id=17` on `B0909-500-0920E Build 84`, `124` on `B1003-500-0947B Build 51` and `0` otherwise. If you see `FAIL_B0909_BUILD`, `FAIL_ID17_IN_USE`, `FAIL_ID124_IN_USE` or `FAIL_B1003_BUILD`, keep the log and check the firmware and existing plugins before retrying.
- H09232A needs a readable head unit build. An existing ID 17 is protected if the build is unknown. I10244A needs a live Build 51 banner and matching hbdata. Do not install over a third-party bundle.
- *Optional manual reboot*: Place an empty file named `noreboot.off` inside `SDATA/` to skip auto-reboot.

### Step 5: Enjoy!

Go to: **Vehicle Information → Sport Data**.  
All 5 live numbers are ready to go!

---

## 4. What Each Button Does

| Metric | What it means | Typical warm-engine range |
|---|---|---|
| **Coolant Temp** | Engine coolant temperature | ~`85–108°C` (N52 often `95–105°C`) |
| **Oil Temp** | Engine oil temperature | ~`85–115°C` |
| **RPM** | Engine revolutions per minute | Idle ~`600–800 rpm` |
| **Voltage** | Battery / alternator voltage | Running ~`13.8–14.8 V`, ignition ON ~`11.8–12.6 V` |
| **Fuel** | Exact remaining fuel + stock range | To `0.1 L`, with OEM `km` range in parentheses |

- **Temperature status and speed** appear next to coolant temperature and voltage respectively. The status can be **Cold**, **Warmup**, **Ready** or **Hot!**. Oil temperature, RPM and speed show the current reading only.
- **Status Bar (Top Slot)**: Pick **1 of 6** options (Off / Coolant / Oil / RPM / Voltage / Fuel) to display right next to the clock, flicker-free.
- **Right splitscreen** requires a supported CIC layout. Leave the factory split screen on and enable **Splitscreen** in Sport Data.
  - If the right pane already shows trip data, stay on the left. The five readings appear under the original **Trip computer** title.
  - If you see a map or another view, push the controller right, choose **Splitscreen content → Sport Data** and push left to return. If the menu still says **Trip computer**, select that entry. Only the menu item changes its name.
  - Turn **Splitscreen** off in Sport Data to restore the trip readings. The pane stays open. The next time you open the menu, the item reads **Trip computer** again.
- **Language** is on row 8 of the Sport Data main page. Each press advances one step through **简体中文 → English → 繁體中文 → Русский → 简体中文**. Your choice survives restarts and upgrades.
  - From English, press twice for Russian. If the CIC font shows squares instead of Cyrillic letters, press twice more on row 8 to return to English. An E70 with a matching `N62_TUE2` defaults to English until you save a preference.
- **Background polling** appears below **Language**. Scroll down to find it.
  - **Off** keeps diagnostics idle until you open Sport Data. Leave the page before opening CIC Live Monitor, BMW Diagnostics or another diagnostic app. The top bar and split pane stop showing Sport Data outside the page. Your display choices are saved.
  - **On** (default) keeps data available for either display. The app briefly releases the connection between batches, so updates can pause. Other apps may still encounter contention. With both displays disabled, Sport Data disconnects on exit in either mode.
  - The CIC remembers this setting after a restart.
- **F10 523i and 535d**. If the native gateway stays silent, Sport Data tries the CIC’s local TCP connection automatically. A responsive gateway can still lack individual readings. On units without Chinese fonts, use row 8 to select English.
- **E92 M3 (S65)**. Leave `pid_map.ini` at its default. A matching MSS60 automatically supplies coolant temperature, oil temperature and RPM. The 0–9,000 rpm display range leaves the rev limiter and CIC coding unchanged. To avoid conflicts over the temporary measurement block, stop Live Monitor and INPA before polling. The [test in #14](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/14#issuecomment-8063622361) covers one European car with a warm engine. Cold starts remain untested.
- **Diesel models**. Leave the default `pid_map.ini` in place for automatic detection. Supported E-series DDE7 units use the X1 E84 20d measurement blocks. F-series diesels use supported standard readings. Active custom maps take priority. A missing value shows `--`.
- **E70 X5 4.8i N62_TUE2**. Check the main page for coolant and RPM on a matching ECU. The oil field stays blank. On B1107 Build 11, the two missing-profile messages are expected. The top bar and split screen keep their factory displays.
- **E60 530Li B1003 Build 51** also uses only the main page. Keep the existing HMI profile and startup guard in place.
- **E61 525d, M57 ([#9](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/9))**. Keep the default `pid_map.ini`. A matching DDE606 selects the new readings automatically. Active custom rules take priority. On B1107 Build 11, check the main Sport Data page. The factory clock and split pane stay unchanged. If a reading is missing, insert the same installer again after using the new version and check the newest `SDATA_EXPORT/sdata.log` and `probe_hits.txt`. Remove vehicle identifiers before sharing logs.
- **CarPlay**: Fully compatible — when CarPlay is active, this plugin politely steps aside from the top bar.

---

## 5. Missing the Status Bar / Splitscreen on Your Firmware?

Don't worry — **that's the safety guard protecting you!**  
Right now, **B0909 (`CIC.C0D`)**, **B1009 (`K10234C`)**, and **late `CIC.C1A` (`B1203 Build 72 / Build 105`)** have status-bar and splitscreen profiles built in. On other firmware builds (e.g., C08 / C0A / C13 / C16), the **main page still works 100%**, and a matching profile can enable the status bar. The split pane keeps its stock behavior until the new layout is supported in code. To generate a profile, follow these steps.

1. Download **`BMW-CIC-Dump-HmiMain-USB.zip`** from Releases and unzip it to a FAT32 USB drive with **at least 200 MB free**.
2. Plug it into the **glovebox USB port** and wait until the LED stops blinking:
   - Newer CIC builds copy `HmiMain` in **~15–30 seconds**.
   - Early CIC builds automatically fall back to dumping the 128 MB `fs0.img` (**~1–2 minutes** — do **not** unplug early!).
   - Confirm `DONE` contains `OK` on your PC.
3. Run:
   ```bash
   python3 tools/gen_hmi_profile.py CIC_HMIMAIN_DUMP/HmiMain -o hmi_profile.ini
   # or if fs0.img was exported:
   python3 tools/gen_hmi_profile.py CIC_HMIMAIN_DUMP/fs0.img -o hmi_profile.ini
   ```
   Copy `hmi_profile.ini` into `SDATA/` on your installer USB and run the install again. Feel free to open a PR to share it with other owners!

---

## 6. Clean Uninstall (15 Seconds — Force-Clean)

Use the updated **force-clean** uninstaller whenever you want to remove Sport Data or clear a residual **`Core missing: /mnt/hbdebug/sdata`** menu left by an older uninstaller:

1. Download the latest **`BMW-CIC-SportData-Uninstall.zip`** from Releases.
2. Unzip it to the **root** of a FAT32 USB drive (you should see `copie_scr.sh` and `SDATA_UNINSTALL/`).
3. With CIC booted, plug into the **glovebox USB port** and wait **15–20 seconds** — CIC will **automatically go black and reboot** (no need to hold the volume knob for 25 seconds). Unplug the USB drive anytime once the BMW logo comes back!
   - Clears `555` read-only permissions, prioritizes deleting `SDPlugin.manifest` / `SDPlugin.xml` (so any residual menu disappears on reboot), and cleans SportData-only `hmigen` cache files. If `SDPlugin.so` is busy (`EBUSY`) while `HmiMain` is running, **plug the same USB drive once more after reboot** to clear the leftover `.so` shell.
   - Logs and configs are automatically backed up to `SDATA_EXPORT/`, and reboot is skipped if already clean (no reboot loop).
   - *Optional manual reboot*: Place an empty file named `noreboot.off` inside `SDATA_UNINSTALL/` to disable auto-reboot.

CarPlay (`CPL`), Android Auto (`AAP`), and all stock BMW files stay completely untouched.

---

## 7. Quick Troubleshooting FAQ

- **I don't see "Sport Data" after rebooting.**  
  Check 3 things: (1) Are `copie_scr.sh` and `SDATA/` directly at the USB root (no extra folder, not zipped)? (2) Does `DONE` on the USB say `OK`? (3) Is `REMOTE_HMI = aktiv` coded on your CIC?
- **All 5 numbers show `--`.**  
  Right after boot, the head unit's internal bus takes **~35–45 seconds** to wake up — wait a moment. Some engine values only appear when the engine is actually running. Occasional bus hiccups self-recover automatically within **15 seconds**.
- **Do I need a separate engine template?**
  Most cars use automatic detection. The matching E92 M3 also works with the original, unmodified `e9x_m3_e60_m5_s65_s85.ini` template. Active custom rules take priority. To replace a custom map, back it up, run the uninstaller, copy your chosen file from `profiles/pid_maps/` to `SDATA/pid_map.ini` on the installer USB and reinstall.
- **Is it free?**  
  **100% free for personal car owners!** Selling USB drives or charging installation/activation fees is strictly forbidden under [LICENSE](LICENSE) (`MITNC-NC-1.0` — non-commercial, Anthropic/Claude excluded).
