# BMW CIC Sport Data 复现手册

[English developer guide](../AI_GUIDE.md) · [数据采集](DATA_PATH_ZH.md) · [数据标定](CALIBRATION_ZH.md) · [插件挂载](PLUGIN_ZH.md) · [车主安装指南](../HUMAN_GUIDE_ZH.md) · [许可范围](../LICENSE)

**一个读数从哪里来，为什么可信，怎么上屏？** 以水温为例。CIC 上的工作线程向发动机电脑读取测量块。它先识别电脑类型，再检查回复的服务、标识、长度和字段。只有通过换算与范围检查的样本才会进入带时间戳的遥测状态。主页把同一个值写入文字模型，顶栏和右侧分屏还需要通过车机固件适配检查。

因此，主页有数字而右侧空白时，先查显示层。三个发动机读数同时消失而油量还在时，先查发动机共用的测量块。

本文以公开标准版 [v1.1.11](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/tree/5d80ecef2e598db056a089cce2d65430009e18fd) 为对照。**请从包含本手册的提交开始**，旧标签没有这次补充的离线工具和最小头文件。标准版第三行显示转速，不含车主专用改动、故障码操作或其他插件的安装文件。代码和文档沿用仓库许可证。

## 先在电脑上重现一个结果

```sh
git clone https://github.com/wangshihao0726-lang/bmw-cic-sport-data.git
cd bmw-cic-sport-data
git rev-parse HEAD
python3 tools/replay_calibration.py
```

需要 Git、Python 3 和 Clang 或 GCC。这一步在临时目录编译和运行宿主机程序，使用合成数据，无需车机、固件或 QNX。预期结尾为 `PASS 23 offline cases`。脚本同时检查内置表和一份有实际规则的 INI。它直接调用[项目的 C 解码器](../src/core/telemetry.c)。

下面用仪表回复做一次可以手算的检查。之后的命令均从仓库根目录执行。

```sh
python3 tools/replay_calibration.py --vendor siemens --ecu 60 --request 2121 --response 612138BA
```

`61 21` 是正响应和回显，后两字节按大端组合为 `0x38BA = 14522` 毫伏。整数除以 100 得到通道内部值 `145`，界面显示 `14.5 V`。输出应含 `MATCH VOLT=145` 和 `offset=2`。把回显改为 `61 22`，应拒绝。下面的反例要求程序返回 1。

```sh
rc=0
python3 tools/replay_calibration.py --vendor siemens --ecu 60 --request 2121 --response 612238BA || rc=$?
test "$rc" -eq 1
```

- 自定义输入须同时给出供应商、ECU 地址、请求和响应。十六进制载荷从诊断服务字节起算。使用合成或脱敏样本，命令行和历史记录可能留存参数。
- 省略 `--map` 使用内置通用表。指定 `--map` 时，文件必须包含可解析的有效规则。空白模板在这个工具里会报错，便于发现自己没有测到目标规则。车机启动时另有回退逻辑。
- 退出码 0 表示至少命中一条，1 表示没有命中，2 表示参数或规则文件有误。每一行 `MATCH` 都是独立候选。`--vendor unknown` 可能命中多套规则。这里不模拟在线身份识别、选路、轮询锁定或原车显示。
- 实际换算、不同代际发动机的差异和新车的证据要求见[标定教程](CALIBRATION_ZH.md)。特别留意同一个 `22 40 00` 在不同 ECU 上的布局差异。

## 系统如何分工

```mermaid
flowchart TD
    USB["安装包与安装器"] --> SDP["NOR 上的 SDP 描述文件、XML 和加载器"]
    USB --> HDD["硬盘上的核心与配置"]
    HMI["CIC HmiMain"] --> SDP
    SDP -->|"sd_core_bind / ABI v2"| HDD
    HDD --> W["worker_main 轮询与恢复"]
    W --> D["CIC 诊断服务与 ECU"]
    D -->|"诊断载荷"| P["身份匹配、规则选择和定点解码"]
    P --> T["遥测状态、来源、时间戳"]
    HMI -->|"原车续航模型 531"| T
    T --> U["push_ui"]
    U --> R["RHMI 主页面与设置"]
    U --> N["匹配固件后在 GUI 定时器刷新顶栏和分屏"]
    R -->|"操作与页面焦点"| W
```

