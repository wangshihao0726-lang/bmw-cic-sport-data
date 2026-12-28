# Changelog / 更新日志

## v1.1.11 (2026-12-28) — 发动机读数恢复和安装识别 / Engine data recovery and installation checks

- #13 的 N47 DDE7 在启动时应答较晚会重新识别。仪表仍在线、DDE7 KWP 读数持续超时，或原本正常的 Siemens 224000 三项读数连续三轮失败时，尝试沿原通道重连。两类恢复共用 30 秒间隔，失效读数仍显示空值。
- #10、#17 修正 B1003 Build 51 版本文件首尾空白和 CRLF 的处理。I10244A 需同时核对主机 Build 51 和完整的 hbdata 版本。保留 ID 124，仅启用主页。H09232A 或已装 ID 17 而主机版本未知时停止安装。
- 仅用于标准版。#20 的第三方整合版另用专包。沿用原分屏焦点和诊断限制。离线模拟和安装测试通过，仍需车主实测。

- Retry late N47 DDE7 identification (#13). Reopen the current route if KWP reads time out repeatedly while the cluster still responds, or if the previously working Siemens 224000 block fails for all three readings in three consecutive rounds with a responsive cluster. The two paths share a 30-second cooldown. Stale samples still expire.
- Handle whitespace and CRLF in B1003 Build 51 version files (#10, #17). I10244A needs both a live Build 51 banner and an exact hbdata match. Build 51 keeps ID 124 and the main page only. Stop on an unknown build with H09232A or an installed ID 17.
- Standard installations only. The third-party integration in #20 requires its own package. Split-screen focus and diagnostic restrictions remain unchanged. Tested offline with simulated responses and installer fixtures. In-car confirmation is pending.

## v1.1.10 (2026-12-25) — 俄语主页排版 / Russian main page

- 针对 [#11 车主](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/11#issuecomment-8064095295)反馈的 8.8 英寸屏幕截字问题，缩短了俄语主页的水温状态、油量与续航两行文字，以及顶栏和分屏缺少配置时的提示。车主已确认 v1.1.8 俄文和读数正常，新排版待实车确认。
- v1.1.8 和 v1.1.9 可直接覆盖升级，保留语言设置。数据采集、分屏焦点和 B1107 Build 11 默认仅使用主页的行为均不变。

- Shortened the Russian coolant status, fuel and range row, and both missing-profile messages for the top bar and split screen. The [E70 owner in #11](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/11#issuecomment-8064095295) confirmed Cyrillic text and live readings in v1.1.8. The revised layout still needs a check on the 8.8-inch screen.
- Upgrade directly from v1.1.8 or v1.1.9 and keep your language setting. Data collection and split-screen focus are unchanged. B1107 Build 11 still uses the main page only by default.

## v1.1.9 (2026-12-25) — E92 M3 S65 / MSS60

- 通用版新增 E92 M3 的 MSS60 适配。匹配 [#14 实测车辆](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/14#issuecomment-8063622361)的发动机电脑后，自动读取转速、冷却水温和机油温度。转速显示范围为 0–9000 rpm，原车限转和编码保持不变。
- 可直接覆盖 v1.1.8 和 v1.1.8-I14T1。默认配置或原样的 S65/S85 候选模板均可自动识别，手动修改并启用的有效规则优先。每次重新连接时核对身份，三项读数分别确认，防止错用上一项响应。
- 车主已在一台欧规 E92 M3 上验证测试版的暖机读数。冷启动和其他 MSS60 版本待验证。MSS65 不在本次新增适配范围内。请勿同时使用其他软件采集同一临时测量块。

- The standard installer now reads RPM, coolant temperature and engine oil temperature on the E92 M3 with the matching MSS60 identity. The display accepts 0–9,000 rpm. The rev limiter and vehicle coding are unchanged.
- Update in place from v1.1.8 or v1.1.8-I14T1. Automatic detection works with the default map or the unmodified S65/S85 template. Active custom rules take priority. Each connection reconfirms the engine identity and each reading uses a separate acknowledged measurement.
- The owner in [#14](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/14#issuecomment-8063622361) confirmed warm-engine readings on one European E92 M3 with the test build. Cold starts and other MSS60 variants are unverified. This update does not add MSS65 support. Avoid running other diagnostic clients that use the same temporary measurement block.

## v1.1.8 (2026-12-25) — 标准版新增俄语 / Russian UI in the standard installer

- 在 Sport Data 主页第 8 行选择 **Русский**。从英文按两次即可切换，选择会以 `ru` 保存到 `lang.cfg`。可直接覆盖旧标准版，保留原有语言设置。安装记录仍在 `SD116.TXT`。
- 车辆编码、诊断采集和原厂分屏焦点逻辑保持不变。俄语需要 CIC 字库支持西里尔字母，待实车验证。

- To select **Русский** from English, press row 8 twice on the Sport Data main page. Sport Data saves `ru` in `lang.cfg`. Upgrading in place preserves your language setting and continues to log installation status in `SD116.TXT`.
- Vehicle coding, diagnostics and factory splitscreen focus are unchanged. Russian requires a CIC font with Cyrillic characters. In-car verification is pending.

## v1.1.7 (2026-12-25) — 超强效一键无损卸载包 / Force-Clean Uninstaller

- 升级 `BMW-CIC-SportData-Uninstall.zip` 为**超强效一键无损卸载包**，专治旧版卸载或误删 `/mnt/hbdebug/sdata` 后残留 `Core missing: /mnt/hbdebug/sdata` 菜单的问题。
- 新增 4 步强效清理：先解除 `555` 只读权限位 → 优先删除 `SDPlugin.manifest` 与 `SDPlugin.xml`（重启后菜单立即消失）→ 对运行中 `HmiMain` 占用 `SDPlugin.so` 报 `EBUSY` 的情况容错不中断（尝试重命名 `.SDPlugin.so.del`，重启后再插一次可清净空壳）→ 清理 `/usr/Hmi/data/rw/hmigen` 下 SportData 缓存。
- 扫描覆盖 `/mnt/EFS_RO`、`/usr/Hmi`、`/mnt/hbuser` 与 `/mnt/hbdata` 全部插件目录，新增 `mount` 动态解析设备与完整诊断输出；USB 挂载探测扩展至 `/fs/usb0..4` 与 `/mnt/umass*`，并保留 `native_try.lock` / `poll_bg.cfg` 备份、已干净不循环重启防呆及 `noreboot.off` 选项。
- 严格保护 `CPL`、`AAP`、`A4AApp`、`PIM`、`TerminalUIApp`、`/mnt/hbdebug/cpl` 与所有原厂文件。已通过宿主机 4 场景卸载仿真回归测试（正常 `555` 全清、`Core missing` + `EBUSY`、重启后二插清壳、已干净不重启），核心插件逻辑与 `v1.1.6` 保持一致。

- Upgraded `BMW-CIC-SportData-Uninstall.zip` to the **force-clean uninstaller**, specifically handling residual `Core missing: /mnt/hbdebug/sdata` menus left behind when `/mnt/hbdebug/sdata` was removed while `Plugins/SDP` remained.
- Added a 4-step safe removal flow: clear read-only `555` permissions, prioritize deleting `SDPlugin.manifest` and `SDPlugin.xml` (clears the menu on reboot), handle `EBUSY` gracefully on an in-use `SDPlugin.so` (attempts renaming to `.SDPlugin.so.del`; plug the USB once more after reboot to clear the leftover shell), and remove SportData-only cache files under `/usr/Hmi/data/rw/hmigen`.
- Scans all known plugin roots (`/mnt/EFS_RO`, `/usr/Hmi`, `/mnt/hbuser`, `/mnt/hbdata`) with dynamic `mount` device parsing and full diagnostics; expands USB probe paths to `/fs/usb0..4` and `/mnt/umass*`; preserves `native_try.lock` / `poll_bg.cfg` backups, the already-clean no-reboot guard, and `noreboot.off`.
- Strictly protects `CPL`, `AAP`, `A4AApp`, `PIM`, `TerminalUIApp`, `/mnt/hbdebug/cpl`, and all stock BMW files. Verified across 4 host-side sandbox regression scenarios (`555` full clean, `Core missing` + `EBUSY`, second plug after reboot, and already-clean no-reboot). Core plugin binaries remain functionally identical to `v1.1.6`.

## v1.1.6 (2026-12-24) — 海外 F10、柴油适配与分屏菜单 / F10 gateways, diesel readings and splitscreen

- 合入 #3 和 #4 的海外 F10 诊断通道回退，减少重复界面刷新。已识别的 F 系柴油电脑使用标准读数，535d 的实际覆盖范围仍待回传确认。
- 合入 #2 X1 E84 20d 等匹配的 E 系 DDE7 读数，以及 #11 E70 N62_TUE2 水温、转速。#10 E60 B1003 Build 51 自动选 ID 124，仅支持主页。保留有效的自定义标定。
- 在支持的车机上开启 Sport Data 的「右侧分屏」后，「分屏显示内容」里的「旅程电脑」改名为 **Sport Data**。右侧标题仍为「旅程电脑」，焦点由 iDrive 管理。关闭后恢复原车菜单名称和旅程数据。
- RightFocus Test3 已通过实车测试。合并后的 v1.1.6 仍待实车复验。保留 v1.1.5 Hotfix 1 的断线重连、固定分屏读数保护和 M57 DDE606 适配。
- 可直接覆盖安装 v1.1.5（含 Hotfix 1）或 RightFocus Test3。请查看 U 盘根目录 `SD116.TXT` 的最后一段记录。

- Added the overseas F10 local TCP fallback from #3 and #4 and reduced duplicate UI updates. Recognized F-series diesels use standard readings. 535d coverage still needs an in-car check.
- Added readings for matching E-series DDE7 units including X1 E84 20d (#2), and coolant and RPM for E70 N62_TUE2 (#11). B1003 Build 51 (#10) uses ID 124 and the main page only. Active custom maps take priority.
- On supported CIC units, enabling the overlay changes **Trip computer** to **Sport Data** only in the **Splitscreen content** menu. The pane title stays **Trip computer** and iDrive controls focus. Turning the overlay off restores the menu label and trip readings.
- RightFocus Test3 passed an in-car test. The merged v1.1.6 build still needs an in-car check. It retains automatic reconnection, stable pinned readings and M57 DDE606 support from v1.1.5 Hotfix 1.
- Install directly over v1.1.5, including Hotfix 1, or RightFocus Test3. Check the last entry in `SD116.TXT` at the root of the USB drive.

## v1.1.5 Hotfix 1 (2026-12-24)

- 针对 E92 330i 行驶中丢失读数的反馈，自动重试曾经读到的项目。发动机和仪表连续多轮同时失联时尝试重连。过期的值仍显示为横杠。
- 右侧固定显示时，阻止原车旅程数据短暂盖住五行读数。保留原车「旅程电脑」名称、左右切换和内容选择。上述两项更新已通过模拟测试，仍待实车确认。
- 原版 v1.1.5 用户可重新下载同名安装包直接覆盖。车主在 [#9](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/9#issuecomment-8028837571) 的实拍图中已显示水温、油温和转速。

- Retry previously working readings after a dropout. Reconnect after sustained loss of both engine and cluster readings. Expired values still show dashes.
- Protect the five pinned values from factory trip refreshes. Keep the stock Trip computer title, focus and content picker. Both fixes have passed simulation and await in-car verification.
- Download the updated installer to upgrade directly from the original v1.1.5. The owner in [#9](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/9#issuecomment-8028837571) shared a photo showing coolant, oil and RPM.

## v1.1.5 (2026-12-24) — 分屏焦点与 E61 525d / Right pane and E61 525d

- 沿用实车验证过的 Test1 分屏逻辑。开启右侧显示后，iDrive 继续管理焦点，菜单和标题均保留「旅程电脑」。关闭后恢复原车旅程数据。
- 修复 [#9](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/9) 中无效填充值被当作 143°C 水温的问题。默认配置识别这台 E61 525d 的 M57 DDE606，读取水温、机油温度、转速和车速。保留原有电压、油量和自定义标定。原始日志回放已消除误报，新读数已通过模拟测试，待实车核对。
- 可直接覆盖 v1.1.3、v1.1.4 或分屏测试版。新安装记录在 `SD115.TXT`。

- iDrive manages focus and keeps the Trip computer menu and title. One vehicle test confirmed that the Test1 fix lets the controller return left. Turning the overlay off restores the stock trip data.
- Fix the false 143°C coolant reading from padding in [#9](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/9). With the default map, the matching M57 DDE606 uses dedicated coolant, oil, RPM and speed readings. Voltage, fuel and existing custom maps are preserved. Recorded responses verified the false reading fix. The new measurements passed simulation and await in-car confirmation.
- Upgrade directly from v1.1.3, v1.1.4 or a split-screen test build. Installation status goes to `SD115.TXT`.

## v1.1.4 (2026-12-24) — 右侧分屏与安装状态 / Split screen and USB installation

- 关闭 Sport Data 右侧分屏后恢复原车旅程数据。重新开启时保留左侧焦点，五项读数自动恢复。已在一台实车上验证这两个切换动作。
- 安装器为 `B0909-500-0920E Build 84` 自动选择 MOST ID 17，其他或未知版本使用 ID 0。若 17 已被其他插件占用，则停止安装。
- 将 `copie_scr.sh` 和整个 `SDATA/` 放在 FAT32 U 盘根目录。安装器最多查找三次，运行记录追加到 `SD114.TXT`。校验工具缺失或自检失败时停止更新。可从 v1.1.3 直接升级，保留自定义标定和显示设置。
- Turning Sport Data off restores the trip computer. Turning it back on restores the five readings without opening the chooser or moving focus. An in-car test confirmed both transitions on one CIC.
- The installer selects MOST ID 17 for `B0909-500-0920E Build 84` and ID 0 for other or unknown builds. It stops if another plugin already occupies ID 17 on the affected build.
- Extract `copie_scr.sh` and `SDATA/` together to the FAT32 USB root. The installer looks for the package up to three times and appends each run to `SD114.TXT`. A missing or failed verification helper stops the update. Upgrades from v1.1.3 keep custom calibration and display settings.

## v1.1.3 (2026-12-24) — Live readings / 实时读数

- [#2](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/2) 去掉油温、引擎转速和车速后的行程峰值，快照不再记录峰值。保留水温旁的「冷车」「暖机」「就绪」「高温！」状态、实时车速和续航里程。
- Removed the trip peak suffixes from oil temperature, RPM and speed, and removed peak tracking from snapshots. The coolant status (including **Ready**), live speed and remaining range stay visible when available.
- 可直接覆盖 v1.1.2，保留原有标定、后台采集和显示设置。Install over v1.1.2 to preserve custom calibration, polling and display preferences.

## v1.1.2 (2026-12-24) — Background polling / 后台数据采集

- [#8](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/8) 新增「后台数据采集」开关，默认开启。关闭后只在 Sport Data 页面内采集，退出释放诊断连接。开关状态保存在车机上。
- 保留 v1.1.1 的分屏修复。后台按批次让出连接。顶栏和分屏同时关闭时，退出页面会停止采集。已完成模拟测试，F10 535d 实车兼容性待确认。
- Added **Background polling** below Language. Choose **Off** to connect only while viewing Sport Data and release the session on exit. The preference persists across restarts.
- **On** remains the default. Background batches leave brief gaps for other clients. With both displays disabled the session closes on exit in either mode. Includes the v1.1.1 splitscreen fix. Tested in simulation, pending F10 535d verification.

## v1.1.1 (2026-12-23) — Splitscreen focus and trip display / 分屏焦点与旅程电脑恢复

- **热修 1** 修复了选中 Sport Data 并退回左侧后右侧仍显示旅程电脑的问题。现在会检查选择菜单的父控件是否可见。已安装早期 v1.1.1 的车主请重新下载安装包并直接覆盖，无需卸载。待实车验证。
- **Hotfix 1** checks the visibility of the chooser's parent so a hidden menu no longer blocks Sport Data when focus returns to the left. If you installed the earlier v1.1.1, download the installer again and install over it. In-car verification is pending.

- 分屏修复待实车验证。右推或选择内容时暂停写入遥测，关闭插件分屏时请求原厂旅程电脑重绘五行数据。手动从关闭切到开启时请求打开原厂选择菜单。仅四个已核对的内置固件布局启用此功能，其他布局保留原厂分屏。
- The splitscreen fix awaits in-car testing. Telemetry yields to iDrive while the right pane or chooser has focus. Switching the overlay off requests a redraw of all five trip rows. Manually switching it back on requests the stock chooser. Only the four checked built-in firmware layouts enable the overlay. Other layouts keep the stock panel.

## v1.1.0 (2026-12-23) — F-Series Native mtp03 UDS Telemetry, GMTP Control Channel Fix & Built-in B1009 (K10234C) / F 系原生 mtp03 UDS 引擎遥测、GMTP 控制通道修复与内置 B1009 (K10234C)

### 中文说明
- **根因修复：GMTP v1 (`mtp03`) 控制通道标志位 `b[11]=0x01`**：
  - 经离线反汇编 F18 / F02 / B1009 固件 `CicHighAsnSecond` `CGEventDeserializer` 及官方 MTP 客户端机器码实证：`b[11]=0x00` 被映射为 `transType=0x10`（AsyncMost/MHP），导致远端 ZGW (`01 03`) 弹回 12B 空帧；设为 `b[11]=0x01` 后正确映射为 `transType=0x00`（标准 MOST Control Channel/AMS）。
  - 仅对 `m->proto_gmtp` 生效，TCP `10200` MOIP 1.2 及 `sdata_moip_build_request()` 默认 `out[11]=0x00u` 保持不变。
- **F 系原生 `mtp03` + 只读 UDS 引擎遥测体系（F02 MSV90 / F18 & F10 MEVD17.2 / MEVD17.2.4 / MSD87）**：
  - 新增 F 系安全只读多 Tester 自动探路（解析并打印完整 `registry 06:` 设备列表，按 `F7 -> FA -> F4 -> 注册表动态地址` 轮试并锁定可达路由）。
  - 支持 `22 F1 50` ECU 识别（含预防性修复：即使 `1A 80` 正响应带 vendor，在 F 系非默认 Tester 路由下仍补发 1 次只读 `22 F1 50` 激活专属模板）、`22 40 00` 通用帧长解析，以及只读白名单允许的 UDS RAM 动态块 `2C 03 F3 03 -> 2C 01 F3 03 44 02 01 02 -> 22 F3 03` 机油温度读取（单步 NRC 31 不踢断会话）。
  - 增强一次性黑匣子诊断日志（`MOIP reg06 dev:`、`MOIP raw[...]`、`DME UDS F150`），零刷屏。
- **内置 `B1009-500-1023AJ-Build100`（`K10234C`）原生顶栏时钟槽与右侧分屏 Profile**：
  - 扩展 `tools/gen_hmi_profile.py` 与 `src/core/hmi_profile.c` / `hmi_native_b0909.c`，开箱内置 `B1009-500-1023AJ-Build100`（覆盖 F02 N52 与同固件 `3407-12FA` 等车型），并附带 `profiles/hmi_profiles/B1009-500-1023AJ-Build100.ini`。
- **测试加固与验证状态（诚实说明）**：
  - `tests/test_e2e_moip.py` 新增 `FakeMoipServer` 严格断言 `frame[11]==0x00`、`FakeGmtpB0909Server` / `FakeFSeriesServer` 严格断言 `b[11]==0x01`（否则回放 F02 实车 12B 空帧），以及 `F02-MSV90-1A80-OK-STILL-F150` 回归用例。
  - **实车验证边界**：E 系 `B0909`（E92 330i N52）、`B1203 Build 72`（E89 Z4 28i N20 全功能 / E82 1M 主页+分屏）保持 100% 零退化；F02（N52/`B1009`）已实车验证主页面、右侧分屏、车速、油量与电压，F18（`B1203 Build 105`）已实车验证主页面、车速、油量与电压；两台 F 系车型的引擎水温/油温/转速（`b[11]=0x01` + F 系 UDS 遥测）已完成固件机器码实证与全量 Mock 回归，**待实车复验**。
  - `SDPlugin.so` 体积精确保持 `14,096 B` 不变，严格只读白名单、65 秒防重启锁及 `bmw-cic-mmi` CarPlay/AA 共存保持不变。

### English
- **Root-cause fix: GMTP v1 (`mtp03`) control-channel flag `b[11]=0x01`**:
  - Offline disassembly of `CicHighAsnSecond` `CGEventDeserializer` (identical across F18, F02, and B1009 firmware) and the stock QNX MTP client confirmed that `b[11]=0x00` maps to `transType=0x10` (AsyncMost/MHP), causing the remote ZGW (`01 03`) to bounce back a 12-byte empty frame. Setting `b[11]=0x01` maps to `transType=0x00` (standard MOST Control Channel/AMS).
  - Applied strictly when `m->proto_gmtp` is set; TCP `10200` MOIP 1.2 and `sdata_moip_build_request()` default `out[11]=0x00u` remain unchanged.
- **F-series native `mtp03` + read-only UDS engine telemetry (F02 MSV90 / F18 & F10 MEVD17.2 / MEVD17.2.4 / MSD87)**:
  - Adds safe read-only multi-tester autoprobe (logs the full `registry 06:` device table, probes `F7 -> FA -> F4 -> registered addresses`, and locks onto the reachable route).
  - Adds `22 F1 50` ECU identification (including a preventive fix that always issues one read-only `22 F1 50` on non-default F-series tester routes even when `1A 80` already reported a vendor), generalized `22 40 00` frame-length handling, and allowlisted read-only UDS dynamic RAM block `2C 03 F3 03 -> 2C 01 F3 03 44 02 01 02 -> 22 F3 03` oil-temp polling (single-step NRC 31 does not break the session).
  - Adds one-shot black-box diagnostics (`MOIP reg06 dev:`, `MOIP raw[...]`, `DME UDS F150`) with zero log spam.
- **Built-in `B1009-500-1023AJ-Build100` (`K10234C`) status-bar & splitscreen profile**:
  - Extended `tools/gen_hmi_profile.py`, `src/core/hmi_profile.c`, and `src/core/hmi_native_b0909.c` to bundle `B1009-500-1023AJ-Build100` out of the box (covering F02 N52 and matching `K10234C` builds), with `profiles/hmi_profiles/B1009-500-1023AJ-Build100.ini` checked in.
- **Test hardening & honest verification status**:
  - `tests/test_e2e_moip.py` strictly asserts `frame[11]==0x00` on `FakeMoipServer`, `b[11]==0x01` on `FakeGmtpB0909Server` / `FakeFSeriesServer` (returning the real F02 12B empty frame otherwise), and adds `F02-MSV90-1A80-OK-STILL-F150`.
  - **Verification boundaries**: E-series `B0909` (E92 330i N52) and `B1203 Build 72` (E89 Z4 28i N20 full / E82 1M main+split) preserve 100% zero regression. F02 (N52/`B1009`) has real-car verification for main page, right splitscreen, speed, fuel, and voltage; F18 (`B1203 Build 105`) has real-car verification for main page, speed, fuel, and voltage. Engine coolant/oil/RPM on both F-series vehicles via `b[11]=0x01` + native UDS telemetry are verified by firmware disassembly and full Mock E2E regression, **pending real-car re-test**.
  - `SDPlugin.so` stays at `14,096 B`; strict read-only allowlist, 65s boot-guard lock, and `bmw-cic-mmi` CarPlay/AA coexistence are unchanged.

---

## v1.0.5 (2026-12-23) — F-Series B1203/CDS, Warmup & Peaks, Auto-Reboot Installer & Traditional Chinese / F 系 B1203/CDS、热车峰值、自动重启安装与繁體中文

### 中文说明
- **F 系与后期 `CIC.C1A (B1203-490-1215A Build 105)` 原生支持**：
  - 内置 Build 105 Profile，新增受 65 秒防重启锁保护的原生 CDS 遥测源（车速、油量、电瓶电压已实车跑通）。
  - 新增无侵入 `CFktIDs` 12-bit FunctionID 解码器、17-word 克隆虚表 `onMessage` 只读被动观察钩子（`CEngineTemperature` / `CEngineSpeed`）与单次 CDS 诊断日志（零刷屏，关机安全还原），并补齐 `gen_hmi_profile.py` 自动提取与旧版 `.ini` 向后兼容。
  - 新增 `probe_hits.txt` 重复超时日志限流保护，以及只读 HSFZ 探针工具。
- **热车状态机、实时车速与行程峰值**：
  - 新增纯软件热车状态（冷车/热车中/已热车）、行程峰值记忆（瞬时超时不清零）、E/F 系实时车速（`22 F4 0D` / `CCarSpeed2`）及右侧分屏动态标题。
- **一键自动重启 U 盘安装/卸载流程**：
  - 通过临时 `/tmp/sdata_helper`（严格 SH-4 ELF 白名单校验 + `sysmgr_reboot`，零 NOR/HDD 残留）实现插拔自动校验并重启生效。
  - 内置 `UP_TO_DATE_NO_REBOOT` 防循环重启保护、仅核心升级跳过 NOR 挂载及 `noreboot.off` 手动关闭开关。
- **多语言新增繁體中文 (`zh-TW`)**：
  - 主界面与右侧分屏全面支持 **简体中文 / English / 繁體中文** 三语循环切换，支持 `lang.cfg` 持久化（`tw` / `zh-TW` / `zh-HK` / `zh-Hant`）。
- **实车验证与零退化**：
  - 补齐 **E89 Z4 28i (N20)** 实车全量遥测与分屏验证记录。
  - 100% 保持 B0909 (`CIC.C0D`)、B1203 Build 72 与 `bmw-cic-mmi` (CarPlay/AA) 零退化，`SDPlugin.so`（`14,096 B`）保持原样不变。

### English
- **F-series & late `CIC.C1A (B1203-490-1215A Build 105)` native support**:
  - Built-in Build 105 profile and boot-guarded (65s lock) native CDS telemetry source (vehicle speed, fuel level, and battery voltage verified on-car).
  - Adds a zero-division MOST 12-bit `CFktIDs` decoder, a passive read-only 17-word cloned vtable `onMessage` observer (`CEngineTemperature` / `CEngineSpeed`) with clean shutdown restoration, and one-shot CDS diagnostics, along with `gen_hmi_profile.py` extraction and backward-compatible `.ini` parsing.
  - Adds timeout throttling for `probe_hits.txt` and read-only HSFZ probing utilities.
- **Warmup state machine, live speed & session peaks**:
  - Pure-software warmup state (`Cold` / `Warming` / `Warm`), session peak tracking (preserved across transient timeouts), E/F-series live vehicle speed (`22 F4 0D` / `CCarSpeed2`), and dynamic right-splitscreen title.
- **One-plug auto-reboot USB installer & uninstaller**:
  - Runs via transient `/tmp/sdata_helper` (strict SH-4 ELF allowlist + `sysmgr_reboot`, zero NOR/HDD footprint) for automatic verify-and-reboot installation and uninstallation.
  - Includes loop-proof `UP_TO_DATE_NO_REBOOT`, NOR mount skip on core-only updates, and `noreboot.off` opt-out.
- **Traditional Chinese (`zh-TW`) localization**:
  - Full UI and right-splitscreen support with 3-language cycling (**简体中文 / English / 繁體中文**) and `lang.cfg` persistence (`tw` / `zh-TW` / `zh-HK` / `zh-Hant`).
- **Real-car verification & zero regression**:
  - Records full real-car telemetry and splitscreen verification for **E89 Z4 28i (N20)**.
  - Preserves 100% zero regression for B0909 (`CIC.C0D`), B1203 Build 72, and `bmw-cic-mmi` (CarPlay/AA); `SDPlugin.so` (`14,096 B`) remains unchanged.

---

## v1.0.4 (2026-12-22) — CIC.C1A (B1203) Status Bar sub4 Hook & Self-Healing Fix / 后期 CIC.C1A 顶栏 sub4 次虚表拦截与自愈修复

### 中文说明
- **修复后期 `CIC.C1A (B1203-490-1143A Build 72 / M11432B)` 顶部时钟框仍居中显示时间、右侧未显示实时数值的问题**：
  - 同步克隆并 Hook `CPeerL6StatusbarNormal` 与 `CPeerL6StatusbarMap` 多重继承的 `CStatusbarStateListener` 次虚表 `sub4`（`+0x268`，`sub4[2]`），彻底拦截 `CHmiStatusbarState::notify(4)` 经次虚表绕过主虚表 Hook 将顶栏刷回 24h 居中的路径。
  - 安装前执行五重严格校验（指针有效、`_ZTV*` 范围、`offset_to_top = -0x268`、与主虚表一致的 `typeinfo`、3 个代码槽有效），关机/卸载时防 UAF 安全原子还原。
- **新增 `ampm_lbl` 可见性自愈检测**：`b1203_update_single_bar()` 检测 `*(lbl + 40) == 0` 或 `Map` 缓存为 `0` 时强制触发重排与重刷，避免数值未变化时一直停留在原厂隐藏态。
- **增强单次十六进制诊断日志与宿主机回归自测**：新增纯位运算 `append_hex32()`（零 libgcc helper），记录 `sub4=1/0` 及异常分支 `td=`、`cn=/cm=/ca=/np=/nv=` 指针值，并补齐 `sub4` 校验、拦截、自愈与还原自测。
- **零退化与安全红线**：100% 保持 B0909 (`CIC.C0D`) 零退化、严格只读诊断白名单、65 秒防重启熔断锁及 SH-4 ELF 安全规范。
- **实车验证更新**：**E89 Z4 28i（N20 / Bosch `MEVD17.2.4` / CIC.C1A）** 经实车验证，全部 5 项实时数据（水温/机油/转速/电压/油量）与右侧分屏均完美运行。

### English
- **Fixed late `CIC.C1A (B1203-490-1143A Build 72 / M11432B)` top status bar staying centered in 24h mode without showing the live value slot**:
  - Clones and hooks the multiple-inheritance `CStatusbarStateListener` secondary vtable `sub4` (`+0x268`, `sub4[2]`) on `CPeerL6StatusbarNormal` and `CPeerL6StatusbarMap`, preventing `CHmiStatusbarState::notify(4)` from bypassing the primary vtable hook and resetting the bar back to centered 24h layout.
  - Enforces 5-way safety checks before patching (valid vptr, within `_ZTV*` bounds, `offset_to_top = -0x268`, matching primary `typeinfo`, 3 valid code slots) and safely restores on shutdown/unload (anti-UAF).
- **Added visibility self-healing**: `b1203_update_single_bar()` detects `*(lbl + 40) == 0` or `Map` cache `== 0` and triggers relayout/refresh even when the formatted value string has not changed.
- **Added one-shot hex diagnostic logs & host regression tests**: Pure bitwise `append_hex32()` (zero libgcc helpers) logs `sub4=1/0` and failure diagnostics (`td=`, `cn=/cm=/ca=/np=/nv=`), covered by new `sub4` host selftests.
- **Zero regression & safety**: Keeps B0909 (`CIC.C0D`) untouched, preserves the strict read-only diagnostic allowlist, 65s boot-guard lock, and SH-4 ELF compliance.
- **Real-car verification update**: **E89 Z4 28i (N20 / Bosch `MEVD17.2.4` / CIC.C1A)** real-car verified with all 5 live telemetry channels (coolant/oil/RPM/voltage/fuel) and right splitscreen working perfectly.

---

## v1.0.3 (2026-12-22) — CIC.C1A (B1203) Status Bar & Splitscreen + Installer Fix / 后期 CIC.C1A 顶栏分屏双代内置与安装修复

### 中文说明
- **内置后期 `CIC.C1A (B1203-490-1143A Build 72 / M11432B)` 原生顶栏时钟槽与右侧分屏 Profile**：
  - 保留 **B0909 (`CIC.C0D`)** 全部既有逻辑与实车体验 100% 零退化；运行时按 14 符号（B0909）/ 11+1 符号（B1203）自动精确分流，严防跨代误匹配。
  - **顶栏时钟旁框（零闪屏）**：实例级克隆 `CPeerL6StatusbarNormal` (`32 words`) 与 `CPeerL6StatusbarMap` (`31 words`) 主虚表钩住 `slot[22]` / `slot[28]`（仅 `mask==4`），在栈上临时替换 `SStatusbarTimeData` (`+0x278`，按值内嵌 `CHmiString` 指针 `hs`) 后无条件原子写回原指针并析构临时串；Map 视图显隐切换时写缓存 `+0x14f0` 强制触发一次重排。
  - **修复 C1A 多重继承 `getPeer()` 偏移问题**：`CHmiComponent::getPeer()` 返回次虚表子对象 `peer + 4`（`sub1`），现已自动识别 `sub1` 虚表后 `-4` 还原完整 `peer` 并复核主虚表（同时补查 `comp_active` 并补充单次诊断日志）。
  - **右侧分屏与 `CHmiList` ABI 适配**：兼容 B1203 的 12B `CListLock` (`lock_buf[4]`) 与 24B `CHmiListCellData` (`cell_buf[8]`)，适配 `CControllerDirectory::find` 的 `out_pair[2]` 接口。
  - **四重 `vptr` 只读定时器链**：`app+68 -> conn+4 -> adapter+180 -> msgr+24(or+20) -> pu+564`，共用 65 秒 `native_try.lock` 防重启熔断器与 CarPlay 礼让。
- **修复后期 C1A 升级安装卡死**：移除 `install.sh` 中写入前执行的阻塞式 `sloginfo`（避免海量内核日志导致拷贝新版 `libsportdata_core.so` 前被拔盘截断），现约 10 秒完成并输出 `DONE=OK`。
- **扩展 `tools/gen_hmi_profile.py`**：新增自动架构识别、确定性 B1203 SH-4 解析器与 `--verify-b1203` 校验，并附带 `profiles/hmi_profiles/B1203-490-1143A-Build72.ini`（33 项符号/虚表/内部函数 100% 精确/同构匹配）。
- **当前已适配车型清单**：
  - **E92 330i（N52 / MSV80 / CIC.C0D `B0909`）**：全功能实车验收（主页 5 项数据 + 顶栏 + 分屏 + CarPlay 共存）。
  - **E82 1M（N54 / CIC.C1A `M11432B`）**：主页面与右侧分屏实车跑通；顶栏已修复多重继承 `getPeer()` 偏移待复验。
  - **E89 Z4 28i（N20 / Bosch `MEVD17.2.4` / CIC.C1A `M11432B`）**：主页与 Bosch 水温已实车验证，已补齐 Bosch `MEVD17` 机油/转速 DID 及 `B1203` 顶栏/分屏。
  - **E84 X1（N20 / Bosch `MEVD17` / CIC）**：主页加载与原生 `mtp03` 连接已实车跑通，已内置 Bosch `MEVD17` 供应商识别与 DID 修复。
  - **E9x 后期 / 升级 `M11432B` 车机**：已通过 `Plugins/SDP` + `<id>0</id>` 解决老版不加载问题并内置 `B1203` Profile。

### English
- **Added built-in native status bar & splitscreen support for late `CIC.C1A (B1203-490-1143A Build 72 / M11432B)`**:
  - Preserves **B0909 (`CIC.C0D`)** with zero regression; dispatches strictly by 14-symbol (B0909) vs 11+1-symbol (B1203) runtime fingerprints with cross-generation mutual exclusion.
  - **Flicker-free status bar**: Clones per-instance `CPeerL6StatusbarNormal` (`32 words`) and `CPeerL6StatusbarMap` (`31 words`) primary vtables to hook `slot[22]` / `slot[28]` (`mask==4` only), temporarily swapping `SStatusbarTimeData` (`+0x278`, by-value embedded `CHmiString` pointer `hs`) and atomically restoring the original pointer; toggles Map cache `+0x14f0` on empty/non-empty transitions to force visibility & relayout.
  - **Fixed C1A multiple-inheritance `getPeer()` offset**: `CHmiComponent::getPeer()` returns the `sub1` base subobject (`peer + 4`). Now verifies the `sub1` vptr, adjusts `-4` to recover `full_peer`, re-verifies the primary vptr, falls back to `comp_active`, and emits one-shot diagnostic logs.
  - **Splitscreen & `CHmiList` ABI adaptation**: Supports B1203's 12B `CListLock` (`lock_buf[4]`), 24B `CHmiListCellData` (`cell_buf[8]`), and `CControllerDirectory::find` `out_pair[2]` ABI.
  - **4-level `vptr`-verified timer chain**: `app+68 -> conn+4 -> adapter+180 -> msgr+24(or+20) -> pu+564`, sharing the 65s `native_try.lock` boot-guard and CarPlay yield logic.
- **Fixed late-C1A installer hang**: Removed blocking pre-install `sloginfo` in `install.sh` (which stalled upgrades on verbose C1A head units before copying the new `libsportdata_core.so`); installs now complete in ~10s with `DONE=OK`.
- **Extended `tools/gen_hmi_profile.py`**: Added auto architecture detection, deterministic B1203 SH-4 analyzer, `--verify-b1203`, and `profiles/hmi_profiles/B1203-490-1143A-Build72.ini` (100% exact/isomorphic match across 33 symbols/sizes/functions).
- **Currently adapted / tested vehicles**:
  - **E92 330i (N52 / MSV80 / CIC.C0D `B0909`)**: Fully real-car verified (main page, status bar, splitscreen, CarPlay coexistence).
  - **E82 1M (N54 / CIC.C1A `M11432B`)**: Main page & right splitscreen verified on real car; status bar `getPeer()` offset fix built in (pending quick re-check).
  - **E89 Z4 28i (N20 / Bosch `MEVD17.2.4` / CIC.C1A `M11432B`)**: Main page & Bosch coolant verified; full Bosch `MEVD17` oil/RPM DIDs & `B1203` bar/split built in.
  - **E84 X1 (N20 / Bosch `MEVD17` / CIC)**: Plugin load & native `mtp03` verified; Bosch `MEVD17` vendor auto-detect & DID fixes built in.
  - **E9x LCI / upgraded `M11432B` CIC**: Fixed via 3-letter `Plugins/SDP/` + `<id>0</id>` and built-in `B1203` profile.

---

## v1.0.2 (2026-12-22) — Bosch MEVD17 / N20 / N55 / N46 Telemetry Fix / 博世发动机遥测精准修复

### 中文说明
- **修复 E89 Z4 28i（N20B20 / Bosch MEVD17.2.4）机油温度误报 `-34 °C` 与引擎转速显示 `--`**：
  - 自动读取 `0x12 1A 80` 应答中的 DME 供应商标识（`rsp[18]`：`0x04`=Siemens/Continental，`0x08`=Bosch），彻底消除跨厂商同 DID 交叉误锁。
  - 将 Siemens `MSV80` 的 `22 40 00` 规则严格收紧为 `len=47 + vendor=siemens`（绝不破坏 E92 N52 实车体验）。
  - **永久移除**此前误当机油温度的 `22 58 1D`（实为排气凸轮轴目标角度）。
  - 新增 `s16be` 有符号大端解码与 Bosch `MEVD17.2` / `MEVD17.2.4` / `MEV17N46` 官方只读映射：
    - 水温：`22 40 00` off=22 (`len=43..47`)、`22 58 05` (`len=4`, E89 实车已验)、`22 43 00` (`len=4`)
    - 机油温度：`22 58 22` (`len=4`, `raw-60`)、`22 44 08` (`len=5`, `s16be/10`)、`22 44 02` (`len=5`, `raw*3/4-48`)
    - 转速：`22 40 00` off=13 (`len=43..47`, `/4`)、`22 48 07` (`len=5`, `/4`)、`22 58 19` (`len=5`, `s16be/2`)、`22 58 0C` (`len=4`, `*40`)
- **增强 `tools/gen_hmi_profile.py` 后期 C1A (`B1203`) 识别**：可从后期 C1A `fs0.img` 提取并识别 `HmiMain` 构建号；若缺少 `CPeerL6StatusBar` 导出符号则明确提示安全降级原因，绝不输出无效 INI。
- **增强首轮探测诊断日志**：`sdata.log` 记录 `DME vendor=0xXX`，`probe_hits.txt` 首轮记录 `SKIP` / `NRC` / `TO` / `MERR` 并将 `BAD`/`SKIP` 响应截断放宽至 64 字节。

### English
- **Fixed E89 Z4 28i (N20B20 / Bosch MEVD17.2.4) showing `-34 °C` oil temp and `--` RPM**:
  - Auto-detects DME vendor from `0x12 1A 80` (`rsp[18]`: `0x04`=Siemens/Continental, `0x08`=Bosch) so same-DID frames never cross-lock across vendors.
  - Tightened Siemens `MSV80` `22 40 00` rules to exact `len=47, vendor=siemens` (zero regression on E92 N52).
  - **Permanently removed** erroneous `22 58 1D` (exhaust camshaft target angle, not oil temperature).
  - Added `s16be` decoding and official Bosch `MEVD17.2` / `MEVD17.2.4` / `MEV17N46` read-only DIDs for WT (`22 40 00` off=22, `22 58 05`, `22 43 00`), OIL (`22 58 22`, `22 44 08`, `22 44 02`), and RPM (`22 40 00` off=13, `22 48 07`, `22 58 19`, `22 58 0C`).
- **Improved `tools/gen_hmi_profile.py` for late C1A (`B1203`) `fs0.img`**: Extracts embedded `HmiMain` via controller-directory fallback, prints its build string, and exits clearly explaining safe downgrade when `CPeerL6StatusBar` symbols are absent.
- **Improved first-round probe observability**: Logs `DME vendor=0xXX` in `sdata.log`, logs `SKIP`/`NRC`/`TO`/`MERR` on round 1 in `probe_hits.txt`, and widens hex dump truncation to 64 bytes.

---

## v1.0.1 (2026-12-22) — Late CIC C1A Compatibility Fix & Diagnostics / 后期 CIC C1A 兼容性修复与安装诊断升级

### 中文说明
- **修复后期 CIC.C1A（`M11432B`）重启后不显示 `Sport Data` 菜单**：
  - 车机 NOR 插件目录由 5 字母 `Plugins/SDATA` 改为 **3 字母 `Plugins/SDP`**（规避 C1A 插件扫描器的 4 字节目录名截断）。
  - `SDPlugin.manifest` 连接器改为与 `wdijahah/bmw-cic-mmi` CarPlay (`CPL`) / Android Auto (`AAP`) 一致的 **`<id>0</id>`**。
- **无感迁移与卸载清理**：安装与卸载脚本在写入/校验 `Plugins/SDP` 成功后自动清理旧版 `Plugins/SDATA`（含 `/mnt/hbuser/*/ro/Plugins/SDATA`），直接覆盖安装即可，绝不触碰 CarPlay / Android Auto 或原厂文件。
- **加载层 `SDPlugin.so` 加固（14,096 B）**：`sd_create()` 入口即刻落盘黑匣子日志（每个失败分支均留记录），并新增 `dlopen("libecpp-ne.so.4")` 解析 `_Znwj` 回退保护，杜绝静默加载失败。
- **只读 `REMOTE_HMI` 安装自检**：安装脚本只读执行 `/opt/bin/codingtool get gHMI fREMOTE_HMI` 并输出至 `SDATA_INSTALL.log` 的 `REMOTE_HMI:` 行，一眼确认车机是否已开启 `vAKTIV`。
- **实车验证**：**E89 后期 C1A（`M11432B`）** 主页面 `Sport Data` 成功点亮，KOMBI 电瓶电压 / 剩余油量 / 原厂续航正常，未知固件自动安全降级（「需匹配Profile」），零崩溃零重启。*(注：非 MSV80 发动机独立 PID 映射与 C1A 顶栏/分屏 Profile 正在收集实车报文持续扩充中。)*

### English
- **Fixed `Sport Data` not appearing after reboot on late CIC.C1A (`M11432B`)**:
  - Renamed on-head-unit NOR plugin directory from 5-letter `Plugins/SDATA` to **3-letter `Plugins/SDP`** (avoids C1A plugin scanner's 4-byte directory-name truncation).
  - Changed `SDPlugin.manifest` `<pluginAppConnector><id>` to **`0`** (matching `wdijahah/bmw-cic-mmi` `CPL`/`AAP` coexistence convention across C0D–C1A).
- **Seamless migration & cleanup**: Installer and uninstaller automatically remove legacy `Plugins/SDATA` (and `/mnt/hbuser/*/ro/Plugins/SDATA`) after `Plugins/SDP` succeeds; safe to install directly over v1.0.0 without touching CarPlay, Android Auto, or stock files.
- **Hardened `SDPlugin.so` shim (14,096 B)**: Added immediate entry logging in `sd_create()` (every early error logs explicitly) and a `dlopen("libecpp-ne.so.4")` fallback for `_Znwj` lookup.
- **Read-only `REMOTE_HMI` diagnostic**: Installer runs `/opt/bin/codingtool get gHMI fREMOTE_HMI` (read-only) and logs the result under `REMOTE_HMI:` in `SDATA_INSTALL.log`.
- **Real-car verification**: Main `Sport Data` page confirmed working on **E89 late CIC.C1A (`M11432B`)** with valid KOMBI voltage / fuel / OEM range and safe fallback downgrade (status bar & splitscreen disabled safely until a C1A `hmi_profile.ini` is added; non-MSV80 engine PID mappings in progress).

---

## v1.0.0 (2026-12-22) — Initial Public Release / 首个公开发布版

- **BMW E92 330i (N52 / MSV80 / GS1912 / KOMBI / CIC.C0D `B0909-500-0920E Build 84`)** 实车全功能验收通过。
- 5 项核心遥测（冷却水温、机油温度、引擎转速、`KOMBI 0x60 21 21` 4B mV 电瓶电压、`KOMBI 0x60 21 0A` 剩余油量 + 原厂续航 `km`）。
- 顶栏时钟旁框（6 选 1 无闪烁无缝刷新）、右侧分屏 `Sport Data`、中英双语切换、与 `bmw-cic-mmi` CarPlay 零冲突共存。
- 严格只读诊断白名单（禁 `0x14` 清码与一切写入/刷写）、11 符号指纹校验 + 三重 `vptr` 校验、65 秒跨整分钟稳定期熔断锁 (`native_try.lock`)、15 秒总线掉线自动复活自愈。
- 附带无损卸载包、只读 `HmiMain` / `fs0.img` 提取盘、`gen_hmi_profile.py` 离线解析工具、E 系 `BMW-CIC-RemoteHMI-Helper.exe` 辅助工具，以及新手保姆级说明书（`HUMAN_GUIDE_ZH.md` / `HUMAN_GUIDE.md`）和 AI 架构指南（`AI_GUIDE.md`）。
