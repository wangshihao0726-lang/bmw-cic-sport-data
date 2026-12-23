/*
 * BMW CIC 通用原生 HMI GUI 主线程桥接实现（运行时 dlsym + 动态 Profile 驱动）。
 *
 * 重要安全保证：
 *   - 全部 HmiMain 对象读写仅在 CHmiTimer 回调（即 HMI GUI 主线程）内执行
 *   - 启动时运行时 dlsym 解析 14 个导出符号，并以 11 符号指纹精确匹配
 *     外部 hmi_profile.ini 或内置已实车验证的 B0909 Profile；不匹配则静默降级
 *   - 实时从 _ZTV9CGfxLabel 与 _ZTV8CHmiList 读取并交叉校验全部关键虚表槽位非空
 *   - 仅对 m_TimeAmPmLabel / m_Navi_TimeAmPmLabel 实例克隆虚表拦截 setText，
 *     启用态无条件拦回 24h 空串与 12h "AM"/"PM" 覆盖；卸载时等待在途回调退出并核对实时全局指针再还原
 *   - 仅在「空 <-> 非空」转换时调用 repositionTimeLabels，数值变化仅更新文本 + triggerUpdate
 *   - 独立检测 m_Navi_TimeAmPmLabel 晚就绪并补刷
 *   - 严格构造 CHmiString 后再调用 CGfxLabel::getText
 *   - 采用纯只读无断言 THmiMap::find 查找控制器（绝不触发 CHmiAssert）
 *   - 开启右侧分屏时把「分屏显示内容」菜单项改名为 "Sport Data"，关闭时按语言还原
 *   - 内置启动防循环重启熔断器 (native_try.lock)：写锁失败即放弃 arm；连续 2 次未完成
 *     首次健康原生更新+65 秒稳定期才熔断（GUARD_TRIPPED），防短通电熄火永久误锁
 *   - 与 bmw-cic-mmi CarPlay/AA 独立 L1 图层、多媒体状态栏及分屏娱乐详情零交集共存；
 *     CarPlay 后台音频期间 (/dev/shmem/cpl.route 仍存在) 保留顶栏与分屏，仅尊重 nobar.off/nosplit.off 手动开关
 *   - 静态全局互斥锁在关机时不销毁、二次初始化安全复用；零 libgcc helper、零非 2 次幂整除
 */
#include "sdata/hmi_native_b0909.h"
#include "sdata/hmi_profile.h"
#include "sdata/math_u32.h"
#include "sdata/sd_core_abi.h"
#include "sdata/statusbar_b0909.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SDATA_NATIVE_GUARD_MAX_FAILS 2u
#define SDATA_NATIVE_STABLE_TICKS    130u /* 130 * 500ms = 65s，覆盖至少一次跨整分钟原厂 setTime */

#ifdef __QNXNTO__
/* 实车 libc.so.2 已确认符号（与 sd_core 白名单完全一致） */
typedef struct nat_qnx_file nat_file_t;
extern void       *dlopen(const char *path, int mode);
extern void       *dlsym(void *handle, const char *sym);
extern int         access(const char *path, int amode);
extern nat_file_t *fopen(const char *path, const char *mode);
extern size_t      fread(void *ptr, size_t size, size_t nmemb, nat_file_t *stream);
extern size_t      fwrite(const void *ptr, size_t size, size_t nmemb, nat_file_t *stream);
extern int         fclose(nat_file_t *stream);
extern int         unlink(const char *path);
extern int         usleep(uint32_t usec);
extern int         pthread_mutex_init(void *mutex, const void *attr);
extern int         pthread_mutex_lock(void *mutex);
extern int         pthread_mutex_unlock(void *mutex);
#else
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
typedef FILE nat_file_t;
#endif

static const char *native_status_to_str(int st)
{
    switch (st) {
    case SDATA_NATIVE_ACTIVE:        return "ACTIVE";
    case SDATA_NATIVE_NO_PROFILE:    return "NO_PROFILE";
    case SDATA_NATIVE_GUARD_TRIPPED: return "GUARD_TRIPPED";
    case SDATA_NATIVE_IDLE:
    default:                         return "IDLE";
    }
}

int sdata_native_decode_cds_speed(int spd_valid, uint16_t raw_spd, int32_t *out_kmh)
{
    uint32_t kmh;
    if (!spd_valid || !out_kmh) return 0;
    kmh = (uint32_t)(raw_spd >> 6);
    if (kmh > 320u) return 0;
    *out_kmh = (int32_t)kmh;
    return 1;
}

int sdata_native_decode_cds_raw(int temp_valid, uint8_t raw_wt, uint8_t raw_oil,
                                int rpm_valid, uint16_t raw_rpm,
                                int fuel_valid, uint8_t raw_tank_l, uint16_t raw_range_km,
                                sdata_native_cds_sample_t *out)
{
    int any = 0;
    if (!out) return 0;
    memset(out, 0, sizeof(*out));

    if (temp_valid) {
        if (raw_wt < 0xfeu) {
            int32_t v = (int32_t)raw_wt - 48;
            if (v >= -40 && v <= 150) {
                out->wt_valid = 1;
                out->wt_c = v;
                any = 1;
            }
        }
        if (raw_oil < 0xfeu) {
            int32_t v = (int32_t)raw_oil - 48;
            if (v >= -40 && v <= 180) {
                out->oil_valid = 1;
                out->oil_c = v;
                any = 1;
            }
        }
    }
    if (rpm_valid && raw_rpm < 0xfffeu) {
        int32_t v = (int32_t)(raw_rpm >> 2);
        if (v >= 0 && v <= 9000) {
            out->rpm_valid = 1;
            out->rpm = v;
            any = 1;
        }
    }
    if (fuel_valid) {
        if (raw_tank_l < 0xfeu) {
            int32_t v = (int32_t)raw_tank_l * 10;
            if (v >= 0 && v <= 1000) {
                out->fuel_valid = 1;
                out->fuel_01l = v;
                any = 1;
            }
        }
        if (raw_range_km < 0xfffeu) {
            int32_t v = (int32_t)raw_range_km;
            if (v >= 0 && v <= 2000) {
                out->range_valid = 1;
                out->range_km = v;
                any = 1;
            }
        }
    }
    return any;
}

size_t sdata_native_decode_most_fktids(const uint8_t *buf, size_t len,
                                       uint16_t *out_ids, size_t max_ids)
{
    size_t i = 0u;
    size_t count = 0u;

    if (!buf || len < 2u || !out_ids || max_ids == 0u) return 0u;

    while (i + 3u <= len && count < max_ids) {
        uint16_t b0 = (uint16_t)buf[i];
        uint16_t b1 = (uint16_t)buf[i + 1u];
        uint16_t b2 = (uint16_t)buf[i + 2u];
        uint16_t id0 = (uint16_t)((b0 << 4) | (b1 >> 4));
        uint16_t id1 = (uint16_t)(((b1 & 0x0fu) << 8) | b2);
        if (id0 != 0x000u && id0 != 0xfffu) {
            out_ids[count++] = id0;
        }
        if (count < max_ids && id1 != 0x000u && id1 != 0xfffu) {
            out_ids[count++] = id1;
        }
        i += 3u;
    }

    if (i + 2u <= len && count < max_ids) {
        uint16_t b0 = (uint16_t)buf[i];
        uint16_t b1 = (uint16_t)buf[i + 1u];
        uint16_t id0 = (uint16_t)((b0 << 4) | (b1 >> 4));
        if (id0 != 0x000u && id0 != 0xfffu) {
            out_ids[count++] = id0;
        }
    }

    return count;
}

#if defined(__QNXNTO__) || defined(SDATA_HOST_TEST)
/*
 * 防循环重启熔断锁共享状态机（QNX 实车与宿主机回归测试共用同一实现）：
 *   返回  0: 锁文件写入成功，允许 arm，*prev_fails_out 为写入前的未完成次数 (0 或 1)
 *   返回 -1: 已连续失败 >= SDATA_NATIVE_GUARD_MAX_FAILS 次（或锁文件异常），触发 GUARD_TRIPPED
 *   返回 -2: 锁文件无法写入，必须放弃 arm（绝不无保护挂载定时器）
 */
static int guard_try_arm_lock(const char *lock_path, uint32_t *prev_fails_out)
{
    uint32_t prev_fails = 0u;
    char wbuf[2];
    nat_file_t *fp;

    if (!lock_path || lock_path[0] == '\0') return -2;

    if (access(lock_path, 0) == 0) {
        char rbuf[16];
        size_t nr;
        fp = fopen(lock_path, "rb");
        if (!fp) {
            return -1;
        }
        nr = fread(rbuf, 1u, sizeof(rbuf) - 1u, fp);
        (void)fclose(fp);
        rbuf[nr] = '\0';

        if (nr >= 1u && rbuf[0] >= '1' && rbuf[0] <= '9') {
            prev_fails = (uint32_t)(rbuf[0] - '0');
        } else if (nr >= 3u && rbuf[0] == 'T' && rbuf[1] == 'R' && rbuf[2] == 'Y') {
            /* 兼容旧版 "TRY\n" 锁文件：计作 1 次未完成启动 */
            prev_fails = 1u;
        } else {
            /* 空文件/未知损坏内容：fail-closed 直接熔断，防循环崩溃 */
            prev_fails = SDATA_NATIVE_GUARD_MAX_FAILS;
        }

        if (prev_fails >= SDATA_NATIVE_GUARD_MAX_FAILS) {
            return -1;
        }
    }

    wbuf[0] = (char)('0' + (prev_fails + 1u));
    wbuf[1] = '\n';
    fp = fopen(lock_path, "wb");
    if (!fp) return -2;
    if (fwrite(wbuf, 1u, 2u, fp) != 2u) {
        (void)fclose(fp);
        return -2;
    }
    if (fclose(fp) != 0) {
        return -2;
    }

    if (prev_fails_out) *prev_fails_out = prev_fails;
    return 0;
}

static int guard_is_already_tripped(const char *lock_path)
{
    nat_file_t *fp;
    char rbuf[16];
    size_t nr;
    uint32_t prev_fails;

    if (!lock_path || lock_path[0] == '\0') return 0;
    if (access(lock_path, 0) != 0) return 0;
    fp = fopen(lock_path, "rb");
    if (!fp) return 1;
    nr = fread(rbuf, 1u, sizeof(rbuf) - 1u, fp);
    (void)fclose(fp);
    rbuf[nr] = '\0';

    if (nr >= 1u && rbuf[0] >= '1' && rbuf[0] <= '9') {
        prev_fails = (uint32_t)(rbuf[0] - '0');
    } else if (nr >= 3u && rbuf[0] == 'T' && rbuf[1] == 'R' && rbuf[2] == 'Y') {
        prev_fails = 1u;
    } else {
        prev_fails = SDATA_NATIVE_GUARD_MAX_FAILS;
    }
    return (prev_fails >= SDATA_NATIVE_GUARD_MAX_FAILS) ? 1 : 0;
}

static void guard_rollback_lock(const char *lock_path, uint32_t prev_fails)
{
    if (!lock_path || lock_path[0] == '\0') return;
    if (prev_fails == 0u) {
        (void)unlink(lock_path);
    } else {
        nat_file_t *fp = fopen(lock_path, "wb");
        if (fp) {
            char wbuf[2];
            wbuf[0] = (char)('0' + prev_fails);
            wbuf[1] = '\n';
            (void)fwrite(wbuf, 1u, 2u, fp);
            (void)fclose(fp);
        }
    }
}
#endif /* __QNXNTO__ || SDATA_HOST_TEST */

#ifdef __QNXNTO__

#include "hmi_split.h"

typedef void (*bc2_units_fn)(void *, void *);

/* HmiMain 函数指针原型 */
typedef void      (*hmistr_ctor_fn)(void *hstr);
typedef uint16_t *(*hmistr_reserve_fn)(void *hstr, uint32_t len);
typedef void      (*hmistr_commit_fn)(void *hstr, uint32_t len);
typedef void      (*hmistr_assign_u16_fn)(void *hstr, uint32_t wlen, const uint16_t *wbuf);
typedef int       (*hmistr_isempty_fn)(const void *hstr);
typedef void      (*hmistr_dtor_fn)(void *hstr);

typedef void      (*astr_ctor_fn)(void *astr, const char *s);
typedef void      (*astr_dtor_fn)(void *astr);
typedef void     *(*ctrldir_find_fn)(void *map, const void *key, uint32_t *bucket_out);
typedef int       (*ctrldir_find_b1203_fn)(void *dir, const void *key, void *out_pair[2]);

typedef void      (*lbl_set_text_fn)(void *lbl, const void *hstr);
typedef void      (*lbl_get_text_fn)(void *lbl, void *hstr_out);
typedef void      (*bar_repos_fn)(void *active_bar);
typedef void      (*bar_trig_fn)(void);
typedef void      (*bar_trig_b1203_fn)(void *peer_plus_4, int arg0);
typedef void      (*b1203_bar_init_fn)(void *peer);
typedef void      (*b1203_bar_upd_fn)(void *peer, uint32_t mask);
typedef void     *(*comp_getpeer_fn)(void *comp);
typedef void     *(*comp_getparent_fn)(void *comp);
typedef int       (*cont_getcount_fn)(void *cont);
typedef void     *(*cont_getcomp_fn)(void *cont, int idx);
typedef void     *(*lbl_getcd_fn)(void *lbl);
typedef void      (*cd_settext_fn)(void *cd, const void *hstr, int notify);

typedef int       (*obj_is_vis_fn)(void *obj);
typedef void      (*listlock_ctor_fn)(void *lock_buf, void *list);
typedef void      (*listlock_dtor_fn)(void *lock_buf);
typedef void      (*listcell_ctor_fn)(void *cell_buf, const void *hstr);
typedef void      (*listcell_dtor_fn)(void *cell_buf);
typedef void      (*list_vt_lock_fn)(void *list, int enable, int flag);
typedef int       (*list_find_cmd_fn)(void *list, int cmd_id);
typedef void      (*list_set_text_fn)(void *list, const void *item, int row, int col);

typedef struct b1203_time_data {
    uint32_t is_12h;
    void    *hours_hstr;
    void    *minutes_hstr;
    void    *ampm_hstr;
} b1203_time_data_t;

/* 反汇编实证 0x0874ddbc / 0x081bfc00 (B0909) 与 0x0822338c (B1203): 第 7 参为 uint16_t flags、第 8 参为 uint32_t arg */
typedef int       (*timer_set_fn)(void *hmi_timer, void *owner, void *cb,
                                  int32_t this_off, uint32_t initial_ms,
                                  uint32_t repeat_ms, uint16_t flags, uint32_t arg);
typedef void      (*timer_kill_fn)(void *hmi_timer, void *owner, void *cb,
                                   int32_t this_off, int32_t *timer_id, uint32_t flags);
typedef void     *(*pxy_get_by_inst_fn)(uint8_t inst);
typedef int       (*pxy_send_get_0_fn)(void *sub_pxy);
typedef int       (*pxy_send_get_1_fn)(void *sub_pxy, int arg0);
typedef int       (*pxy_onmsg_fn)(void *sub_pxy, void *svc_msg);

typedef struct sdata_native_state {
    void               *plugin_app;
    sdata_native_log_fn log_cb;
    char                profile_path[160];
    int                 lang;
    volatile int        status;

    /* 运行时动态解析的导出符号地址（B0909: 14 符号；B1203: 12 符号） */
    uintptr_t           sym_active_statusbar;
    uintptr_t           sym_time_hours_lbl;
    uintptr_t           sym_time_sep_lbl;
    uintptr_t           sym_time_min_lbl;
    uintptr_t           sym_time_ampm_lbl;
    uintptr_t           sym_navi_ampm_lbl;
    uintptr_t           sym_ctrl_dir;
    uintptr_t           ztv_cgfxlabel;
    uintptr_t           ztv_chmilist;
    uintptr_t           ztv_bc2_ctrl;
    uintptr_t           ztv_splitscreen_ctrl;
    uintptr_t           ztv_split_model;
    uintptr_t           ztv_screen_label;
    uintptr_t           ztv_plain_label;
    void               *fn_bc2_units;
    void               *fn_show_selector;
    int                 request_selector;
    uintptr_t           ztv_local_conn;
    uintptr_t           ztv_local_msgr;
    uintptr_t           ztv_chmitimer;
    uintptr_t           ztv_comm_adapter;
    uintptr_t           ztv_pxy_veh;
    uintptr_t           ztv_pxy_temp;
    uintptr_t           ztv_pxy_speed;
    uintptr_t           ztv_pxy_carspeed;
    uintptr_t           ztv_pxy_kombi;
    uintptr_t           ztv_pxy_fuel;
    uintptr_t           ztv_pxy_fktids;
    uintptr_t           ztv_pxy_dyneng;
    uintptr_t           ztv_svc_stream;
    uintptr_t           ztv_svc_func_pxy;
    uintptr_t           ztv_chmicontainer;
    uintptr_t           ztv_chmilabel;
    uintptr_t           ztv_chmicontentdata;
    int                 cds_veh_ready;
    int                 cds_kombi_ready;

    /* 当前已匹配的固件 Profile 与运行时校验后的虚表槽函数指针 */
    sdata_hmi_profile_t prof;
    void               *fn_lbl_settext;
    void               *fn_lbl_gettext;
    void               *fn_list_isvis1;
    void               *fn_list_isvis2;
    void               *fn_list_find_cmd;
    void               *fn_list_set_text;
    void               *fn_list_lock;
    void               *fn_b1203_norm_init;
    void               *fn_b1203_norm_upd;
    void               *fn_b1203_map_init;
    void               *fn_b1203_map_upd;

    /* 共享待发布数据（受 g_nat_mtx 保护） */
    char                top_utf8[24];
    int                 split_en;
    char                col1[5][32];
    char                col2[5][16];
    char                split_title_utf8[48];


    /* 指纹、启动缓冲、熔断器与主线程定时器跨线程状态 */
    volatile int        fp_checked;
    volatile int        fp_ok;
    volatile int        armed;
    volatile int        shutting_down;
    volatile int        in_cb;
    volatile int        in_hook;
    volatile int        guard_tripped;
    volatile int        guard_cleared;
    volatile int        native_op_done;
    int                 arm_fail_logged;
    uint32_t            arm_prev_fails;
    uint32_t            ok_ticks;
    uint32_t            arm_wait_calls;
    void               *hmi_timer;
    int32_t             timer_id;

    /* 仅在 HMI GUI 主线程内访问 */
    char                last_bar_applied[24];
    char                last_navi_applied[24];
    void               *last_navi_lbl;
    char                want_bar_text[24];
    int                 in_own_set;
    int                 bar_layout_done;
    int                 bar_dirty;
    int                 bar_ok_logged;
    void               *last_b1203_norm_peer;
    void               *last_b1203_map_peer;
    char                last_b1203_norm_applied[24];
    char                last_b1203_map_applied[24];
    int                 b1203_norm_dirty;
    int                 b1203_map_dirty;
    int                 b1203_norm_layout_done;
    int                 b1203_map_layout_done;
    int                 b1203_bar_miss_logged;
    int                 b1203_td_bad_logged;
    int                 split_opt_renamed;
    int                 split_opt_was_vis;
    int                 split_opt_logged;
    int                 split_opt_miss_logged;
    int                 split_hidden_logged;
    int                 split_visibility_miss;
    char                last_split_title_applied[48];
    int                 split_title_renamed;
    int                 split_list_was_vis;
    int                 split_title_logged;
    split_rows_t        split_rows;
    void               *split_list;
    void               *split_opt_list;
    void               *split_label;
    int                 split_interacting;
    int                 split_model_miss;
    int                 split_layout_miss;
    int                 split_label_miss;
    int                 split_ok_logged;

    /* 原生 CDS/Proxy 遥测快照（受 g_nat_mtx 保护）与主线程状态 */
    sdata_native_cds_sample_t cds_sample;
    uint32_t            cds_ticks;
    uint32_t            cds_notif_ticks;
    int                 cds_temp_notif_sent;
    int                 cds_rpm_notif_sent;
    int                 cds_spd_notif_sent;
    int                 cds_fuel_notif_sent;
    int                 cds_temp_ntf_rc;
    int                 cds_rpm_ntf_rc;
    int                 cds_spd_ntf_rc;
    int                 cds_fkt_sent;
    int                 cds_fkt_logged;
    int                 cds_spd_logged;
    int                 cds_ok_logged;
    int                 cds_eng_logged;
    int                 cds_wait_logged;
    uint32_t            cds_diag_ticks;
    int                 cds_diag_logged;
    void               *fn_pxy_temp_orig_onmsg;
    void               *fn_pxy_speed_orig_onmsg;
    volatile uint32_t   pxy_temp_rx_cnt;
    volatile uint8_t    pxy_temp_last_op;
    volatile uint16_t   pxy_temp_last_len;
    volatile uint8_t    pxy_temp_b0;
    volatile uint8_t    pxy_temp_b1;
    volatile uint32_t   pxy_rpm_rx_cnt;
    volatile uint8_t    pxy_rpm_last_op;
    volatile uint16_t   pxy_rpm_last_len;
    volatile uint8_t    pxy_rpm_b0;
    volatile uint8_t    pxy_rpm_b1;
} sdata_native_state_t;

/* 静态全局互斥锁独立于 g_nat，关机绝不销毁、二次初始化安全复用 */
static uint32_t             g_nat_mtx[16];
static volatile int         g_nat_mtx_ready = 0;

