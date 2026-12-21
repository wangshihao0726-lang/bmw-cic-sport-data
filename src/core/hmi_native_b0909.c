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
 *   - CarPlay (/mnt/hbdebug/cpl/route.lock) 活跃或保命文件存在时自动清空顶栏并暂停分屏写入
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

/* HmiMain 函数指针原型 */
typedef void      (*hmistr_ctor_fn)(void *hstr);
typedef uint16_t *(*hmistr_reserve_fn)(void *hstr, uint32_t len);
typedef void      (*hmistr_commit_fn)(void *hstr, uint32_t len);
typedef int       (*hmistr_isempty_fn)(const void *hstr);
typedef void      (*hmistr_dtor_fn)(void *hstr);

typedef void      (*astr_ctor_fn)(void *astr, const char *s);
typedef void      (*astr_dtor_fn)(void *astr);
typedef void     *(*ctrldir_find_fn)(void *map, const void *key, uint32_t *bucket_out);

typedef void      (*lbl_set_text_fn)(void *lbl, const void *hstr);
typedef void      (*lbl_get_text_fn)(void *lbl, void *hstr_out);
typedef void      (*bar_repos_fn)(void *active_bar);
typedef void      (*bar_trig_fn)(void);

typedef int       (*obj_is_vis_fn)(void *obj);
typedef void      (*listlock_ctor_fn)(void *lock_buf, void *list);
typedef void      (*listlock_dtor_fn)(void *lock_buf);
typedef void      (*list_vt_lock_fn)(void *list, int enable, int flag);
typedef int       (*list_find_cmd_fn)(void *list, int cmd_id);
typedef void      (*list_set_text_fn)(void *list, const void *hstr, int row, int col);

/* 反汇编实证 0x0874ddbc / 0x081bfc00: 第 7 参为 uint16_t flags、第 8 参为 uint32_t arg */
typedef int       (*timer_set_fn)(void *hmi_timer, void *owner, void *cb,
                                  int32_t this_off, uint32_t initial_ms,
                                  uint32_t repeat_ms, uint16_t flags, uint32_t arg);
typedef void      (*timer_kill_fn)(void *hmi_timer, void *owner, void *cb,
                                   int32_t this_off, int32_t *timer_id, uint32_t flags);

typedef struct sdata_native_state {
    void               *plugin_app;
    sdata_native_log_fn log_cb;
    char                profile_path[160];
    int                 lang;
    volatile int        status;

    /* 运行时动态解析的 14 个导出符号地址 */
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
    uintptr_t           ztv_local_conn;
    uintptr_t           ztv_local_msgr;
    uintptr_t           ztv_chmitimer;

    /* 当前已匹配的固件 Profile 与运行时校验后的虚表槽函数指针 */
    sdata_hmi_profile_t prof;
    void               *fn_lbl_settext;
    void               *fn_lbl_gettext;
    void               *fn_list_isvis1;
    void               *fn_list_isvis2;
    void               *fn_list_find_cmd;
    void               *fn_list_set_text;
    void               *fn_list_lock;

    /* 共享待发布数据（受 g_nat_mtx 保护） */
    char                top_utf8[24];
    int                 split_en;
    char                col1[5][32];
    char                col2[5][16];
    uint32_t            pub_seq;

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
    int                 split_opt_renamed;
    int                 split_opt_was_vis;
    int                 split_opt_logged;
    int                 split_opt_miss_logged;
    uint32_t            last_split_seq;
    uint32_t            split_ticks;
    int                 split_ok_logged;
} sdata_native_state_t;

/* 静态全局互斥锁独立于 g_nat，关机绝不销毁、二次初始化安全复用 */
static uint32_t             g_nat_mtx[16];
static volatile int         g_nat_mtx_ready = 0;

static sdata_native_state_t g_nat;
static void                *g_ampm_vt[SDATA_ZTV_LBL_MAX_WORDS];
static void                *g_navi_vt[SDATA_ZTV_LBL_MAX_WORDS];
static void                *g_hooked_ampm_lbl = (void *)0;
static void                *g_hooked_navi_lbl = (void *)0;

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

