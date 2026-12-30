# CIC 怎样加载 Sport Data，怎样把控制权交还给原车

[复现索引](REPRODUCTION_ZH.md) · [数据采集](DATA_PATH_ZH.md) · [数据标定](CALIBRATION_ZH.md) · [车主安装说明](../HUMAN_GUIDE_ZH.md)

本文对应公开标准版 `v1.1.11`。先分开验收三件事。**安装器把文件放对位置，HmiMain 创建插件并显示主页，原生显示层在匹配的固件上更新顶栏和分屏。** 前一步成功，不能证明后一步成功。主页显示了水温，右侧仍显示旅程电脑，就该查原生显示层和分屏选择，无须先改发动机标定。

## 1. 从 U 盘走到车机菜单

```text
安装阶段
copie_scr.sh → SDATA/install.sh → 核对固件和连接器 → HDD 核心与配置
                                                  → NOR 上的 SDP 三件套
                                                  → 校验、恢复只读、决定是否请求重启
运行阶段
HmiMain → SDPlugin.manifest → SDPlugin.so 的 pluginAppInfo.create
                 └─ DescFile → SDPlugin.xml → 车辆信息 → Sport Data
                                   ↓
          loader_thread → sd_core_bind → worker_main → 遥测快照
                                                   ├─ RHMI 模型 → 主页和顶栏设置页
                                                   └─ 原生缓存 → GUI 定时器 → 顶栏和右侧
```

标准版以 CIC HIGH 的 `PluginApp` 机制运行在 `HmiMain` 进程内。完成安装并重启后，运行时从车机加载，U 盘只参与安装、导出或卸载。仓库另有历史 CFW 模块 `libsportdata.so`，把它放进 SDP 目录无法满足这个接口。

### 分层的原因

NOR 余量小，HDD 在启动时可能还没挂好。把创建菜单、注册回调和等待 HDD 的工作留给小型加载库，诊断、标定和实际绘制交给硬盘核心。只有核心变化时，安装器可以跳过 NOR 写入。

| 车机位置 | 职责与可核对的源码 |
|---|---|
| `/mnt/EFS_RO/Hmi/data/ro/Plugins/SDP/` | 安装器写入 `SDPlugin.manifest`、`SDPlugin.xml`、`SDPlugin.so`。保持三字母目录和大小写 |
| `/usr/Hmi/data/ro/Plugins/SDP/` | [manifest](../assets/sdata/SDPlugin.manifest) 中的运行时路径。`type=App`、`autoStart=true`，`file` 指向加载库，`DescFile` 指向 [XML](../assets/sdata/SDPlugin.xml) |
| `/mnt/hbdebug/sdata/` | `libsportdata_core.so`、`pid_map.ini`、可选 `hmi_profile.ini`、用户偏好、启动保护和日志 |
| `/tmp/sdata_helper` | [安装辅助程序](../tools/sdata_helper.c)，用于文件比对、构建识别和请求重启，无需常驻 |

[ELF 校验器](../tools/verify_sh4_elf.py) 对 `sd_shim` 规定上限 24 KiB，仅导出 `pluginAppInfo`，直接依赖 libc、AppFramework、CoreFramework。对 `sd_core` 规定上限 128 KiB，仅导出 `sd_core_bind`，直接依赖 libc 和 libsocket。核对 [加载库导出表](../src/plugin/sd_plugin_exports.map) 和 [核心导出表](../src/plugin/sd_core_exports.map)。宿主机能编译通过，仍需另做 SH-4 目标库校验。

### 安装器按什么顺序决定是否写入

按 [make_install_usb.py](../tools/make_install_usb.py) 里的 `build_packages`、`make_compact_installer`、`INSTALL_COPIE`、`INSTALL_SH` 阅读。**只在临时目录用仓库测试回放这些脚本**。车机安装按车主说明操作，先确认授权、供电稳定和 `REMOTE_HMI` 已启用。标准 U 盘脚本只尝试查询这项编码。