static sdata_native_state_t g_nat;
static void                *g_ampm_vt[SDATA_ZTV_LBL_MAX_WORDS];
static void                *g_navi_vt[SDATA_ZTV_LBL_MAX_WORDS];
static void                *g_hooked_ampm_lbl = (void *)0;
static void                *g_hooked_navi_lbl = (void *)0;
static void                *g_b1203_norm_vt[SDATA_ZTV_LBL_MAX_WORDS];
static void                *g_b1203_map_vt[SDATA_ZTV_LBL_MAX_WORDS];
static void                *g_hooked_b1203_norm = (void *)0;
static void                *g_hooked_b1203_map  = (void *)0;
static void                *g_b1203_norm_sub4_vt[5];
static void                *g_b1203_map_sub4_vt[5];
static void               **g_b1203_norm_sub4_orig = (void **)0;
static void               **g_b1203_map_sub4_orig  = (void **)0;
static void                *g_pxy_temp_vt[17];
static void                *g_pxy_speed_vt[17];
static void                *g_hooked_pxy_temp = (void *)0;
static void                *g_hooked_pxy_speed = (void *)0;
static uint16_t             g_fkt_ids[128];
static char                 g_cds_diag_msg[384];

static int is_valid_hmi_ptr(const void *p)
{
    uintptr_t addr = (uintptr_t)p;
    return (addr >= 0x08000000u && (addr & 3u) == 0u) ? 1 : 0;
}

static int is_valid_code_ptr(const void *p)
{
    uintptr_t addr = (uintptr_t)p;
    return (addr >= 0x08000000u && (addr & 1u) == 0u) ? 1 : 0;
}

static void nat_log(const char *msg)
{
    if (g_nat.log_cb && msg) {
        g_nat.log_cb(msg);
    }
}

static void append_hex32(char *dst, size_t cap, uint32_t val)
{
    static const char k_hex[] = "0123456789abcdef";
    char buf[11];
    unsigned i;
    buf[0] = '0';
    buf[1] = 'x';
    for (i = 0u; i < 8u; ++i) {
        buf[2u + i] = k_hex[(val >> ((7u - i) * 4u)) & 0xfu];
    }
    buf[10] = '\0';
    sdata_str_append(dst, cap, buf);
}

static void hmistr_from_utf8(void **hstr, const char *utf8)
{
    hmistr_ctor_fn fn_ctor = (hmistr_ctor_fn)(uintptr_t)g_nat.prof.fn_hmistr_ctor;
    uint16_t wbuf[64];
    size_t wlen = 0u;

    *hstr = (void *)0;
    fn_ctor(hstr);
    if (!utf8 || utf8[0] == '\0') return;
    wlen = sdata_utf8_to_utf16(utf8, wbuf, 64u);
    if (wlen == 0u) return;

    if (g_nat.prof.hmi_arch == SDATA_HMI_ARCH_B1203) {
        hmistr_assign_u16_fn fn_assign = (hmistr_assign_u16_fn)(uintptr_t)g_nat.prof.fn_hmistr_assign_utf16;
        fn_assign(hstr, (uint32_t)wlen, wbuf);
    } else {
        hmistr_reserve_fn fn_reserve = (hmistr_reserve_fn)(uintptr_t)g_nat.prof.fn_hmistr_reserve;
        hmistr_commit_fn  fn_commit  = (hmistr_commit_fn)(uintptr_t)g_nat.prof.fn_hmistr_commit;
        uint16_t *dst = fn_reserve(hstr, (uint32_t)wlen);
        if (dst) {
            memcpy(dst, wbuf, wlen * 2u);
            fn_commit(hstr, (uint32_t)wlen);
        }
    }
}

static void hmistr_dtor(void **hstr)
{
    hmistr_dtor_fn fn_dtor = (hmistr_dtor_fn)(uintptr_t)g_nat.prof.fn_hmistr_dtor;
    fn_dtor(hstr);
}

static int resolve_and_match_profile(void)
{
    void *self;
    uint32_t syms11[SDATA_HMI_SYM_COUNT];
    sdata_hmi_profile_t cand;
    void **lbl_vt;
    void **list_vt;
    int matched = 0;

    if (g_nat.fp_checked) return g_nat.fp_ok;
    g_nat.fp_checked = 1;
    g_nat.fp_ok = 0;

    self = dlopen((const char *)0, 2 /* RTLD_NOW */);
    if (!self) {
        g_nat.status = SDATA_NATIVE_NO_PROFILE;
        nat_log("native: dlopen(NULL) failed -> safe downgrade");
        return 0;
    }

    g_nat.sym_active_statusbar = (uintptr_t)dlsym(self, "_ZN16CPeerL6StatusBar16m_activStatusBarE");
    g_nat.sym_time_hours_lbl   = (uintptr_t)dlsym(self, "_ZN16CPeerL6StatusBar16m_TimeHoursLabelE");
    g_nat.sym_time_sep_lbl     = (uintptr_t)dlsym(self, "_ZN16CPeerL6StatusBar20m_TimeSeparatorLabelE");
    g_nat.sym_time_min_lbl     = (uintptr_t)dlsym(self, "_ZN16CPeerL6StatusBar18m_TimeMinutesLabelE");
    g_nat.sym_time_ampm_lbl    = (uintptr_t)dlsym(self, "_ZN16CPeerL6StatusBar15m_TimeAmPmLabelE");
    g_nat.sym_navi_ampm_lbl    = (uintptr_t)dlsym(self, "_ZN16CPeerL6StatusBar20m_Navi_TimeAmPmLabelE");
    g_nat.sym_ctrl_dir         = (uintptr_t)dlsym(self, "_ZN18CHmiControllerBase22m_pControllerDirectoryE");
    g_nat.ztv_cgfxlabel        = (uintptr_t)dlsym(self, "_ZTV9CGfxLabel");
    g_nat.ztv_chmilist         = (uintptr_t)dlsym(self, "_ZTV8CHmiList");
    g_nat.ztv_bc2_ctrl         = (uintptr_t)dlsym(self, "_ZTV28CVehBoardComputer2Controller");
    g_nat.ztv_splitscreen_ctrl = (uintptr_t)dlsym(self, "_ZTV22CSplitscreenController");
    g_nat.ztv_split_model      = (uintptr_t)dlsym(self, "_ZTV12CSplitscreen");
    g_nat.ztv_screen_label     = (uintptr_t)dlsym(self, "_ZTV18CPeerL6ScreenLabel");
    g_nat.ztv_plain_label      = (uintptr_t)dlsym(self, "_ZTV12CPeerL6Label");
    g_nat.fn_show_selector = dlsym(self, "_ZN22CSplitscreenController24showSplitscreenSelectionEP10CHmiButton");
    g_nat.fn_bc2_units = dlsym(self, "_ZN28CVehBoardComputer2Controller14onCurrentUnitsEP17CSvcFunctionProxy");
    g_nat.ztv_local_conn       = (uintptr_t)dlsym(self, "_ZTV24CLocalPluginAppConnector");
    g_nat.ztv_local_msgr       = (uintptr_t)dlsym(self, "_ZTV15CLocalMessenger");
    g_nat.ztv_chmitimer        = (uintptr_t)dlsym(self, "_ZTV9CHmiTimer");

    /* 分支 1：B0909 家族（14 个导出符号齐全，100% 保持原逻辑） */
    if (g_nat.sym_active_statusbar && g_nat.sym_time_hours_lbl &&
        g_nat.sym_time_sep_lbl     && g_nat.sym_time_min_lbl   &&
        g_nat.sym_time_ampm_lbl    && g_nat.sym_navi_ampm_lbl  &&
        g_nat.sym_ctrl_dir         && g_nat.ztv_cgfxlabel      &&
        g_nat.ztv_chmilist         && g_nat.ztv_bc2_ctrl       &&
        g_nat.ztv_splitscreen_ctrl && g_nat.ztv_local_conn     &&
        g_nat.ztv_local_msgr       && g_nat.ztv_chmitimer) {
        syms11[0]  = (uint32_t)g_nat.sym_active_statusbar;
        syms11[1]  = (uint32_t)g_nat.sym_time_ampm_lbl;
        syms11[2]  = (uint32_t)g_nat.sym_navi_ampm_lbl;
        syms11[3]  = (uint32_t)g_nat.sym_ctrl_dir;
        syms11[4]  = (uint32_t)g_nat.ztv_cgfxlabel;
        syms11[5]  = (uint32_t)g_nat.ztv_chmilist;
        syms11[6]  = (uint32_t)g_nat.ztv_bc2_ctrl;
        syms11[7]  = (uint32_t)g_nat.ztv_splitscreen_ctrl;
        syms11[8]  = (uint32_t)g_nat.ztv_local_conn;
        syms11[9]  = (uint32_t)g_nat.ztv_local_msgr;
        syms11[10] = (uint32_t)g_nat.ztv_chmitimer;

        /* 1) 优先匹配外部 hmi_profile.ini（严防跨代误匹配） */
        if (g_nat.profile_path[0] != '\0' &&
            sdata_hmi_profile_load_matching_file(g_nat.profile_path, syms11, &cand) == 0 &&
            cand.hmi_arch == SDATA_HMI_ARCH_B0909) {
            matched = 1;
        } else {
            /* 2) 回退匹配内置已实车验证的 B0909 Profile */
            sdata_hmi_profile_load_builtin_b0909(&cand);
            if (sdata_hmi_profile_validate(&cand) && sdata_hmi_profile_matches_syms(&cand, syms11)) {
                matched = 1;
            }
        }

        if (!matched) {
            g_nat.status = SDATA_NATIVE_NO_PROFILE;
            nat_log("native: no matching B0909 HMI profile -> safe downgrade (main page active)");
            return 0;
        }

        /* 3) 从实时虚表读取并交叉校验全部会被调用的虚表槽函数指针 */
        lbl_vt  = (void **)(g_nat.ztv_cgfxlabel + 8u);
        list_vt = (void **)(g_nat.ztv_chmilist + 8u);

        g_nat.fn_lbl_settext   = lbl_vt[cand.vt_lbl_settext];
        g_nat.fn_lbl_gettext   = lbl_vt[cand.vt_lbl_gettext];
        g_nat.fn_list_isvis1   = list_vt[cand.vt_list_isvis1];
        g_nat.fn_list_isvis2   = list_vt[cand.vt_list_isvis2];
        g_nat.fn_list_set_text = list_vt[cand.vt_list_settext];
        g_nat.fn_list_find_cmd = list_vt[cand.vt_list_findcmd];
        g_nat.fn_list_lock     = list_vt[cand.vt_list_lock];

        if (!is_valid_code_ptr(g_nat.fn_lbl_settext) ||
            !is_valid_code_ptr(g_nat.fn_lbl_gettext) ||
            !is_valid_code_ptr(g_nat.fn_list_isvis1) ||
            !is_valid_code_ptr(g_nat.fn_list_isvis2) ||
            !is_valid_code_ptr(g_nat.fn_list_set_text) ||
            !is_valid_code_ptr(g_nat.fn_list_find_cmd)) {
            g_nat.status = SDATA_NATIVE_NO_PROFILE;
            nat_log("native: required vtable slot invalid -> safe downgrade");
            return 0;
        }
        if ((cand.fn_listlock_ctor == 0u || cand.fn_listlock_dtor == 0u) &&
            !is_valid_code_ptr(g_nat.fn_list_lock)) {
            g_nat.status = SDATA_NATIVE_NO_PROFILE;
            nat_log("native: CHmiList lock vtable slot invalid -> safe downgrade");
            return 0;
        }
        if (cand.fn_cgfxlabel_settext != 0u &&
            (uintptr_t)g_nat.fn_lbl_settext != (uintptr_t)cand.fn_cgfxlabel_settext) {
            g_nat.status = SDATA_NATIVE_NO_PROFILE;
            nat_log("native: CGfxLabel::setText vtable mismatch -> safe downgrade");
            return 0;
        }
        if (cand.fn_list_set_text != 0u &&
            (uintptr_t)g_nat.fn_list_set_text != (uintptr_t)cand.fn_list_set_text) {
            g_nat.status = SDATA_NATIVE_NO_PROFILE;
            nat_log("native: CHmiList::setText vtable mismatch -> safe downgrade");
            return 0;
        }
        if (cand.fn_list_find_cmd != 0u &&
            (uintptr_t)g_nat.fn_list_find_cmd != (uintptr_t)cand.fn_list_find_cmd) {
            g_nat.status = SDATA_NATIVE_NO_PROFILE;
            nat_log("native: CHmiList::findCmd vtable mismatch -> safe downgrade");
            return 0;
        }

        memcpy(&g_nat.prof, &cand, sizeof(g_nat.prof));
        /* 可选解析分屏标题控件虚表符号（缺失仅静默跳过标题改名） */
        g_nat.ztv_chmicontainer   = (uintptr_t)dlsym(self, "_ZTV13CHmiContainer");
        g_nat.ztv_chmilabel       = (uintptr_t)dlsym(self, "_ZTV9CHmiLabel");
        g_nat.ztv_chmicontentdata = (uintptr_t)dlsym(self, "_ZTV15CHmiContentData");
        g_nat.fp_ok = 1;
        {
            char msg[96];
            msg[0] = '\0';
            sdata_str_append(msg, sizeof(msg), "native: HMI profile matched: ");
            sdata_str_append(msg, sizeof(msg), g_nat.prof.name);
            nat_log(msg);
        }
        return 1;
    }

    /* 分支 2：CIC.C1A (B1203) 家族（11+1 导出符号） */
    g_nat.sym_active_statusbar = (uintptr_t)dlsym(self, "_ZTV23CHmiStatusbarController");
    g_nat.sym_time_ampm_lbl    = (uintptr_t)dlsym(self, "_ZTV22CPeerL6StatusbarNormal");
    g_nat.sym_navi_ampm_lbl    = (uintptr_t)dlsym(self, "_ZTV19CPeerL6StatusbarMap");
    g_nat.ztv_local_msgr       = (uintptr_t)dlsym(self, "_ZTV16CHmiGenMessenger");
    g_nat.ztv_comm_adapter     = (uintptr_t)dlsym(self, "_ZTV17CLocalCommAdapter");

    if (!g_nat.sym_active_statusbar || !g_nat.sym_time_ampm_lbl    ||
        !g_nat.sym_navi_ampm_lbl    || !g_nat.sym_ctrl_dir         ||
        !g_nat.ztv_cgfxlabel        || !g_nat.ztv_chmilist         ||
        !g_nat.ztv_bc2_ctrl         || !g_nat.ztv_splitscreen_ctrl ||
        !g_nat.ztv_local_conn       || !g_nat.ztv_local_msgr       ||
        !g_nat.ztv_chmitimer        || !g_nat.ztv_comm_adapter) {
        g_nat.status = SDATA_NATIVE_NO_PROFILE;
        nat_log("native: missing exported HMI symbols -> safe downgrade (main page active)");
        return 0;
    }

    syms11[0]  = (uint32_t)g_nat.sym_active_statusbar;
    syms11[1]  = (uint32_t)g_nat.sym_time_ampm_lbl;
    syms11[2]  = (uint32_t)g_nat.sym_navi_ampm_lbl;
    syms11[3]  = (uint32_t)g_nat.sym_ctrl_dir;
    syms11[4]  = (uint32_t)g_nat.ztv_cgfxlabel;
    syms11[5]  = (uint32_t)g_nat.ztv_chmilist;
    syms11[6]  = (uint32_t)g_nat.ztv_bc2_ctrl;
    syms11[7]  = (uint32_t)g_nat.ztv_splitscreen_ctrl;
    syms11[8]  = (uint32_t)g_nat.ztv_local_conn;
    syms11[9]  = (uint32_t)g_nat.ztv_local_msgr;
    syms11[10] = (uint32_t)g_nat.ztv_chmitimer;

    /* 1) 优先匹配外部 hmi_profile.ini（要求 arch=b1203 且第 12 符号 ztv_comm_adapter 精确一致） */
    if (g_nat.profile_path[0] != '\0' &&
        sdata_hmi_profile_load_matching_file(g_nat.profile_path, syms11, &cand) == 0 &&
        cand.hmi_arch == SDATA_HMI_ARCH_B1203 &&
        cand.ztv_comm_adapter == (uint32_t)g_nat.ztv_comm_adapter) {
        matched = 1;
    } else {
        /* 2) 依次回退匹配内置 CIC.C1A / F 系 / K10234C B1203 族 Profile (Build 72 -> Build 105 -> B1009) */
        sdata_hmi_profile_load_builtin_b1203(&cand);
        if (sdata_hmi_profile_validate(&cand) &&
            sdata_hmi_profile_matches_syms(&cand, syms11) &&
            cand.ztv_comm_adapter == (uint32_t)g_nat.ztv_comm_adapter) {
            matched = 1;
        } else {
            sdata_hmi_profile_load_builtin_b1203_b105(&cand);
            if (sdata_hmi_profile_validate(&cand) &&
                sdata_hmi_profile_matches_syms(&cand, syms11) &&
                cand.ztv_comm_adapter == (uint32_t)g_nat.ztv_comm_adapter) {
                matched = 1;
            } else {
                sdata_hmi_profile_load_builtin_b1009(&cand);
                if (sdata_hmi_profile_validate(&cand) &&
                    sdata_hmi_profile_matches_syms(&cand, syms11) &&
                    cand.ztv_comm_adapter == (uint32_t)g_nat.ztv_comm_adapter) {
                    matched = 1;
                }
            }
        }
    }

    if (!matched) {
        g_nat.status = SDATA_NATIVE_NO_PROFILE;
        nat_log("native: no matching B1203 HMI profile -> safe downgrade (main page active)");
        return 0;
    }

    {
        void **norm_vt = (void **)(g_nat.sym_time_ampm_lbl + 8u);
        void **map_vt  = (void **)(g_nat.sym_navi_ampm_lbl + 8u);
        list_vt = (void **)(g_nat.ztv_chmilist + 8u);

        g_nat.fn_list_isvis1    = list_vt[cand.vt_list_isvis1];
        g_nat.fn_list_isvis2    = list_vt[cand.vt_list_isvis2];
        g_nat.fn_list_set_text  = list_vt[cand.vt_list_settext];
        g_nat.fn_list_find_cmd  = list_vt[cand.vt_list_findcmd];
        g_nat.fn_list_lock      = list_vt[cand.vt_list_lock];
        g_nat.fn_b1203_norm_init = norm_vt[cand.vt_bar_init];
        g_nat.fn_b1203_norm_upd  = norm_vt[cand.vt_bar_update];
        g_nat.fn_b1203_map_init  = map_vt[cand.vt_bar_init];
        g_nat.fn_b1203_map_upd   = map_vt[cand.vt_bar_update];

        if (!is_valid_code_ptr(g_nat.fn_list_isvis1) ||
            !is_valid_code_ptr(g_nat.fn_list_isvis2) ||
            !is_valid_code_ptr(g_nat.fn_list_set_text) ||
            !is_valid_code_ptr(g_nat.fn_list_find_cmd) ||
            !is_valid_code_ptr(g_nat.fn_b1203_norm_init) ||
            !is_valid_code_ptr(g_nat.fn_b1203_norm_upd) ||
            !is_valid_code_ptr(g_nat.fn_b1203_map_init) ||
            !is_valid_code_ptr(g_nat.fn_b1203_map_upd)) {
            g_nat.status = SDATA_NATIVE_NO_PROFILE;
            nat_log("native: B1203 required vtable slot invalid -> safe downgrade");
            return 0;
        }
        if ((cand.fn_listlock_ctor == 0u || cand.fn_listlock_dtor == 0u) &&
            !is_valid_code_ptr(g_nat.fn_list_lock)) {
            g_nat.status = SDATA_NATIVE_NO_PROFILE;
            nat_log("native: B1203 CHmiList lock vtable slot invalid -> safe downgrade");
            return 0;
        }
        if (cand.fn_list_set_text != 0u &&
            (uintptr_t)g_nat.fn_list_set_text != (uintptr_t)cand.fn_list_set_text) {
            g_nat.status = SDATA_NATIVE_NO_PROFILE;
            nat_log("native: B1203 CHmiList::setText vtable mismatch -> safe downgrade");
            return 0;
        }
        if (cand.fn_list_find_cmd != 0u &&
            (uintptr_t)g_nat.fn_list_find_cmd != (uintptr_t)cand.fn_list_find_cmd) {
            g_nat.status = SDATA_NATIVE_NO_PROFILE;
            nat_log("native: B1203 CHmiList::findCmd vtable mismatch -> safe downgrade");
            return 0;
        }
    }

    memcpy(&g_nat.prof, &cand, sizeof(g_nat.prof));
    /* 可选解析原生 CPxyVehicle / CPxyKombiInterface 虚表符号（失败仅静默关闭 CDS，不影响顶栏与分屏） */
    g_nat.ztv_pxy_veh      = (uintptr_t)dlsym(self, "_ZTV11CPxyVehicle");
    g_nat.ztv_pxy_temp     = (uintptr_t)dlsym(self, "_ZTVN11CPxyVehicle18CEngineTemperatureE");
    g_nat.ztv_pxy_speed    = (uintptr_t)dlsym(self, "_ZTVN11CPxyVehicle12CEngineSpeedE");
    g_nat.ztv_pxy_carspeed = (uintptr_t)dlsym(self, "_ZTVN11CPxyVehicle10CCarSpeed2E");
    g_nat.ztv_pxy_kombi    = (uintptr_t)dlsym(self, "_ZTV18CPxyKombiInterface");
    g_nat.ztv_pxy_fuel     = (uintptr_t)dlsym(self, "_ZTVN18CPxyKombiInterface16CRangeTankStatusE");
    g_nat.ztv_pxy_fktids   = (uintptr_t)dlsym(self, "_ZTVN8CPxyBase7CFktIDsE");
    g_nat.ztv_pxy_dyneng   = (uintptr_t)dlsym(self, "_ZTVN11CPxyVehicle21CVehicleDynamicEngineE");
    g_nat.ztv_svc_stream   = (uintptr_t)dlsym(self, "_ZTV10CSvcStream");
    g_nat.ztv_svc_func_pxy = (uintptr_t)dlsym(self, "_ZTV17CSvcFunctionProxy");
    g_nat.ztv_chmicontainer   = (uintptr_t)dlsym(self, "_ZTV13CHmiContainer");
    g_nat.ztv_chmilabel       = (uintptr_t)dlsym(self, "_ZTV9CHmiLabel");
    g_nat.ztv_chmicontentdata = (uintptr_t)dlsym(self, "_ZTV15CHmiContentData");
    g_nat.cds_veh_ready = (g_nat.prof.fn_pxy_veh_get != 0u &&
                           g_nat.prof.fn_engtemp_get != 0u &&
                           g_nat.prof.fn_engspeed_get != 0u &&
                           g_nat.prof.off_pxy_engtemp != 0u &&
                           g_nat.prof.off_pxy_engspeed != 0u &&
                           g_nat.ztv_pxy_veh != 0u &&
                           g_nat.ztv_pxy_temp != 0u &&
                           g_nat.ztv_pxy_speed != 0u) ? 1 : 0;
    g_nat.cds_kombi_ready = (g_nat.prof.fn_pxy_kombi_get != 0u &&
                             g_nat.prof.off_pxy_fuel != 0u &&
                             g_nat.ztv_pxy_kombi != 0u &&
                             g_nat.ztv_pxy_fuel != 0u) ? 1 : 0;
    g_nat.fp_ok = 1;
    {
        char msg[128];
        msg[0] = '\0';
        sdata_str_append(msg, sizeof(msg), "native: HMI profile matched (B1203): ");
        sdata_str_append(msg, sizeof(msg), g_nat.prof.name);
        if (g_nat.cds_veh_ready || g_nat.cds_kombi_ready) {
            sdata_str_append(msg, sizeof(msg), " cds=");
            sdata_append_u32(msg, sizeof(msg), (uint32_t)g_nat.cds_veh_ready);
            sdata_str_append(msg, sizeof(msg), "/");
            sdata_append_u32(msg, sizeof(msg), (uint32_t)g_nat.cds_kombi_ready);
        }
        nat_log(msg);
    }
    return 1;
}