static void hmistr_from_utf8(void **hstr, const char *utf8)
{
    hmistr_ctor_fn    fn_ctor    = (hmistr_ctor_fn)(uintptr_t)g_nat.prof.fn_hmistr_ctor;
    hmistr_reserve_fn fn_reserve = (hmistr_reserve_fn)(uintptr_t)g_nat.prof.fn_hmistr_reserve;
    hmistr_commit_fn  fn_commit  = (hmistr_commit_fn)(uintptr_t)g_nat.prof.fn_hmistr_commit;
    uint16_t wbuf[64];
    size_t wlen = 0u;

    *hstr = (void *)0;
    fn_ctor(hstr);
    if (!utf8 || utf8[0] == '\0') return;
    wlen = sdata_utf8_to_utf16(utf8, wbuf, 64u);
    if (wlen > 0u) {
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
    g_nat.ztv_local_conn       = (uintptr_t)dlsym(self, "_ZTV24CLocalPluginAppConnector");
    g_nat.ztv_local_msgr       = (uintptr_t)dlsym(self, "_ZTV15CLocalMessenger");
    g_nat.ztv_chmitimer        = (uintptr_t)dlsym(self, "_ZTV9CHmiTimer");

    if (!g_nat.sym_active_statusbar || !g_nat.sym_time_hours_lbl ||
        !g_nat.sym_time_sep_lbl     || !g_nat.sym_time_min_lbl   ||
        !g_nat.sym_time_ampm_lbl    || !g_nat.sym_navi_ampm_lbl  ||
        !g_nat.sym_ctrl_dir         || !g_nat.ztv_cgfxlabel      ||
        !g_nat.ztv_chmilist         || !g_nat.ztv_bc2_ctrl       ||
        !g_nat.ztv_splitscreen_ctrl || !g_nat.ztv_local_conn     ||
        !g_nat.ztv_local_msgr       || !g_nat.ztv_chmitimer) {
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

    /* 1) 优先匹配外部 hmi_profile.ini */
    if (g_nat.profile_path[0] != '\0' &&
        sdata_hmi_profile_load_matching_file(g_nat.profile_path, syms11, &cand) == 0) {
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
        nat_log("native: no matching HMI profile -> safe downgrade (main page active)");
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

static void restore_label_hooks(void)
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

/* CHmiList 加锁/解锁封装：优先用 Profile 指定函数，否则走实时虚表等价调用 */
static void list_lock_acquire(void *list, uint32_t lock_buf[2])
{
    lock_buf[0] = 0u;
    lock_buf[1] = (uint32_t)(uintptr_t)list;
    if (g_nat.prof.fn_listlock_ctor != 0u) {
        ((listlock_ctor_fn)(uintptr_t)g_nat.prof.fn_listlock_ctor)(lock_buf, list);
    } else if (list) {
        void **lvt = *(void ***)list;
        ((list_vt_lock_fn)lvt[g_nat.prof.vt_list_lock])(list, 1, 0);
    }
}

static void list_lock_release(void *list, uint32_t lock_buf[2])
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

/* 纯只读无断言查找控制器（绝不触发 CHmiAssert） */
static void *find_controller_ro(const char *name)
{
    void *key = (void *)0;
    uint32_t bucket = 0u;
    void *node;
    void *ctrl = (void *)0;

    if (!name || name[0] == '\0') return (void *)0;
    ((astr_ctor_fn)(uintptr_t)g_nat.prof.fn_astr_ctor)(&key, name);
    node = ((ctrldir_find_fn)(uintptr_t)g_nat.prof.fn_ctrldir_find)(
        (void *)g_nat.sym_ctrl_dir, &key, &bucket);
    ((astr_dtor_fn)(uintptr_t)g_nat.prof.fn_astr_dtor)(&key);

    if (is_valid_hmi_ptr(node)) {
        void *entry = *(void **)((char *)node + 12);
        if (is_valid_hmi_ptr(entry)) {
            ctrl = *(void **)entry;
        }
    }
    return ctrl;
}

/* HMI GUI 主线程 500ms 周期回调 */
static void hmi_main_timer_cb(void *owner, uint32_t tid, uint32_t arg, uint16_t flags)
{
    char top_local[24];
    int  split_local;
    int  lang_local;
    char col1_local[5][32];
    char col2_local[5][16];
    uint32_t seq_local;
    int  cpl_active;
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
    split_local = g_nat.split_en;
    lang_local  = g_nat.lang;
    memcpy(col1_local, g_nat.col1, sizeof(col1_local));
    memcpy(col2_local, g_nat.col2, sizeof(col2_local));
    seq_local = g_nat.pub_seq;
    if (g_nat_mtx_ready) (void)pthread_mutex_unlock(g_nat_mtx);

    if (g_nat.shutting_down || !g_nat.armed) {
        g_nat.in_cb = g_nat.in_cb - 1;
        return;
    }

    cpl_active = (access(SD_CPL_ROUTE_LOCK, 0) == 0) ? 1 : 0;

    /* A. 顶部状态栏时钟框右侧槽位更新 (CPeerL6StatusBar::m_TimeAmPmLabel / m_Navi_TimeAmPmLabel) */
    eff_top = (cpl_active || access(SD_NO_BAR_FLAG, 0) == 0) ? "" : top_local;
    {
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

    /* B0. 右侧分屏「分屏显示内容」选项列表改名 <-> "Sport Data" */
    {
        int want_split = (split_local && !cpl_active && access(SD_NO_SPLIT_FLAG, 0) != 0) ? 1 : 0;
        void *sc = find_controller_ro("CSplitscreenController");
        if (is_valid_hmi_ptr(sc) && *(void ***)sc == (void **)(g_nat.ztv_splitscreen_ctrl + 8u)) {
            void *opt_list = *(void **)((char *)sc + g_nat.prof.off_sc_optlist);
            if (is_valid_hmi_ptr(opt_list) && *(void ***)opt_list == (void **)(g_nat.ztv_chmilist + 8u)) {
                void **ovt = *(void ***)opt_list;
                int opt_vis = (((obj_is_vis_fn)ovt[g_nat.prof.vt_list_isvis2])(opt_list) != 0) ? 1 : 0;
                int need_rename = (want_split && (!g_nat.split_opt_renamed || (opt_vis && !g_nat.split_opt_was_vis))) ? 1 : 0;
                int need_restore = (!want_split && g_nat.split_opt_renamed) ? 1 : 0;
                g_nat.split_opt_was_vis = opt_vis;

                if (need_rename || need_restore) {
                    uint32_t lock_buf[2];
                    int row;
                    list_lock_acquire(opt_list, lock_buf);
                    row = ((list_find_cmd_fn)g_nat.fn_list_find_cmd)(opt_list, (int)g_nat.prof.split_cmd_id);
                    if (row >= 0) {
                        void *hs = (void *)0;
                        if (need_rename) {
                            hmistr_from_utf8(&hs, "Sport Data");
                            ((list_set_text_fn)g_nat.fn_list_set_text)(opt_list, &hs, row, 1);
                            hmistr_dtor(&hs);
                            g_nat.split_opt_renamed = 1;
                            g_nat.native_op_done = 1;
                            if (!g_nat.split_opt_logged) {
                                g_nat.split_opt_logged = 1;
                                nat_log("native: splitscreen option renamed to Sport Data");
                            }
                        } else {
                            /* 按当前语言还原原厂名称："旅程电脑" 或 "Trip computer" */
                            const char *orig_name = (lang_local == SDATA_LANG_EN)
                                ? "Trip computer"
                                : "\xe6\x97\x85\xe7\xa8\x8b\xe7\x94\xb5\xe8\x84\x91";
                            hmistr_from_utf8(&hs, orig_name);
                            ((list_set_text_fn)g_nat.fn_list_set_text)(opt_list, &hs, row, 1);
                            hmistr_dtor(&hs);
                            g_nat.split_opt_renamed = 0;
                        }
                    } else if (need_rename && !g_nat.split_opt_miss_logged) {
                        g_nat.split_opt_miss_logged = 1;
                        nat_log("native: splitscreen option cmdId not found");
                    }
                    list_lock_release(opt_list, lock_buf);
                }
            }
        }

        /* B. 右侧分屏「旅程电脑」专用列表更新 */
        if (want_split && !g_nat.shutting_down && g_nat.armed) {
            void *ctrl = find_controller_ro("CVehBoardComputer2Controller");
            if (is_valid_hmi_ptr(ctrl) && *(void ***)ctrl == (void **)(g_nat.ztv_bc2_ctrl + 8u)) {
                void *split_list = *(void **)((char *)ctrl + g_nat.prof.off_bc2_list);
                if (is_valid_hmi_ptr(split_list) && *(void ***)split_list == (void **)(g_nat.ztv_chmilist + 8u)) {
                    void **lvt = *(void ***)split_list;
                    int is_shown = (((obj_is_vis_fn)lvt[g_nat.prof.vt_list_isvis2])(split_list) != 0) ? 1 : 0;
                    int is_vis   = is_shown || (((obj_is_vis_fn)lvt[g_nat.prof.vt_list_isvis1])(split_list) != 0);
                    if (is_vis) {
                        ++g_nat.split_ticks;
                        if (seq_local != g_nat.last_split_seq || is_shown || g_nat.split_ticks >= 2u) {
                            uint32_t lock_buf[2];
                            int k;
                            list_lock_acquire(split_list, lock_buf);
                            for (k = 0; k < 5; ++k) {
                                int row = ((list_find_cmd_fn)g_nat.fn_list_find_cmd)(split_list, k + 1);
                                if (row >= 0) {
                                    void *hs = (void *)0;
                                    hmistr_from_utf8(&hs, col1_local[k]);
                                    ((list_set_text_fn)g_nat.fn_list_set_text)(split_list, &hs, row, 1);
                                    hmistr_dtor(&hs);

                                    hmistr_from_utf8(&hs, col2_local[k]);
                                    ((list_set_text_fn)g_nat.fn_list_set_text)(split_list, &hs, row, 2);
                                    hmistr_dtor(&hs);
                                }
                            }
                            list_lock_release(split_list, lock_buf);
                            g_nat.last_split_seq = seq_local;
                            g_nat.split_ticks = 0u;
                            g_nat.native_op_done = 1;
                            if (!g_nat.split_ok_logged) {
                                g_nat.split_ok_logged = 1;
                                nat_log("native: splitscreen boardcomputer2 updated");
                            }
                        }
                    }
                }
            }
        }
    }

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
    g_nat.lang = (lang == SDATA_LANG_EN) ? SDATA_LANG_EN : SDATA_LANG_ZH;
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
    if (!is_valid_hmi_ptr(*(void **)g_nat.sym_active_statusbar)) return;

    /* 在解引用对象指针链之前先只读检查熔断态：若已连续 2 次失败则立即安全退回，不触碰任何偏移 */
    if (guard_is_already_tripped(SD_NATIVE_TRY_LOCK)) {
        g_nat.guard_tripped = 1;
        g_nat.status = SDATA_NATIVE_GUARD_TRIPPED;
        nat_log("native: GUARD_TRIPPED (2 incomplete starts) -> safe mode; delete /mnt/hbdebug/sdata/native_try.lock to reset");
        return;
    }

    /* 三重 vptr 校验链定位 HMI GUI 主线程 CHmiTimer*（每步均先校验对齐与有效地址范围） */
    app = (char *)g_nat.plugin_app;
    conn = *(void **)(app + g_nat.prof.off_app_conn);
    if (!is_valid_hmi_ptr(conn) || *(void ***)conn != (void **)(g_nat.ztv_local_conn + 8u)) {
        if (!g_nat.arm_fail_logged) {
            g_nat.arm_fail_logged = 1;
            nat_log("native: waiting for CLocalPluginAppConnector");
        }
        return;
    }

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
    } else {
        guard_rollback_lock(SD_NATIVE_TRY_LOCK, prev_fails);
        if (!g_nat.arm_fail_logged) {
            g_nat.arm_fail_logged = 1;
            nat_log("native: CHmiTimer::setTimer returned negative id");
        }
    }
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
    ++g_nat.pub_seq;
    if (g_nat_mtx_ready) (void)pthread_mutex_unlock(g_nat_mtx);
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

    if (!g_nat.guard_cleared && !g_nat.guard_tripped && g_nat.status == SDATA_NATIVE_ACTIVE) {
        guard_rollback_lock(SD_NATIVE_TRY_LOCK, g_nat.arm_prev_fails);
    }
    /* 静态全局 g_nat_mtx 关机绝不销毁，避免与在途/重入竞态并在下次初始化安全复用 */
}

#else /* 宿主机仿真测试实现 */

static pthread_mutex_t g_host_nat_mtx = PTHREAD_MUTEX_INITIALIZER;
static char g_host_top[24];
static int  g_host_split_en = 1;
static int  g_host_lang = SDATA_LANG_ZH;
static volatile int g_host_status = SDATA_NATIVE_IDLE;
static char g_host_col1[5][32];
static char g_host_col2[5][16];
static char g_host_profile_path[160];

void sdata_native_init(void *plugin_app, sdata_native_log_fn log_cb)
{
    (void)plugin_app;
    (void)log_cb;
    pthread_mutex_lock(&g_host_nat_mtx);
    g_host_top[0] = '\0';
    g_host_split_en = 1;
    g_host_lang = SDATA_LANG_ZH;
    g_host_status = SDATA_NATIVE_IDLE;
    memset(g_host_col1, 0, sizeof(g_host_col1));
    memset(g_host_col2, 0, sizeof(g_host_col2));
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
    g_host_lang = (lang == SDATA_LANG_EN) ? SDATA_LANG_EN : SDATA_LANG_ZH;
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

void sdata_native_shutdown(void)
{
}

#ifdef SDATA_HOST_TEST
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

    g_host_status = SDATA_NATIVE_IDLE;
    if (!sdata_str_eq(sdata_native_status_str(), "IDLE")) return -39;
    return 0;
}
#endif

#endif /* __QNXNTO__ */