1. 构建器校验 XML 和 ID，生成三份连接器清单，对入口脚本做 LF 规范化和编码往返检查。正式安装 ZIP 共 12 个文件，根目录只有 `copie_scr.sh` 和 `SDATA/` 两项。构建目录里另有明文脚本备份和可选配置，不能把整个构建目录当作发布包。
2. 入口在 `/fs/usb0` 至 `/fs/usb2` 查找同一盘上的入口及第二行标记为 `# SD116` 的安装脚本，最多查三轮。多个合格盘会报 `FAIL_MULTIPLE_USB`。找到唯一安装盘后向 `SD116.TXT` 追加本次开始记录，初始化 `DONE` 和 `SDATA_INSTALL.log`，再调用安装脚本。SD116 是入口与载荷的配对标记。
3. 检查目录、载荷和辅助程序自检。全新安装时，若能读出 NOR 剩余空间且不足 40 KiB，会报 `FAIL_LOW_NOR`。无法解析空间时脚本只记录警告。辅助程序自检失败则停止。随后才选择清单并排查冲突。
4. 尝试把旧日志和配置复制到 `SDATA_EXPORT/`。标准版打印 `EXPORTED` 时未验证每个副本，复查实际文件的更新时间和内容。导出目录可能保留旧文件。勿公开原始车机日志。
5. 先更新 HDD 核心，再按配置保留规则处理文件。已有大写键规则的 `pid_map.ini` 通常保留，仅注释的文件通常刷新。这里用 `has_active_pid_rules` 做文本判断，不能证明规则能被核心解析。可选 `lang.cfg` 仅在车机没有该文件时写入。非 124 路径可用盘上的非空 `hmi_profile.ini` 更新配置。
6. 比对 SDP 三件套及旧目录。只有需要改变时才尝试将 NOR 重新挂载为可写。通常先复制到同目录 `.new`，设置权限，改名，再按字节验证。兼容迁移会在 SDP 写入成功后处理旧 `Plugins/SDATA`。非 124 路径还会向已有的区域插件目录同步 XML 和清单。完成后恢复只读并检查关键文件。
7. 版本号相同也可能触发覆盖。决定因素是安装器的文件比较和 `CHANGED`。若有变更且连接器不是 124，标准安装器还会清理旧 `shim.log` 和 `native_try.lock`。无变更、存在 `SDATA/noreboot.off` 或 NOR 未确认恢复只读时不请求自动重启。入口要同时看到成功返回、`DONE=OK` 和本次重启标志才会请求重启。

### 连接器 ID 和固件判断

`pluginAppConnector` 的 MOST ID 关系到应用能否接入 HMI。它与 ECU 地址、XML 模型号、测量值的字节偏移分别使用不同的编号。构建器从 ID 0 的模板派生两份清单，安装时只选一份写成 `SDPlugin.manifest`。

| 识别结果 | 清单与 ID | 限制 |
|---|---|---|
| `B0909-500-0920E-Build84` | `SDPlugin_0920E.manifest`，17 | 检查其他插件的 17 占用，已有 17 且构建未知时停止 |
| `B1003-500-0947B-Build51` | `SDPlugin_B1003.manifest`，124 | 只支持标准目录和主页。交叉检查构建、已有版本文件、旧安装身份及连接器占用。仅原厂 `A4AApp/A4AApp.manifest` 路径允许共享 124 |
| 通过预检的其余情况 | `SDPlugin.manifest`，0 | 部分未知构建也会落到这里。ID 0 不能证明固件兼容 |

安装器优先读取本次车机的 HMI 构建标识，Build 51 还会继续检查其他可见副本是否冲突。读不到时只认源码列出的两组完整版本配对，不能凭文件名、底盘或单个 L6 代号选 17 或 124。具体配对见 `INSTALL_SH` 的 `read_version` 后续分支。`H09232A` 需要实时构建标识，`I10244A` 还要求实时 Build 51 和匹配的 hbdata。已装 124 但本次无法确认时会停止。遇到身份或冲突错误，应保留日志核对环境，勿直接改清单强装。

## 2. HmiMain 和核心怎样连接

先读 [sd_plugin_shim.c](../src/plugin/sd_plugin_shim.c) 的 `pluginAppInfo`、`sd_create`、`loader_thread`、`sd_destroy`，再读 [sd_core_main.c](../src/plugin/sd_core_main.c) 的 `sd_core_bind`、`worker_main` 和 `core_destroy`。