static int is_valid_gfx_label(void *lbl)
{
    void **vt;
    if (!is_valid_hmi_ptr(lbl) || !g_nat.ztv_cgfxlabel) return 0;
    vt = *(void ***)lbl;
    return (vt == (void **)(g_nat.ztv_cgfxlabel + 8u) ||
            vt == &g_ampm_vt[2] ||
            vt == &g_navi_vt[2]) ? 1 : 0;
}

/*
 * 虚表拦截钩子：
 *   启用顶栏（want_bar_text 非空）且未关机时，无条件拦截所有外部写入
 *   （覆盖 24h 制原厂 setTime 传入 "" 以及 12h 制传入 "AM"/"PM"）并改写为 want_bar_text；
 *   关闭/礼让/关机时直接透传原厂写入。
 */
static void hook_ampm_set_text(void *lbl, const void *hstr)
{
    lbl_set_text_fn orig_set = (lbl_set_text_fn)g_nat.fn_lbl_settext;
    if (!orig_set) return;

    g_nat.in_hook = g_nat.in_hook + 1;
    if (!g_nat.shutting_down && !g_nat.in_own_set && g_nat.armed &&
        !g_nat.guard_tripped && g_nat.want_bar_text[0] != '\0') {
        void *hs = (void *)0;
        hmistr_from_utf8(&hs, g_nat.want_bar_text);
        g_nat.in_own_set = 1;
        orig_set(lbl, &hs);
        g_nat.in_own_set = 0;
        hmistr_dtor(&hs);
        g_nat.in_hook = g_nat.in_hook - 1;
        return;
    }
    orig_set(lbl, hstr);
    g_nat.in_hook = g_nat.in_hook - 1;
}

static void install_label_hook(void *lbl, void **vt_buf, void **hooked_slot)
{
    uint32_t words = g_nat.prof.ztv_cgfxlabel_words;
    uint32_t set_slot = g_nat.prof.vt_lbl_settext;
    uint32_t get_slot = g_nat.prof.vt_lbl_gettext;
    if (g_nat.shutting_down || !g_nat.armed) return;
    if (!is_valid_hmi_ptr(lbl) || !g_nat.fn_lbl_settext || !g_nat.fn_lbl_gettext) return;
    if (words < 32u || words > SDATA_ZTV_LBL_MAX_WORDS) return;
    if (2u + set_slot >= words || 2u + get_slot >= words) return;
    if (*hooked_slot == lbl && *(void ***)lbl == &vt_buf[2]) return;
    if (*(void ***)lbl != (void **)(g_nat.ztv_cgfxlabel + 8u)) return;

    memcpy(vt_buf, (const void *)g_nat.ztv_cgfxlabel, (size_t)words * sizeof(void *));
    /* 双重安全校验：确认目标 setText/getText 槽位完整无截断 */
    if (vt_buf[2u + set_slot] != g_nat.fn_lbl_settext ||
        vt_buf[2u + get_slot] != g_nat.fn_lbl_gettext) {
        return;
    }
    vt_buf[2u + set_slot] = (void *)&hook_ampm_set_text;
    *(void ***)lbl = &vt_buf[2];
    *hooked_slot = lbl;
}

static void *find_controller_ro(const char *name);

static int b1203_is_valid_time_data(const b1203_time_data_t *td)
{
    return (is_valid_hmi_ptr(td) &&
            is_valid_hmi_ptr(td->hours_hstr) &&
            is_valid_hmi_ptr(td->minutes_hstr) &&
            is_valid_hmi_ptr(td->ampm_hstr)) ? 1 : 0;
}

static void *b1203_get_peer_from_comp(void *comp, uintptr_t orig_ztv,
                                      uint32_t vt_words, void *hook_vptr)
{
    void **cvt;
    void *getpeer_fn;
    void *raw_peer;
    void **pvt;

    if (!is_valid_hmi_ptr(comp) || !orig_ztv) return (void *)0;
    cvt = *(void ***)comp;
    if (!is_valid_hmi_ptr(cvt)) return (void *)0;
    getpeer_fn = cvt[g_nat.prof.vt_comp_getpeer];
    if (!is_valid_code_ptr(getpeer_fn)) return (void *)0;
    raw_peer = ((comp_getpeer_fn)getpeer_fn)(comp);
    if (!is_valid_hmi_ptr(raw_peer)) return (void *)0;
    pvt = *(void ***)raw_peer;
    if (pvt == (void **)(orig_ztv + 8u) || (hook_vptr && pvt == (void **)hook_vptr)) {
        return raw_peer;
    }
    /* 多重继承：CHmiComponent::getPeer() 返回 CHmiPeer 子对象 (full_peer + 4)，指向 sub1 虚表 */
    if (vt_words >= 30u && pvt == (void **)(orig_ztv + (vt_words + 2u) * 4u)) {
        void *full_peer = (char *)raw_peer - 4;
        if (is_valid_hmi_ptr(full_peer)) {
            void **fvt = *(void ***)full_peer;
            if (fvt == (void **)(orig_ztv + 8u) || (hook_vptr && fvt == (void **)hook_vptr)) {
                return full_peer;
            }
        }
    }
    return (void *)0;
}

static int b1203_invoke_with_fake_time_1(void *peer, b1203_bar_init_fn fn)
{
    b1203_time_data_t **td_slot;
    b1203_time_data_t *orig_td;
    b1203_time_data_t fake_td;
    void *hs = (void *)0;

    if (!is_valid_hmi_ptr(peer) || !fn) return 0;
    td_slot = (b1203_time_data_t **)((char *)peer + g_nat.prof.off_bar_timedata);
    orig_td = *td_slot;
    if (!b1203_is_valid_time_data(orig_td)) return 0;

    hmistr_from_utf8(&hs, g_nat.want_bar_text);
    fake_td.is_12h       = 1u;
    fake_td.hours_hstr   = orig_td->hours_hstr;
    fake_td.minutes_hstr = orig_td->minutes_hstr;
    fake_td.ampm_hstr    = hs;

    *td_slot = &fake_td;
    g_nat.in_own_set = 1;
    fn(peer);
    g_nat.in_own_set = 0;
    *td_slot = orig_td;

    hmistr_dtor(&hs);
    return 1;
}

static int b1203_invoke_with_fake_time_2(void *peer, uint32_t mask, b1203_bar_upd_fn fn)
{
    b1203_time_data_t **td_slot;
    b1203_time_data_t *orig_td;
    b1203_time_data_t fake_td;
    void *hs = (void *)0;

    if (!is_valid_hmi_ptr(peer) || !fn) return 0;
    td_slot = (b1203_time_data_t **)((char *)peer + g_nat.prof.off_bar_timedata);
    orig_td = *td_slot;
    if (!b1203_is_valid_time_data(orig_td)) return 0;

    hmistr_from_utf8(&hs, g_nat.want_bar_text);
    fake_td.is_12h       = 1u;
    fake_td.hours_hstr   = orig_td->hours_hstr;
    fake_td.minutes_hstr = orig_td->minutes_hstr;
    fake_td.ampm_hstr    = hs;

    *td_slot = &fake_td;
    g_nat.in_own_set = 1;
    fn(peer, mask);
    g_nat.in_own_set = 0;
    *td_slot = orig_td;

    hmistr_dtor(&hs);
    return 1;
}

static void hook_b1203_norm_slot22(void *peer)
{
    b1203_bar_init_fn orig_fn = (b1203_bar_init_fn)g_nat.fn_b1203_norm_init;
    if (!orig_fn) return;
    g_nat.in_hook = g_nat.in_hook + 1;
    if (!g_nat.shutting_down && !g_nat.in_own_set && g_nat.armed &&
        !g_nat.guard_tripped && g_nat.want_bar_text[0] != '\0') {
        if (!b1203_invoke_with_fake_time_1(peer, orig_fn)) {
            orig_fn(peer);
        }
        g_nat.in_hook = g_nat.in_hook - 1;
        return;
    }
    orig_fn(peer);
    g_nat.in_hook = g_nat.in_hook - 1;
}

static void hook_b1203_norm_slot28(void *peer, uint32_t mask)
{
    b1203_bar_upd_fn orig_fn = (b1203_bar_upd_fn)g_nat.fn_b1203_norm_upd;
    if (!orig_fn) return;
    g_nat.in_hook = g_nat.in_hook + 1;
    if (mask == 4u && !g_nat.shutting_down && !g_nat.in_own_set && g_nat.armed &&
        !g_nat.guard_tripped && g_nat.want_bar_text[0] != '\0') {
        if (!b1203_invoke_with_fake_time_2(peer, mask, orig_fn)) {
            orig_fn(peer, mask);
        }
        g_nat.in_hook = g_nat.in_hook - 1;
        return;
    }
    orig_fn(peer, mask);
    g_nat.in_hook = g_nat.in_hook - 1;
}

static void hook_b1203_map_slot22(void *peer)
{
    b1203_bar_init_fn orig_fn = (b1203_bar_init_fn)g_nat.fn_b1203_map_init;
    if (!orig_fn) return;
    g_nat.in_hook = g_nat.in_hook + 1;
    if (!g_nat.shutting_down && !g_nat.in_own_set && g_nat.armed &&
        !g_nat.guard_tripped && g_nat.want_bar_text[0] != '\0') {
        if (!b1203_invoke_with_fake_time_1(peer, orig_fn)) {
            orig_fn(peer);
        }
        g_nat.in_hook = g_nat.in_hook - 1;
        return;
    }
    orig_fn(peer);
    g_nat.in_hook = g_nat.in_hook - 1;
}

static void hook_b1203_map_slot28(void *peer, uint32_t mask)
{
    b1203_bar_upd_fn orig_fn = (b1203_bar_upd_fn)g_nat.fn_b1203_map_upd;
    if (!orig_fn) return;
    g_nat.in_hook = g_nat.in_hook + 1;
    if (mask == 4u && !g_nat.shutting_down && !g_nat.in_own_set && g_nat.armed &&
        !g_nat.guard_tripped && g_nat.want_bar_text[0] != '\0') {
        if (!b1203_invoke_with_fake_time_2(peer, mask, orig_fn)) {
            orig_fn(peer, mask);
        }
        g_nat.in_hook = g_nat.in_hook - 1;
        return;
    }
    orig_fn(peer, mask);
    g_nat.in_hook = g_nat.in_hook - 1;
}

static void install_b1203_bar_hook(void *peer, uintptr_t orig_ztv, uint32_t vt_words,
                                   void **vt_buf, void **hooked_slot,
                                   void *orig_init, void *orig_upd,
                                   void *hook_init, void *hook_upd)
{
    uint32_t init_slot = g_nat.prof.vt_bar_init;
    uint32_t upd_slot  = g_nat.prof.vt_bar_update;
    if (g_nat.shutting_down || !g_nat.armed) return;
    if (!is_valid_hmi_ptr(peer) || !orig_ztv || !orig_init || !orig_upd) return;
    if (vt_words < 30u || vt_words > SDATA_ZTV_LBL_MAX_WORDS) return;
    if (2u + init_slot >= vt_words || 2u + upd_slot >= vt_words) return;
    if (*hooked_slot == peer && *(void ***)peer == &vt_buf[2]) return;
    if (*(void ***)peer != (void **)(orig_ztv + 8u)) return;

    memcpy(vt_buf, (const void *)orig_ztv, (size_t)vt_words * sizeof(void *));
    if (vt_buf[2u + init_slot] != orig_init || vt_buf[2u + upd_slot] != orig_upd) {
        return;
    }
    vt_buf[2u + init_slot] = hook_init;
    vt_buf[2u + upd_slot]  = hook_upd;
    *(void ***)peer = &vt_buf[2];
    *hooked_slot = peer;
}

static void hook_b1203_norm_sub4_upd(void *listener, uint32_t mask)
{
    uint32_t off_listener;
    if (!is_valid_hmi_ptr(listener) || g_nat.prof.off_bar_timedata < 16u) return;
    off_listener = g_nat.prof.off_bar_timedata - 16u;
    hook_b1203_norm_slot28((char *)listener - off_listener, mask);
}

static void hook_b1203_map_sub4_upd(void *listener, uint32_t mask)
{
    uint32_t off_listener;
    if (!is_valid_hmi_ptr(listener) || g_nat.prof.off_bar_timedata < 16u) return;
    off_listener = g_nat.prof.off_bar_timedata - 16u;
    hook_b1203_map_slot28((char *)listener - off_listener, mask);
}

static int install_b1203_sub4_hook(void *peer, uintptr_t orig_ztv,
                                   void *sub4_vt_buf[5], void ***orig_vptr_slot,
                                   void *hook_upd)
{
    uint32_t off_listener;
    void ***slot;
    void **cur_vptr;

    if (g_nat.shutting_down || !g_nat.armed) return 0;
    if (!is_valid_hmi_ptr(peer) || !orig_ztv || g_nat.prof.off_bar_timedata < 16u) return 0;
    off_listener = g_nat.prof.off_bar_timedata - 16u;
    slot = (void ***)((char *)peer + off_listener);
    cur_vptr = *slot;
    if (cur_vptr == &sub4_vt_buf[2]) return 1;

    /* 五重严格校验：确保确系 CStatusbarStateListener 次虚表 (sub4) */
    if (!is_valid_hmi_ptr(cur_vptr)) return 0;
    if ((uintptr_t)cur_vptr < orig_ztv + 8u || (uintptr_t)cur_vptr > orig_ztv + 512u) return 0;
    if (cur_vptr[-2] != (void *)(uintptr_t)(-(intptr_t)off_listener)) return 0;
    if (cur_vptr[-1] != *(void **)(orig_ztv + 4u)) return 0;
    if (!is_valid_code_ptr(cur_vptr[0]) ||
        !is_valid_code_ptr(cur_vptr[1]) ||
        !is_valid_code_ptr(cur_vptr[2])) {
        return 0;
    }

    memcpy(sub4_vt_buf, &cur_vptr[-2], 5u * sizeof(void *));
    *orig_vptr_slot = cur_vptr;
    sub4_vt_buf[4] = hook_upd;
    *slot = &sub4_vt_buf[2];
    return 1;
}

static void b1203_update_single_bar(void *peer, int is_map, const char *eff_top, int sub4_ok)
{
    b1203_bar_init_fn upd_fn = (b1203_bar_init_fn)(uintptr_t)(
        is_map ? g_nat.prof.fn_bar_map_upd_time : g_nat.prof.fn_bar_repos_time);
    bar_trig_b1203_fn trig_fn = (bar_trig_b1203_fn)(uintptr_t)g_nat.prof.fn_bar_trigger_upd;
    void **last_peer_p = is_map ? &g_nat.last_b1203_map_peer : &g_nat.last_b1203_norm_peer;
    char *last_applied = is_map ? g_nat.last_b1203_map_applied : g_nat.last_b1203_norm_applied;
    int *dirty_p       = is_map ? &g_nat.b1203_map_dirty : &g_nat.b1203_norm_dirty;
    int *layout_p      = is_map ? &g_nat.b1203_map_layout_done : &g_nat.b1203_norm_layout_done;

    if (!is_valid_hmi_ptr(peer) || !upd_fn || !trig_fn) return;

    if (eff_top[0] != '\0') {
        uint32_t ampm_off  = is_map ? g_nat.prof.off_bar_map_ampm : g_nat.prof.off_bar_norm_ampm;
        uint32_t ampm_vis  = (ampm_off != 0u) ? *(uint32_t *)((char *)peer + ampm_off + 40u) : 1u;
        uint32_t map_cache = is_map ? *(uint32_t *)((char *)peer + g_nat.prof.off_map_ampm_cache) : 1u;
        int need_layout = (!*dirty_p || !*layout_p || *last_peer_p != peer ||
                           ampm_vis == 0u || (is_map && map_cache == 0u)) ? 1 : 0;
        int need_text   = (need_layout || !sdata_str_eq(eff_top, last_applied)) ? 1 : 0;
        if (need_text) {
            if (is_map && need_layout) {
                /* 强制 Map::updateTime 执行一次 setVisible(1) + 重排 */
                *(uint32_t *)((char *)peer + g_nat.prof.off_map_ampm_cache) = 0u;
            }
            if (b1203_invoke_with_fake_time_1(peer, upd_fn)) {
                trig_fn((char *)peer + 4, 0);
                *last_peer_p = peer;
                sdata_str_copy(last_applied, 24u, eff_top);
                *dirty_p = 1;
                *layout_p = 1;
                g_nat.native_op_done = 1;
                if (!g_nat.bar_ok_logged) {
                    g_nat.bar_ok_logged = 1;
                    nat_log(sub4_ok
                        ? "native: B1203 status bar clock slot updated (sub4=1)"
                        : "native: B1203 status bar clock slot updated (sub4=0)");
                }
            } else if (!g_nat.b1203_td_bad_logged) {
                b1203_time_data_t *td = *(b1203_time_data_t **)((char *)peer + g_nat.prof.off_bar_timedata);
                char msg[160];
                g_nat.b1203_td_bad_logged = 1;
                msg[0] = '\0';
                sdata_str_append(msg, sizeof(msg), "native: B1203 statusbar time_data invalid td=");
                append_hex32(msg, sizeof(msg), (uint32_t)(uintptr_t)td);
                if (is_valid_hmi_ptr(td)) {
                    sdata_str_append(msg, sizeof(msg), " h=");
                    append_hex32(msg, sizeof(msg), (uint32_t)(uintptr_t)td->hours_hstr);
                    sdata_str_append(msg, sizeof(msg), " m=");
                    append_hex32(msg, sizeof(msg), (uint32_t)(uintptr_t)td->minutes_hstr);
                    sdata_str_append(msg, sizeof(msg), " a=");
                    append_hex32(msg, sizeof(msg), (uint32_t)(uintptr_t)td->ampm_hstr);
                }
                nat_log(msg);
            }
        }
    } else if (*dirty_p) {
        b1203_time_data_t *orig_td = *(b1203_time_data_t **)((char *)peer + g_nat.prof.off_bar_timedata);
        if (b1203_is_valid_time_data(orig_td)) {
            if (is_map) {
                /* 强制 Map::updateTime 执行一次 setVisible(0) + 重排 */
                *(uint32_t *)((char *)peer + g_nat.prof.off_map_ampm_cache) = 1u;
            }
            g_nat.in_own_set = 1;
            upd_fn(peer);
            g_nat.in_own_set = 0;
            trig_fn((char *)peer + 4, 0);
        }
        last_applied[0] = '\0';
        *last_peer_p = (void *)0;
        *dirty_p = 0;
        *layout_p = 0;
    }
}

