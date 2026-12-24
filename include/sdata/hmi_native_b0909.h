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
 *   - 严格受 vptr 校验、isVisible 校验、nobar.off/nosplit.off 手动保命开关与 65 秒防循环重启熔断锁保护
 *   - 与 bmw-cic-mmi CarPlay/AA 的独立 L1 图层、多媒体状态栏及分屏娱乐详情零交集共存
 */
#ifndef SDATA_HMI_NATIVE_B0909_H
#define SDATA_HMI_NATIVE_B0909_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*sdata_native_log_fn)(const char *msg);

typedef struct sdata_native_cds_sample {
    uint32_t seq;
    uint32_t updated_ms; /* 仅宿主/测试可选，实车由消费方打 sdata_clock_ms() */
    int      wt_valid;
    int32_t  wt_c;       /* °C, -40..150 */
    int      oil_valid;
    int32_t  oil_c;      /* °C, -40..180 */
    int      rpm_valid;
    int32_t  rpm;        /* rpm, 0..9000 */
    int      fuel_valid;
    int32_t  fuel_01l;   /* 0.1L 定点, 0..1000 */
    int      range_valid;
    int32_t  range_km;   /* km, 0..2000 */
    int      spd_valid;
    int32_t  spd_kmh;    /* km/h, 0..320 */
} sdata_native_cds_sample_t;

enum {
    SDATA_NATIVE_IDLE          = 0, /* 尚未初始化/等待就绪 */
    SDATA_NATIVE_ACTIVE        = 1, /* 已匹配 Profile 且已挂载主线程定时器 */
    SDATA_NATIVE_NO_PROFILE    = 2, /* 未知固件，已安全降级关闭顶栏/分屏 */
    SDATA_NATIVE_GUARD_TRIPPED = 3  /* 启动熔断锁触发，已进入安全模式 */
};

void sdata_native_init(void *plugin_app, sdata_native_log_fn log_cb);
void sdata_native_set_profile_path(const char *path);
void sdata_native_set_lang(int lang);
/* Positive while iDrive owns the right pane or its content picker. */
int  sdata_native_split_busy(void);
int  sdata_native_get_status(void);
const char *sdata_native_status_str(void);
const char *sdata_native_get_profile_name(void);
void sdata_native_try_arm(void);
void sdata_native_publish(const char *top_slot_utf8,
                          int split_enabled,
                          char col1[5][32],
                          char col2[5][16]);
void sdata_native_publish_split_title(const char *title_utf8);
/* B1003 Build 51 supports only the RHMI page, even with a locally generated profile. */
int  sdata_native_b1003_main_only(const uint32_t *syms, uint32_t comm_adapter);
int  sdata_native_decode_cds_speed(int spd_valid, uint16_t raw_spd, int32_t *out_kmh);
int  sdata_native_decode_cds_raw(int temp_valid, uint8_t raw_wt, uint8_t raw_oil,
                                 int rpm_valid, uint16_t raw_rpm,
                                 int fuel_valid, uint8_t raw_tank_l, uint16_t raw_range_km,
                                 sdata_native_cds_sample_t *out);
size_t sdata_native_decode_most_fktids(const uint8_t *buf, size_t len,
                                       uint16_t *out_ids, size_t max_ids);
int  sdata_native_read_cds(sdata_native_cds_sample_t *out);
void sdata_native_shutdown(void);

#ifdef SDATA_HOST_TEST
void sdata_native_host_set_split_busy(int busy);
void sdata_native_get_published(char *top_out, unsigned top_cap,
                                int *split_en_out,
                                char col1_out[5][32],
                                char col2_out[5][16]);
void sdata_native_get_published_split_title(char *out, unsigned cap);
void sdata_native_host_inject_cds(const sdata_native_cds_sample_t *s);
int  sdata_native_host_run_selftests(const char *tmp_dir);
#endif

#ifdef __cplusplus
}
#endif

#endif /* SDATA_HMI_NATIVE_B0909_H */