1. `pluginAppInfo` 是数据描述符，含三个置零的 32 位字段和创建、销毁两个函数指针。QNX 目标编译期检查总长 20 字节。宿主机的指针宽度可能不同。
2. `sd_create` 通过宿主运行库分配 512 字节的对象空间，用框架构造 `PluginApp`，注册状态、控件、动作和续航回调。生命周期观察仅在六个符号与对象虚表及边界均匹配后启用，使用当前实例的表副本。布局不符则跳过这层观察，继续用框架回调。这个检查与后文的顶栏固件检查相互独立。
3. 加载线程最多先等 10 秒，UI 激活后可提前结束等待。若跳过了生命周期观察且仍未激活，则允许 UI 更新。随后最多检查核心文件 120 次，间隔约 1 秒。路径存在后执行 `dlopen` 并解析 `sd_core_bind`。此时如果库加载或绑定失败，本轮直接报错。120 次重试只用于等待文件出现。
4. [ABI v2](../include/sdata/sd_core_abi.h) 双向核对版本。加载库提供 `user`、`update_text_utf8`、`log_line`、`trigger_event`。核心返回 `on_action`、`on_page_focus`、`on_rhmi_data`、`destroy`。修改结构布局或调用约定必须成对处理两边和测试。两个二进制混用可能在绑定处失败。
5. 核心在启动工作线程前加载显示设置、后台开关、语言和 PID 规则，初始化原生显示缓存。加载线程发布绑定成功的接口后，把提前到达的续航值和当前页面可见状态传给核心。未绑定时的按钮动作不会排队重放。
6. 退出时加载库先设置 `g_quit` 并等待加载线程结束，解除核心引用，再调用核心销毁。核心请求中止诊断、等待工作线程、停止原生定时器、恢复实例状态并关闭连接。加载库最后恢复原实例虚表并调用宿主析构。关闭时不能先释放界面对象再等待工作线程。

## 3. 一次旋钮操作如何变成模型更新

XML 声明页面、组件、动作和模型，核心只传稳定的数字 ID 和文本。`pluginApp` 的 `applicationType="VehicleInformation"` 决定入口挂在哪个原车菜单。标准版构建要求 manifest 和 XML 的原始字节全为 ASCII，中文等本地化文字在运行时通过模型发布。下面的对应关系应同时在 XML、ABI 头文件、`sd_create` 注册表和核心 `on_action` 里核对。

| 页面或来源 | 控件 | 动作 | 数据模型与效果 |
|---|---|---|---|
| 主页 50 | 60 至 64 | 只读标签 | 590 至 594，依次为水温、油温、转速、电压一行、油量一行 |
| 主页 50 | 65 | 574 | 595，进入顶栏设置 |
| 主页 50 | 66 | 573 | 596，切换分屏覆盖 |
| 主页 50 | 67 | 572 | 597，切换语言 |
| 主页 50 | 68 | 581 | 598，切换后台采集 |
| 顶栏设置 70 | 71 至 76 | 575 至 580 | 560 至 565，关闭、水温、油温、转速、电压、油量 |
| 顶栏设置 70 | 77 | 提示标签 | 566 |
| 原车 RHMI | `vehicle.tankrange` | 数据更新 | 531，剩余续航。头文件中的 532 未在这份 XML 中订阅 |

按下 65 后，加载库把动作 574 交给核心。核心先用 `push_top_menu_models` 发布选项，再请求事件 507。XML 将事件 507 连接到 HMI 动作 504，目标为状态 70。选择 74 会把 578 减去 575，得到模式 3，保存到 `top_bar.cfg` 并刷新模型。XML 还声明了 506 → 503 → 50，当前顶栏选项处理没有主动触发这个返回事件。

首次启动无偏好时，顶栏默认水温，分屏和后台采集默认开启。旧 `top_temp.cfg` 的关闭值仍可生效。分屏、后台、语言依次使用 `split_bar.cfg`、`poll_bg.cfg`、`lang.cfg`。启用分屏只表示允许覆盖，实际还需原车显示相应的旅程电脑窗格。

### 防止回调把界面卡住

- **UI 可调用**。激活、控件回调或数据回调可以让加载库开始更新模型。非 ASCII 文本在宿主宽字符接口可用时转成 UTF-16。该状态本身不能证明页面在前台。
- **页面有焦点**。50 和 70 的状态事件 1 由 `page_focus_value` 解析。只接受剩余一字节且能读出 0 或 1 的载荷。1 记录当前页，0 或未知值只清除对应页的记录。例子是先收到 70 获焦，再收到 50 失焦，70 仍保持前台。60、65 间的控件焦点变化不判为离开页面。
- **右侧占用旋钮**。原生分屏单独取样。即使左侧没有收到失焦回调，右侧交互期间也要暂停 RHMI 模型写入。页面失焦后，后台是否继续取数由 `update_poll_mode_locked` 判断，详见[数据采集](DATA_PATH_ZH.md)。
- **回调可重入**。`push_ui` 在核心锁内整理遥测快照并复制到原生缓存，释放核心锁后才调用宿主。`publish_model` 按文本去重，在交互或页面离开时使缓存失效。加载库的 UI 锁支持同线程重入，因为 `updateModel` 或 `triggerEvent` 可能同步带来另一次焦点回调。不要在持有核心锁时等待宿主返回。

## 4. 顶栏和分屏如何安全降级