| 要回答的问题 | 先读的实现 | 用什么证明 |
|---|---|---|
| 插 U 盘后为何出现菜单 | [包生成与安装](../tools/make_install_usb.py)、[描述文件](../assets/sdata/SDPlugin.manifest)、[页面定义](../assets/sdata/SDPlugin.xml) | 核对连接器、目标目录和最近一次安装结果 |
| 菜单如何连接采集线程 | [加载器](../src/plugin/sd_plugin_shim.c)、[ABI](../include/sdata/sd_core_abi.h)、[核心](../src/plugin/sd_core_main.c) | 区分创建、绑定、激活、焦点和线程退出，见[插件挂载](PLUGIN_ZH.md) |
| 注册成功为何还没有数据 | [传输](../src/core/moip_ro.c)、[车机平台](../src/plat/plat_qnx_sh4.c)、[轮询](../src/plugin/sd_core_main.c) | 分别核对路由、目标 ECU 身份、每项测量的响应，见[数据采集](DATA_PATH_ZH.md) |
| 如何判定一个字节代表油温 | [规则与解码](../src/core/telemetry.c)、[通道类型](../include/sdata/telemetry.h)、[候选表](../profiles/pid_maps/) | 对照独立测量，重放不同工况和错误样本，见[数据标定](CALIBRATION_ZH.md) |
| 为什么顶栏、主页、分屏会不一致 | [固件配置](../src/core/hmi_profile.c)、[原生显示](../src/core/hmi_native_b0909.c)、[分屏策略](../src/core/hmi_split.h) | 先查样本是否有效，再查显示开关、布局、焦点、启动保护 |
| 如何区分宿主机与车机结果 | [构建入口](../tools/build.py)、[目标文件审计](../tools/verify_sh4_elf.py) | 依次核对测试、目标架构、包内文件、特定固件的实车表现 |

做独立实现时，可以先用模拟回复驱动一个只有水温的页面。保留服务回显、长度、解码和过期四项检查。随后加上共享测量块、跨轮次锁定、失联恢复和后台释放。最后再接入车机加载器和可选原生显示。这样每一步都能用已知输入定位差异。

## 复现标准版的工程环境

### 宿主机测试

这次复验使用 macOS、Python 3.9.6、Apple Clang 21 和 ksh。其他 POSIX 环境需提供 C99、pthread、回环网络与可写的临时目录。完整安装脚本仿真使用 ksh。检查末尾的跳过项，缺少依赖时请记录未运行的检查。

```sh
python3 --version
command -v clang || command -v gcc
command -v ksh
python3 -B tools/build.py --host
python3 -B tests/test_native_split.py --san
```

构建器在 `out/build/host/` 编译宿主机程序，并写入 `out/receipt_host.txt`。其中的程序只用于计算机。等命令正常结束，早期的单个 PASS 不能代表整套通过。

| 检查 | 重点观察 |
|---|---|
| [核心单元测试](../tests/test_core.c) | 允许的请求、拒绝条件、固定精度换算、失效、温度提示和语言 |
| [协议模拟](../tests/test_e2e_moip.py) | 本地模拟 MOIP 与 GMTP，覆盖心跳、异常回复及插件联调 |
| [轮询测试](../tests/test_polling.py) | 前后台切换、发动机识别、故障恢复和连接释放 |
| [原生分屏测试](../tests/test_native_split.py) | 四种已知布局的菜单、右推左退、开关及原厂旅程数据显示恢复 |
| [安装和打包测试](../tests/test_tools.py) | 在临时目录检查安装、重复插盘、失败路径、文件归属与卸载 |

### 在已有 SH-4 工具链上交叉编译

目标为小端 SH-4、32 位指针、QNX 6.3.2。需自备合法可用、能在宿主机运行的交叉工具链。仓库不分发编译器、QNX SDK 或原厂二进制文件。复验使用 GCC 4.6.3，工具前缀中的版本号为 6.3.0。下面是一种可识别的目录结构。

```text
$QNX_ROOT/
  prefix/
    usr/bin/sh-unknown-nto-qnx6.3.0-gcc
    usr/bin/sh-unknown-nto-qnx6.3.0-as
    usr/bin/sh-unknown-nto-qnx6.3.0-ld
    usr/bin/sh-unknown-nto-qnx6.3.0-strip
    usr/libexec/gcc/sh-unknown-nto-qnx6.3.0/4.6.3/cc1
```

也支持把 `usr/` 直接放在根目录下。`find_qnx_toolchain` 依次检查命令行路径、`QNX_ROOT`、`SDATA_NTO_ROOT`、仓库内 `toolchain/qnx630`，再考虑 `QNX_HOST`。优先使用工具链根目录的 `mininc/`，缺少时使用[仓库附带的最小声明](../mininc/)。这些声明仅适用于本项目的独立编译，使用目标编译器给出的整数类型、指针类型和偏移量。不要把它们加到宿主机头文件路径中。

```sh
# 先把 QNX_ROOT 设置成上面展示的工具链根目录
test -d "$QNX_ROOT" && python3 -B tools/build.py --all --qnx-root "$QNX_ROOT"
python3 tools/verify_sh4_elf.py --profile sd_shim out/build/sh4_sd_shim/SDPlugin.so
python3 tools/verify_sh4_elf.py --profile sd_core out/build/sh4_sd_core/libsportdata_core.so
```

如果已单独跑过宿主机测试，`--sh4` 只执行目标构建及相应校验与打包。检查 `out/receipt.txt` 和六个 ELF 的审计结果。构建器生成的链接桩只用来检查依赖，严禁把 `out/build/stubs/` 放进安装包。真实车机还必须提供对应的库和符号。

