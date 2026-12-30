# BMW CIC Sport Data — E/F 底盘通用（中文说明）

## 写给车友们的几句话

[直接前往下载与安装](#下载与安装) · [English](README.md#a-note-to-fellow-bmw-drivers)

**从今天起，我不再定期维护 Sport Data 了。** 以后有空、有兴趣，我可能还会回来改点东西，但更新和回复 Issue 都没有固定时间了。

看到你们发来实车照片，告诉我「能用了」，我是真的开心。可有时候，屏幕上就那么几行数字，碰上不同的发动机或 CIC 版本，就得重新看日志、找数据、做标定，再等车友上车试。这样一轮轮做下来，说实话，挺累的。

最近有车友特意来提醒我，有人拿这个项目收费。谢谢你们惦记着这件事。当初公开源码时，我就想过会有这么一天。我不认同这种做法，也不打算把时间花在逐一追究上。[许可条款](LICENSE)保持不变，未经书面授权，仍不得转卖或收费安装。

我更愿意把时间用来讲清楚这东西到底是怎么做出来的。CIC 怎么取数、不同车型怎么标定、插件怎么挂载，我都写进了[复现手册](docs/REPRODUCTION_ZH.md)。你可以自己动手，也可以请 AI 帮忙，照着例子一步步验证、复现，再按自己的想法改。**我理解的技术平权，就是哪怕有一天我没空了，你也不用等我。**

除了本职工作，我还有一份副业。副业赚得特别多，真的，特别多。至于我为什么还想这么努力工作……因为我想开上保时捷 911 啊。😄

接下来，我打算多花些时间在工作上，也给自己留点时间好好享受生活。开上 911 还得再等等，可开着我的 E92，带身边的人出去兜一圈，今天就行。

谢谢每一位帮忙测试、发日志、提建议的车友。祝大家早日开上自己喜欢的车，也别忘了看看眼前的风景，多陪陪身边的人。

## 下载与安装

> **[Sport Data v1.1.11 标准版](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/releases/tag/v1.1.11)** 改进 N47 DDE7 启动识别和发动机读数中断后的恢复，修正 B1003 Build 51 版本识别。标准版 v1.1.3 至 v1.1.10 可用 `BMW-CIC-SportData-Install.zip` 覆盖升级。第三方整合版请勿覆盖。

> [!WARNING]
> **[发动机读码与清码思路分享 · v1.1.11-I18T6](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/releases/tag/v1.1.11-I18T6) 仅适配 [#18](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/18) 这台 2009 款 E93 M3（S65 / MSS60）的特定配置。**
> 这个专用实验包可逐条读取故障码，也能一次清除发动机电脑的全部普通故障码。整合版仅做过离线模拟，尚未实车验证。**其他车辆（包括同款 M3）请勿安装。** 上方标准版仍保持只读。

> **标准版面向 E/F 底盘的宝马 CIC HIGH，免费、源代码公开（非商业用途，Anthropic / Claude 除外）。** 具体支持范围取决于车机固件和发动机电脑。
> 插件在 `HmiMain` 进程内运行，无需外接 OBD 盒子、手机投屏或常驻 U 盘。与 CarPlay 使用独立的插件目录。

> **快速分流导航（点对应入口直接看）：**
> - **新手车主看这里（小学生都能看懂的保姆级安装说明书）**：[`HUMAN_GUIDE_ZH.md`](HUMAN_GUIDE_ZH.md)（英文版：[`HUMAN_GUIDE.md`](HUMAN_GUIDE.md)）
> - **AI / 开发者看这里（高密度架构、红线与扩展手册）**：[`AI_GUIDE.md`](AI_GUIDE.md)
> - **直接下载安装包 / 卸载包 / 辅助工具**：前往仓库右侧 **Releases** 页面下载 `BMW-CIC-SportData-Install.zip`、`BMW-CIC-SportData-Uninstall.zip`、`BMW-CIC-Dump-HmiMain-USB.zip`、`BMW-CIC-RemoteHMI-Helper.exe`

[English README](README.md) · [超简单说明书](HUMAN_GUIDE_ZH.md) · [AI 指南](AI_GUIDE.md) · [更新日志](CHANGELOG.md) · [贡献指南](CONTRIBUTING.md) · [许可证：MITNC-NC-1.0](LICENSE)

---

## 从源码复现

先读[复现手册](docs/REPRODUCTION_ZH.md)，再按问题进入[数据采集](docs/DATA_PATH_ZH.md)、[数据标定](docs/CALIBRATION_ZH.md)或[插件挂载与分屏](docs/PLUGIN_ZH.md)。手册给出了架构图、可直接交给开发者或 AI 的任务说明，以及和 v1.1.11 正式包逐文件对比的方法。

在装有 Clang 或 GCC 的电脑上运行 `python3 tools/replay_calibration.py`，用项目的 C 解码器验证 23 个合成样例。再运行 `python3 tools/build.py --host` 验证协议、显示和安装流程。以上步骤均无需连接车辆。

## 核心特性

- **原生安装**。等重启和 U 盘读写结束后即可拔盘，后续从车机本地加载。
- **诊断白名单**对通用请求仅放行 `1A / 21 / 22 / 2C10 / 2C01|03(F2xx/F3xx) / 3E`。另有三项内置读数，只有在当前连接确认匹配 MSS60 后，才能配置临时测量块 `2C F0`。自定义规则不能配置该测量块。标准版禁止清码、编码和刷写。
- **按固件启用显示功能**
  - **主页面**位于「车辆信息 → Sport Data」，通过 PluginApp 导出接口显示。请先确认完整 Build、连接器 ID 和菜单入口。
  - **顶栏和分屏**需要通过固件指纹检查。分屏还要求核心支持该布局。无法匹配时优先验证主页面。
  - **启动保护**在原生刷新后累计 130 个半秒节拍。连续两次启动未完成稳定期，后续可停用原生显示。先核对日志和固件。
- **实时数据**包括冷却水温、机油温度、引擎转速、电瓶电压、剩余油量和原厂续航里程。能读取车速时，车速显示在电压右侧。水温行保留「冷车」「暖机」「就绪」「高温！」提示。
- **顶栏零闪烁无缝刷新**：实例级克隆 `CGfxLabel` 虚表拦截原厂 `setTime` 清空槽位，支持 6 选 1 单选菜单（关闭 / 水温 / 机油 / 转速 / 电压 / 油量）。
- **右侧分屏**沿用原车旅程电脑窗格。在支持的车机上开启 Sport Data 的「右侧分屏」后，如果右边显示的是其他内容，右推旋钮选择 **分屏显示内容 → Sport Data**，再左推返回。如果菜单仍显示「旅程电脑」，直接选它即可。焦点由 iDrive 管理。关闭后，菜单项恢复为「旅程电脑」，右侧恢复原车旅程数据。
- **后台数据采集**默认开启，供顶栏和分屏使用。每批采集完成后会短暂释放诊断连接。若两个显示都已关闭，退出 Sport Data 后会停止采集。
- **界面语言**在主页面第 8 行。每按一次旋钮切换一种语言，顺序为 **简体中文 → English → 繁體中文 → Русский → 简体中文**。俄语显示需要 CIC 字库支持西里尔字母。#11 的 E70 车主已确认 v1.1.8 俄文和读数正常，新排版仍待实车确认。
- **可选俄英双语菜单**。在安装 U 盘的 `SDATA/` 中放入空文件 `ru_en.on` 后运行安装程序。第 8 行仅在俄语和英语之间切换，原中文设置会切换为俄语。升级时保留该选项。删除 `/mnt/hbdebug/sdata/ru_en.on` 并重启 CIC 可恢复四种语言。
- **海外 F10 与柴油车型**。原生通道无应答时尝试本机 TCP。E 系和 F 系柴油车按发动机电脑身份选择不同的读数方式。请在下方兼容矩阵核对支持范围。
- **自动选择 MOST 连接器**。`B0909-500-0920E Build 84` 用 `17`，`B1003-500-0947B Build 51` 用 `124`，其余通常用 `0`。保留安装盘上的三份 manifest，安装器会选一份。遇到冲突或主机版本未知且已装 ID 17 或 124时会停止，详见 `SDATA_INSTALL.log`。
- **CarPlay 和 Android Auto 共存**。安装与卸载保留 `CPL` 和 `AAP` 文件。CarPlay 后台听歌切回原车时保留顶栏与右侧分屏，诊断日志记录 `/dev/shmem/cpl.route`。可用 `nobar.off` 和 `nosplit.off` 手动关闭。

---

## 兼容矩阵

### 车机固件（CIC HIGH）

| 固件版本 | 主页面 + 实时总线 | 顶栏显示 + 右侧分屏 | 状态 |
|---|---|---|---|
| **CIC.C0D（`B0909-500-0920E Build 84`）** | 支持 | 支持（内置 Profile） | **实车全功能验收（E92 330i N52）** |
| **B1003-500-0947B Build 51** | ID 124 | 仅主页 | #10 的 I09466A 可处理版本文件首尾空白。#17 的 I10244A 需同时确认实机 Build 51 和 I09471A 对应的完整 hbdata 版本。保留已有配置和启动保护锁。 |
| **B1107 Build 11** | 支持 | 无内置布局 | #9 和 #11 使用主页。 |
| **CIC.C10 / K10234C（`B1009-500-1023AJ Build 100`，F02 等）** | 支持 | 支持（内置 B1009 Profile） | **F02 N52 主页面 / 右侧分屏 / 车速 / 油量 / 电瓶电压已实车跑通；引擎水温/油温/转速 `v1.1.0` 已合入 GMTP `b[11]=0x01` 与 F 系 UDS 遥测修复（Mock 回归通过，待实车复验）** |
| **CIC.C1A（`B1203-490-1143A Build 72` / `M11432B`）** | 支持 | 支持（内置 B1203 Profile，含 `sub1`/`sub4` 多重继承拦截） | **实车验证：E89 Z4 28i N20（全部 5 项数据 + 右侧分屏实测完美）；E82 1M N54（主页 + 分屏已验）；E84 X1 N20 / 升级 `M11432B` 的 E9x（主页已验）；`v1.0.4` 已合入顶栏 `sub4` 修复** |
| **CIC.C1A（`B1203-490-1215A Build 105`，F 系）** | 支持 | 支持（内置 Build 105 Profile + 65s 防重启锁原生 CDS 遥测源） | **F18 主页面 / 车速 / 油量 / 电瓶电压已实车跑通；引擎水温/油温/转速 `v1.1.0` 已合入原生 `mtp03` + GMTP `b[11]=0x01` 控制通道修复与多 Tester 自动探路 UDS 采集（Mock 回归通过，待实车复验）** |
| **其它 CIC（C08 / C0A / C13 / C16）** | 按完整 Build 验证 | 需要匹配的配置和分屏布局 | 单独生成 INI 无法证明兼容性 |

### 车型与发动机模板（`profiles/pid_maps/`）

| 发动机 / 电脑型号 | 典型底盘 / 已测车型 | 模板文件 | 验证状态 |
|---|---|---|---|
| **N52 / N53 / N54（`MSV80` / `MSD80` / `MSD81`）** | **E92 330i (N52)**、**E82 1M (N54)**、E90/E93、E60、E70 | `e9x_e60_e70_n52_n53_n54_msv80_msd80.ini` | **E92 N52 全功能已验**；**E82 1M (`M11432B`) 主页+分屏已验** |
| **F 系 N52 / N55 / N20（`MSV90` / `MEVD17.2` / `MEVD17.2.4` / `MSD87`）** | **F02 (N52 / `MSV90`)**、**F18 / F10 (`MEVD17.2` / `MEVD17.2.4`)** | `universal_autoprobe.ini`（内置自动识别） | **`v1.1.0` 已合入 GMTP `b[11]=0x01` 修复、多 Tester 自动探路、`22 F1 50` 识别与 `22 40 00` / `2C F3 03` 只读采集（Mock 回归通过，待实车复验）** |
| **N55 / N20 / 后期 N46（`MEVD17.2` / `MEVD17.2.4` / `MEV17N46`）** | **E89 Z4 28i (N20)**、**E84 X1 (N20)**、E82/E9x 后期、F10、F25 | `e8x_e9x_f10_n55_n20_mevd172.ini` | **E89 Z4 28i（N20 / `MEVD17.2.4`）全 5 项实时数据与右侧分屏实测完美**；**E84 X1 加载与 `mtp03` 已验**；已内置 Bosch 供应商识别与官方 DID |
| **S65（MSS60）** | 欧规 E92 M3 | 精确匹配发动机电脑后自动启用 | [#14 车主](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/14#issuecomment-8063622361)使用测试版验证了这台车的暖机读数，冷启动待测。 |
| **其他 S65 / S85 版本** | 其他 M3、E60 M5、E63 M6 | `e9x_m3_e60_m5_s65_s85.ini` | 仅为旧版候选模板，MSS65 仍待验证。 |
| **N63 / S63 V8（`MSD85` / `MEVD17.2.8`）** | E70/E71, F01, F10/F12 | `e70_f01_f10_n63_s63_v8.ini` | 候选模板（待社区实车校验） |
| **海外 F10** | 523i MSV90（#3）、535d（#4） | 自动 | 原生通道完全无应答时尝试本机 TCP。欧规、美规仍待实车复验。网关连通后，各项读数和原生分屏还要看发动机电脑和车机版本。 |
| **F 系 UDS 柴油** | 已识别的 N47/N57 DDE7 | `22 F1 50` 自动识别 | 按标准 `22 F4xx` 读取，缺失或无效数据为 `--`。535d 的专用温度标定尚待确认。 |
| **E 系 KWP 柴油** | X1 E84 20d N47（#2）及匹配的 DDE7 | `1A 80` 自动识别 | 已回放 X1 温度与转速数据。[E84 手动配置](profiles/pid_maps/e84_20d_n47.ini) 只供确认匹配的车辆使用。 |
| **N62_TUE2** | E70 X5 4.8i（#11） | 匹配发动机电脑后自动启用 | 已用 55 字节回复回放水温、转速。机油温度留空。 |
| **M57 DDE606** | [#9](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/9) 中的 E61 LCI 525d | 默认 `pid_map.ini` 自动匹配 | 车主[拍摄的照片](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/9#issuecomment-8028837571)可见水温、油温和转速。 |
| **其他 M57 / N47 / N57 柴油（`DDE6` / `DDE7`）** | E60/E70/E9x/F10 | `diesel_m57_n47_n57_dde.ini` | 候选模板（待社区实车校验） |
| **通用 OBD-II / UDS（`22 F4xx` + `21 0A`）** | 大多数宝马机型 | `obd_uds_generic_fallback.ini` | 内置默认后备 |
| **通用自动探测默认模板** | 全系 E 系 / F 系 CIC | `universal_autoprobe.ini` | 默认全注释模板 |

默认全注释的 `pid_map.ini` 会启用内置通用表。识别结果和回包布局共同决定采用哪套规则。只要一条自定义规则解析成功，就可能替换整张候选表。先读[数据标定](docs/CALIBRATION_ZH.md)再选模板。旧 N63/S63 候选项 `22581D` 可能对应排气凸轮轴目标角，勿用于机油温度。

---

## 快速安装

**前置条件**：CIC 编码中需确认 `REMOTE_HMI = aktiv`（与 `wdijahah/bmw-cic-mmi` CarPlay 要求一致）。

> **如何安全开启 `REMOTE_HMI = aktiv`**：
> - **E 系 CIC + K+DCAN 线**：可使用仓库附带的独立 Windows 辅助工具 [`tools/win_remote_hmi_helper/`](tools/win_remote_hmi_helper/README.md)（基于官方 **NCS Expert + SP-Daten**，支持 1ms 串口/INI 体检、严格单行 `FSW_PSW.MAN` Diff 校验、自动备份防污染及窗口硬锁操作）。车机端主插件本体仍保持 **100% 严格只读**。
> - **F 系 CIC**：K+DCAN / NCS Expert 不支持 F 系 `HU_CIC` 编码，请改用 **ENET 网线 + BimmerCode / E-Sys** 开启。

1. 将 `BMW-CIC-SportData-Install.zip` 完整解压到空白 FAT32 U 盘根目录。打开盘符应直接看到 `copie_scr.sh` 和 `SDATA/`。请勿混用不同版本的文件。
2. 保留默认 `SDATA/pid_map.ini` 即可自动识别。可选发动机模板在 `profiles/pid_maps/`。自定义车机配置请放在 `SDATA/hmi_profile.ini`。
   - **E92 M3（S65）** 使用未经修改的旧 S65/S85 模板也能自动匹配该 MSS60。手动修改并启用的有效规则优先。0–9000 rpm 仅为显示范围，车机编码和发动机限转均不变。Sport Data 采集时会使用临时测量块，请勿同时使用 Live Monitor 或 INPA 采集。
   - B0909、B1009、B1203 Build 72 和 Build 105 的配置已内置。[参考配置](profiles/hmi_profiles/)随源码提供。
   - 升级时默认保留车机上已自定义的 `pid_map.ini`（如需更换模板请先用卸载盘清理）；若 U 盘中显式放置了 `SDATA/hmi_profile.ini` 则会直接覆盖更新（旧版自动备份至 `SDATA_EXPORT/`）。
3. 车辆通电等待 CIC 完全启动后，将 U 盘插入**手套箱 USB 口**。
4. 保持供电。若文件有变化，等主机重启完成且 U 盘停止读写后再拔盘。文件一致时会跳过重启。
   - 查看 U 盘上 `SD116.TXT` 的最后一段。`INSTALLED_REBOOTING` 表示文件已更新，`UP_TO_DATE_NO_REBOOT` 表示本次检查文件一致。重启后再次扫描可能依次出现两条记录。
   - 如希望关闭自动重启，可在 `SDATA/`（或 `SDATA_UNINSTALL/`）中放置空文件 `noreboot.off`。
5. 进入 iDrive → **车辆信息 → Sport Data** 即可使用！

如需彻底无损卸载（含专治 `Core missing: /mnt/hbdebug/sdata` 残留菜单），使用新版**超强效一键无损卸载包** `BMW-CIC-SportData-Uninstall.zip` 解压至 FAT32 U 盘根目录插入手套箱 USB 口，等待约 15~20 秒同样会**自动黑屏重启**生效：自动解除 `555` 只读位、优先删除 `manifest/xml`、容错运行中 `.so` 占用（若日志提示 `.so` 曾被占用，重启后再插一次即可清净残壳）、清理 `hmigen` 缓存；已卸载干净自动跳过重启防死循环，原日志与配置自动备份至 `SDATA_EXPORT/`，绝不触碰 CarPlay (`CPL`) / Android Auto (`AAP`) 与原厂文件。

---

## 适配其他 CIC 固件的顶栏

分屏覆盖还需在核心库中核对固件布局，仅使用外部配置文件无法启用。

只需 3 步即可为你的 `HmiMain` 版本生成专属 `hmi_profile.ini`：

1. 生成 100% 只读提取盘：`python3 tools/make_dump_hmimain_usb.py` → 解压 `out/BMW-CIC-Dump-HmiMain-USB.zip` 至 FAT32 U 盘（建议预留 **>= 200 MB** 空闲空间），插入手套箱 USB 口。
   - **请务必等 U 盘指示灯停闪后再拔盘**：直接拷贝 `HmiMain` 约 **15~30 秒**；早期 CIC（IFS2 布局）会自动回退导出 128 MB 的 `fs0.img`，耗时约 **60~120 秒**，切勿提前拔盘！拔盘后请在电脑确认 U 盘生成 `DONE` 且内容为 `OK`。
2. 在电脑运行纯 Python 3 离线分析工具（零外部工具依赖，直接支持 `HmiMain` 或整份 `fs0.img`）：
   ```bash
   python3 tools/gen_hmi_profile.py CIC_HMIMAIN_DUMP/HmiMain -o hmi_profile.ini
   # 早期 CIC 若自动回退导出了 fs0.img，同样直接输入即可：
   python3 tools/gen_hmi_profile.py CIC_HMIMAIN_DUMP/fs0.img -o hmi_profile.ini
   ```
3. 将 `hmi_profile.ini` 放入安装盘 `SDATA/` 目录（或 `/mnt/hbdebug/sdata/`）即可生效，也欢迎提交 PR 到 `profiles/hmi_profiles/` 造福同版本车友！

> 该工具已通过实车 B0909 `HmiMain` 与 `fs0.img` 严格验证（`--verify-b0909`），全部 26 项符号与内部函数 100% 精确/同构还原。

---

## 从源码构建

### 宿主机单元测试与端到端仿真（无需 SH-4 工具链）

```bash
python3 tools/build.py --host
```

### 全量 SH-4 QNX 6.3.2 交叉编译 + ELF 白名单校验 + 生成全部 U 盘包

```bash
python3 tools/build.py --all --qnx-root /path/to/qnx-sh4-toolchain
# 或通过环境变量指定：
QNX_ROOT=/path/to/qnx-sh4-toolchain python3 tools/build.py --all
```

> **工具链目录与 `mininc/` 说明**：`tools/build.py --sh4` 需要独立交叉编译器 `sh-unknown-nto-qnx6.3.0-gcc` / `-as` / `-ld`（自动探测 `usr/libexec/gcc/sh-unknown-nto-qnx6.3.0/` 下的 GCC 版本目录），以及位于 `<qnx-root>/mininc` 或 `<repo>/mininc` 的最小 C99 freestanding 头文件目录（`stdint.h`、`stddef.h`、`string.h`，仓库已附上[最小备用声明](mininc/)）。若使用 Windows 官方 QNX Momentics 6.3.0 / 6.3.2（`qcc` / `ntosh-gcc`），可用 `python3 tools/pack_win_qnx_kit.py` 打包独立探针编译套件。仓库中的 `package/sport-data/`（`libsportdata.so`）仅作历史 CFW 兼容目标保留，现行默认安装路径为原生 RHMI 双层插件（`SDPlugin.so` + `libsportdata_core.so`）。

所有生成的 SH-4 二进制均经过 `tools/verify_sh4_elf.py` 严格审计（零 libgcc helper、零禁止 libc 符号、无 `DT_TEXTREL`/`DF_TEXTREL`、`PT_GNU_STACK` 不可执行、精确 `DT_SONAME`、SysV `.hash`、`SDPlugin.so <= 24 KB`）。

---

## 贡献者

- [@apolzhang-xiaokele](https://github.com/apolzhang-xiaokele) 在宝马 F18 523Li（N52）上进行了实车测试，并在 [Issue #1](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/issues/1) 中详细记录了车辆配置和五项数据均未显示的问题。

## 安全声明与致谢

- 标准版对车辆 ECU **严格只读**，不具备清故障码、屏蔽排放、刷写或控制执行器功能。
- 安装器写入车机插件目录和配置，保留原厂 `HmiMain`。启动保护仅覆盖原生显示层，安装前请另备回退方案。
- 许可证：**MIT + NO CLAUDE + NON-COMMERCIAL License (MITNC-NC-1.0)**（`LicenseRef-MITNC-NC-1.0`，基于 [the-shop/mitnc](https://github.com/the-shop/mitnc) 扩展禁止商用条款，详见 [LICENSE](LICENSE)）：
  1. **个人车友完全免费**：允许自由用于个人车辆、非营利学习研究及完全免费的社区非营利分享与贡献；
  2. **严禁任何商业用途与收费倒卖**：未经书面许可，禁止售卖本软件或预装 U 盘、禁止向车主收取安装/刷机/解锁/激活费用、禁止汽修店/改装店/电商/短视频平台有偿或变相收费分发、禁止捆绑任何付费硬件或服务销售；
  3. **永久排除 Anthropic / Claude**：沿用 `MITNC-1.0` 排除条款，严禁 Anthropic, PBC 及其关联实体、爬虫、训练/评测管道、产品与内部研究模型使用（含向下传递与文本数据挖掘 opt-out）。由于含特定组织排除与非商用限制，按 OSI 定义属 **source-available（源码可用）** 自定义许可证。
- 原生 `HmiMain` PluginApp 加载机制参考并致敬 [wdijahah/bmw-cic-mmi](https://github.com/wdijahah/bmw-cic-mmi)。