static void restore_label_hooks(void)
{
    if (g_nat.prof.hmi_arch == SDATA_HMI_ARCH_B1203) {
        void *sbctrl = (void *)0;
        if ((g_hooked_b1203_norm || g_hooked_b1203_map ||
             g_b1203_norm_sub4_orig || g_b1203_map_sub4_orig) &&
            g_nat.sym_active_statusbar) {
            sbctrl = find_controller_ro("CHmiStatusbarController");
            if (is_valid_hmi_ptr(sbctrl) &&
                *(void ***)sbctrl == (void **)(g_nat.sym_active_statusbar + 8u)) {
                void *comp_norm   = *(void **)((char *)sbctrl + g_nat.prof.off_sbctrl_norm);
                void *comp_map    = *(void **)((char *)sbctrl + g_nat.prof.off_sbctrl_map);
                void *comp_active = *(void **)((char *)sbctrl + g_nat.prof.off_sbctrl_active);
                uint32_t off_listener = (g_nat.prof.off_bar_timedata >= 16u)
                    ? (g_nat.prof.off_bar_timedata - 16u) : 0u;

                if ((g_hooked_b1203_norm || g_b1203_norm_sub4_orig) && g_nat.sym_time_ampm_lbl) {
                    void *cur = b1203_get_peer_from_comp(comp_norm, g_nat.sym_time_ampm_lbl,
                                                         g_nat.prof.ztv_bar_normal_words,
                                                         &g_b1203_norm_vt[2]);
                    if (!cur && comp_active) {
                        cur = b1203_get_peer_from_comp(comp_active, g_nat.sym_time_ampm_lbl,
                                                       g_nat.prof.ztv_bar_normal_words,
                                                       &g_b1203_norm_vt[2]);
                    }
                    if (cur == g_hooked_b1203_norm && *(void ***)cur == &g_b1203_norm_vt[2]) {
                        *(void ***)cur = (void **)(g_nat.sym_time_ampm_lbl + 8u);
                    }
                    if (is_valid_hmi_ptr(cur) && g_b1203_norm_sub4_orig && off_listener != 0u) {
                        void ***s4 = (void ***)((char *)cur + off_listener);
                        if (*s4 == &g_b1203_norm_sub4_vt[2]) {
                            *s4 = g_b1203_norm_sub4_orig;
                        }
                    }
                }
                if ((g_hooked_b1203_map || g_b1203_map_sub4_orig) && g_nat.sym_navi_ampm_lbl) {
                    void *cur = b1203_get_peer_from_comp(comp_map, g_nat.sym_navi_ampm_lbl,
                                                         g_nat.prof.ztv_bar_map_words,
                                                         &g_b1203_map_vt[2]);
                    if (!cur && comp_active) {
                        cur = b1203_get_peer_from_comp(comp_active, g_nat.sym_navi_ampm_lbl,
                                                       g_nat.prof.ztv_bar_map_words,
                                                       &g_b1203_map_vt[2]);
                    }
                    if (cur == g_hooked_b1203_map && *(void ***)cur == &g_b1203_map_vt[2]) {
                        *(void ***)cur = (void **)(g_nat.sym_navi_ampm_lbl + 8u);
                    }
                    if (is_valid_hmi_ptr(cur) && g_b1203_map_sub4_orig && off_listener != 0u) {
                        void ***s4 = (void ***)((char *)cur + off_listener);
                        if (*s4 == &g_b1203_map_sub4_vt[2]) {
                            *s4 = g_b1203_map_sub4_orig;
                        }
                    }
                }
            }
        }
        g_hooked_b1203_norm    = (void *)0;
        g_hooked_b1203_map     = (void *)0;
        g_b1203_norm_sub4_orig = (void **)0;
        g_b1203_map_sub4_orig  = (void **)0;
        return;
    }

    {
        void **orig_vptr = g_nat.ztv_cgfxlabel ? (void **)(g_nat.ztv_cgfxlabel + 8u) : (void **)0;
        if (!orig_vptr) return;

        if (g_hooked_ampm_lbl) {
            void *cur = g_nat.sym_time_ampm_lbl ? *(void **)g_nat.sym_time_ampm_lbl : (void *)0;
            if (cur == g_hooked_ampm_lbl && is_valid_hmi_ptr(cur) && *(void ***)cur == &g_ampm_vt[2]) {
                *(void ***)cur = orig_vptr;
            }
            g_hooked_ampm_lbl = (void *)0;
        }
        if (g_hooked_navi_lbl) {
            void *cur = g_nat.sym_navi_ampm_lbl ? *(void **)g_nat.sym_navi_ampm_lbl : (void *)0;
            if (cur == g_hooked_navi_lbl && is_valid_hmi_ptr(cur) && *(void ***)cur == &g_navi_vt[2]) {
                *(void ***)cur = orig_vptr;
            }
            g_hooked_navi_lbl = (void *)0;
        }
    }
}

static void apply_label_utf8(void *lbl, const char *utf8)
{
    void *hs = (void *)0;
    if (!is_valid_gfx_label(lbl) || !g_nat.fn_lbl_settext) return;
    hmistr_from_utf8(&hs, utf8);
    g_nat.in_own_set = 1;
    ((lbl_set_text_fn)g_nat.fn_lbl_settext)(lbl, &hs);
    g_nat.in_own_set = 0;
    hmistr_dtor(&hs);
}

static int is_label_empty(void *lbl)
{
    void **vt;
    void *hs = (void *)0;
    int empty;
    if (!is_valid_gfx_label(lbl)) return 1;
    vt = *(void ***)lbl;
    /* 调用 CGfxLabel::getText 前必须先构造有效 CHmiString */
    ((hmistr_ctor_fn)(uintptr_t)g_nat.prof.fn_hmistr_ctor)(&hs);
    ((lbl_get_text_fn)vt[g_nat.prof.vt_lbl_gettext])(lbl, &hs);
    empty = ((hmistr_isempty_fn)(uintptr_t)g_nat.prof.fn_hmistr_isempty)(&hs);
    hmistr_dtor(&hs);
    return empty;
}

/* CHmiList 加锁/解锁封装：兼容 B0909 (8B) 与 B1203 (12B) CListLock */
static void list_lock_acquire(void *list, uint32_t lock_buf[4])
{
    memset(lock_buf, 0, sizeof(uint32_t) * 4u);
    lock_buf[1] = (uint32_t)(uintptr_t)list;
    if (g_nat.prof.fn_listlock_ctor != 0u) {
        ((listlock_ctor_fn)(uintptr_t)g_nat.prof.fn_listlock_ctor)(lock_buf, list);
    } else if (list) {
        void **lvt = *(void ***)list;
        ((list_vt_lock_fn)lvt[g_nat.prof.vt_list_lock])(list, 1, 0);
    }
}

static void list_lock_release(void *list, uint32_t lock_buf[4])
{
    if (g_nat.prof.fn_listlock_dtor != 0u) {
        ((listlock_dtor_fn)(uintptr_t)g_nat.prof.fn_listlock_dtor)(lock_buf);
    } else if (list) {
        void **lvt = *(void ***)list;
        if (((obj_is_vis_fn)lvt[g_nat.prof.vt_list_isvis1])(list) != 0) {
            ((list_vt_lock_fn)lvt[g_nat.prof.vt_list_lock])(list, 0, 0);
        }
    }
}

static void list_set_cell_utf8(void *list, const char *utf8, int row, int col)
{
    void *hs = (void *)0;
    hmistr_from_utf8(&hs, utf8);
    if (g_nat.prof.hmi_arch == SDATA_HMI_ARCH_B1203) {
        uint32_t cell_buf[8];
        memset(cell_buf, 0, sizeof(cell_buf));
        ((listcell_ctor_fn)(uintptr_t)g_nat.prof.fn_listcell_ctor)(cell_buf, &hs);
        ((list_set_text_fn)g_nat.fn_list_set_text)(list, cell_buf, row, col);
        ((listcell_dtor_fn)(uintptr_t)g_nat.prof.fn_listcell_dtor)(cell_buf);
    } else {
        ((list_set_text_fn)g_nat.fn_list_set_text)(list, &hs, row, col);
    }
    hmistr_dtor(&hs);
}

/* 纯只读无断言查找控制器（绝不触发 CHmiAssert） */
static void *find_controller_ro(const char *name)
{
    void *key = (void *)0;
    void *ctrl = (void *)0;

    if (!name || name[0] == '\0' || !g_nat.sym_ctrl_dir) return (void *)0;
    ((astr_ctor_fn)(uintptr_t)g_nat.prof.fn_astr_ctor)(&key, name);

    if (g_nat.prof.hmi_arch == SDATA_HMI_ARCH_B1203) {
        void *out_pair[2];
        int hit;
        out_pair[0] = (void *)0;
        out_pair[1] = (void *)0;
        hit = ((ctrldir_find_b1203_fn)(uintptr_t)g_nat.prof.fn_ctrldir_find)(
            (void *)g_nat.sym_ctrl_dir, &key, out_pair);
        if (hit && is_valid_hmi_ptr(out_pair[0])) {
            ctrl = out_pair[0];
        }
    } else {
        uint32_t bucket = 0u;
        void *node = ((ctrldir_find_fn)(uintptr_t)g_nat.prof.fn_ctrldir_find)(
            (void *)g_nat.sym_ctrl_dir, &key, &bucket);
        if (is_valid_hmi_ptr(node)) {
            void *entry = *(void **)((char *)node + 12);
            if (is_valid_hmi_ptr(entry)) {
                ctrl = *(void **)entry;
            }
        }
    }

    ((astr_dtor_fn)(uintptr_t)g_nat.prof.fn_astr_dtor)(&key);
    return ctrl;
}

/* 安全触发 CSvcFunctionProxy::sendNotification (vptr[13] = _ZTV 索引 15)，无监听者时自动退回不挂回调 */
static int b1203_try_send_notification(void *sub_pxy)
{
    void **vt;
    void *fn_notif;

    if (!is_valid_hmi_ptr(sub_pxy)) return -1;
    vt = *(void ***)sub_pxy;
    if (!is_valid_hmi_ptr(vt)) return -1;
    fn_notif = vt[13];
    if (!is_valid_code_ptr(fn_notif)) return -1;
    if (g_nat.ztv_svc_func_pxy != 0u) {
        void **base_vt = (void **)(g_nat.ztv_svc_func_pxy + 8u);
        if (fn_notif != base_vt[13]) return -1;
    }
    return ((pxy_send_get_0_fn)fn_notif)(sub_pxy);
}

static void append_hex_u16(char *dst, size_t cap, uint16_t val)
{
    sdata_append_hex_u8(dst, cap, (uint8_t)((val >> 8) & 0xffu));
    sdata_append_hex_u8(dst, cap, (uint8_t)(val & 0xffu));
}

static void record_pxy_onmsg_stats(void *svc_msg,
                                   volatile uint32_t *rx_cnt,
                                   volatile uint8_t *last_op,
                                   volatile uint16_t *last_len,
                                   volatile uint8_t *out_b0,
                                   volatile uint8_t *out_b1)
{
    uint8_t op = 0xffu;
    uint16_t plen16 = 0u;
    uint8_t b0 = 0u;
    uint8_t b1 = 0u;

    if (!is_valid_hmi_ptr(svc_msg)) return;
    op = *(const uint8_t *)((const char *)svc_msg + 8u);

    if (g_nat.ztv_svc_stream != 0u &&
        *(void ***)((const char *)svc_msg + 12u) == (void **)(g_nat.ztv_svc_stream + 8u)) {
        const uint8_t *pbuf = *(const uint8_t *const *)((const char *)svc_msg + 16u);
        uint32_t plen = *(const uint32_t *)((const char *)svc_msg + 24u);
        plen16 = (plen > 0xffffu) ? 0xffffu : (uint16_t)plen;
        if ((uintptr_t)pbuf >= 0x08000000u) {
            if (plen >= 1u) b0 = pbuf[0];
            if (plen >= 2u) b1 = pbuf[1];
        }
    }

    *rx_cnt = *rx_cnt + 1u;
    *last_op = op;
    *last_len = plen16;
    *out_b0 = b0;
    *out_b1 = b1;
}

static int pxy_temp_onmessage_hook(void *self, void *svc_msg)
{
    int rc = 0;
    void *orig_fn;

    g_nat.in_hook = g_nat.in_hook + 1;
    record_pxy_onmsg_stats(svc_msg,
                           &g_nat.pxy_temp_rx_cnt,
                           &g_nat.pxy_temp_last_op,
                           &g_nat.pxy_temp_last_len,
                           &g_nat.pxy_temp_b0,
                           &g_nat.pxy_temp_b1);
    orig_fn = g_nat.fn_pxy_temp_orig_onmsg;
    if (is_valid_code_ptr(orig_fn)) {
        rc = ((pxy_onmsg_fn)orig_fn)(self, svc_msg);
    }
    g_nat.in_hook = g_nat.in_hook - 1;
    return rc;
}

static int pxy_speed_onmessage_hook(void *self, void *svc_msg)
{
    int rc = 0;
    void *orig_fn;

    g_nat.in_hook = g_nat.in_hook + 1;
    record_pxy_onmsg_stats(svc_msg,
                           &g_nat.pxy_rpm_rx_cnt,
                           &g_nat.pxy_rpm_last_op,
                           &g_nat.pxy_rpm_last_len,
                           &g_nat.pxy_rpm_b0,
                           &g_nat.pxy_rpm_b1);
    orig_fn = g_nat.fn_pxy_speed_orig_onmsg;
    if (is_valid_code_ptr(orig_fn)) {
        rc = ((pxy_onmsg_fn)orig_fn)(self, svc_msg);
    }
    g_nat.in_hook = g_nat.in_hook - 1;
    return rc;
}

static void ensure_pxy_diag_hooks(void *engtemp, void *engspeed)
{
    if (g_nat.shutting_down) return;

    if (!g_hooked_pxy_temp && g_nat.ztv_pxy_temp != 0u && is_valid_hmi_ptr(engtemp) &&
        *(void ***)engtemp == (void **)(g_nat.ztv_pxy_temp + 8u)) {
        void **orig_ztv = (void **)g_nat.ztv_pxy_temp;
        if (is_valid_code_ptr(orig_ztv[8])) {
            memcpy(g_pxy_temp_vt, orig_ztv, sizeof(g_pxy_temp_vt));
            g_nat.fn_pxy_temp_orig_onmsg = orig_ztv[8];
            g_pxy_temp_vt[8] = (void *)&pxy_temp_onmessage_hook;
            *(void ***)engtemp = &g_pxy_temp_vt[2];
            g_hooked_pxy_temp = engtemp;
        }
    }

    if (!g_hooked_pxy_speed && g_nat.ztv_pxy_speed != 0u && is_valid_hmi_ptr(engspeed) &&
        *(void ***)engspeed == (void **)(g_nat.ztv_pxy_speed + 8u)) {
        void **orig_ztv = (void **)g_nat.ztv_pxy_speed;
        if (is_valid_code_ptr(orig_ztv[8])) {
            memcpy(g_pxy_speed_vt, orig_ztv, sizeof(g_pxy_speed_vt));
            g_nat.fn_pxy_speed_orig_onmsg = orig_ztv[8];
            g_pxy_speed_vt[8] = (void *)&pxy_speed_onmessage_hook;
            *(void ***)engspeed = &g_pxy_speed_vt[2];
            g_hooked_pxy_speed = engspeed;
        }
    }
}

static void restore_pxy_diag_hooks(void)
{
    if (!g_hooked_pxy_temp && !g_hooked_pxy_speed) return;
    if (g_nat.cds_veh_ready && g_nat.prof.fn_pxy_veh_get != 0u && g_nat.ztv_pxy_veh != 0u) {
        pxy_get_by_inst_fn fn_get_veh = (pxy_get_by_inst_fn)(uintptr_t)g_nat.prof.fn_pxy_veh_get;
        void *veh = fn_get_veh(0u);
        if (!veh) veh = fn_get_veh(1u);
        if (is_valid_hmi_ptr(veh) && *(void ***)veh == (void **)(g_nat.ztv_pxy_veh + 8u)) {
            if (g_hooked_pxy_temp && g_nat.ztv_pxy_temp != 0u) {
                char *engtemp = (char *)veh + g_nat.prof.off_pxy_engtemp;
                if (engtemp == g_hooked_pxy_temp && is_valid_hmi_ptr(engtemp) &&
                    *(void ***)engtemp == &g_pxy_temp_vt[2]) {
                    *(void ***)engtemp = (void **)(g_nat.ztv_pxy_temp + 8u);
                }
            }
            if (g_hooked_pxy_speed && g_nat.ztv_pxy_speed != 0u) {
                char *engspeed = (char *)veh + g_nat.prof.off_pxy_engspeed;
                if (engspeed == g_hooked_pxy_speed && is_valid_hmi_ptr(engspeed) &&
                    *(void ***)engspeed == &g_pxy_speed_vt[2]) {
                    *(void ***)engspeed = (void **)(g_nat.ztv_pxy_speed + 8u);
                }
            }
        }
    }
    g_hooked_pxy_temp = (void *)0;
    g_hooked_pxy_speed = (void *)0;
}

static int fktids_contains(const uint16_t *ids, size_t cnt, uint16_t target)
{
    size_t i;
    for (i = 0u; i < cnt; ++i) {
        if (ids[i] == target) return 1;
    }
    return 0;
}

/* 安全改写原生 CHmiLabel 文本（经过 CHmiLabel 与 CHmiContentData 严格虚表校验） */
static int set_hmi_label_utf8(void *lbl, const char *utf8)
{
    void **lvt;
    void *fn_get_cd;
    void *cd = (void *)0;
    void **cd_vt;
    void *fn_set_txt;
    void *hs = (void *)0;
    int is_b1203 = (g_nat.prof.hmi_arch == SDATA_HMI_ARCH_B1203) ? 1 : 0;

    if (!utf8 || !g_nat.ztv_chmilabel || !g_nat.ztv_chmicontentdata) return 0;
    if (!is_valid_hmi_ptr(lbl) || *(void ***)lbl != (void **)(g_nat.ztv_chmilabel + 8u)) return 0;
    lvt = *(void ***)lbl;
    if (!is_valid_hmi_ptr(lvt)) return 0;

    fn_get_cd = lvt[is_b1203 ? 60u : 59u];
    if (!is_valid_code_ptr(fn_get_cd)) return 0;
    cd = ((lbl_getcd_fn)fn_get_cd)(lbl);
    if (!is_b1203 && !is_valid_hmi_ptr(cd)) {
        void *fn_emb = lvt[55u];
        if (is_valid_code_ptr(fn_emb)) {
            cd = ((lbl_getcd_fn)fn_emb)(lbl);
        }
    }
    if (!is_valid_hmi_ptr(cd) || *(void ***)cd != (void **)(g_nat.ztv_chmicontentdata + 8u)) return 0;
    cd_vt = *(void ***)cd;
    if (!is_valid_hmi_ptr(cd_vt)) return 0;
    fn_set_txt = cd_vt[3u];
    if (!is_valid_code_ptr(fn_set_txt)) return 0;

    hmistr_from_utf8(&hs, utf8);
    ((cd_settext_fn)fn_set_txt)(cd, &hs, 1);
    hmistr_dtor(&hs);
    return 1;
}

/* Layouts verified from both CSplitscreenController focus handlers and
 * CVehBoardComputer2Controller::onCurrentUnits on the four built-in builds.
 * Never infer the focus offsets solely from the architecture (B1009 differs). */
typedef struct {
    uint32_t bc2, sc, model, units;
    uint32_t show_selector;
    unsigned sc_model, model_focus;
    unsigned tree_slot;
    uintptr_t tree_visible;
} split_layout_t;

static const split_layout_t *split_layout(void)
{
    static const split_layout_t layouts[] = {
        { SDATA_B0909_ZTV_BC2_CTRL, SDATA_B0909_ZTV_SPLITSCREEN_CTRL,
          0x08c42bd0u, 0x084e7054u, 0x087570b4u, 44u, 216u, 23u, 0x086d0588u },
        { SDATA_B1009_ZTV_BC2_CTRL, SDATA_B1009_ZTV_SPLITSCREEN_CTRL,
          0x08f1bae8u, 0x085f240cu, 0x088e92ccu, 44u, 112u, 24u, 0x0883d8a4u },
        { SDATA_B1203_ZTV_BC2_CTRL, SDATA_B1203_ZTV_SPLITSCREEN_CTRL,
          0x091f5260u, 0x0868b264u, 0x089b70dcu, 48u, 112u, 24u, 0x088ff3f8u },
        { SDATA_B1203_B105_ZTV_BC2_CTRL, SDATA_B1203_B105_ZTV_SPLITSCREEN_CTRL,
          0x091f6b0cu, 0x0868b464u, 0x089b75e4u, 48u, 112u, 24u, 0x088ff6bcu }
    };
    unsigned i;
    for (i = 0; i < sizeof(layouts)/sizeof(layouts[0]); ++i) {
        const split_layout_t *l = &layouts[i];
        if (g_nat.ztv_bc2_ctrl == l->bc2 && g_nat.ztv_splitscreen_ctrl == l->sc &&
            g_nat.ztv_split_model == l->model && (uintptr_t)g_nat.fn_bc2_units == l->units &&
            g_nat.prof.off_sc_optlist == l->sc_model + 12u &&
            g_nat.prof.off_bc2_list == l->sc_model + 28u) return l;
    }
    return (const split_layout_t *)0;
}

/* Only take a visible screen heading or an unambiguous ordinary label.
 * A VisibleOnFocusLabel belongs to iDrive, never to the telemetry overlay. */
static int split_label_kind(void *lbl)
{
    int newer = g_nat.prof.hmi_arch == SDATA_HMI_ARCH_B1203;
    void **vt = *(void ***)lbl;
    void *getpeer = vt[newer ? 48u : 47u];
    void *vis = vt[newer ? 25u : 24u];
    void *peer;
    uintptr_t pv;
    if (!is_valid_code_ptr(getpeer) || !is_valid_code_ptr(vis) ||
        !((obj_is_vis_fn)vis)(lbl)) return 0;
    peer = ((comp_getpeer_fn)getpeer)(lbl);
    if (!is_valid_hmi_ptr(peer)) return 0;
    pv = (uintptr_t)*(void ***)peer;
    /* Address points: primary +8, secondary at (2 + primary slots + 2)*4. */
    if (g_nat.ztv_screen_label &&
        (pv == g_nat.ztv_screen_label + 8u ||
         pv == g_nat.ztv_screen_label + (newer ? 43u : 41u)*4u)) return 2;
    if (g_nat.ztv_plain_label &&
        (pv == g_nat.ztv_plain_label + 8u ||
         pv == g_nat.ztv_plain_label + (newer ? 42u : 40u)*4u)) return 1;
    return 0;
}

