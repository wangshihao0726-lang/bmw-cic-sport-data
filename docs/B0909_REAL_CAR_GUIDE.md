# B0909-500-0920E 实车只读验证指南（历史 CFW 兼容参考）

> [!NOTE]
> **历史 CFW 兼容参考文档**：本文档记录早期 CFW 模块（`package/sport-data/libsportdata.so`）与 `moip_probe` 在 E92 B0909 实车上的初步摸底与标定步骤。
>
> **现行默认安装路径为全系通用原生 RHMI 双层插件**（`SDPlugin.so` + `libsportdata_core.so`，默认 `SDPlugin.manifest` connector `<id>17</id>` 并自动避让 CarPlay 及其他插件占用，顶栏时间旁框与右侧分屏已通过 11 符号指纹匹配 + 65 秒防循环重启熔断锁在 B0909 上实车验证启用）。日常安装与跨固件适配请直接参阅根目录 [README_ZH.md](../README_ZH.md) / [README.md](../README.md)。

本指南针对早期实测提取信息编写：
- **车型**：BMW E92 330i（中国版）· N52 · MSV80 (`0x12`) · GS1912 (`0x18`) · KOMBI (`0x60`) · JBE (`0x00`)
- **主机**：CIC HIGH (`CIC.C0D`, `ZB 9231730`, `Part 9231729`)
- **HmiMain**：`CIC_L6_Release B0909-500-0920E Build 84 - Rev:29470(+LC)  2009/05/27 17:40:14`

## 安全红线
1. 本工程**只允许只读诊断服务**（`1A` / `21` / `22` / `2C 10` / `2C 01|03 (F2xx/F3xx)` / `3E`）。
2. `0x14` (ClearDTC) 与所有写入、安全访问、复位、刷写服务已在代码与配置文件解析层永久拒绝。
3. 顶部时钟栏 `CPeerL6StatusBar` 仅作文本预览（`live_write_arm = 0`），不会在未经验证前修改 `HmiMain` 内存。

## 实车第一步：仅测只读 MOIP 通信（不动 HMI Flash）
1. 在确认 QNX 开发授权/目标环境就绪后，使用本工程 `moip_probe` 源码编译出 QNX SH-4 可执行文件并拷贝至 U 盘。
2. 车辆通电（建议 IGN ON 或怠速），执行：
   ```sh
   /fs/usb0/moip_probe --scan-e92 --log /fs/usb0/e92_moip_scan.log
   ```
3. 核查输出日志中以下 4 个地址的 `1A 80` 响应：
   - `0x00` (JBE)
   - `0x60` (KOMBI)
   - `0x12` (MSV80)
   - `0x18` (GS1912)
4. 若 `06/F7` 未列出，自动或手动加 `-t FA` 重试：
   ```sh
   /fs/usb0/moip_probe -t FA --scan-e92 --log /fs/usb0/e92_moip_fa.log
   ```

## 第二步：标定 `pid_map.ini`
拿到 MSV80 (`0x12`)、GS1912 (`0x18`)、KOMBI (`0x60`) 的真实 KWP `21 xx` / `2C 10 <id16>` 响应后：
1. 复制 `pid_map.ini.example` 为 `pid_map.ini`，放入插件数据目录（`data_dir` 或插件目录）。
2. 填入经过实测验证的 `ECU,REQ_HEX,OFFSET,ENC,SCALE_NUM,SCALE_DEN,OFFSET_VAL,MIN,MAX,verified`。
3. 重启插件后会自动优先加载 `pid_map.ini`；可在列表点击 `Save Debug Snapshot` 验证原始十六进制报文与换算结果。

## 第三步：B0909 部署注意事项
1. 本车 `/mnt/EFS_RO/Hmi/data/ro/Plugins` 目录出厂不存在，若将来安装 CFW bootstrap，需逐级创建目录。
2. `B0909` 的 `HmiMain` 没有 `addHandlerWithMap`，所有交互走 `addHandler(unsigned, Delegate)` + `Parcel`。
3. 早期 2009 版固件若菜单未出现，检查 `.manifest` 中 `<pluginAppConnector><type>MOST</type><id>124</id></pluginAppConnector>`。
4. `B0909` 的 `CPeerL6StatusBar` 导出地址已在 `include/sdata/statusbar_b0909.h` 中锁定，务必在完成前两步实车稳定性验证后再单独评估启用顶部栏写入。
