# BMW E-Series CIC `REMOTE_HMI` Helper (Windows / NCS Expert)

> **Scope Warning / 适用范围警告**
> - **E-series BMW CIC + K+DCAN cable ONLY** (requires locally installed BMW Standard Tools / NCS Expert + matching SP-Daten).
> - **F-series CIC is NOT supported by K+DCAN / NCS Expert** — use an **ENET cable + BimmerCode / E-Sys** instead.
> - This is an optional Windows companion utility; the main car plugin (`SDPlugin.so` + `libsportdata_core.so`) remains **100% strictly read-only**.

零依赖原生 Windows 桌面程序（C# 5.0 / .NET Framework 4.x WinForms，`x86` 单文件 `.exe`），基于官方 **NCS Expert + SP-Daten** 字典流程，安全将 **E 系 CIC** 的 `REMOTE_HMI` 参数从 `nicht_aktiv` / `restricted` 改为 `aktiv`。

---

## 功能特性

1. **环境一键体检与 K+DCAN 串口配置**
   - 自动扫描 COM 口并高亮 FTDI K+DCAN 适配器（`VID_0403` / `FTDIBUS`），读取 `LatencyTimer`。
   - 一键将 `LatencyTimer` 设为 `1ms`（需管理员权限时提示 UAC 提权重启）。
   - 自动备份并幂等同步 `C:\EDIABAS\BIN\OBD.INI`（`Port`/`Hardware=OBD`/`RETRY=ON`）与 `EDIABAS.INI`（`Interface = STD:OBD`）。
   - 自动检查 `NCSEXPER.EXE`、`WORK\`、`DATEN\*\CIC.C*` 与 `PFL\*.PFL`，对疑似只读/出厂恢复 Profile 给出强警告。

2. **安全半自动闭环（推荐主流程）**
   - `FileSystemWatcher` 实时监听 `C:\NCSEXPER\WORK\FSW_PSW.TRC` 变化。
   - **CIC 特征指纹强校验**：必须存在唯一 `REMOTE_HMI` 键且命中 ≥ 2 项 CIC 专属特征（如 `TEXTKUERZUNG`/`ALTERNATIV_ROUTEN`/`CDMM_*`/`NAVI_*`），拒绝误加载 `CAS`/`FRM`/`KOMBI`/`DME` 文件。
   - **严格单行 Diff 断言**：仅修改 `REMOTE_HMI` 紧跟的值行（保留原编码 `Windows-1252`、缩进与换行符），落盘后二次复核字节行数精确一致且仅差 1 行。
   - 自动时间戳备份原车 TRC 至 `WORK\backups\`，支持「清零 `FSW_PSW.MAN`（0 字节防污染）」与「一键恢复原车备份」。

3. **NCS Expert 窗口强校验自动操作（四重硬锁）**
   - 全程采用 Win32 句柄级消息（`BM_CLICK` / `LB_SETCURSEL` / `WM_COMMAND`），**不使用易点偏的鼠标点击或 `SendKeys`**。
   - 兼容英文/德文版 NCS Expert 按钮与弹窗标题。
   - 写入 `SG_CODIEREN` 前强制通过四重硬锁：
     1. 弹窗监控：发现 `Error` / `Fehler` / `COAPI` / `EDIABAS` / `IFH-` 立刻急停；
     2. 精确列表匹配：模块仅允许 `"CIC"`、Job 仅允许 `"CODIERDATEN_LESEN"` 或 `"SG_CODIEREN"`；
     3. 终极窗口文本快照校验：断言选中模块确为 `CIC`（排除 `CAS`/`FRM`/`KOMBI`/`DME` 等）、Job 精确一致且非整车编码模式；
     4. Profile 与 MAN 单行复核：拒绝 `Default`/`Factory`/`Werkseinstellung` Profile，且再次验证 `FSW_PSW.MAN` 严格仅改 `REMOTE_HMI -> aktiv`。
   - 随时可点击「紧急停止」或按 `ESC` 中止。

---

## NCS Expert Profile 设置指引（一次性）

1. 打开 NCS Expert → `File` → `Load Profile`，加载常用 Coding / Manipulation Profile。
2. `File` → `Edit Profile`（常见老版编辑密码：`repxet`）。
3. 点击 `FSW/PSW`，确认已勾选：
   - `FSW-/PSW-Trace`
   - `FSW-/PSW-Manipulate with FSW_PSW.MAN`
4. 建议另存为单独的 Profile（如 `MANIP_CIC.PFL`），切勿使用 `Factory` / `Default` / `Werkseinstellung` 写入。

---

## 写入与收尾步骤

1. 点火 ON（电瓶电压稳定），插好 K+DCAN 线。
2. 点击「刷新体检」→ 选择 K+DCAN 串口 →「设为 1ms 并同步 OBD/EDIABAS.INI」。
3. 执行读取 CIC（半自动在 NCS 里执行 `CODIERDATEN_LESEN`，或点「自动读取 CIC 编码」）。
4. 核对 Diff 预览仅改 `REMOTE_HMI -> aktiv` 这一行 → 点击「① 生成 FSW_PSW.MAN (仅改1行)」。
5. 勾选 Profile 确认框 → 写入 CIC（半自动在 NCS 执行 `SG_CODIEREN`，或点「自动写入 CIC (四重硬锁)」并二次确认）。
6. 写入完成后**立即点击「② 写完清零 .MAN (防污染)」**，然后长按 CIC 音量旋钮约 25 秒重启车机。

---

## 从源码编译（Windows 自带 .NET Framework 4.x）

无需安装 Visual Studio 或 Python，直接双击或在命令行运行：

```bat
tools\win_remote_hmi_helper\build_win.bat
```

运行编译并执行 10 组内置自动化测试（含真实 WinForms 模拟窗口硬锁拦截测试）：

```bat
tools\win_remote_hmi_helper\build_win.bat --test
```

输出产物：`out\BMW-CIC-RemoteHMI-Helper.exe`。