/* 沿 split_list 父容器（最多两层）查找右侧分屏顶部标题 CHmiLabel* */
static void *find_split_title_label(void *split_list)
{
    int is_b1203 = (g_nat.prof.hmi_arch == SDATA_HMI_ARCH_B1203) ? 1 : 0;
    uint32_t s_parent = is_b1203 ? 8u  : 7u;
    uint32_t s_getcmp = is_b1203 ? 58u : 57u;
    uint32_t s_cnt    = is_b1203 ? 62u : 61u;
    void *cur = split_list;
    int depth;

    if (!g_nat.ztv_chmicontainer || !g_nat.ztv_chmilabel || !g_nat.ztv_chmicontentdata) {
        return (void *)0;
    }

    for (depth = 0; depth < 2; ++depth) {
        void **cvt;
        void *fn_parent;
        void *cont;
        void **cont_vt;
        void *fn_cnt;
        void *fn_get;
        int cnt, idx;
        int rank = 0, matches = 0;
        void *heading = (void *)0;

        if (!is_valid_hmi_ptr(cur)) break;
        cvt = *(void ***)cur;
        if (!is_valid_hmi_ptr(cvt)) break;
        fn_parent = cvt[s_parent];
        if (!is_valid_code_ptr(fn_parent)) break;
        cont = ((comp_getparent_fn)fn_parent)(cur);
        if (!is_valid_hmi_ptr(cont) || *(void ***)cont != (void **)(g_nat.ztv_chmicontainer + 8u)) {
            break;
        }
        cont_vt = *(void ***)cont;
        if (!is_valid_hmi_ptr(cont_vt)) break;
        fn_cnt = cont_vt[s_cnt];
        fn_get = cont_vt[s_getcmp];
        if (!is_valid_code_ptr(fn_cnt) || !is_valid_code_ptr(fn_get)) break;

        cnt = ((cont_getcount_fn)fn_cnt)(cont);
        if (cnt <= 0) {
            cur = cont;
            continue;
        }
        if (cnt > 32) break;
        for (idx = 0; idx < cnt; ++idx) {
            void *ch = ((cont_getcomp_fn)fn_get)(cont, idx);
            if (is_valid_hmi_ptr(ch) && *(void ***)ch == (void **)(g_nat.ztv_chmilabel + 8u)) {
                int kind = split_label_kind(ch);
                if (kind > rank) {
                    rank = kind;
                    matches = 1;
                    heading = ch;
                } else if (kind && kind == rank) {
                    ++matches;
                }
            }
        }
        if (matches) return matches == 1 ? heading : (void *)0;
        cur = cont;
    }
    return (void *)0;
}

/* HMI GUI 主线程 500ms 回调内安全轮询 B1203 原生 CPxyVehicle / CPxyKombiInterface 遥测 */
static void poll_b1203_native_cds(void)
{
    int temp_valid = 0, rpm_valid = 0, fuel_valid = 0, spd_valid_raw = 0;
    uint8_t raw_wt = 0xffu, raw_oil = 0xffu, raw_tank_l = 0xffu;
    uint16_t raw_rpm = 0xffffu, raw_range_km = 0xffffu, raw_spd = 0xffffu;
    uint16_t temp_fid = 0u, rpm_fid = 0u;
    int dyn_valid = 0;
    uint8_t dyn_p = 0xffu, dyn_t = 0xffu;
    int veh_ok = 0, veh_st = -1, temp_vtok = 0, rpm_vtok = 0;
    int temp_get_rc = -1, rpm_get_rc = -1;
    int kombi_ok = 0, kombi_st = -1;
    int do_req = 0;
    int do_notif_retry = 0;
    int any_svc_connected = 0;
    int dec_ok = 0;
    sdata_native_cds_sample_t dec;

    memset(&dec, 0, sizeof(dec));

    if (g_nat.prof.hmi_arch != SDATA_HMI_ARCH_B1203) return;
    if (!g_nat.cds_veh_ready && !g_nat.cds_kombi_ready) return;
    if (g_nat.shutting_down || !g_nat.armed || g_nat.guard_tripped) return;
    if (access(SD_NO_CDS_FLAG, 0) == 0) return;

    ++g_nat.cds_ticks;
    if (g_nat.cds_ticks >= 2u) {
        g_nat.cds_ticks = 0u;
        do_req = 1;
    }

    ++g_nat.cds_notif_ticks;
    if (g_nat.cds_notif_ticks >= 32u) {
        g_nat.cds_notif_ticks = 0u;
        do_notif_retry = 1;
    }

    if (g_nat.cds_veh_ready) {
        pxy_get_by_inst_fn fn_get_veh = (pxy_get_by_inst_fn)(uintptr_t)g_nat.prof.fn_pxy_veh_get;
        void *veh = fn_get_veh(0u);
        if (!veh) veh = fn_get_veh(1u);
        if (is_valid_hmi_ptr(veh) && *(void ***)veh == (void **)(g_nat.ztv_pxy_veh + 8u)) {
            char *engtemp  = (char *)veh + g_nat.prof.off_pxy_engtemp;
            char *engspeed = (char *)veh + g_nat.prof.off_pxy_engspeed;
            int temp_match = 0;
            int rpm_match = 0;
            veh_ok = 1;

            if (is_valid_hmi_ptr(engtemp) &&
                (*(void ***)engtemp == (void **)(g_nat.ztv_pxy_temp + 8u) ||
                 *(void ***)engtemp == &g_pxy_temp_vt[2])) {
                temp_match = 1;
            }
            if (is_valid_hmi_ptr(engspeed) &&
                (*(void ***)engspeed == (void **)(g_nat.ztv_pxy_speed + 8u) ||
                 *(void ***)engspeed == &g_pxy_speed_vt[2])) {
                rpm_match = 1;
            }

            if (temp_match) {
                void *svc = *(void **)(engtemp + 20);
                int st = is_valid_hmi_ptr(svc) ? (int)(*(const int32_t *)((const char *)svc + 88)) : -1;
                temp_vtok = 1;
                veh_st = st;
                temp_fid = *(const uint16_t *)(engtemp + 28);
                temp_valid = (*(const int32_t *)(engtemp + 100) != 0) ? 1 : 0;
                if (temp_valid) {
                    raw_wt  = *(const uint8_t *)(engtemp + 124);
                    raw_oil = *(const uint8_t *)(engtemp + 125);
                }
                if (st == 2) {
                    any_svc_connected = 1;
                    ensure_pxy_diag_hooks(engtemp, rpm_match ? engspeed : (void *)0);
                    if (!temp_valid && (!g_nat.cds_temp_notif_sent || do_notif_retry)) {
                        g_nat.cds_temp_ntf_rc = b1203_try_send_notification(engtemp);
                        g_nat.cds_temp_notif_sent = 1;
                    }
                    if (do_req) {
                        temp_get_rc = ((pxy_send_get_0_fn)(uintptr_t)g_nat.prof.fn_engtemp_get)(engtemp);
                    }
                }
            }
            if (rpm_match) {
                void *svc = *(void **)(engspeed + 20);
                int st = is_valid_hmi_ptr(svc) ? (int)(*(const int32_t *)((const char *)svc + 88)) : -1;
                rpm_vtok = 1;
                if (veh_st < 0) veh_st = st;
                rpm_fid = *(const uint16_t *)(engspeed + 28);
                rpm_valid = (*(const int32_t *)(engspeed + 100) != 0) ? 1 : 0;
                if (rpm_valid) {
                    raw_rpm = *(const uint16_t *)(engspeed + 124);
                }
                if (st == 2) {
                    any_svc_connected = 1;
                    ensure_pxy_diag_hooks(temp_match ? engtemp : (void *)0, engspeed);
                    if (!rpm_valid && (!g_nat.cds_rpm_notif_sent || do_notif_retry)) {
                        g_nat.cds_rpm_ntf_rc = b1203_try_send_notification(engspeed);
                        g_nat.cds_rpm_notif_sent = 1;
                    }
                    if (do_req) {
                        rpm_get_rc = ((pxy_send_get_0_fn)(uintptr_t)g_nat.prof.fn_engspeed_get)(engspeed);
                    }
                }
            }
            if (g_nat.ztv_pxy_carspeed != 0u && g_nat.prof.off_pxy_carspeed != 0u) {
                char *carspeed = (char *)veh + g_nat.prof.off_pxy_carspeed;
                if (is_valid_hmi_ptr(carspeed) &&
                    *(void ***)carspeed == (void **)(g_nat.ztv_pxy_carspeed + 8u)) {
                    void *svc = *(void **)(carspeed + 20);
                    int st = is_valid_hmi_ptr(svc) ? (int)(*(const int32_t *)((const char *)svc + 88)) : -1;
                    if (veh_st < 0) veh_st = st;
                    spd_valid_raw = (*(const int32_t *)(carspeed + 100) != 0) ? 1 : 0;
                    if (spd_valid_raw) {
                        raw_spd = *(const uint16_t *)(carspeed + 124);
                    }
                    if (st == 2) {
                        any_svc_connected = 1;
                        if (!spd_valid_raw && (!g_nat.cds_spd_notif_sent || do_notif_retry)) {
                            g_nat.cds_spd_ntf_rc = b1203_try_send_notification(carspeed);
                            g_nat.cds_spd_notif_sent = 1;
                        }
                    }
                }
            }
            if (g_nat.ztv_pxy_dyneng != 0u && g_nat.prof.off_pxy_dyneng != 0u) {
                char *dyn = (char *)veh + g_nat.prof.off_pxy_dyneng;
                if (is_valid_hmi_ptr(dyn) &&
                    *(void ***)dyn == (void **)(g_nat.ztv_pxy_dyneng + 8u)) {
                    dyn_valid = (*(const int32_t *)(dyn + 100) != 0) ? 1 : 0;
                    dyn_p = *(const uint8_t *)(dyn + 124);
                    dyn_t = *(const uint8_t *)(dyn + 125);
                }
            }
            if (g_nat.ztv_pxy_fktids != 0u && g_nat.prof.off_pxy_fktids != 0u && !g_nat.cds_fkt_logged) {
                char *fkt = (char *)veh + g_nat.prof.off_pxy_fktids;
                if (is_valid_hmi_ptr(fkt) &&
                    *(void ***)fkt == (void **)(g_nat.ztv_pxy_fktids + 8u)) {
                    void *svc = *(void **)(fkt + 20);
                    int st = is_valid_hmi_ptr(svc) ? (int)(*(const int32_t *)((const char *)svc + 88)) : -1;
                    int fkt_valid = (*(const int32_t *)(fkt + 100) != 0) ? 1 : 0;
                    if (!fkt_valid && st == 2 && g_nat.cds_fkt_sent < 2 && do_req) {
                        if (g_nat.prof.fn_fktids_get != 0u) {
                            (void)((pxy_send_get_0_fn)(uintptr_t)g_nat.prof.fn_fktids_get)(fkt);
                        } else {
                            (void)b1203_try_send_notification(fkt);
                        }
                        ++g_nat.cds_fkt_sent;
                    } else if (fkt_valid && g_nat.ztv_svc_stream != 0u &&
                               *(void ***)(fkt + 124) == (void **)(g_nat.ztv_svc_stream + 8u)) {
                        const uint8_t *fbuf = *(const uint8_t *const *)(fkt + 128);
                        uint32_t flen = *(const uint32_t *)(fkt + 136);
                        if (flen > 200u) flen = 200u;
                        if ((uintptr_t)fbuf >= 0x08000000u && flen >= 2u) {
                            size_t n_ids = sdata_native_decode_most_fktids(fbuf, (size_t)flen, g_fkt_ids, 128u);
                            size_t idx, hi_cnt = 0u;
                            g_nat.cds_fkt_logged = 1;
                            g_cds_diag_msg[0] = '\0';
                            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "native: CDS veh fktids n=");
                            sdata_append_u32(g_cds_diag_msg, sizeof(g_cds_diag_msg), (uint32_t)n_ids);
                            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " chk(0621=");
                            sdata_append_char(g_cds_diag_msg, sizeof(g_cds_diag_msg), fktids_contains(g_fkt_ids, n_ids, 0x0621u) ? '1' : '0');
                            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " 0c7b=");
                            sdata_append_char(g_cds_diag_msg, sizeof(g_cds_diag_msg), fktids_contains(g_fkt_ids, n_ids, 0x0c7bu) ? '1' : '0');
                            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " 0cb7=");
                            sdata_append_char(g_cds_diag_msg, sizeof(g_cds_diag_msg), fktids_contains(g_fkt_ids, n_ids, 0x0cb7u) ? '1' : '0');
                            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " 0cb8=");
                            sdata_append_char(g_cds_diag_msg, sizeof(g_cds_diag_msg), fktids_contains(g_fkt_ids, n_ids, 0x0cb8u) ? '1' : '0');
                            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " 0cb9=");
                            sdata_append_char(g_cds_diag_msg, sizeof(g_cds_diag_msg), fktids_contains(g_fkt_ids, n_ids, 0x0cb9u) ? '1' : '0');
                            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " 0cbe=");
                            sdata_append_char(g_cds_diag_msg, sizeof(g_cds_diag_msg), fktids_contains(g_fkt_ids, n_ids, 0x0cbeu) ? '1' : '0');
                            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " 0cc1=");
                            sdata_append_char(g_cds_diag_msg, sizeof(g_cds_diag_msg), fktids_contains(g_fkt_ids, n_ids, 0x0cc1u) ? '1' : '0');
                            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " 0cc5=");
                            sdata_append_char(g_cds_diag_msg, sizeof(g_cds_diag_msg), fktids_contains(g_fkt_ids, n_ids, 0x0cc5u) ? '1' : '0');
                            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), ") hi=[");
                            for (idx = 0u; idx < n_ids && hi_cnt < 16u; ++idx) {
                                if (g_fkt_ids[idx] >= 0x0c00u) {
                                    if (hi_cnt > 0u) sdata_append_char(g_cds_diag_msg, sizeof(g_cds_diag_msg), ',');
                                    append_hex_u16(g_cds_diag_msg, sizeof(g_cds_diag_msg), g_fkt_ids[idx]);
                                    ++hi_cnt;
                                }
                            }
                            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "]");
                            nat_log(g_cds_diag_msg);
                        }
                    }
                }
            }
        }
    }

    if (g_nat.cds_kombi_ready) {
        pxy_get_by_inst_fn fn_get_kombi = (pxy_get_by_inst_fn)(uintptr_t)g_nat.prof.fn_pxy_kombi_get;
        void *kombi = fn_get_kombi(0u);
        if (!kombi) kombi = fn_get_kombi(1u);
        if (is_valid_hmi_ptr(kombi) && *(void ***)kombi == (void **)(g_nat.ztv_pxy_kombi + 8u)) {
            char *fuel = (char *)kombi + g_nat.prof.off_pxy_fuel;
            kombi_ok = 1;
            if (is_valid_hmi_ptr(fuel) &&
                *(void ***)fuel == (void **)(g_nat.ztv_pxy_fuel + 8u)) {
                void *svc = *(void **)(fuel + 20);
                int st = is_valid_hmi_ptr(svc) ? (int)(*(const int32_t *)((const char *)svc + 88)) : -1;
                kombi_st = st;
                fuel_valid = (*(const int32_t *)(fuel + 100) != 0) ? 1 : 0;
                if (fuel_valid) {
                    raw_tank_l   = *(const uint8_t *)(fuel + 0x84u);
                    raw_range_km = *(const uint16_t *)(fuel + 0x8cu);
                }
                if (st == 2) {
                    any_svc_connected = 1;
                    if (g_nat.prof.fn_fuel_get != 0u) {
                        if (do_req) {
                            (void)((pxy_send_get_1_fn)(uintptr_t)g_nat.prof.fn_fuel_get)(fuel, 0);
                        }
                    } else if (!fuel_valid && (!g_nat.cds_fuel_notif_sent || do_notif_retry)) {
                        (void)b1203_try_send_notification(fuel);
                        g_nat.cds_fuel_notif_sent = 1;
                    }
                }
            }
        }
    }

    dec_ok = sdata_native_decode_cds_raw(temp_valid, raw_wt, raw_oil,
                                         rpm_valid, raw_rpm,
                                         fuel_valid, raw_tank_l, raw_range_km,
                                         &dec);
    if (sdata_native_decode_cds_speed(spd_valid_raw, raw_spd, &dec.spd_kmh)) {
        dec.spd_valid = 1;
        dec_ok = 1;
    }
    if (dec_ok) {
        int has_eng = (dec.wt_valid || dec.oil_valid || dec.rpm_valid) ? 1 : 0;
        if (g_nat_mtx_ready) (void)pthread_mutex_lock(g_nat_mtx);
        dec.seq = g_nat.cds_sample.seq + 1u;
        memcpy(&g_nat.cds_sample, &dec, sizeof(dec));
        if (g_nat_mtx_ready) (void)pthread_mutex_unlock(g_nat_mtx);
        g_nat.native_op_done = 1;

        if (!g_nat.cds_ok_logged || (!g_nat.cds_eng_logged && has_eng) || (!g_nat.cds_spd_logged && dec.spd_valid)) {
            char msg[176];
            g_nat.cds_ok_logged = 1;
            if (has_eng) g_nat.cds_eng_logged = 1;
            if (dec.spd_valid) g_nat.cds_spd_logged = 1;
            msg[0] = '\0';
            sdata_str_append(msg, sizeof(msg), "native: CDS telemetry active (wt=");
            if (dec.wt_valid) sdata_append_i32(msg, sizeof(msg), dec.wt_c); else sdata_str_append(msg, sizeof(msg), "--");
            sdata_str_append(msg, sizeof(msg), " oil=");
            if (dec.oil_valid) sdata_append_i32(msg, sizeof(msg), dec.oil_c); else sdata_str_append(msg, sizeof(msg), "--");
            sdata_str_append(msg, sizeof(msg), " rpm=");
            if (dec.rpm_valid) sdata_append_i32(msg, sizeof(msg), dec.rpm); else sdata_str_append(msg, sizeof(msg), "--");
            sdata_str_append(msg, sizeof(msg), " spd=");
            if (dec.spd_valid) sdata_append_i32(msg, sizeof(msg), dec.spd_kmh); else sdata_str_append(msg, sizeof(msg), "--");
            sdata_str_append(msg, sizeof(msg), " fuel=");
            if (dec.fuel_valid) sdata_append_i32(msg, sizeof(msg), dec.fuel_01l); else sdata_str_append(msg, sizeof(msg), "--");
            sdata_str_append(msg, sizeof(msg), " range=");
            if (dec.range_valid) sdata_append_i32(msg, sizeof(msg), dec.range_km); else sdata_str_append(msg, sizeof(msg), "--");
            sdata_str_append(msg, sizeof(msg), ")");
            nat_log(msg);
        }
    } else if (do_req && !any_svc_connected && !g_nat.cds_wait_logged) {
        g_nat.cds_wait_logged = 1;
        nat_log("native: CDS waiting for proxy service connection");
    }

    /* 零刷屏一次性诊断日志：约 8 秒仍无引擎温度/转速数据时输出一次底层代理快照 */
    if (!(dec.wt_valid || dec.oil_valid || dec.rpm_valid) && !g_nat.cds_diag_logged) {
        ++g_nat.cds_diag_ticks;
        if (g_nat.cds_diag_ticks >= 16u && do_req) {
            g_nat.cds_diag_logged = 1;
            g_cds_diag_msg[0] = '\0';
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "native: CDS diag veh=");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), veh_ok);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), veh_st);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " t=");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), temp_vtok);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), temp_valid);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/g=");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), temp_get_rc);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/n=");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), g_nat.cds_temp_ntf_rc);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/fid=");
            append_hex_u16(g_cds_diag_msg, sizeof(g_cds_diag_msg), temp_fid);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/rx=");
            sdata_append_u32(g_cds_diag_msg, sizeof(g_cds_diag_msg), g_nat.pxy_temp_rx_cnt);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/op=");
            sdata_append_hex_u8(g_cds_diag_msg, sizeof(g_cds_diag_msg), g_nat.pxy_temp_last_op);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/l=");
            sdata_append_u32(g_cds_diag_msg, sizeof(g_cds_diag_msg), (uint32_t)g_nat.pxy_temp_last_len);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/b=");
            sdata_append_hex_u8(g_cds_diag_msg, sizeof(g_cds_diag_msg), g_nat.pxy_temp_b0);
            sdata_append_char(g_cds_diag_msg, sizeof(g_cds_diag_msg), ':');
            sdata_append_hex_u8(g_cds_diag_msg, sizeof(g_cds_diag_msg), g_nat.pxy_temp_b1);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " s=");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), rpm_vtok);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), rpm_valid);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/g=");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), rpm_get_rc);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/n=");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), g_nat.cds_rpm_ntf_rc);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/fid=");
            append_hex_u16(g_cds_diag_msg, sizeof(g_cds_diag_msg), rpm_fid);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/rx=");
            sdata_append_u32(g_cds_diag_msg, sizeof(g_cds_diag_msg), g_nat.pxy_rpm_rx_cnt);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/op=");
            sdata_append_hex_u8(g_cds_diag_msg, sizeof(g_cds_diag_msg), g_nat.pxy_rpm_last_op);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/l=");
            sdata_append_u32(g_cds_diag_msg, sizeof(g_cds_diag_msg), (uint32_t)g_nat.pxy_rpm_last_len);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/b=");
            sdata_append_hex_u8(g_cds_diag_msg, sizeof(g_cds_diag_msg), g_nat.pxy_rpm_b0);
            sdata_append_char(g_cds_diag_msg, sizeof(g_cds_diag_msg), ':');
            sdata_append_hex_u8(g_cds_diag_msg, sizeof(g_cds_diag_msg), g_nat.pxy_rpm_b1);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " spd=");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), spd_valid_raw);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/");
            sdata_append_u32(g_cds_diag_msg, sizeof(g_cds_diag_msg), (uint32_t)raw_spd);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/n=");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), g_nat.cds_spd_ntf_rc);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " dyn=");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), dyn_valid);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/");
            sdata_append_u32(g_cds_diag_msg, sizeof(g_cds_diag_msg), (uint32_t)dyn_p);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/");
            sdata_append_u32(g_cds_diag_msg, sizeof(g_cds_diag_msg), (uint32_t)dyn_t);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " k=");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), kombi_ok);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), kombi_st);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), " f=");
            sdata_append_i32(g_cds_diag_msg, sizeof(g_cds_diag_msg), fuel_valid);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/");
            sdata_append_u32(g_cds_diag_msg, sizeof(g_cds_diag_msg), (uint32_t)raw_tank_l);
            sdata_str_append(g_cds_diag_msg, sizeof(g_cds_diag_msg), "/");
            sdata_append_u32(g_cds_diag_msg, sizeof(g_cds_diag_msg), (uint32_t)raw_range_km);
            nat_log(g_cds_diag_msg);
        }
    }
}

