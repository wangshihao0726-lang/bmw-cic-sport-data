/*
 * 超薄 NOR Flash 加载层 (SDPlugin.so) 与车机硬盘核心引擎 (libsportdata_core.so)
 * 之间的纯 C 稳定 ABI 契约 (v2)。
 *
 * 所有 ID 与 assets/sdata/SDPlugin.xml 严格一一对应。
 */
#ifndef SDATA_SD_CORE_ABI_H
#define SDATA_SD_CORE_ABI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 与 SDPlugin.xml 一致的页面/事件/动作/模型 ID（避开 AAPlugin 10..245 与 CPPlugin 20..443） */
enum {
    SD_PAGE_MAIN         = 50u,
    SD_PAGE_TOP_MENU     = 70u,

    SD_EVT_OPEN_MAIN     = 506u,
    SD_EVT_OPEN_TOP_MENU = 507u,

    SD_ACT_TOGGLE_LANG   = 572u,
    SD_ACT_TOGGLE_SPLIT  = 573u,
    SD_ACT_OPEN_TOP_MENU = 574u,
    SD_ACT_TOP_OPT_OFF   = 575u,
    SD_ACT_TOP_OPT_WT    = 576u,
    SD_ACT_TOP_OPT_OIL   = 577u,
    SD_ACT_TOP_OPT_RPM   = 578u,
    SD_ACT_TOP_OPT_VOLT  = 579u,
    SD_ACT_TOP_OPT_FUEL  = 580u,
    SD_ACT_TOGGLE_BG     = 581u,

    /* 主界面 5 行数据 + 4 个菜单按钮 */
    SD_MODEL_LINE_WT     = 590u,
    SD_MODEL_LINE_OIL    = 591u,
    SD_MODEL_LINE_RPM    = 592u,
    SD_MODEL_LINE_VOLT   = 593u,
    SD_MODEL_LINE_FUEL   = 594u,
    SD_MODEL_BTN_TOP     = 595u,
    SD_MODEL_BTN_SPLIT   = 596u,
    SD_MODEL_BTN_LANG    = 597u,
    SD_MODEL_BTN_BG      = 598u,

    /* 二级顶栏设置菜单 6 个单选选项 + 1 行底部提示 */
    SD_MODEL_OPT_OFF     = 560u,
    SD_MODEL_OPT_WT      = 561u,
    SD_MODEL_OPT_OIL     = 562u,
    SD_MODEL_OPT_RPM     = 563u,
    SD_MODEL_OPT_VOLT    = 564u,
    SD_MODEL_OPT_FUEL    = 565u,
    SD_MODEL_OPT_HINT    = 566u,

    /* 原厂数据请求模型（v7 已彻底移除车速 vehicle.speed） */
    SD_DATA_TANKRANGE    = 531u,
    SD_DATA_MILEAGE      = 532u
};

/* 车机内部持久存储路径（绝不触碰 CarPlay /mnt/hbdebug/cpl/） */
#define SD_DATA_DIR         "/mnt/hbdebug/sdata"
#define SD_CORE_LIB_PATH    "/mnt/hbdebug/sdata/libsportdata_core.so"
#define SD_PID_MAP_PATH     "/mnt/hbdebug/sdata/pid_map.ini"
#define SD_HMI_PROFILE_PATH "/mnt/hbdebug/sdata/hmi_profile.ini"
#define SD_LANG_CFG         "/mnt/hbdebug/sdata/lang.cfg"
#define SD_TOP_BAR_CFG      "/mnt/hbdebug/sdata/top_bar.cfg"
#define SD_TOP_TEMP_CFG     "/mnt/hbdebug/sdata/top_temp.cfg"
#define SD_SPLIT_BAR_CFG    "/mnt/hbdebug/sdata/split_bar.cfg"
#define SD_POLL_BG_CFG      "/mnt/hbdebug/sdata/poll_bg.cfg"
#define SD_SNAPSHOT_PATH    "/mnt/hbdebug/sdata/snapshot.txt"
#define SD_PROBE_HITS_LOG   "/mnt/hbdebug/sdata/probe_hits.txt"
#define SD_LOG_PATH         "/mnt/hbdebug/sdata/sdata.log"
#define SD_CPL_ROUTE_LOCK        "/dev/shmem/cpl.route"
#define SD_CPL_ROUTE_LOCK_LEGACY "/mnt/hbdebug/cpl/route.lock"
#define SD_NO_BAR_FLAG      "/mnt/hbdebug/sdata/nobar.off"
#define SD_NO_SPLIT_FLAG    "/mnt/hbdebug/sdata/nosplit.off"
#define SD_NO_CDS_FLAG      "/mnt/hbdebug/sdata/nocds.off"
#define SD_NATIVE_TRY_LOCK  "/mnt/hbdebug/sdata/native_try.lock"

#define SD_CORE_ABI_VERSION 2u

typedef struct sd_host_ops {
    uint32_t    abi_version;
    void       *user;
    void      (*update_text_utf8)(void *user, uint32_t model_id, const char *utf8);
    void      (*log_line)(void *user, const char *line);
    void      (*trigger_event)(void *user, uint32_t event_id);
} sd_host_ops_t;

typedef struct sd_core_ops {
    uint32_t abi_version;
    void   (*on_action)(uint32_t action_id);
    void   (*on_page_focus)(int focused);
    void   (*on_rhmi_data)(uint32_t model_id, const char *utf8_val);
    void   (*destroy)(void);
} sd_core_ops_t;

typedef const sd_core_ops_t *(*sd_core_bind_fn)(const sd_host_ops_t *host);
const sd_core_ops_t *sd_core_bind(const sd_host_ops_t *host);

#ifdef __cplusplus
}
#endif

#endif /* SDATA_SD_CORE_ABI_H */