[hmi_native_b0909.c](../src/core/hmi_native_b0909.c) 同时包含多个固件家族。核心工作线程调用 `sdata_native_try_arm`，最早在第 4 次调用时尝试匹配。原生绘制交给 GUI 线程的 `hmi_main_timer_cb`，周期 500 ms。工作线程仅发布文本和状态快照，诊断等待不能放进绘制回调。

| 分支 | `resolve_and_match_profile` 的选择 | 顶栏更新 |
|---|---|---|
| B0909 | 先确认所需的 14 个导出符号存在，匹配 11 个指纹地址，优先外部同架构配置，再查内置 Build 84 | 对普通和导航时钟旁的标签实例处理文本更新，关闭时交还原车 |
| B1203 族，含 B1009 | 匹配 11 个指纹地址以及通信适配器。先排除 B1003 Build 51，再查同架构外部配置和内置 Build 72、Build 105、B1009 Build 100 | 普通与地图界面的状态栏对象不同，分别使用校验过的更新路径 |
| B1003 Build 51 | `sdata_native_b1003_main_only` 命中时直接走主页模式，先于外部配置和定时器启动保护 | 不启用原生顶栏和分屏 |

配置字段及校验见 [hmi_profile.c](../src/core/hmi_profile.c)、[B0909 样本](../profiles/hmi_profiles/B0909-500-0920E-Build84.ini) 和 [B1009 样本](../profiles/hmi_profiles/B1009-500-1023AJ-Build100.ini)。启动时还会核对实际函数和对象链。固件不匹配时可显示 `NO_PROFILE`，对象尚未就绪时可能暂留 `IDLE`。二者都要和主页能否加载分开诊断。原生定时器进入 `ACTIVE` 也不保证每个窗格已可见。

### 分屏的关键是让原车拥有导航权

按 [hmi_split.h](../src/core/hmi_split.h) 的 `split_phase_next`、`split_plan` 和原生桥的 `split_tick` 追踪。只有 `split_layout` 确认的四种布局能执行覆盖。外部 INI 单独匹配不足以启用分屏。

| 状态 | 当前可以做什么 |
|---|---|
| `SPLIT_LEFT` | 左侧操作，右侧被动显示。仅在旅程列表实例、可见性、未锁定状态和五行命令映射都通过检查后绘制 |
| `SPLIT_RIGHT` | 右侧拥有旋钮。停止写旅程行和普通 RHMI 模型，让原车处理左右导航 |
| `SPLIT_PICKER` | 原车选择器已打开。仅在可见且未锁定时处理命令 12 的菜单文字。保留原始命令、选中行和右侧标题 |
| `SPLIT_SETTLING` | 从右侧、选择器或未知状态返回后的第一个空闲样本。再等一次稳定采样，避免两个回调之间短暂失焦被当成返回 |
| `SPLIT_UNKNOWN` | 跳过旅程行覆盖。未知状态不会单独阻断 RHMI 主页 |

右侧覆盖原厂旅程电脑列表，按命令 1 至 5 查实际行号，列 1 和 2 成对更新数值与单位。首次可见、行号变化或定期重绘时整批更新，中间只更新变动的行。原厂也会在两次定时器之间刷新。只有当前列表实例仍可见、焦点在左侧且该单元格已由插件绘制时，`split_keep_cell` 才允许保留它。其余写入交还原车。这样可以减少原车旅程数据短暂跳回来的情况。

关闭分屏时，等原列表可见、未锁定且焦点稳定回到左侧，再解除文本处理并请求原车刷新一次。若控制器或列表换了实例，舍弃旧记录。不要模拟按键、改选择行、写右侧标题或在原车更新批次里另行锁住列表。菜单改名和右侧标题是两个不同目标。

### 防循环重启

`native_try.lock` 记录原生显示启动未完成次数。前次未完成一次，还允许再试。连续两次未完成或内容不可识别时，后续启动会走 `GUARD_TRIPPED`。写锁失败也不会启动原生定时器。定时器创建失败或正常提前退出时会尝试恢复原计数。

至少发生一次原生显示更新后，标准版累计 130 个 500 ms 回调才尝试清除锁，按标称周期约 65 秒。定时器启动时保护仍在生效。即便看到 `boot-guard cleared`，该分支也没有检查 `unlink` 的返回值，需另核对锁文件状态。先保留构建和启动日志，检查配置或异常退出原因。不要用反复覆盖安装或手动删锁代替排障。

## 5. 按最后一个成功信号排障

