# Sport Data v1.1.11-I20T1

从本测试标签的仓库根目录构建，使用项目原有 QNX 交叉编译器和 ELF 检查工具。请提前设置 QNX_ROOT，并安装 ksh、Python 3 和本机 C 编译器。

~~~sh
python3 -B tools/build.py --all --qnx-root "$QNX_ROOT"
cd i20/installer
(cd out && shasum -a 256 -c SHA256SUMS.txt)
~~~

默认使用合成数据测试安装逻辑。构建使用预先核对的旧文件长度及 CRC32，无需用户资料。若持有对应的 2026.12.24 整合版，请将环境变量 I20_REFERENCE 指向该 ZIP，再运行以下命令。测试程序按 SHA-256 核对其中四个指定条目，仅用作不可执行的测试数据。该 ZIP 不随项目发布。

~~~sh
I20_USE_OUTPUT=1 python3 -B test_i20.py
~~~

默认核心取自仓库根目录下的 out/build/sh4_sd_core/libsportdata_core.so。必要时使用 --core 指定路径。必须包含 v1.1.11-I20T1 标记，体积在 102400 至 131072 字节之间并通过 sd_core 白名单检查。新核心一旦变化需重新生成两件套，回退包只认同批次配对的测试核心。请仅分发 i20/installer/out 下的两个 ZIP，分别解压到两只空盘。不能使用仓库根目录下 out 中的通用包。

测试版与回退版会分别检查入口和目录角色，确认实机 Build、L6、hbdata、SDP 布局、旧 XML、旧加载器和旧核心。manifest 按原件校验，只允许已有十进制连接器 ID 字段不同，不判断该车使用哪一个 ID。CRC32 和长度用于兼容性核对，不能用于鉴别恶意修改。压缩包内无整合版 XML、manifest、原始核心或加载器。

首次更新将原核心保存在同一台车的 /mnt/hbdebug/sdata/libsportdata_core.so.pre-I20T1。若已存在则校验，不覆盖。写入前在相同磁盘临时目录完成复制校验，经 sync 后用 mv 原子替换。回退从该备份恢复，同样先验证和复制。原始备份继续保留。两个角色都不卸载任何插件，不修改 NOR、配置或启动保护。重插当前版本仅导出日志，不触发重复重启。每次看 SD116.TXT 最后一个 SD116 START 区块，以 EXPORTED 和文件名确认该次导出。测试盘及回退盘内的 README.txt 为车主说明。

测试通过替换 QNX 入口路径、以同源码编译宿主辅助程序、使用本地临时目录和 HOST_DRY_RUN_SYSREBOOT 完成。覆盖错版、混盘、备份错误、中断写入、复插、日志导出及回退。没有实车验证。