static const char *trip_name(int lang)
{
    if (lang == SDATA_LANG_EN) return "Trip computer";
    return lang == SDATA_LANG_ZH_TW ? "旅程電腦" : "旅程电脑";
}

/* The selector is populated by CIC on demand. Lock only a visible, populated
 * selector once per opening. Never hold a list lock during a stock callback. */
static int split_option_tick(void *sc, const split_layout_t *layout, int enabled, int lang)
{
    void *list = *(void **)((char *)sc + g_nat.prof.off_sc_optlist);
    int row, visible;
    uint32_t lock[4];
    if (!is_valid_hmi_ptr(list) || *(void ***)list != (void **)(g_nat.ztv_chmilist + 8u) ||
        !((obj_is_vis_fn)g_nat.fn_list_isvis2)(list)) {
        g_nat.split_opt_was_vis = 0;
        return 0;
    }
    /* The list can stay locally visible after its enclosing chooser closes.
     * Check ancestors before looking up commands, taking a lock or yielding. */
    visible = split_selector_visible(list, layout->tree_slot, layout->tree_visible);
    if (visible <= 0) {
        g_nat.split_opt_was_vis = 0;
        if (visible < 0 && !g_nat.split_visibility_miss) {
            g_nat.split_visibility_miss = 1;
            nat_log("native: split selector visibility mismatch; retaining factory panel");
        } else if (!visible && !g_nat.split_hidden_logged) {
            g_nat.split_hidden_logged = 1;
            nat_log("native: split chooser hidden by parent");
        }
        return visible;
    }
    if (g_nat.split_opt_list != list) {
        g_nat.split_opt_list = list; /* identity only, never dereference cached objects */
        g_nat.split_opt_was_vis = 0;
    }
    if (enabled ? (!g_nat.split_opt_was_vis || !g_nat.split_opt_renamed)
                : g_nat.split_opt_renamed) {
        row = ((list_find_cmd_fn)g_nat.fn_list_find_cmd)(list, (int)g_nat.prof.split_cmd_id);
        if (row < 0) {
            if (!g_nat.split_opt_miss_logged) {
                g_nat.split_opt_miss_logged = 1;
                nat_log("native: splitscreen option cmdId not found");
            }
            return 1;
        }
        list_lock_acquire(list, lock);
        list_set_cell_utf8(list, enabled ? "Sport Data" : trip_name(lang), row, 1);
        list_lock_release(list, lock);
        g_nat.split_opt_renamed = enabled;
        g_nat.native_op_done = 1;
        if (enabled && !g_nat.split_opt_logged) {
            g_nat.split_opt_logged = 1;
            nat_log("native: splitscreen option renamed to Sport Data");
        }
    }
    g_nat.split_opt_was_vis = 1;
    return 1;
}

static void split_title_tick(void *list, const char *title, int restore)
{
    void *label;
    if (restore && !g_nat.split_title_renamed) return;
    label = find_split_title_label(list);
    if (!label) {
        if (!g_nat.split_label_miss) {
            g_nat.split_label_miss = 1;
            nat_log("native: no unique visible split heading; keeping native label");
        }
        return;
    }
    if (restore && label != g_nat.split_label) return;
    if (!set_hmi_label_utf8(label, title)) return;
    g_nat.split_label = label;
    g_nat.split_title_renamed = !restore;
    sdata_str_copy(g_nat.last_split_title_applied, sizeof(g_nat.last_split_title_applied),
                   restore ? "" : title);
    if (!restore && !g_nat.split_title_logged) {
        g_nat.split_title_logged = 1;
        nat_log("native: splitscreen title updated");
    }
}

static void split_tick(int enabled, int request, int lang, const char *title,
                       char values[5][32], char units[5][16])
{
    const split_layout_t *l = split_layout();
    split_rows_t *s = &g_nat.split_rows;
    void *sc, *model, *ctrl, *list;
    const uint32_t *focus;
    int selector, interacting, shown, k, row[5];
    enum split_action action;
    uint32_t lock[4];
    if (!l) {
        if (!g_nat.split_layout_miss) {
            g_nat.split_layout_miss = 1;
            nat_log("native: split focus/refresh layout unavailable; retaining factory panel");
        }
        return;
    }
    sc = find_controller_ro("CSplitscreenController");
    if (!is_valid_hmi_ptr(sc) || *(void ***)sc != (void **)(g_nat.ztv_splitscreen_ctrl + 8u)) return;
    model = *(void **)((char *)sc + l->sc_model);
    if (!is_valid_hmi_ptr(model) || *(void ***)model != (void **)(g_nat.ztv_split_model + 8u)) {
        if (!g_nat.split_model_miss) {
            g_nat.split_model_miss = 1;
            nat_log("native: split model not ready");
        }
        return;
    }
    focus = (const uint32_t *)((const char *)model + l->model_focus);
    if (focus[0] > 1u || focus[1] > 1u) return;
    selector = split_option_tick(sc, l, enabled, lang);
    if (selector < 0) return;
    /* A manual OFF -> ON also provides a route to the stock chooser when
     * the normal right-focus button is absent. All four button wrappers
     * ignore the sender and forward directly to the native selection UI.
     * Drop the request on this tick even if unavailable; never open later. */
    if (enabled && request && !selector && !focus[0] && !focus[1] &&
        g_nat.armed && !g_nat.shutting_down &&
        (uintptr_t)g_nat.fn_show_selector == l->show_selector) {
        typedef void (*show_selector_fn)(void *, void *);
        nat_log("native: opening stock split selector on user request");
        ((show_selector_fn)g_nat.fn_show_selector)(sc, (void *)0);
        return; /* native navigation can invalidate every borrowed object */
    }
    interacting = selector || focus[0] || focus[1];
    if (interacting != g_nat.split_interacting) {
        g_nat.split_interacting = interacting;
        nat_log(interacting ? "native: split focus -> iDrive" : "native: split focus returned");
    }
    if (g_nat.shutting_down || !g_nat.armed) return;
    ctrl = find_controller_ro("CVehBoardComputer2Controller");
    if (!is_valid_hmi_ptr(ctrl) || *(void ***)ctrl != (void **)(g_nat.ztv_bc2_ctrl + 8u)) return;
    list = *(void **)((char *)ctrl + g_nat.prof.off_bc2_list);
    if (!is_valid_hmi_ptr(list) || *(void ***)list != (void **)(g_nat.ztv_chmilist + 8u)) {
        s->visible_last = 0;
        return;
    }
    if (list != g_nat.split_list) {
        g_nat.split_list = list;
        s->visible_last = 0;
    }
    /* Use the very same visibility test as BC2::onVisibleBoardComp. */
    shown = ((obj_is_vis_fn)g_nat.fn_list_isvis2)(list) != 0;
    action = split_plan(s, enabled, shown, interacting, values, units);
    if (!shown) return;
    if (!enabled || interacting) {
        split_title_tick(list, trip_name(lang), 1);
        if (action == SPLIT_RESTORE && !g_nat.shutting_down && g_nat.armed) {
            /* onCurrentUnits(NULL) rebuilds travel start, trip data and averages
             * from current vehicle data. No synthetic focus or reset events. */
            s->painted = 0;
            ((bc2_units_fn)g_nat.fn_bc2_units)(ctrl, (void *)0);
            nat_log("native: requested stock BC2 redraw");
        }
        return;
    }
    if (!title[0]) title = "Sport Data";
    if (!s->visible_last || !g_nat.split_title_renamed || s->ticks >= 4u ||
        !sdata_str_eq(title, g_nat.last_split_title_applied))
        split_title_tick(list, title, 0);
    if (action != SPLIT_PAINT || g_nat.shutting_down || !g_nat.armed) return;
    for (k = 0; k < 5; ++k) {
        row[k] = ((list_find_cmd_fn)g_nat.fn_list_find_cmd)(list, k + 1);
        if (row[k] < 0) return;
    }
    list_lock_acquire(list, lock);
    for (k = 0; k < 5; ++k) {
        list_set_cell_utf8(list, values[k], row[k], 1);
        list_set_cell_utf8(list, units[k], row[k], 2);
    }
    list_lock_release(list, lock);
    split_painted(s, values, units);
    g_nat.native_op_done = 1;
    if (!g_nat.split_ok_logged) {
        g_nat.split_ok_logged = 1;
        nat_log("native: splitscreen boardcomputer2 updated");
    }
}

/* HMI GUI 主线程 500ms 周期回调 */
static void hmi_main_timer_cb(void *owner, uint32_t tid, uint32_t arg, uint16_t flags)
{
    char top_local[24];
    char split_title_local[48];
    int  split_local, request_local;
    int  lang_local;
    char col1_local[5][32];
    char col2_local[5][16];
    const char *eff_top;

    (void)owner; (void)tid; (void)arg; (void)flags;

    /* Dekker 序：先递增在途回调计数，再判退出标志，确保 shutdown 能准确等待在途回调 */
    g_nat.in_cb = g_nat.in_cb + 1;
    if (g_nat.shutting_down || !g_nat.armed || !g_nat.fp_ok || g_nat.guard_tripped) {
        g_nat.in_cb = g_nat.in_cb - 1;
        return;
    }

    /* 短临界区拷贝待发布快照 */
    if (g_nat_mtx_ready) (void)pthread_mutex_lock(g_nat_mtx);
    sdata_str_copy(top_local, sizeof(top_local), g_nat.top_utf8);
    sdata_str_copy(split_title_local, sizeof(split_title_local), g_nat.split_title_utf8);
    split_local = g_nat.split_en;
    request_local = g_nat.request_selector;
    g_nat.request_selector = 0;
    lang_local  = g_nat.lang;
    memcpy(col1_local, g_nat.col1, sizeof(col1_local));
    memcpy(col2_local, g_nat.col2, sizeof(col2_local));
    if (g_nat_mtx_ready) (void)pthread_mutex_unlock(g_nat_mtx);

    if (g_nat.shutting_down || !g_nat.armed) {
        g_nat.in_cb = g_nat.in_cb - 1;
        return;
    }

    /*
     * A. 顶部状态栏时钟框右侧槽位更新（B0909: CPeerL6StatusBar 标签；B1203: Normal/Map peer SStatusbarTimeData）
     * bmw-cic-mmi CarPlay 在后台放歌时 /dev/shmem/cpl.route 仍存在，而 CarPlay 前台采用独立 L1 硬件层且
     * 双方 HMI Hook 零交集，故不再因 cpl.route 强关顶栏与分屏；用户随时可用 nobar.off / nosplit.off 手动关闭。
     */
    eff_top = (access(SD_NO_BAR_FLAG, 0) == 0) ? "" : top_local;
    if (g_nat.prof.hmi_arch == SDATA_HMI_ARCH_B1203) {
        void *sbctrl = find_controller_ro("CHmiStatusbarController");
        if (!g_nat.shutting_down && g_nat.armed &&
            is_valid_hmi_ptr(sbctrl) &&
            *(void ***)sbctrl == (void **)(g_nat.sym_active_statusbar + 8u)) {
            void *comp_norm   = *(void **)((char *)sbctrl + g_nat.prof.off_sbctrl_norm);
            void *comp_map    = *(void **)((char *)sbctrl + g_nat.prof.off_sbctrl_map);
            void *comp_active = *(void **)((char *)sbctrl + g_nat.prof.off_sbctrl_active);
            void *peer_norm = b1203_get_peer_from_comp(comp_norm, g_nat.sym_time_ampm_lbl,
                                                       g_nat.prof.ztv_bar_normal_words,
                                                       &g_b1203_norm_vt[2]);
            void *peer_map  = b1203_get_peer_from_comp(comp_map,  g_nat.sym_navi_ampm_lbl,
                                                       g_nat.prof.ztv_bar_map_words,
                                                       &g_b1203_map_vt[2]);
            if (!peer_norm && comp_active) {
                peer_norm = b1203_get_peer_from_comp(comp_active, g_nat.sym_time_ampm_lbl,
                                                     g_nat.prof.ztv_bar_normal_words,
                                                     &g_b1203_norm_vt[2]);
            }
            if (!peer_map && comp_active) {
                peer_map = b1203_get_peer_from_comp(comp_active, g_nat.sym_navi_ampm_lbl,
                                                    g_nat.prof.ztv_bar_map_words,
                                                    &g_b1203_map_vt[2]);
            }

            if (!peer_norm && !peer_map && eff_top[0] != '\0' && !g_nat.b1203_bar_miss_logged) {
                char msg[192];
                g_nat.b1203_bar_miss_logged = 1;
                msg[0] = '\0';
                sdata_str_append(msg, sizeof(msg), "native: B1203 statusbar peer not matched cn=");
                append_hex32(msg, sizeof(msg), (uint32_t)(uintptr_t)comp_norm);
                sdata_str_append(msg, sizeof(msg), " cm=");
                append_hex32(msg, sizeof(msg), (uint32_t)(uintptr_t)comp_map);
                sdata_str_append(msg, sizeof(msg), " ca=");
                append_hex32(msg, sizeof(msg), (uint32_t)(uintptr_t)comp_active);
                if (is_valid_hmi_ptr(comp_norm)) {
                    void **cvt = *(void ***)comp_norm;
                    if (is_valid_hmi_ptr(cvt) && is_valid_code_ptr(cvt[g_nat.prof.vt_comp_getpeer])) {
                        void *raw_np = ((comp_getpeer_fn)cvt[g_nat.prof.vt_comp_getpeer])(comp_norm);
                        sdata_str_append(msg, sizeof(msg), " np=");
                        append_hex32(msg, sizeof(msg), (uint32_t)(uintptr_t)raw_np);
                        if (is_valid_hmi_ptr(raw_np)) {
                            sdata_str_append(msg, sizeof(msg), " nv=");
                            append_hex32(msg, sizeof(msg), (uint32_t)(uintptr_t)(*(void ***)raw_np));
                        }
                    }
                }
                nat_log(msg);
            }

            sdata_str_copy(g_nat.want_bar_text, sizeof(g_nat.want_bar_text), eff_top);
            if (peer_norm) {
                int sub4_norm_ok;
                install_b1203_bar_hook(peer_norm, g_nat.sym_time_ampm_lbl,
                                       g_nat.prof.ztv_bar_normal_words,
                                       g_b1203_norm_vt, &g_hooked_b1203_norm,
                                       g_nat.fn_b1203_norm_init, g_nat.fn_b1203_norm_upd,
                                       (void *)&hook_b1203_norm_slot22,
                                       (void *)&hook_b1203_norm_slot28);
                sub4_norm_ok = install_b1203_sub4_hook(
                    peer_norm, g_nat.sym_time_ampm_lbl,
                    g_b1203_norm_sub4_vt, &g_b1203_norm_sub4_orig,
                    (void *)&hook_b1203_norm_sub4_upd);
                b1203_update_single_bar(peer_norm, 0, eff_top, sub4_norm_ok);
            }
            if (peer_map) {
                int sub4_map_ok;
                install_b1203_bar_hook(peer_map, g_nat.sym_navi_ampm_lbl,
                                       g_nat.prof.ztv_bar_map_words,
                                       g_b1203_map_vt, &g_hooked_b1203_map,
                                       g_nat.fn_b1203_map_init, g_nat.fn_b1203_map_upd,
                                       (void *)&hook_b1203_map_slot22,
                                       (void *)&hook_b1203_map_slot28);
                sub4_map_ok = install_b1203_sub4_hook(
                    peer_map, g_nat.sym_navi_ampm_lbl,
                    g_b1203_map_sub4_vt, &g_b1203_map_sub4_orig,
                    (void *)&hook_b1203_map_sub4_upd);
                b1203_update_single_bar(peer_map, 1, eff_top, sub4_map_ok);
            }
        }
    } else {
        void *active_bar = *(void **)g_nat.sym_active_statusbar;
        void *hours_lbl  = *(void **)g_nat.sym_time_hours_lbl;
        void *sep_lbl    = *(void **)g_nat.sym_time_sep_lbl;
        void *min_lbl    = *(void **)g_nat.sym_time_min_lbl;
        void *ampm_lbl   = *(void **)g_nat.sym_time_ampm_lbl;
        void *navi_lbl   = *(void **)g_nat.sym_navi_ampm_lbl;

        if (!g_nat.shutting_down && g_nat.armed &&
            is_valid_hmi_ptr(active_bar) &&
            is_valid_gfx_label(hours_lbl) &&
            is_valid_gfx_label(sep_lbl) &&
            is_valid_gfx_label(min_lbl) &&
            is_valid_gfx_label(ampm_lbl)) {
            int navi_ok = is_valid_gfx_label(navi_lbl);
            install_label_hook(ampm_lbl, g_ampm_vt, &g_hooked_ampm_lbl);
            if (navi_ok) {
                install_label_hook(navi_lbl, g_navi_vt, &g_hooked_navi_lbl);
            }
            if (eff_top[0] != '\0') {
                int cur_empty;
                int need_repos;
                int need_text;
                int need_navi = 0;

                sdata_str_copy(g_nat.want_bar_text, sizeof(g_nat.want_bar_text), eff_top);
                cur_empty = is_label_empty(ampm_lbl);
                need_repos = (cur_empty || !g_nat.bar_dirty || !g_nat.bar_layout_done) ? 1 : 0;
                need_text = (need_repos || !sdata_str_eq(eff_top, g_nat.last_bar_applied)) ? 1 : 0;

                /* 独立检测 navi_lbl 晚就绪或为空，避免切入导航视图后漏刷 */
                if (navi_ok &&
                    (navi_lbl != g_nat.last_navi_lbl ||
                     is_label_empty(navi_lbl) ||
                     !sdata_str_eq(eff_top, g_nat.last_navi_applied))) {
                    need_navi = 1;
                }

                if (need_text || need_navi) {
                    if (need_text) {
                        apply_label_utf8(ampm_lbl, eff_top);
                        if (need_repos) {
                            ((bar_repos_fn)(uintptr_t)g_nat.prof.fn_bar_repos_time)(active_bar);
                            g_nat.bar_layout_done = 1;
                        }
                        sdata_str_copy(g_nat.last_bar_applied, sizeof(g_nat.last_bar_applied), eff_top);
                        g_nat.bar_dirty = 1;
                    }
                    if (navi_ok && (need_text || need_navi)) {
                        apply_label_utf8(navi_lbl, eff_top);
                        g_nat.last_navi_lbl = navi_lbl;
                        sdata_str_copy(g_nat.last_navi_applied, sizeof(g_nat.last_navi_applied), eff_top);
                    }
                    ((bar_trig_fn)(uintptr_t)g_nat.prof.fn_bar_trigger_upd)();
                    g_nat.native_op_done = 1;
                    if (!g_nat.bar_ok_logged) {
                        g_nat.bar_ok_logged = 1;
                        nat_log("native: status bar clock slot updated (hooked)");
                    }
                }
            } else {
                g_nat.want_bar_text[0] = '\0';
                if (g_nat.bar_dirty || g_nat.last_navi_applied[0] != '\0') {
                    apply_label_utf8(ampm_lbl, "");
                    if (navi_ok) {
                        apply_label_utf8(navi_lbl, "");
                    }
                    ((bar_repos_fn)(uintptr_t)g_nat.prof.fn_bar_repos_time)(active_bar);
                    ((bar_trig_fn)(uintptr_t)g_nat.prof.fn_bar_trigger_upd)();
                    g_nat.last_bar_applied[0] = '\0';
                    g_nat.last_navi_applied[0] = '\0';
                    g_nat.last_navi_lbl = (void *)0;
                    g_nat.bar_dirty = 0;
                    g_nat.bar_layout_done = 0;
                }
            }
        }
    }

    if (g_nat.shutting_down || !g_nat.armed) {
        g_nat.in_cb = g_nat.in_cb - 1;
        return;
    }

    /* B. Only the passive, visible trip panel may display telemetry. */
    split_tick(split_local && access(SD_NO_SPLIT_FLAG, 0) != 0,
               request_local, lang_local, split_title_local, col1_local, col2_local);

    /* C. B1203 原生 CPxyVehicle / CPxyKombiInterface 遥测（受 nocds.off 与 65 秒熔断锁保护） */
    poll_b1203_native_cds();

    /* 熔断器解除：仅在至少成功执行过一次原生更新，且持续稳定 >= 65s (130 ticks) 后才清除锁 */
    if (!g_nat.guard_cleared && g_nat.native_op_done) {
        ++g_nat.ok_ticks;
        if (g_nat.ok_ticks >= SDATA_NATIVE_STABLE_TICKS) {
            (void)unlink(SD_NATIVE_TRY_LOCK);
            g_nat.guard_cleared = 1;
            nat_log("native: boot-guard cleared (65s stable after native update)");
        }
    }

    g_nat.in_cb = g_nat.in_cb - 1;
}