| 产物 | 作用 | 复验标记 |
|---|---|---|
| `SDPlugin.so` | NOR 加载器 | 唯一导出 `pluginAppInfo`，上限 24,576 字节 |
| `libsportdata_core.so` | 硬盘核心 | 唯一导出 `sd_core_bind`，与加载器同一套 ABI |
| `sdata_helper` | 临时安装辅助程序 | 目标架构及允许的库依赖通过 helper 审计 |
| `libsportdata.so` | 历史 CFW 兼容模块 | 独立 `cfw` 审计，不能代替上面两个插件文件 |
| `moip_probe` 和 `hsfz_probe` | 两个独立诊断工具 | 各自通过 `exec` 审计，不作为常驻插件安装 |

[Windows 编译套件](../tools/pack_win_qnx_kit.py)面向独立探针。可选的 [Windows REMOTE_HMI 工具](../tools/win_remote_hmi_helper/README.md)是另一个项目目标。两者均不属于插件构建的依赖。

## 怎样证明自己编出了同一版

用同一源版本、编译器、汇编器、链接器和裁剪工具做比较。先核对 `git rev-parse HEAD`。下面的比较适用于这次交接时的标准版。后续有功能改动时要切换对照版本并解释差异。

```sh
git diff --exit-code 5d80ecef2e598db056a089cce2d65430009e18fd HEAD -- src include assets package tools/build.py tools/make_install_usb.py
```

从 [v1.1.11 正式发布页](https://github.com/wangshihao0726-lang/bmw-cic-sport-data/releases/tag/v1.1.11) 取得安装和卸载 ZIP，放在仓库根目录下的 `out/reference/`。保留 ZIP 原样，避免覆盖刚生成的包。下面先核对发布文件的原始 SHA-256，再逐项比对重建包的路径和内容。ZIP 时间戳和压缩器可能使整个新 ZIP 的哈希不同。

```sh
python3 - <<'PY'
import hashlib
from pathlib import Path
from zipfile import ZipFile

published = {
    "Install": "0fa10c128720960af2ecc1e19ab5b1a973471ce99b3eae44c17ed4f58bf1b2d4",
    "Uninstall": "59f085c812d657228ddc4b20cbceb6b56147c7b337ee2952ae21786a43492504",
}
for kind, digest in published.items():
    name = "BMW-CIC-SportData-" + kind + ".zip"
    ref = Path("out/reference") / name
    if hashlib.sha256(ref.read_bytes()).hexdigest() != digest:
        raise SystemExit("Check reference version and download integrity " + name)
    with ZipFile(ref) as a, ZipFile(Path("out") / name) as b:
        for z in (a, b):
            if len(z.namelist()) != len(set(z.namelist())) or z.testzip():
                raise SystemExit("Duplicate or damaged entry " + name)
        diff = sorted(set(a.namelist()) ^ set(b.namelist()))
        diff += [p for p in a.namelist() if p in b.namelist() and a.read(p) != b.read(p)]
        if diff:
            raise SystemExit(f"{kind} differences {diff}")
        print(kind, len(a.namelist()), "entries match")
PY
```

本次对照结果为 `Install 12 entries match`、`Uninstall 6 entries match`。这能验证打包出来的文件内容。它不能替代车机加载、字库、总线响应或操作手感的实车验证。

## 给下一位开发者或 AI 的交接任务

把仓库和下面这段任务说明一起交给接手者。先看许可范围，再开始工作。

> 从本仓库的标准版开始，记录当前提交号、主机 Build 和故障现象。先运行标定回放和宿主机测试，再按问题选择采集、标定或挂载章节。用一个最小、脱敏的失败样本证明问题，指出源码文件、函数、输入和预期输出。修复后让原样本通过，再增加至少一个应该被拒绝的反例。保留诊断白名单、身份检查、超时、分屏焦点交还和启动保护。没有实车证据的字段显示为未知。提交时分开列出宿主机模拟、目标编译、包内容比对和实车结果。缺少工具链或实车时明确标记未验证的部分。

| 交付记录 | 最少需要保留的信息 |
|---|---|
| 基线 | 提交号、是否标准版、测试工具版本、安装包摘要 |
| 适配范围 | CIC 完整 Build、脱敏后的 ECU 家族和协议、适用条件、未验证变体 |
| 标定证据 | 测量条件、独立参考值、合成样本、偏移起点、单位、容差、拒绝条件 |
| 运行证据 | 首次启动、重复安装、首次显示、断线恢复、切换分屏及恢复原厂视图 |
| 回退 | 已知可用的完整旧包、配置备份、卸载日志和仍存在的限制 |

上车前先读[安装说明](../HUMAN_GUIDE_ZH.md)。只在获授权的车辆上操作，停车并保持供电稳定。诊断采集可能占用会话，部分车型还会临时定义测量块。安装程序会写车机文件。标准版没有发动机清码、编码或刷写功能。不要同时运行其他诊断客户端。公开材料只保留最小合成样本，移除车主姓名、邮箱、VIN、设备标识、原始记录和固件。