| 观察到的现象 | 下一步 |
|---|---|
| 盘上无新记录 | 查根目录、盘是否可写、手套箱 USB 和本次 `SD116 START`。先排除入口未执行和记录写不进去 |
| `FAIL_LAYOUT`、`FAIL_HELPER`、`FAIL_*BUILD` 或 ID 冲突 | 核对完整同版安装包、`SDATA_INSTALL.log` 中的构建来源和清单。先解决预检失败 |
| `UP_TO_DATE_NO_REBOOT` | 核对本次日志中的 `SAME` 和选定 ID。文件一致时重复插盘可用于导出 |
| `DONE=OK`，重启后无入口 | 查实际重启、`REMOTE_HMI`、清单路径和连接器，再查 `shim.log` 中是否出现 `sd_create enter`。硬盘未就绪也会影响日志落盘 |
| `loader core missing` | 等待 HDD 核心文件超时。检查上次核心部署和硬盘可用性 |
| `loader core load error` | 文件已经可见。核对库架构、依赖、导出、ABI 版本及绑定是否成功 |
| `loader core bound v2` 且主页显示 `--` | 加载已成功。按 `sdata.log` 检查前后台状态、会话、有效回包和[标定](CALIBRATION_ZH.md) |
| 主页有数，顶栏或分屏缺失 | 查 `NO_PROFILE`、`GUARD_TRIPPED`、`nobar.off`、`nosplit.off`、GUI 定时器和原车窗格。资料不匹配时保留主页模式 |
| 右推后显示变化或左推异常 | 对照 `RF1: right`、`RF1: stock picker`、`RF1: left`、`RF1: passive trip rows updated` 等日志。短暂回到原车内容可能正是交还焦点 |

### 失败恢复和卸载

安装器按单文件更新，整个过程没有跨 HDD 和 NOR 的事务。普通路径在部分 NOR 写入失败时可能清除不完整的 SDP 目录。Build 51 识别到原有 SDP 后会设置 `KEEP_SDP`，避免整目录删除，但不能保证恢复每个已写文件的旧版本。失败时保留日志和原安装包，先确认恢复只读和供电情况，勿混用版本拼接修复。

需要移除时使用同项目的完整卸载包，提前另存配置和日志。查看 `UNINSTALL_COPIE`、`UNINSTALL_SH` 和 `safe_remove_plugin_dir`。卸载器保护原车及其他插件的已知目录，优先删除清单和 XML，然后处理加载库、硬盘目录和对应菜单缓存。若日志明确提示 `SDPlugin.so busy`，待重启释放占用后再用同一卸载盘清理一次。复查 `SDATA_UNINSTALL.log`，尤其注意残余文件和只读恢复警告。第三方混装目录需先核清文件归属。

## 6. 不接车复现

在仓库根目录运行。需要 Python 3、C99 编译器和 `ksh`，缺少 `ksh` 时安装回放会跳过。第一组使用临时目录和模拟挂载，第二组用替身列表与控制器回放实际分屏逻辑。

```sh
python3 -B tests/test_tools.py \
  TestKshScriptsAndSyntax.test_compact_installer_keeps_only_two_root_items \
  TestLiveKshInstallerAndDumper.test_auto_connector_overlay_and_repeat \
  TestLiveKshInstallerAndDumper.test_b1003_protect_existing_install_on_mismatch_or_failed_copy \
  TestLiveKshInstallerAndDumper.test_nor_partial_write_rollback_and_cpl_preserved \
  TestLiveKshInstallerAndDumper.test_force_clean_uninstaller_555_ebusy_and_no_reboot_loop
python3 -B tests/test_native_split.py --san
```

第一组应运行 5 项，逐项查看是否有跳过。第二组应打印 B0909、B1009、B1203、B1203_B105 四组 PASS。编译器缺少地址或未定义行为检查器时可以去掉 `--san` 做普通回放，但须记录未执行的检查。

完整宿主机回归用 `python3 tools/build.py --host`。[test_sd_plugin_host.c](../tests/test_sd_plugin_host.c) 中的 `test_page_visibility` 和 `test_shim_p0_p1_regressions` 覆盖迟到失焦、绑定期间销毁、同步回调重入和加载失败提示。[test_native_split.py](../tests/test_native_split.py) 和 [native_split_fixture.c](../tests/native_split_fixture.c) 验证焦点与原车刷新交错。[test_tools.py](../tests/test_tools.py) 验证安装和卸载脚本。

离线回放无法验证特定车机的物理存储、运行时对象布局、字体或真实旋钮事件。实车验收需安全停车，记录准确构建和插件版本，分别验证冷启动、顶栏跨分钟、右推选项和左推返回、关闭后原车旅程刷新、再次开启、离开 Sport Data 到其他页面以及重复插盘的行为。