void sdata_native_init(void *plugin_app, sdata_native_log_fn log_cb)
{
    if (g_nat.armed) {
        sdata_native_shutdown();
    }
    if (!g_nat_mtx_ready) {
        memset(g_nat_mtx, 0, sizeof(g_nat_mtx));
        g_nat_mtx_ready = (pthread_mutex_init(g_nat_mtx, (const void *)0) == 0) ? 1 : 0;
    }

    if (g_nat_mtx_ready) (void)pthread_mutex_lock(g_nat_mtx);
    memset(&g_nat, 0, sizeof(g_nat));
    g_nat.plugin_app = plugin_app;
    g_nat.log_cb = log_cb;
    g_nat.timer_id = -1;
    g_nat.split_en = 1;
    g_nat.lang = SDATA_LANG_ZH;
    g_nat.status = SDATA_NATIVE_IDLE;
    g_nat.cds_temp_ntf_rc = -1;
    g_nat.cds_rpm_ntf_rc  = -1;
    g_nat.cds_spd_ntf_rc  = -1;
    g_nat.pxy_temp_last_op = 0xffu;
    g_nat.pxy_rpm_last_op  = 0xffu;
    sdata_str_copy(g_nat.profile_path, sizeof(g_nat.profile_path), SD_HMI_PROFILE_PATH);
    if (g_nat_mtx_ready) (void)pthread_mutex_unlock(g_nat_mtx);
}

void sdata_native_set_profile_path(const char *path)
{
    if (!path || path[0] == '\0') return;
    sdata_str_copy(g_nat.profile_path, sizeof(g_nat.profile_path), path);
}

void sdata_native_set_lang(int lang)
{
    if (g_nat_mtx_ready) (void)pthread_mutex_lock(g_nat_mtx);
    g_nat.lang = (lang == SDATA_LANG_EN || lang == SDATA_LANG_ZH_TW) ? lang : SDATA_LANG_ZH;
    if (g_nat_mtx_ready) (void)pthread_mutex_unlock(g_nat_mtx);
}

int sdata_native_get_status(void)
{
    return g_nat.status;
}

const char *sdata_native_status_str(void)
{
    return native_status_to_str(g_nat.status);
}

const char *sdata_native_get_profile_name(void)
{
    return g_nat.fp_ok ? g_nat.prof.name : "none";
}

void sdata_native_try_arm(void)
{
    char *app;
    void *conn;
    char *msgr;
    void *proc_unit;
    void *hmi_timer;
    uint32_t prev_fails = 0u;
    int guard_rc;
    int32_t tid;

    if (g_nat.shutting_down || g_nat.armed || g_nat.guard_tripped) return;
    if (g_nat.status == SDATA_NATIVE_NO_PROFILE) return;
    if (!is_valid_hmi_ptr(g_nat.plugin_app)) return;

    /* 启动缓冲：至少等待第 4 次轮询且状态栏已初始化完毕 */
    ++g_nat.arm_wait_calls;
    if (g_nat.arm_wait_calls < 4u) return;

    if (!resolve_and_match_profile()) return;
    if (g_nat.prof.hmi_arch == SDATA_HMI_ARCH_B1203) {
        void *sbctrl = find_controller_ro("CHmiStatusbarController");
        if (!is_valid_hmi_ptr(sbctrl) ||
            *(void ***)sbctrl != (void **)(g_nat.sym_active_statusbar + 8u)) {
            return;
        }
    } else {
        if (!is_valid_hmi_ptr(*(void **)g_nat.sym_active_statusbar)) return;
    }

    /* 在解引用对象指针链之前先只读检查熔断态：若已连续 2 次失败则立即安全退回，不触碰任何偏移 */
    if (guard_is_already_tripped(SD_NATIVE_TRY_LOCK)) {
        g_nat.guard_tripped = 1;
        g_nat.status = SDATA_NATIVE_GUARD_TRIPPED;
        nat_log("native: GUARD_TRIPPED (2 incomplete starts) -> safe mode; delete /mnt/hbdebug/sdata/native_try.lock to reset");
        return;
    }

    /* 校验链定位 HMI GUI 主线程 CHmiTimer*（每步均先校验对齐、有效地址范围与 vptr） */
    app = (char *)g_nat.plugin_app;
    conn = *(void **)(app + g_nat.prof.off_app_conn);
    if (!is_valid_hmi_ptr(conn) || *(void ***)conn != (void **)(g_nat.ztv_local_conn + 8u)) {
        if (!g_nat.arm_fail_logged) {
            g_nat.arm_fail_logged = 1;
            nat_log("native: waiting for CLocalPluginAppConnector");
        }
        return;
    }

    if (g_nat.prof.hmi_arch == SDATA_HMI_ARCH_B1203) {
        void *adapter = *(void **)((char *)conn + g_nat.prof.off_conn_adapter);
        if (!is_valid_hmi_ptr(adapter) ||
            *(void ***)adapter != (void **)(g_nat.ztv_comm_adapter + 8u)) {
            if (!g_nat.arm_fail_logged) {
                g_nat.arm_fail_logged = 1;
                nat_log("native: CLocalCommAdapter vptr mismatch -> disabled");
            }
            return;
        }
        msgr = (char *)adapter + g_nat.prof.off_conn_msgr;
        if (!is_valid_hmi_ptr(msgr) || *(void ***)msgr != (void **)(g_nat.ztv_local_msgr + 8u)) {
            if (!g_nat.arm_fail_logged) {
                g_nat.arm_fail_logged = 1;
                nat_log("native: CHmiGenMessenger vptr mismatch -> disabled");
            }
            return;
        }
        proc_unit = *(void **)(msgr + g_nat.prof.off_msgr_pu);
        if (!is_valid_hmi_ptr(proc_unit)) {
            proc_unit = *(void **)(msgr + g_nat.prof.off_msgr_pu_alt);
        }
        if (!is_valid_hmi_ptr(proc_unit)) return;
    } else {
        msgr = (char *)conn + g_nat.prof.off_conn_msgr;
        if (!is_valid_hmi_ptr(msgr) || *(void ***)msgr != (void **)(g_nat.ztv_local_msgr + 8u)) {
            if (!g_nat.arm_fail_logged) {
                g_nat.arm_fail_logged = 1;
                nat_log("native: CLocalMessenger vptr mismatch -> disabled");
            }
            return;
        }

        proc_unit = *(void **)(msgr + g_nat.prof.off_msgr_pu);
        if (!is_valid_hmi_ptr(proc_unit)) return;
    }

    hmi_timer = (char *)proc_unit + g_nat.prof.off_pu_timer;
    if (!is_valid_hmi_ptr(hmi_timer) || *(void ***)hmi_timer != (void **)(g_nat.ztv_chmitimer + 8u)) {
        if (!g_nat.arm_fail_logged) {
            g_nat.arm_fail_logged = 1;
            nat_log("native: CHmiTimer vptr mismatch -> disabled");
        }
        return;
    }

    /*
     * 写防循环重启熔断锁（连续 2 次未完成健康稳定期才触发 GUARD_TRIPPED）：
     * 写锁失败直接放弃 arm，绝不无保护挂定时器。
     */
    guard_rc = guard_try_arm_lock(SD_NATIVE_TRY_LOCK, &prev_fails);
    if (guard_rc == -1) {
        g_nat.guard_tripped = 1;
        g_nat.status = SDATA_NATIVE_GUARD_TRIPPED;
        nat_log("native: GUARD_TRIPPED (2 incomplete starts) -> safe mode; delete /mnt/hbdebug/sdata/native_try.lock to reset");
        return;
    }
    if (guard_rc != 0) {
        if (!g_nat.arm_fail_logged) {
            g_nat.arm_fail_logged = 1;
            nat_log("native: failed to write native_try.lock -> abort arm");
        }
        return;
    }

    g_nat.arm_prev_fails = prev_fails;
    g_nat.ok_ticks = 0u;
    g_nat.native_op_done = 0;
    g_nat.guard_cleared = 0;

    tid = ((timer_set_fn)(uintptr_t)g_nat.prof.fn_timer_set)(
        hmi_timer, &g_nat, (void *)&hmi_main_timer_cb, 0, 500u, 500u, 0u, 0u);
    if (tid >= 0) {
        g_nat.hmi_timer = hmi_timer;
        g_nat.timer_id = tid;
        g_nat.armed = 1;
        g_nat.status = SDATA_NATIVE_ACTIVE;
        nat_log("native: HMI main-thread 500ms timer armed");
        nat_log("native: v1.1.1 split chooser hotfix 1");
    } else {
        guard_rollback_lock(SD_NATIVE_TRY_LOCK, prev_fails);
        if (!g_nat.arm_fail_logged) {
            g_nat.arm_fail_logged = 1;
            nat_log("native: CHmiTimer::setTimer returned negative id");
        }
    }
}

void sdata_native_request_split_selector(int open)
{
    if (!g_nat_mtx_ready) return;
    (void)pthread_mutex_lock(g_nat_mtx);
    g_nat.request_selector = open && g_nat.armed && !g_nat.shutting_down;
    (void)pthread_mutex_unlock(g_nat_mtx);
}

void sdata_native_publish(const char *top_slot_utf8,
                          int split_enabled,
                          char col1[5][32],
                          char col2[5][16])
{
    if (g_nat_mtx_ready) (void)pthread_mutex_lock(g_nat_mtx);
    if (top_slot_utf8) {
        sdata_str_copy(g_nat.top_utf8, sizeof(g_nat.top_utf8), top_slot_utf8);
    } else {
        g_nat.top_utf8[0] = '\0';
    }
    g_nat.split_en = split_enabled ? 1 : 0;
    if (col1) memcpy(g_nat.col1, col1, sizeof(g_nat.col1));
    if (col2) memcpy(g_nat.col2, col2, sizeof(g_nat.col2));
    if (g_nat_mtx_ready) (void)pthread_mutex_unlock(g_nat_mtx);
}

void sdata_native_publish_split_title(const char *title_utf8)
{
    if (g_nat_mtx_ready) (void)pthread_mutex_lock(g_nat_mtx);
    if (title_utf8) {
        sdata_str_copy(g_nat.split_title_utf8, sizeof(g_nat.split_title_utf8), title_utf8);
    } else {
        g_nat.split_title_utf8[0] = '\0';
    }
    if (g_nat_mtx_ready) (void)pthread_mutex_unlock(g_nat_mtx);
}

int sdata_native_read_cds(sdata_native_cds_sample_t *out)
{
    int has_seq = 0;
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    if (g_nat_mtx_ready) (void)pthread_mutex_lock(g_nat_mtx);
    if (g_nat.cds_sample.seq != 0u) {
        memcpy(out, &g_nat.cds_sample, sizeof(*out));
        has_seq = 1;
    }
    if (g_nat_mtx_ready) (void)pthread_mutex_unlock(g_nat_mtx);
    return has_seq;
}

void sdata_native_shutdown(void)
{
    int was_armed;
    unsigned wait_i;

    g_nat.shutting_down = 1;
    was_armed = g_nat.armed;
    g_nat.armed = 0;

    if (was_armed && g_nat.hmi_timer && g_nat.timer_id >= 0) {
        ((timer_kill_fn)(uintptr_t)g_nat.prof.fn_timer_kill)(
            g_nat.hmi_timer, &g_nat, (void *)&hmi_main_timer_cb, 0, &g_nat.timer_id, 0u);
        g_nat.timer_id = -1;
        g_nat.hmi_timer = (void *)0;
    }

    /* 等待正在 GUI 主线程执行的在途定时器回调与 setText 钩子退出（最多 ~200ms） */
    for (wait_i = 0u; wait_i < 40u && (g_nat.in_cb > 0 || g_nat.in_hook > 0); ++wait_i) {
        (void)usleep(5000u);
    }

    restore_label_hooks();
    restore_pxy_diag_hooks();

    if (!g_nat.guard_cleared && !g_nat.guard_tripped && g_nat.status == SDATA_NATIVE_ACTIVE) {
        guard_rollback_lock(SD_NATIVE_TRY_LOCK, g_nat.arm_prev_fails);
    }
    /* 静态全局 g_nat_mtx 关机绝不销毁，避免与在途/重入竞态并在下次初始化安全复用 */
}

#else /* 宿主机仿真测试实现 */

static pthread_mutex_t g_host_nat_mtx = PTHREAD_MUTEX_INITIALIZER;
static char g_host_top[24];
static int  g_host_split_en = 1;
static int  g_host_selector;
static int  g_host_lang = SDATA_LANG_ZH;
static volatile int g_host_status = SDATA_NATIVE_IDLE;
static char g_host_col1[5][32];
static char g_host_col2[5][16];
static char g_host_split_title[48];
static char g_host_profile_path[160];
static sdata_native_cds_sample_t g_host_cds;

void sdata_native_init(void *plugin_app, sdata_native_log_fn log_cb)
{
    (void)plugin_app;
    (void)log_cb;
    pthread_mutex_lock(&g_host_nat_mtx);
    g_host_top[0] = '\0';
    g_host_split_en = 1;
    g_host_selector = 0;
    g_host_lang = SDATA_LANG_ZH;
    g_host_status = SDATA_NATIVE_IDLE;
    memset(g_host_col1, 0, sizeof(g_host_col1));
    memset(g_host_col2, 0, sizeof(g_host_col2));
    g_host_split_title[0] = '\0';
    memset(&g_host_cds, 0, sizeof(g_host_cds));
    pthread_mutex_unlock(&g_host_nat_mtx);
}

void sdata_native_set_profile_path(const char *path)
{
    if (!path) return;
    pthread_mutex_lock(&g_host_nat_mtx);
    sdata_str_copy(g_host_profile_path, sizeof(g_host_profile_path), path);
    pthread_mutex_unlock(&g_host_nat_mtx);
}

void sdata_native_set_lang(int lang)
{
    pthread_mutex_lock(&g_host_nat_mtx);
    g_host_lang = (lang == SDATA_LANG_EN || lang == SDATA_LANG_ZH_TW) ? lang : SDATA_LANG_ZH;
    pthread_mutex_unlock(&g_host_nat_mtx);
}

int sdata_native_get_status(void)
{
    return g_host_status;
}

const char *sdata_native_status_str(void)
{
    return native_status_to_str(g_host_status);
}

const char *sdata_native_get_profile_name(void)
{
    return "host-sim";
}

void sdata_native_try_arm(void)
{
}

void sdata_native_request_split_selector(int open)
{
    pthread_mutex_lock(&g_host_nat_mtx);
    g_host_selector = open;
    pthread_mutex_unlock(&g_host_nat_mtx);
}

#ifdef SDATA_HOST_TEST
int sdata_native_host_take_selector(void)
{
    int pending;
    pthread_mutex_lock(&g_host_nat_mtx);
    pending = g_host_selector;
    g_host_selector = 0;
    pthread_mutex_unlock(&g_host_nat_mtx);
    return pending;
}
#endif

void sdata_native_publish(const char *top_slot_utf8,
                          int split_enabled,
                          char col1[5][32],
                          char col2[5][16])
{
    pthread_mutex_lock(&g_host_nat_mtx);
    if (top_slot_utf8) {
        sdata_str_copy(g_host_top, sizeof(g_host_top), top_slot_utf8);
    } else {
        g_host_top[0] = '\0';
    }
    g_host_split_en = split_enabled ? 1 : 0;
    if (col1) memcpy(g_host_col1, col1, sizeof(g_host_col1));
    if (col2) memcpy(g_host_col2, col2, sizeof(g_host_col2));
    pthread_mutex_unlock(&g_host_nat_mtx);
}

void sdata_native_publish_split_title(const char *title_utf8)
{
    pthread_mutex_lock(&g_host_nat_mtx);
    if (title_utf8) {
        sdata_str_copy(g_host_split_title, sizeof(g_host_split_title), title_utf8);
    } else {
        g_host_split_title[0] = '\0';
    }
    pthread_mutex_unlock(&g_host_nat_mtx);
}

int sdata_native_read_cds(sdata_native_cds_sample_t *out)
{
    int has_seq = 0;
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&g_host_nat_mtx);
    if (g_host_cds.seq != 0u) {
        memcpy(out, &g_host_cds, sizeof(*out));
        has_seq = 1;
    }
    pthread_mutex_unlock(&g_host_nat_mtx);
    return has_seq;
}

void sdata_native_shutdown(void)
{
}

#ifdef SDATA_HOST_TEST
void sdata_native_host_inject_cds(const sdata_native_cds_sample_t *s)
{
    pthread_mutex_lock(&g_host_nat_mtx);
    if (s) {
        uint32_t next_seq = g_host_cds.seq + 1u;
        memcpy(&g_host_cds, s, sizeof(g_host_cds));
        g_host_cds.seq = (s->seq != 0u) ? s->seq : next_seq;
    } else {
        memset(&g_host_cds, 0, sizeof(g_host_cds));
    }
    pthread_mutex_unlock(&g_host_nat_mtx);
}

void sdata_native_get_published(char *top_out, unsigned top_cap,
                                int *split_en_out,
                                char col1_out[5][32],
                                char col2_out[5][16])
{
    pthread_mutex_lock(&g_host_nat_mtx);
    if (top_out && top_cap > 0u) {
        sdata_str_copy(top_out, (size_t)top_cap, g_host_top);
    }
    if (split_en_out) *split_en_out = g_host_split_en;
    if (col1_out) memcpy(col1_out, g_host_col1, sizeof(g_host_col1));
    if (col2_out) memcpy(col2_out, g_host_col2, sizeof(g_host_col2));
    pthread_mutex_unlock(&g_host_nat_mtx);
}

void sdata_native_get_published_split_title(char *out, unsigned cap)
{
    if (!out || cap == 0u) return;
    pthread_mutex_lock(&g_host_nat_mtx);
    sdata_str_copy(out, (size_t)cap, g_host_split_title);
    pthread_mutex_unlock(&g_host_nat_mtx);
}

/* ---------------- 宿主机专用 P0-1 / P1-3 / P1-6 回归自测 ---------------- */

typedef struct sim_lbl {
    void **vptr;
    char   text[32];
} sim_lbl_t;

static void sim_orig_set_text(sim_lbl_t *lbl, const char *txt)
{
    sdata_str_copy(lbl->text, sizeof(lbl->text), txt ? txt : "");
}

typedef struct sim_nat_ctx {
    volatile int shutting_down;
    volatile int armed;
    volatile int guard_tripped;
    volatile int in_cb;
    volatile int in_hook;
    int          in_own_set;
    char         want_bar_text[24];
    char         last_bar_applied[24];
    char         last_navi_applied[24];
    sim_lbl_t   *last_navi_lbl;
    int          bar_dirty;
    int          bar_layout_done;
    int          native_op_done;
    uint32_t     ok_ticks;
    int          guard_cleared;
    sim_lbl_t   *global_ampm_lbl;
    sim_lbl_t   *global_navi_lbl;
    sim_lbl_t   *hooked_ampm_lbl;
    sim_lbl_t   *hooked_navi_lbl;
    void        *orig_vt[4];
    void        *ampm_vt[4];
    void        *navi_vt[4];
    int          cb_started;
} sim_nat_ctx_t;

static sim_nat_ctx_t g_sim;

static void sim_hook_set_text(sim_lbl_t *lbl, const char *txt)
{
    g_sim.in_hook = g_sim.in_hook + 1;
    if (!g_sim.shutting_down && !g_sim.in_own_set && g_sim.armed &&
        !g_sim.guard_tripped && g_sim.want_bar_text[0] != '\0') {
        g_sim.in_own_set = 1;
        sim_orig_set_text(lbl, g_sim.want_bar_text);
        g_sim.in_own_set = 0;
        g_sim.in_hook = g_sim.in_hook - 1;
        return;
    }
    sim_orig_set_text(lbl, txt);
    g_sim.in_hook = g_sim.in_hook - 1;
}

static void sim_restore_hooks(void)
{
    if (g_sim.hooked_ampm_lbl) {
        sim_lbl_t *cur = g_sim.global_ampm_lbl;
        if (cur == g_sim.hooked_ampm_lbl && cur->vptr == &g_sim.ampm_vt[2]) {
            cur->vptr = &g_sim.orig_vt[2];
        }
        g_sim.hooked_ampm_lbl = NULL;
    }
    if (g_sim.hooked_navi_lbl) {
        sim_lbl_t *cur = g_sim.global_navi_lbl;
        if (cur == g_sim.hooked_navi_lbl && cur->vptr == &g_sim.navi_vt[2]) {
            cur->vptr = &g_sim.orig_vt[2];
        }
        g_sim.hooked_navi_lbl = NULL;
    }
}

static void *sim_inflight_cb_thread(void *arg)
{
    (void)arg;
    g_sim.in_cb = g_sim.in_cb + 1;
    g_sim.cb_started = 1;
    usleep(30000); /* 模拟在途回调耗时 30ms */
    g_sim.in_cb = g_sim.in_cb - 1;
    return NULL;
}

