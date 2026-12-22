# Changelog / 更新日志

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
