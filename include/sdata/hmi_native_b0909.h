/*
 * BMW CIC 通用原生 HMI GUI 主线程桥接接口（运行时 dlsym + hmi_profile.ini 动态驱动）。
 *
 * 通过 CHmiTimer::setTimer 在 HMI GUI 主线程安全驱动：
 *   1. CPeerL6StatusBar 顶部时钟栏方框右侧槽位 (m_TimeAmPmLabel / m_Navi_TimeAmPmLabel)
 *   2. CVehBoardComputer2Controller 专用右侧分屏「旅程电脑 / Trip computer」列表
 *
 * 安全红线：
 *   - 严格通过 11 个导出符号指纹匹配外部 /mnt/hbdebug/sdata/hmi_profile.ini 或内置 B0909 Profile
 *   - 未知固件自动安全降级为 SDATA_NATIVE_NO_PROFILE（绝不跳转硬编码地址，主界面 100% 零崩溃可用）
 *   - 严格受 vptr 校验、isVisible 校验、CarPlay route.lock 礼让、10 秒防循环重启熔断锁保护
 */
#ifndef SDATA_HMI_NATIVE_B0909_H
#define SDATA_HMI_NATIVE_B0909_H

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*sdata_native_log_fn)(const char *msg);

enum {
    SDATA_NATIVE_IDLE          = 0, /* 尚未初始化/等待就绪 */
    SDATA_NATIVE_ACTIVE        = 1, /* 已匹配 Profile 且已挂载主线程定时器 */
    SDATA_NATIVE_NO_PROFILE    = 2, /* 未知固件，已安全降级关闭顶栏/分屏 */
    SDATA_NATIVE_GUARD_TRIPPED = 3  /* 启动熔断锁触发，已进入安全模式 */
};

void sdata_native_init(void *plugin_app, sdata_native_log_fn log_cb);
void sdata_native_set_profile_path(const char *path);
void sdata_native_set_lang(int lang);
int  sdata_native_get_status(void);
const char *sdata_native_status_str(void);
const char *sdata_native_get_profile_name(void);
void sdata_native_try_arm(void);
void sdata_native_publish(const char *top_slot_utf8,
                          int split_enabled,
                          char col1[5][32],
                          char col2[5][16]);
void sdata_native_shutdown(void);

#ifdef SDATA_HOST_TEST
void sdata_native_get_published(char *top_out, unsigned top_cap,
                                int *split_en_out,
                                char col1_out[5][32],
                                char col2_out[5][16]);
int  sdata_native_host_run_selftests(const char *tmp_dir);
#endif

#ifdef __cplusplus
}
#endif

#endif /* SDATA_HMI_NATIVE_B0909_H */