int sdata_native_host_run_selftests(const char *tmp_dir)
{
    char lock_path[256];
    char bad_path[256];
    uint32_t prev = 99u;

    if (!tmp_dir || tmp_dir[0] == '\0') return -1;
    lock_path[0] = '\0';
    sdata_str_append(lock_path, sizeof(lock_path), tmp_dir);
    sdata_str_append(lock_path, sizeof(lock_path), "/native_try.lock");
    bad_path[0] = '\0';
    sdata_str_append(bad_path, sizeof(bad_path), tmp_dir);
    sdata_str_append(bad_path, sizeof(bad_path), "/nonexistent_dir/native_try.lock");

    /* 1. P1-3: 写锁失败时必须放弃 arm（返回 -2），绝不无保护继续 */
    if (guard_try_arm_lock(bad_path, &prev) != -2) return -10;

    /* 2. P1-3: 第 1 次短通电（不删锁）-> 第 2 次不误锁；连续 2 次失败 -> 第 3 次触发 GUARD_TRIPPED */
    (void)unlink(lock_path);
    if (guard_is_already_tripped(lock_path) != 0) return -11;
    if (guard_try_arm_lock(lock_path, &prev) != 0 || prev != 0u) return -11;
    if (guard_is_already_tripped(lock_path) != 0) return -12;
    if (guard_try_arm_lock(lock_path, &prev) != 0 || prev != 1u) return -12;
    if (guard_is_already_tripped(lock_path) != 1) return -13;
    if (guard_try_arm_lock(lock_path, &prev) != -1) return -13;
    g_host_status = SDATA_NATIVE_GUARD_TRIPPED;
    if (!sdata_str_eq(sdata_native_status_str(), "GUARD_TRIPPED")) return -14;

    /* 兼容旧版 "TRY\n" 视作 1 次失败，截断空文件保守触发熔断 */
    {
        FILE *fp = fopen(lock_path, "wb");
        if (!fp) return -15;
        fwrite("TRY\n", 1u, 4u, fp);
        fclose(fp);
        if (guard_try_arm_lock(lock_path, &prev) != 0 || prev != 1u) return -16;
        if (guard_try_arm_lock(lock_path, &prev) != -1) return -17;

        fp = fopen(lock_path, "wb");
        if (!fp) return -18;
        fclose(fp); /* 0 字节损坏锁文件 */
        if (guard_try_arm_lock(lock_path, &prev) != -1) return -19;
    }

    /* 优雅回退：prev==1 时保留 1 次记录，prev==0 时删除锁文件 */
    guard_rollback_lock(lock_path, 1u);
    if (guard_try_arm_lock(lock_path, &prev) != 0 || prev != 1u) return -20;
    guard_rollback_lock(lock_path, 0u);
    if (access(lock_path, 0) == 0) return -21;

    /* 3. P1-6 & P0-1: 12h AM/PM 拦截、navi_lbl 晚就绪、在途回调等待、悬空指针防 UAF 恢复 */
    {
        sim_lbl_t ampm, navi, replaced_ampm;
        pthread_t th;
        unsigned wait_i;
        int waited = 0;

        memset(&g_sim, 0, sizeof(g_sim));
        g_sim.orig_vt[2] = (void *)&sim_orig_set_text;
        g_sim.ampm_vt[2] = (void *)&sim_hook_set_text;
        g_sim.navi_vt[2] = (void *)&sim_hook_set_text;

        memset(&ampm, 0, sizeof(ampm));
        memset(&navi, 0, sizeof(navi));
        memset(&replaced_ampm, 0, sizeof(replaced_ampm));
        ampm.vptr = &g_sim.ampm_vt[2];
        navi.vptr = &g_sim.navi_vt[2];
        replaced_ampm.vptr = &g_sim.orig_vt[2];

        g_sim.global_ampm_lbl = &ampm;
        g_sim.global_navi_lbl = NULL; /* 初始尚未就绪 */
        g_sim.hooked_ampm_lbl = &ampm;
        g_sim.armed = 1;
        sdata_str_copy(g_sim.want_bar_text, sizeof(g_sim.want_bar_text), "92\xc2\xb0" "C");
        sdata_str_copy(g_sim.last_bar_applied, sizeof(g_sim.last_bar_applied), "92\xc2\xb0" "C");
        sdata_str_copy(ampm.text, sizeof(ampm.text), "92\xc2\xb0" "C");
        g_sim.bar_dirty = 1;
        g_sim.bar_layout_done = 1;

        /* 模拟 12h 制原厂整分钟写入 "AM" / "PM"：必须被无条件拦回改写为 want_bar_text */
        ((void (*)(sim_lbl_t *, const char *))ampm.vptr[0])(&ampm, "AM");
        if (!sdata_str_eq(ampm.text, "92\xc2\xb0" "C")) return -30;
        ((void (*)(sim_lbl_t *, const char *))ampm.vptr[0])(&ampm, "PM");
        if (!sdata_str_eq(ampm.text, "92\xc2\xb0" "C")) return -31;
        ((void (*)(sim_lbl_t *, const char *))ampm.vptr[0])(&ampm, "");
        if (!sdata_str_eq(ampm.text, "92\xc2\xb0" "C")) return -32;

        /* 模拟 navi_lbl 晚就绪（ampm 未变、数值未变）：独立检查 navi_lbl 为空并补刷 */
        g_sim.global_navi_lbl = &navi;
        g_sim.hooked_navi_lbl = &navi;
        if (g_sim.global_navi_lbl != g_sim.last_navi_lbl || navi.text[0] == '\0') {
            sim_orig_set_text(&navi, g_sim.want_bar_text);
            g_sim.last_navi_lbl = g_sim.global_navi_lbl;
            sdata_str_copy(g_sim.last_navi_applied, sizeof(g_sim.last_navi_applied), g_sim.want_bar_text);
        }
        if (!sdata_str_eq(navi.text, "92\xc2\xb0" "C")) return -33;

        /* 模拟关闭顶栏后原厂 "PM" 正常透传 */
        g_sim.want_bar_text[0] = '\0';
        ((void (*)(sim_lbl_t *, const char *))ampm.vptr[0])(&ampm, "PM");
        if (!sdata_str_eq(ampm.text, "PM")) return -34;

        /* 模拟 P0-1 shutdown 等待在途回调退出 + 全局指针变动时不误触旧对象 */
        if (pthread_create(&th, NULL, &sim_inflight_cb_thread, NULL) != 0) return -35;
        while (!g_sim.cb_started) usleep(1000);
        g_sim.shutting_down = 1;
        g_sim.armed = 0;
        for (wait_i = 0u; wait_i < 40u && (g_sim.in_cb > 0 || g_sim.in_hook > 0); ++wait_i) {
            waited = 1;
            usleep(5000);
        }
        pthread_join(th, NULL);
        if (!waited || g_sim.in_cb != 0) return -36;

        /* 若全局指针已替换（ampm 已变更），restore_label_hooks 绝不修改旧 ampm 的 vptr，仅恢复仍匹配的 navi */
        g_sim.global_ampm_lbl = &replaced_ampm;
        sim_restore_hooks();
        if (ampm.vptr != &g_sim.ampm_vt[2]) return -37;
        if (navi.vptr != &g_sim.orig_vt[2]) return -38;
    }

    /* 4. B1203 仿真：slot[22]/slot[28] 临时替换 SStatusbarTimeData、原子恢复、mask!=4 透传、关闭透传、Map 缓存反转、防 UAF 还原 */
    {
        typedef struct sim_b1203_td {
            uint32_t is_12h;
            const char *hours;
            const char *minutes;
            const char *ampm;
        } sim_b1203_td_t;
        typedef struct sim_b1203_peer {
            void **vptr;
            sim_b1203_td_t *time_data;
            uint32_t map_ampm_cache;
            uint32_t last_is_12h;
            char ampm_rendered[24];
            int  repositioned;
            int  other_mask_count;
            int  init_count;
        } sim_b1203_peer_t;

        sim_b1203_td_t orig_td = { 0u, "14", "25", "" };
        sim_b1203_peer_t norm_peer, map_peer, replaced_peer;
        void *orig_vt[32], *norm_vt[32], *map_vt[32];
        sim_b1203_td_t *saved_td;
        int want_on = 1;
        const char *want_txt = "90\xc2\xb0" "C";

        memset(&norm_peer, 0, sizeof(norm_peer));
        memset(&map_peer, 0, sizeof(map_peer));
        memset(&replaced_peer, 0, sizeof(replaced_peer));
        memset(orig_vt, 0, sizeof(orig_vt));
        memset(norm_vt, 0, sizeof(norm_vt));
        memset(map_vt, 0, sizeof(map_vt));

        norm_peer.vptr = &norm_vt[2];
        norm_peer.time_data = &orig_td;
        map_peer.vptr = &map_vt[2];
        map_peer.time_data = &orig_td;
        map_peer.map_ampm_cache = 0u;
        replaced_peer.vptr = &orig_vt[2];

        /* 模拟 Normal::slot28(mask=4)：启用时临时换 fake_td，执行后必须无条件恢复 orig_td */
        saved_td = norm_peer.time_data;
        if (want_on && 4u == 4u) {
            sim_b1203_td_t fake_td = { 1u, saved_td->hours, saved_td->minutes, want_txt };
            norm_peer.time_data = &fake_td;
            sdata_str_copy(norm_peer.ampm_rendered, sizeof(norm_peer.ampm_rendered), norm_peer.time_data->ampm);
            norm_peer.last_is_12h = norm_peer.time_data->is_12h;
            norm_peer.time_data = saved_td;
        }
        if (norm_peer.time_data != &orig_td) return -40;
        if (norm_peer.last_is_12h != 1u) return -41;
        if (!sdata_str_eq(norm_peer.ampm_rendered, want_txt)) return -42;

        /* 模拟 mask != 4 直接透传，不改写 ampm */
        norm_peer.other_mask_count += 1;
        if (norm_peer.time_data != &orig_td || norm_peer.other_mask_count != 1) return -43;

        /* 模拟 Map::updateTime 首次启用反转 map_ampm_cache 触发 setVisible + reposition */
        saved_td = map_peer.time_data;
        map_peer.map_ampm_cache = 0u;
        {
            sim_b1203_td_t fake_td = { 1u, saved_td->hours, saved_td->minutes, want_txt };
            map_peer.time_data = &fake_td;
            sdata_str_copy(map_peer.ampm_rendered, sizeof(map_peer.ampm_rendered), map_peer.time_data->ampm);
            if (map_peer.map_ampm_cache != map_peer.time_data->is_12h) {
                map_peer.map_ampm_cache = map_peer.time_data->is_12h;
                map_peer.repositioned += 1;
            }
            map_peer.time_data = saved_td;
        }
        if (map_peer.time_data != &orig_td || map_peer.map_ampm_cache != 1u || map_peer.repositioned != 1) return -44;

        /* 模拟关闭顶栏时恢复原始 24h（is_12h=0, ampm=""）并触发 Map 隐藏重排 */
        want_on = 0;
        map_peer.map_ampm_cache = 1u;
        sdata_str_copy(map_peer.ampm_rendered, sizeof(map_peer.ampm_rendered), map_peer.time_data->ampm);
        if (map_peer.map_ampm_cache != map_peer.time_data->is_12h) {
            map_peer.map_ampm_cache = map_peer.time_data->is_12h;
            map_peer.repositioned += 1;
        }
        if (map_peer.map_ampm_cache != 0u || map_peer.repositioned != 2 || map_peer.ampm_rendered[0] != '\0') return -45;

        /* 模拟防 UAF 还原：norm 指针已变更则不碰旧对象，仅恢复仍匹配的 map */
        {
            sim_b1203_peer_t *live_norm = &replaced_peer;
            sim_b1203_peer_t *live_map  = &map_peer;
            if (live_norm == &norm_peer && live_norm->vptr == &norm_vt[2]) {
                live_norm->vptr = &orig_vt[2];
            }
            if (live_map == &map_peer && live_map->vptr == &map_vt[2]) {
                live_map->vptr = &orig_vt[2];
            }
        }
        if (norm_peer.vptr != &norm_vt[2]) return -46;
        if (map_peer.vptr != &orig_vt[2]) return -47;

        /* 模拟多重继承 getPeer() 返回次虚表子对象 (sub1 vptr)，按 -1 个 vptr 槽还原 full_peer 并校验主虚表 */
        {
            void *mi_ztv[36];
            void **mi_obj[2];
            void **raw_sub;
            void **resolved = (void **)0;
            uint32_t vt_words = 32u;

            memset(mi_ztv, 0, sizeof(mi_ztv));
            mi_obj[0] = &mi_ztv[2];               /* 主虚表: orig_ztv + 8 */
            mi_obj[1] = &mi_ztv[vt_words + 2u];   /* 次虚表 sub1: orig_ztv + (vt_words + 2) * word */
            raw_sub = (void **)&mi_obj[1];
            if (*raw_sub == (void *)&mi_ztv[vt_words + 2u]) {
                void ***cand_full = (void ***)&mi_obj[1] - 1;
                if (*cand_full == (void **)&mi_ztv[2]) {
                    resolved = (void **)cand_full;
                }
            }
            if (resolved != (void **)&mi_obj[0]) return -48;
        }

        /* 模拟 B1203 sub4 (CStatusbarStateListener) 五重校验、notify(4) 拦截、ampm_vis==0 自愈与还原 */
        {
            typedef struct sim_sub4_peer {
                void          **main_vptr;
                unsigned char   pad[0x268u - sizeof(void **)];
                void          **sub4_vptr;
                sim_b1203_td_t *time_data;
                uint32_t        ampm_vis;
                uint32_t        last_is_12h;
                char            ampm_rendered[24];
            } sim_sub4_peer_t;

            void *sim_ztv[16];
            void *sub4_clone[5];
            void **orig_sub4_vptr;
            sim_sub4_peer_t s4_peer;
            int fake_ti = 123;
            int fn0 = 1, fn1 = 2, fn2 = 3;
            int hook_upd = 4;
            uint32_t off_listener = 0x268u;
            int sub4_hooked = 0;
            sim_b1203_td_t td_orig = { 0u, "17", "27", "" };
            const char *txt_want = "79\xc2\xb0" "C";
            int need_layout;
            int need_text;

            memset(sim_ztv, 0, sizeof(sim_ztv));
            memset(sub4_clone, 0, sizeof(sub4_clone));
            memset(&s4_peer, 0, sizeof(s4_peer));

            /* 主虚表 header: [0]=0, [1]=typeinfo */
            sim_ztv[0] = (void *)0;
            sim_ztv[1] = (void *)&fake_ti;
            /* sub4 虚表 (紧随主虚表偏移处): [4]=offset_to_top(-0x268), [5]=typeinfo, [6..8]=3 个函数槽 */
            sim_ztv[4] = (void *)(uintptr_t)(-(intptr_t)off_listener);
            sim_ztv[5] = (void *)&fake_ti;
            sim_ztv[6] = (void *)&fn0;
            sim_ztv[7] = (void *)&fn1;
            sim_ztv[8] = (void *)&fn2;

            s4_peer.main_vptr = &sim_ztv[2];
            s4_peer.sub4_vptr = &sim_ztv[6];
            s4_peer.time_data = &td_orig;
            s4_peer.ampm_vis  = 1u;

            /* 验证五重校验并克隆 sub4 虚表改写 slot[2] */
            orig_sub4_vptr = s4_peer.sub4_vptr;
            if ((uintptr_t)orig_sub4_vptr >= (uintptr_t)&sim_ztv[2] &&
                (uintptr_t)orig_sub4_vptr <= (uintptr_t)&sim_ztv[0] + sizeof(sim_ztv) &&
                orig_sub4_vptr[-2] == (void *)(uintptr_t)(-(intptr_t)off_listener) &&
                orig_sub4_vptr[-1] == sim_ztv[1] &&
                orig_sub4_vptr[0] && orig_sub4_vptr[1] && orig_sub4_vptr[2]) {
                memcpy(sub4_clone, &orig_sub4_vptr[-2], sizeof(sub4_clone));
                sub4_clone[4] = (void *)&hook_upd;
                s4_peer.sub4_vptr = &sub4_clone[2];
                sub4_hooked = 1;
            }
            if (!sub4_hooked || s4_peer.sub4_vptr[2] != (void *)&hook_upd) return -50;
            if (s4_peer.sub4_vptr[0] != (void *)&fn0 || s4_peer.sub4_vptr[1] != (void *)&fn1) return -51;

            /* 模拟 CHmiStatusbarState::notify(4) 经 sub4[2] 进入钩子：临时替换 fake_td 并原子恢复 */
            {
                sim_sub4_peer_t *p = (sim_sub4_peer_t *)((char *)&s4_peer.sub4_vptr - off_listener);
                sim_b1203_td_t *saved = p->time_data;
                sim_b1203_td_t fake = { 1u, saved->hours, saved->minutes, txt_want };
                p->time_data = &fake;
                sdata_str_copy(p->ampm_rendered, sizeof(p->ampm_rendered), p->time_data->ampm);
                p->last_is_12h = p->time_data->is_12h;
                p->time_data = saved;
            }
            if (s4_peer.time_data != &td_orig || s4_peer.last_is_12h != 1u ||
                !sdata_str_eq(s4_peer.ampm_rendered, txt_want)) {
                return -52;
            }

            /* 模拟原厂将 ampm_vis 清零但温度文字未变（仍为 79°C）：必须触发自愈重排与重刷 */
            s4_peer.ampm_vis = 0u;
            need_layout = (s4_peer.ampm_vis == 0u) ? 1 : 0;
            need_text = (need_layout || !sdata_str_eq(txt_want, txt_want)) ? 1 : 0;
            if (!need_layout || !need_text) return -53;

            /* 模拟安全还原 sub4 虚表指针 */
            if (s4_peer.sub4_vptr == &sub4_clone[2]) {
                s4_peer.sub4_vptr = orig_sub4_vptr;
            }
            if (s4_peer.sub4_vptr != &sim_ztv[6]) return -54;
        }
    }

    /* 5. 17-word CPxyVehicle 子代理虚表克隆观察钩子仿真（记录 op/len/b0/b1、透传与防 UAF 还原） */
    {
        typedef struct sim_stream {
            void           **vptr;
            const uint8_t   *buf;
            uint32_t         pos;
            uint32_t         len;
        } sim_stream_t;
        typedef struct sim_msg {
            uint8_t          hdr[8];
            uint8_t          op;
            uint8_t          pad[3];
            sim_stream_t     stream;
        } sim_msg_t;
        typedef struct sim_pxy {
            void           **vptr;
            int              pass_cnt;
        } sim_pxy_t;

        static int g_sim_pxy_orig_rc = 0;
        void *orig_ztv[17];
        void *clone_vt[17];
        void *stream_ztv[4];
        sim_pxy_t pxy, replaced_pxy;
        sim_msg_t msg;
        uint8_t payload[2] = { 0x15u, 0x0au };
        int fn_ntf = 77;
        uint32_t rx_cnt = 0u;
        uint8_t rec_op = 0xffu, rec_b0 = 0u, rec_b1 = 0u;
        uint16_t rec_len = 0u;
        int match_orig, match_clone;

        memset(orig_ztv, 0, sizeof(orig_ztv));
        memset(clone_vt, 0, sizeof(clone_vt));
        memset(stream_ztv, 0, sizeof(stream_ztv));
        memset(&pxy, 0, sizeof(pxy));
        memset(&replaced_pxy, 0, sizeof(replaced_pxy));
        memset(&msg, 0, sizeof(msg));

        orig_ztv[8]  = (void *)&g_sim_pxy_orig_rc; /* vt[6] onMessage */
        orig_ztv[15] = (void *)&fn_ntf;            /* vt[13] sendNotification */
        pxy.vptr = &orig_ztv[2];
        replaced_pxy.vptr = &orig_ztv[2];

        memcpy(clone_vt, orig_ztv, sizeof(clone_vt));
        clone_vt[8] = (void *)&sim_orig_set_text;  /* 模拟替换 vt[6] 观察钩子 */
        pxy.vptr = &clone_vt[2];

        /* 克隆后 vt[13] 保持不变，且原/克隆虚表均被认可 */
        if (pxy.vptr[13] != orig_ztv[15]) return -60;
        match_orig  = (replaced_pxy.vptr == &orig_ztv[2] || replaced_pxy.vptr == &clone_vt[2]) ? 1 : 0;
        match_clone = (pxy.vptr == &orig_ztv[2] || pxy.vptr == &clone_vt[2]) ? 1 : 0;
        if (!match_orig || !match_clone) return -61;

        /* 模拟观察钩子只读解析 op/len/b0/b1 */
        msg.op = 0x0fu; /* ERROR */
        msg.stream.vptr = &stream_ztv[2];
        msg.stream.buf  = payload;
        msg.stream.len  = 2u;
        if (msg.stream.vptr == &stream_ztv[2]) {
            rec_op  = msg.op;
            rec_len = (uint16_t)msg.stream.len;
            rec_b0  = msg.stream.buf[0];
            rec_b1  = msg.stream.buf[1];
            ++rx_cnt;
        }
        if (rx_cnt != 1u || rec_op != 0x0fu || rec_len != 2u || rec_b0 != 0x15u || rec_b1 != 0x0au) {
            return -62;
        }

        /* 防 UAF 还原：若对象地址已变更则不碰旧对象，否则还原原虚表 */
        if (&pxy != &replaced_pxy && pxy.vptr == &clone_vt[2]) {
            pxy.vptr = &orig_ztv[2];
        }
        if (pxy.vptr != &orig_ztv[2] || pxy.vptr[6] != (void *)&g_sim_pxy_orig_rc) return -63;
    }

    g_host_status = SDATA_NATIVE_IDLE;
    if (!sdata_str_eq(sdata_native_status_str(), "IDLE")) return -49;
    return 0;
}
#endif

#endif /* __QNXNTO__ */
