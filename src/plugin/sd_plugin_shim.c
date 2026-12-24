/*
 * BMW E92 CIC (B0909-500-0920E Build 84) 原生 HmiMain 超薄加载层 (SDPlugin.so, v7)。
 *
 * 部署位置: /mnt/EFS_RO/Hmi/data/ro/Plugins/SDP/SDPlugin.so (目标体积 <= 24 KB)
 * 运行机制:
 *   - 导出 20 字节 pluginAppInfo，由 HmiMain 启动时原生加载
 *   - 纯 C 实现 Itanium C++ ABI 绑定实车 libAppFramework.A.so / libCoreFramework.A.so
 *   - v7 彻底移除车速 (vehicle.speed)，仅保留原厂续航 (vehicle.tankrange)
 *   - 注册顶栏二级单选菜单跳转 (574 -> triggerEvent 507 -> page 70)、
 *     6 项单选按钮动作 (575..580)、右侧分屏开关动作 (573)、语言切换 (572) 与后台采集 (581)
 *   - 独立 g_log_mtx / g_ui_mtx（HMI 主线程与后台线程双向互斥且支持同线程安全重入）
 *   - loader_thread 采用可 join 生命周期（取消 detach + 短步长睡眠响应 g_quit），
 *     sd_destroy() 等待 loader_thread 彻底退出后再销毁 g_core 与 PluginApp，杜绝 UAF
 *   - 与 wdijahah/bmw-cic-mmi CarPlay (Plugins/CPL) 完全独立、零冲突共存
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "sdata/math_u32.h"
#include "sdata/sd_core_abi.h"

#if defined(__QNXNTO__) || defined(SDATA_SHIM_HOST_TEST)

/* libCoreFramework.A.so & libAppFramework.A.so 实证 C++ 导出 */
typedef struct { void *data; } bmw_bstr_c_t;
typedef struct { void *data; } bmw_bstr_w_t;
typedef struct {
    void *object;
    int (*stub)(void *obj, const void *parcel);
} bmw_delegate_t;

#ifdef __QNXNTO__
/* 实车 libc.so.2 / libAppFramework.A.so / libCoreFramework.A.so 已实证白名单符号 */
typedef uint32_t sd_tid_t;
extern void  *dlopen(const char *path, int mode);
extern void  *dlsym(void *handle, const char *sym);
extern int    access(const char *path, int amode);
extern void  *fopen(const char *path, const char *mode);
extern size_t fwrite(const void *ptr, size_t size, size_t nmemb, void *stream);
extern int    fclose(void *stream);
extern int    pthread_mutex_init(void *mutex, const void *attr);
extern int    pthread_mutex_lock(void *mutex);
extern int    pthread_mutex_unlock(void *mutex);
extern int    pthread_create(uint32_t *thread, const void *attr, void *(*start)(void *), void *arg);
extern int    pthread_join(uint32_t thread, void **value_ptr);
extern uint32_t pthread_self(void);
extern unsigned int sleep(unsigned int seconds);

extern void _ZN3bmw11BasicStringIcEC1EPKc(bmw_bstr_c_t *self, const char *s);
extern void _ZN3bmw11BasicStringIcED1Ev(bmw_bstr_c_t *self);
/* 反汇编 libAppFramework.A.so @ 0x7e04 实证: r4=this, r5=dispatcher, r6=&name, r7=&deps, sp[0]=&params */
extern void _ZN3bmw9PluginAppC1ERNS_11IDispatcherENS_11BasicStringIcEERKNS_6BundleES7_(
    void *self, void *dispatcher, const bmw_bstr_c_t *name, const void *deps, const void *params);
extern void _ZN3bmw9PluginApp10addHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE(
    void *self, uint32_t id, const bmw_delegate_t *cb);
extern void _ZN3bmw9PluginApp10addHandlerEjjRKNS_8DelegateIbRKNS_6ParcelEvvvEE(
    void *self, uint32_t id, uint32_t sub_id, const bmw_delegate_t *cb);
extern void _ZN3bmw9PluginApp11updateModelEjPKc(
    void *self, uint32_t model_id, const char *text);
extern void _ZN3bmw9PluginApp12triggerEventEj(
    void *self, uint32_t event_id);

#define SD_SHIM_LOG_PATH "/mnt/hbdebug/sdata/shim.log"
#define SD_SHIM_DATA_DIR SD_DATA_DIR
#define SD_SHIM_CORE_LIB SD_CORE_LIB_PATH
#define SD_SHIM_WAIT_MS  10000u
#define SD_SHIM_POLL_MS  1000u
#define SD_SHIM_RETRIES  120
#else
/* 宿主机并发与边界回归测试桩映射（仅用于 tests/test_sd_plugin_host.c） */
#include <pthread.h>
typedef pthread_t sd_tid_t;
extern void  *shim_mock_dlopen(const char *path, int mode);
extern void  *shim_mock_dlsym(void *handle, const char *sym);
extern int    shim_mock_access(const char *path, int amode);
extern void  *shim_mock_fopen(const char *path, const char *mode);
extern size_t shim_mock_fwrite(const void *ptr, size_t size, size_t nmemb, void *stream);
extern int    shim_mock_fclose(void *stream);
extern unsigned int shim_mock_sleep(unsigned int seconds);
extern void   shim_mock_bstr_c_ctor(bmw_bstr_c_t *self, const char *s);
extern void   shim_mock_bstr_c_dtor(bmw_bstr_c_t *self);
extern void   shim_mock_app_ctor(void *self, void *dispatcher, const bmw_bstr_c_t *name, const void *deps, const void *params);
extern void   shim_mock_add_handler(void *self, uint32_t id, const bmw_delegate_t *cb);
extern void   shim_mock_add_sub_handler(void *self, uint32_t id, uint32_t sub_id, const bmw_delegate_t *cb);
extern void   shim_mock_update_model(void *self, uint32_t model_id, const char *text);
extern void   shim_mock_trigger_event(void *self, uint32_t event_id);
extern const char *shim_mock_log_path(void);
extern const char *shim_mock_data_dir(void);
extern const char *shim_mock_core_lib_path(void);
extern uint32_t    shim_mock_wait_ms(void);
extern uint32_t    shim_mock_poll_ms(void);
extern int         shim_mock_retries(void);

#define dlopen(p, m)   shim_mock_dlopen((p), (m))
#define dlsym(h, s)    shim_mock_dlsym((h), (s))
#define access(p, m)   shim_mock_access((p), (m))
#define fopen(p, m)    shim_mock_fopen((p), (m))
#define fwrite(a,b,c,d) shim_mock_fwrite((a),(b),(c),(d))
#define fclose(f)      shim_mock_fclose((f))
#define sleep(s)       shim_mock_sleep((s))
#define _ZN3bmw11BasicStringIcEC1EPKc shim_mock_bstr_c_ctor
#define _ZN3bmw11BasicStringIcED1Ev   shim_mock_bstr_c_dtor
#define _ZN3bmw9PluginAppC1ERNS_11IDispatcherENS_11BasicStringIcEERKNS_6BundleES7_ shim_mock_app_ctor
#define _ZN3bmw9PluginApp10addHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE  shim_mock_add_handler
#define _ZN3bmw9PluginApp10addHandlerEjjRKNS_8DelegateIbRKNS_6ParcelEvvvEE shim_mock_add_sub_handler
#define _ZN3bmw9PluginApp11updateModelEjPKc shim_mock_update_model
#define _ZN3bmw9PluginApp12triggerEventEj   shim_mock_trigger_event
#define SD_SHIM_LOG_PATH shim_mock_log_path()
#define SD_SHIM_DATA_DIR shim_mock_data_dir()
#define SD_SHIM_CORE_LIB shim_mock_core_lib_path()
#define SD_SHIM_WAIT_MS  shim_mock_wait_ms()
#define SD_SHIM_POLL_MS  shim_mock_poll_ms()
#define SD_SHIM_RETRIES  shim_mock_retries()
#endif

typedef void *(*fn_new_t)(uint32_t sz);
typedef void  (*fn_wctor_t)(bmw_bstr_w_t *self, const uint16_t *text);
typedef void  (*fn_wctor_empty_t)(bmw_bstr_w_t *self);
typedef void  (*fn_wdtor_t)(bmw_bstr_w_t *self);
typedef const uint16_t *(*fn_wcstr_t)(const bmw_bstr_w_t *self);
typedef void  (*fn_wupdate_t)(void *app, uint32_t model_id, const bmw_bstr_w_t *text);
typedef const char *(*fn_ccstr_t)(const bmw_bstr_c_t *self);
typedef void  (*fn_add_data_upd_t)(void *app, uint32_t id, const bmw_delegate_t *cb);
typedef void  (*fn_act_data_upd_t)(void *app, uint32_t id, int enable);
typedef void  (*fn_req_data_val_t)(void *app, uint32_t id);
typedef int   (*fn_parcel_u8_t)(const void *parcel, uint8_t *out);
typedef int   (*fn_parcel_u32_t)(const void *parcel, uint32_t *out);
typedef int   (*fn_parcel_i32_t)(const void *parcel, int32_t *out);
typedef int   (*fn_parcel_u16_t)(const void *parcel, uint16_t *out);
typedef int   (*fn_parcel_wstr_t)(const void *parcel, bmw_bstr_w_t *out);
typedef void  (*fn_parcel_setpos_t)(void *parcel, uint32_t pos);
typedef uint32_t (*fn_parcel_size_t)(const void *parcel);
typedef uint32_t (*fn_parcel_avail_t)(const void *parcel);
typedef int   (*fn_usleep_t)(uint32_t usec);
typedef void  (*fn_vt_void_t)(void *obj);
typedef int   (*fn_vt_int_t)(void *obj);
typedef void  (*fn_vt_err_t)(void *obj, uint32_t code, const bmw_bstr_c_t *msg);

/* 静态状态（保持极简无全局构造器） */
static void *volatile               g_app = (void *)0;
static const sd_core_ops_t *volatile g_core = (const sd_core_ops_t *)0;
static sd_host_ops_t                g_host_ops;

/* 独立日志锁与 UI 锁（静态持久化，不重复覆盖初始化，彻底避免重入死锁） */
#ifdef __QNXNTO__
static uint32_t                     g_ui_mtx[16];
static uint32_t                     g_log_mtx[16];
static volatile uint32_t            g_ui_lock_owner = 0u;
static volatile int                 g_ui_lock_depth = 0;
#else
static pthread_mutex_t              g_ui_mtx;
static pthread_mutex_t              g_log_mtx;
static volatile int                 g_ui_lock_owned = 0;
static pthread_t                    g_ui_lock_owner;
static volatile int                 g_ui_lock_depth = 0;
#endif
static int                          g_ui_mtx_ready = 0;
static int                          g_log_mtx_ready = 0;

/* loader 线程可 join 生命周期状态 */
static sd_tid_t                     g_loader_tid;
static volatile int                 g_loader_started = 0;
static volatile int                 g_quit = 0;
static volatile int                 g_ui_activated = 0;
/* UI readiness can also come from a range update. Only state events establish visibility. */
static uint32_t                     g_visible_page;
static int                          g_bad_focus_logged;
static const char *volatile         g_load_err_msg = (const char *)0;

/* 原厂 raDataRequestModel (仅保留 vehicle.tankrange) 缓存 */
static volatile int                 g_data_sub_armed = 0;
static volatile int                 g_has_rhmi_range = 0;
static volatile int32_t             g_rhmi_range = 0;
static int                          g_range_logged = 0;

/* 实证 _ZTVN3bmw9PluginAppE 布局: vt[-2..-1] + slot 0..22 = 25 词，紧接 vt[23] = -4 (0xfffffffc) */
static void                       **g_orig_vt = (void **)0;
static void                        *g_vt_buf[25];
static volatile int                 g_vt_hooked = 0;

/* 早期黑匣子内存缓冲（在 /mnt/hbdebug/sdata 挂载前绝不丢失日志，受 g_log_mtx 保护） */
static char                         g_early_log[1024];
static size_t                       g_early_len = 0u;
static int                          g_early_flushed = 0;

/* 动态解析的 HmiMain UTF-16、BasicString、Parcel 与 usleep 函数 */
static fn_wctor_t                   g_wctor = (fn_wctor_t)0;
static fn_wctor_empty_t             g_wctor_empty = (fn_wctor_empty_t)0;
static fn_wdtor_t                   g_wdtor = (fn_wdtor_t)0;
static fn_wcstr_t                   g_wcstr = (fn_wcstr_t)0;
static fn_wupdate_t                 g_wupdate = (fn_wupdate_t)0;
static fn_ccstr_t                   g_ccstr = (fn_ccstr_t)0;
static fn_add_data_upd_t            g_add_data_upd = (fn_add_data_upd_t)0;
static fn_act_data_upd_t            g_act_data_upd = (fn_act_data_upd_t)0;
static fn_req_data_val_t            g_req_data_val = (fn_req_data_val_t)0;
static fn_parcel_u8_t               g_parcel_u8;
static fn_parcel_u32_t              g_parcel_u32 = (fn_parcel_u32_t)0;
static fn_parcel_i32_t              g_parcel_i32 = (fn_parcel_i32_t)0;
static fn_parcel_u16_t              g_parcel_u16 = (fn_parcel_u16_t)0;
static fn_parcel_wstr_t             g_parcel_wstr = (fn_parcel_wstr_t)0;
static fn_parcel_setpos_t           g_parcel_setpos = (fn_parcel_setpos_t)0;
static fn_parcel_size_t             g_parcel_size = (fn_parcel_size_t)0;
static fn_parcel_avail_t            g_parcel_avail = (fn_parcel_avail_t)0;
static fn_usleep_t                  g_usleep = (fn_usleep_t)0;
static int                          g_wide_ok = 0;

static void log_lock(int *locked)
{
    *locked = 0;
    if (g_log_mtx_ready) {
#ifdef __QNXNTO__
        (void)pthread_mutex_lock(g_log_mtx);
#else
        (void)pthread_mutex_lock(&g_log_mtx);
#endif
        *locked = 1;
    }
}

static void log_unlock(int locked)
{
    if (locked) {
#ifdef __QNXNTO__
        (void)pthread_mutex_unlock(g_log_mtx);
#else
        (void)pthread_mutex_unlock(&g_log_mtx);
#endif
    }
}

/*
 * UI 锁：所有线程（含 HMI GUI 主线程与后台 worker/loader 线程）一律参与互斥，
 * 移除了旧版 pthread_self() != g_hmi_tid 跳过逻辑；同时支持同线程安全重入，
 * 防止 triggerEvent / requestDataValue 同步触发回调时自锁。
 */
static void ui_lock(int *locked)
{
    *locked = 0;
    if (!g_ui_mtx_ready) return;
#ifdef __QNXNTO__
    {
        uint32_t me = pthread_self();
        if (me != 0u && g_ui_lock_owner == me) {
            g_ui_lock_depth = g_ui_lock_depth + 1;
            return;
        }
        (void)pthread_mutex_lock(g_ui_mtx);
        g_ui_lock_owner = me;
        g_ui_lock_depth = 1;
        *locked = 1;
    }
#else
    {
        pthread_t me = pthread_self();
        if (g_ui_lock_owned && pthread_equal(g_ui_lock_owner, me)) {
            g_ui_lock_depth = g_ui_lock_depth + 1;
            return;
        }
        (void)pthread_mutex_lock(&g_ui_mtx);
        g_ui_lock_owner = me;
        g_ui_lock_owned = 1;
        g_ui_lock_depth = 1;
        *locked = 1;
    }
#endif
}

static void ui_unlock(int locked)
{
    if (!g_ui_mtx_ready) return;
#ifdef __QNXNTO__
    if (locked) {
        g_ui_lock_depth = 0;
        g_ui_lock_owner = 0u;
        (void)pthread_mutex_unlock(g_ui_mtx);
    } else if (g_ui_lock_depth > 0) {
        g_ui_lock_depth = g_ui_lock_depth - 1;
    }
#else
    if (locked) {
        g_ui_lock_depth = 0;
        g_ui_lock_owned = 0;
        (void)pthread_mutex_unlock(&g_ui_mtx);
    } else if (g_ui_lock_depth > 0) {
        g_ui_lock_depth = g_ui_lock_depth - 1;
    }
#endif
}

static void shim_flush_early_locked(void)
{
    void *fp;
    if (g_early_flushed || g_early_len == 0u) return;
    if (access(SD_SHIM_DATA_DIR, 0) != 0) return;
    fp = fopen(SD_SHIM_LOG_PATH, "ab");
    if (!fp) return;
    (void)fwrite(g_early_log, 1u, g_early_len, fp);
    (void)fclose(fp);
    g_early_flushed = 1;
}

static void shim_trace(const char *msg)
{
    size_t len;
    int locked = 0;
    if (!msg) return;
    len = sdata_str_len(msg);
    if (len == 0u) return;

    log_lock(&locked);

    if (!g_early_flushed) {
        if (g_early_len + len + 1u < sizeof(g_early_log)) {
            memcpy(g_early_log + g_early_len, msg, len);
            g_early_len += len;
            g_early_log[g_early_len++] = '\n';
        }
        shim_flush_early_locked();
    } else {
        void *fp = fopen(SD_SHIM_LOG_PATH, "ab");
        if (fp) {
            (void)fwrite(msg, 1u, len, fp);
            (void)fwrite("\n", 1u, 1u, fp);
            (void)fclose(fp);
        }
    }

    log_unlock(locked);
}

static void shim_update_text_utf8(void *user, uint32_t model_id, const char *utf8)
{
    int locked = 0;
    int need_wide = 0;
    const unsigned char *p;
    void *app = user ? user : g_app;
    if (!app || !utf8 || g_quit || !g_ui_activated) return;

    for (p = (const unsigned char *)utf8; *p; ++p) {
        if (*p >= 0x80u) {
            need_wide = 1;
            break;
        }
    }

    ui_lock(&locked);
    if (!g_quit && g_app && g_ui_activated) {
        void *cur_app = user ? user : g_app;
        if (need_wide && g_wide_ok) {
            uint16_t wbuf[128];
            bmw_bstr_w_t ws;
            (void)sdata_utf8_to_utf16(utf8, wbuf, 128u);
            ws.data = (void *)0;
            g_wctor(&ws, wbuf);
            g_wupdate(cur_app, model_id, &ws);
            g_wdtor(&ws);
        } else {
            _ZN3bmw9PluginApp11updateModelEjPKc(cur_app, model_id, utf8);
        }
    }
    ui_unlock(locked);
}

static void shim_trigger_event(void *user, uint32_t event_id)
{
    int locked = 0;
    void *app = user ? user : g_app;
    if (!app || g_quit || !g_ui_activated) return;
    ui_lock(&locked);
    if (!g_quit && g_app && g_ui_activated) {
        void *cur_app = user ? user : g_app;
        _ZN3bmw9PluginApp12triggerEventEj(cur_app, event_id);
    }
    ui_unlock(locked);
}

static void shim_log_line(void *user, const char *line)
{
    (void)user;
    if (line) shim_trace(line);
}

static void arm_rhmi_data_updates(void *app)
{
    int locked = 0;
    void *target;
    if (g_quit || g_data_sub_armed) return;
    ui_lock(&locked);
    target = app ? app : g_app;
    if (!g_quit && target && !g_data_sub_armed) {
        g_data_sub_armed = 1;
        if (g_act_data_upd) {
            g_act_data_upd(target, SD_DATA_TANKRANGE, 1);
        }
        if (g_req_data_val) {
            g_req_data_val(target, SD_DATA_TANKRANGE);
        }
    }
    ui_unlock(locked);
}

static void push_load_error_if_needed(void)
{
    const char *err = g_load_err_msg;
    if (err && !g_core && !g_quit && g_ui_activated && g_app) {
        shim_update_text_utf8(g_app, SD_MODEL_LINE_FUEL, err);
    }
}

/* ---------------- bmw::Parcel 安全读取（防游标错位） ---------------- */

static void parcel_reset_pos(const void *parcel, uint32_t pos)
{
    if (g_parcel_setpos) {
        g_parcel_setpos((void *)parcel, pos);
    }
}

/* 返回: 1=读出合法值, -1=底层 read 返回真(已推游标)但值越界/非数字, 0=read 返回假 */
static int parcel_try_u32(const void *parcel, int32_t *out)
{
    uint32_t u = 0u;
    if (!g_parcel_u32) return 0;
    if (!g_parcel_u32(parcel, &u)) return 0;
    if (u <= 10000u) {
        *out = (int32_t)u;
        return 1;
    }
    return -1;
}

static int parcel_try_i32(const void *parcel, int32_t *out)
{
    int32_t iv = 0;
    if (!g_parcel_i32) return 0;
    if (!g_parcel_i32(parcel, &iv)) return 0;
    if (iv >= 0 && iv <= 10000) {
        *out = iv;
        return 1;
    }
    return -1;
}

static int parcel_try_u16(const void *parcel, int32_t *out)
{
    uint16_t u16 = 0u;
    if (!g_parcel_u16) return 0;
    if (!g_parcel_u16(parcel, &u16)) return 0;
    if (u16 <= 10000u) {
        *out = (int32_t)u16;
        return 1;
    }
    return -1;
}

static int parcel_try_wstr(const void *parcel, int32_t *out)
{
    bmw_bstr_w_t ws;
    if (!g_parcel_wstr || !g_wctor_empty || !g_wcstr || !g_wdtor) return 0;
    ws.data = (void *)0;
    g_wctor_empty(&ws);
    if (!g_parcel_wstr(parcel, &ws)) {
        g_wdtor(&ws);
        return 0;
    }
    {
        const uint16_t *p = g_wcstr(&ws);
        int32_t acc = 0;
        int got = 0;
        if (p) {
            while (*p == ' ' || *p == '\t') ++p;
            while (*p >= '0' && *p <= '9' && acc < 100000) {
                acc = acc * 10 + (int32_t)(*p - '0');
                got = 1;
                ++p;
            }
        }
        g_wdtor(&ws);
        if (got && acc <= 10000) {
            *out = acc;
            return 1;
        }
    }
    return -1;
}

/*
 * 安全读取 vehicle.tankrange：
 *   1) 通过 size()/dataAvail() 探测入口游标 init_pos 与剩余载荷字节数 avail，按长度精准选型；
 *   2) 每次跨类型回退前若 setDataPos 可用则恢复至 init_pos，绝不带着错位游标串联试探；
 *   3) 若固件缺失 setDataPos，一旦某个 read* 返回真(已消耗游标)但值越界则立即终止，杜绝错位误值。
 */
static int parcel_read_i32(const void *parcel, int32_t *out)
{
    uint32_t init_pos = 0u;
    uint32_t avail = 0u;
    int has_avail = 0;
    int can_reset = (g_parcel_setpos != (fn_parcel_setpos_t)0) ? 1 : 0;
    int rc;

    if (!parcel || !out) return 0;

    if (g_parcel_size && g_parcel_avail) {
        uint32_t sz = g_parcel_size(parcel);
        avail = g_parcel_avail(parcel);
        if (sz >= avail) {
            init_pos = sz - avail;
            has_avail = 1;
        }
    } else if (g_parcel_avail) {
        avail = g_parcel_avail(parcel);
        has_avail = 1;
    }

    /* 精确 2 字节载荷：直接按 uint16 读取，绝不尝试 4 字节读推坏游标 */
    if (has_avail && avail == 2u) {
        rc = parcel_try_u16(parcel, out);
        if (rc == 1) return 1;
        parcel_reset_pos(parcel, init_pos);
        return 0;
    }

    /* 精确 4 字节载荷：优先 uint32；若返回真但 >10000 则同位 int32 必越界或为负，无需再读 */
    if (has_avail && avail == 4u) {
        rc = parcel_try_u32(parcel, out);
        if (rc == 1) return 1;
        if (rc == 0) {
            parcel_reset_pos(parcel, init_pos);
            if (parcel_try_i32(parcel, out) == 1) return 1;
        }
        parcel_reset_pos(parcel, init_pos);
        return 0;
    }

    /* 超过 4 字节载荷（如带长度头的 UTF-16 宽字符串）：优先尝试 readWString */
    if (has_avail && avail > 4u) {
        rc = parcel_try_wstr(parcel, out);
        if (rc == 1) return 1;
        if (!can_reset && rc < 0) return 0;
        parcel_reset_pos(parcel, init_pos);
    }

    rc = parcel_try_u32(parcel, out);
    if (rc == 1) return 1;
    if (!can_reset && rc < 0) return 0;
    parcel_reset_pos(parcel, init_pos);

    /* 若 u32 未消耗流（如带类型头拒绝）则尝试 i32；若 u32 已读出 4B 但 >10000 则同位 i32 不可能落在 0..10000 */
    if (rc == 0) {
        rc = parcel_try_i32(parcel, out);
        if (rc == 1) return 1;
        if (!can_reset && rc < 0) return 0;
        parcel_reset_pos(parcel, init_pos);
    }

    rc = parcel_try_u16(parcel, out);
    if (rc == 1) return 1;
    if (!can_reset && rc < 0) return 0;
    parcel_reset_pos(parcel, init_pos);

    if (!(has_avail && avail > 4u)) {
        rc = parcel_try_wstr(parcel, out);
        if (rc == 1) return 1;
    }

    parcel_reset_pos(parcel, init_pos);
    return 0;
}

static void push_rhmi_val_to_core_ops(const sd_core_ops_t *core, uint32_t model_id, int32_t v)
{
    char buf[24];
    if (!core || !core->on_rhmi_data) return;
    buf[0] = '\0';
    sdata_append_i32(buf, sizeof(buf), v);
    core->on_rhmi_data(model_id, buf);
}

static void push_rhmi_cached_to_core_ops(const sd_core_ops_t *core)
{
    if (g_has_rhmi_range) {
        push_rhmi_val_to_core_ops(core, SD_DATA_TANKRANGE, g_rhmi_range);
    }
}

static int on_data_tankrange(void *obj, const void *parcel)
{
    int32_t v = 0;
    (void)obj;
    /* P1-1: 安全模式下收到原厂数据回调即视为 UI 已激活 */
    g_ui_activated = 1;
    arm_rhmi_data_updates(g_app);
    if (parcel_read_i32(parcel, &v) && v >= 0 && v <= 2000) {
        const sd_core_ops_t *core = g_core;
        g_rhmi_range = v;
        g_has_rhmi_range = 1;
        if (!g_range_logged) {
            char buf[48];
            g_range_logged = 1;
            buf[0] = '\0';
            sdata_str_append(buf, sizeof(buf), "RHMI range=");
            sdata_append_i32(buf, sizeof(buf), v);
            shim_trace(buf);
        }
        push_rhmi_val_to_core_ops(core, SD_DATA_TANKRANGE, v);
    }
    return 1;
}

/* ---------------- 按钮动作回调（10 项） ---------------- */
static void dispatch_action(uint32_t act_id)
{
    const sd_core_ops_t *core;
    /* P1-1: 按钮被触发说明页面已可见，确保 g_ui_activated 置 1 防止安全模式拦截翻页事件 */
    g_ui_activated = 1;
    arm_rhmi_data_updates(g_app);
    core = g_core;
    if (core && core->on_action) {
        core->on_action(act_id);
    } else {
        push_load_error_if_needed();
    }
}

static int on_act_toggle_bg(void *o, const void *p)     { (void)o; (void)p; dispatch_action(SD_ACT_TOGGLE_BG);     return 1; }
static int on_act_toggle_lang(void *o, const void *p)   { (void)o; (void)p; dispatch_action(SD_ACT_TOGGLE_LANG);   return 1; }
static int on_act_toggle_split(void *o, const void *p)  { (void)o; (void)p; dispatch_action(SD_ACT_TOGGLE_SPLIT);  return 1; }
static int on_act_open_top(void *o, const void *p)     { (void)o; (void)p; dispatch_action(SD_ACT_OPEN_TOP_MENU); return 1; }
static int on_act_top_off(void *o, const void *p)      { (void)o; (void)p; dispatch_action(SD_ACT_TOP_OPT_OFF);   return 1; }
static int on_act_top_wt(void *o, const void *p)       { (void)o; (void)p; dispatch_action(SD_ACT_TOP_OPT_WT);    return 1; }
static int on_act_top_oil(void *o, const void *p)      { (void)o; (void)p; dispatch_action(SD_ACT_TOP_OPT_OIL);   return 1; }
static int on_act_top_rpm(void *o, const void *p)      { (void)o; (void)p; dispatch_action(SD_ACT_TOP_OPT_RPM);   return 1; }
static int on_act_top_volt(void *o, const void *p)     { (void)o; (void)p; dispatch_action(SD_ACT_TOP_OPT_VOLT);  return 1; }
static int on_act_top_fuel(void *o, const void *p)     { (void)o; (void)p; dispatch_action(SD_ACT_TOP_OPT_FUEL);  return 1; }

/* ---------------- PluginApp 虚表黑匣子透传钩子 ---------------- */
static int vt_start(void *self)
{
    int rc = 0;
    char buf[48];
    if (g_orig_vt && g_orig_vt[2]) {
        rc = ((fn_vt_int_t)g_orig_vt[2])(self);
    }
    buf[0] = '\0';
    sdata_str_append(buf, sizeof(buf), "VT start rc=");
    sdata_append_i32(buf, sizeof(buf), rc);
    shim_trace(buf);
    return rc;
}

/* Serialize loader replay and actual page changes. The UI lock is reentrant
 * because on_page_focus can publish models back into this shim. */
static void publish_visibility(void)
{
    int locked;
    ui_lock(&locked);
    if (!g_quit && g_ui_activated) {
        if (g_core && g_core->on_page_focus) {
            g_core->on_page_focus(g_visible_page != 0u);
        } else {
            push_load_error_if_needed();
        }
    }
    ui_unlock(locked);
}

static int vt_activate(void *self)
{
    int rc = 0;
    char buf[48];
    if (g_orig_vt && g_orig_vt[4]) {
        rc = ((fn_vt_int_t)g_orig_vt[4])(self);
    }
    buf[0] = '\0';
    sdata_str_append(buf, sizeof(buf), "VT activate rc=");
    sdata_append_i32(buf, sizeof(buf), rc);
    shim_trace(buf);
    if (rc != 0) {
        g_ui_activated = 1;
        arm_rhmi_data_updates(self);
        publish_visibility();
    }
    return rc;
}

static void vt_init(void *self)
{
    shim_trace("VT init");
    if (g_orig_vt && g_orig_vt[6]) {
        ((fn_vt_void_t)g_orig_vt[6])(self);
    }
}

static void vt_on_error(void *self, uint32_t code, const bmw_bstr_c_t *msg)
{
    char buf[192];
    const char *s = "(null)";
    if (msg && g_ccstr) {
        const char *cs = g_ccstr(msg);
        if (cs) s = cs;
    }
    buf[0] = '\0';
    sdata_str_append(buf, sizeof(buf), "VT onError code=");
    sdata_append_u32(buf, sizeof(buf), code);
    sdata_str_append(buf, sizeof(buf), " msg=");
    sdata_str_append(buf, sizeof(buf), s);
    shim_trace(buf);
    if (g_orig_vt && g_orig_vt[19]) {
        ((fn_vt_err_t)g_orig_vt[19])(self, code, msg);
    }
}

static void vt_on_init(void *self)
{
    shim_trace("VT onInit");
    if (g_orig_vt && g_orig_vt[20]) {
        ((fn_vt_void_t)g_orig_vt[20])(self);
    }
}

/* ---------------- 页面焦点回调 ---------------- */
/* RHMI state event 1 carries one boolean. Reject unrecognized payloads so
 * a missing or malformed focus notification cannot start background reads. */
static int page_focus_value(const void *parcel)
{
    uint32_t size, left;
    uint8_t value = 0;
    int ok;
    if (!parcel || !g_parcel_u8 || (!g_parcel_avail && !g_parcel_size)) return -1;
    size = g_parcel_size ? g_parcel_size(parcel) : 0u;
    left = g_parcel_avail ? g_parcel_avail(parcel) : size;
    if (left != 1u || (g_parcel_size && size < left)) return -1;
    ok = g_parcel_u8(parcel, &value);
    if (g_parcel_size) parcel_reset_pos(parcel, size - left);
    return ok && value <= 1u ? (int)value : -1;
}

static int on_state_focus(uint32_t page, const void *parcel)
{
    int locked, focused = page_focus_value(parcel);
    g_ui_activated = 1;
    arm_rhmi_data_updates(g_app);
    ui_lock(&locked);
    if (focused == 1) {
        g_visible_page = page;
    } else if (g_visible_page == page) {
        g_visible_page = 0u;
    }
    if (focused < 0 && !g_bad_focus_logged) {
        g_bad_focus_logged = 1;
        shim_trace("Unknown RHMI state focus payload");
    }
    publish_visibility();
    ui_unlock(locked);
    return 1;
}

static int on_main_focus(void *obj, const void *parcel)
{
    (void)obj;
    return on_state_focus(SD_PAGE_MAIN, parcel);
}

static int on_top_focus(void *obj, const void *parcel)
{
    (void)obj;
    return on_state_focus(SD_PAGE_TOP_MENU, parcel);
}

static int on_component_focus(void *obj, const void *parcel)
{
    (void)obj; (void)parcel;
    /* Moving between controls never implies leaving the page. */
    g_ui_activated = 1;
    arm_rhmi_data_updates(g_app);
    push_load_error_if_needed();
    return 1;
}

static void add_action_handler(void *app, uint32_t id, int (*fn)(void *, const void *))
{
    bmw_delegate_t d;
    d.object = app;
    d.stub = fn;
    _ZN3bmw9PluginApp10addHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE(app, id, &d);
}

static void add_sub_handler(void *app, uint32_t id, uint32_t sub, int (*fn)(void *, const void *))
{
    bmw_delegate_t d;
    d.object = app;
    d.stub = fn;
    _ZN3bmw9PluginApp10addHandlerEjjRKNS_8DelegateIbRKNS_6ParcelEvvvEE(app, id, sub, &d);
}

static void add_data_handler(void *app, uint32_t id, int (*fn)(void *, const void *))
{
    bmw_delegate_t d;
    if (!g_add_data_upd) return;
    d.object = app;
    d.stub = fn;
    g_add_data_upd(app, id, &d);
}

static void resolve_dynamic_helpers(void *self)
{
    if (!self) return;

    g_wctor         = (fn_wctor_t)dlsym(self, "_ZN3bmw11BasicStringItEC1EPKt");
    g_wctor_empty   = (fn_wctor_empty_t)dlsym(self, "_ZN3bmw11BasicStringItEC1Ev");
    g_wdtor         = (fn_wdtor_t)dlsym(self, "_ZN3bmw11BasicStringItED1Ev");
    g_wcstr         = (fn_wcstr_t)dlsym(self, "_ZNK3bmw11BasicStringItE5c_strEv");
    g_wupdate       = (fn_wupdate_t)dlsym(self, "_ZN3bmw9PluginApp11updateModelEjRKNS_11BasicStringItEE");
    g_ccstr         = (fn_ccstr_t)dlsym(self, "_ZNK3bmw11BasicStringIcE5c_strEv");
    g_add_data_upd  = (fn_add_data_upd_t)dlsym(self, "_ZN3bmw9PluginApp20addDataUpdateHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE");
    g_act_data_upd  = (fn_act_data_upd_t)dlsym(self, "_ZN3bmw9PluginApp18activateDataUpdateEjb");
    g_req_data_val  = (fn_req_data_val_t)dlsym(self, "_ZN3bmw9PluginApp16requestDataValueEj");
    g_parcel_u8     = (fn_parcel_u8_t)dlsym(self, "_ZNK3bmw6Parcel9readUInt8ERh");
    if (!g_parcel_u8) g_parcel_u8 = (fn_parcel_u8_t)dlsym(self, "_ZNK3bmw6Parcel8readBoolERb");
    g_parcel_u32    = (fn_parcel_u32_t)dlsym(self, "_ZNK3bmw6Parcel10readUInt32ERj");
    g_parcel_i32    = (fn_parcel_i32_t)dlsym(self, "_ZNK3bmw6Parcel9readInt32ERi");
    g_parcel_u16    = (fn_parcel_u16_t)dlsym(self, "_ZNK3bmw6Parcel10readUInt16ERt");
    g_parcel_wstr   = (fn_parcel_wstr_t)dlsym(self, "_ZNK3bmw6Parcel11readWStringERNS_11BasicStringItEE");
    g_parcel_setpos = (fn_parcel_setpos_t)dlsym(self, "_ZN3bmw6Parcel10setDataPosEj");
    g_parcel_size   = (fn_parcel_size_t)dlsym(self, "_ZNK3bmw6Parcel4sizeEv");
    g_parcel_avail  = (fn_parcel_avail_t)dlsym(self, "_ZNK3bmw6Parcel9dataAvailEv");
    g_usleep        = (fn_usleep_t)dlsym(self, "usleep");
    g_wide_ok       = (g_wctor && g_wdtor && g_wupdate) ? 1 : 0;
}

/* 短步长可中断睡眠（纯减法零除法）：优先 50ms usleep 高频响应 g_quit，不可用时回退 1s sleep */
static void shim_sleep_interruptible(uint32_t total_ms, int stop_on_activate)
{
    uint32_t rem = total_ms;
    while (rem > 0u && !g_quit) {
        if (stop_on_activate && g_ui_activated) break;
        if (g_usleep) {
            uint32_t step = (rem > 50u) ? 50u : rem;
            (void)g_usleep(step * 1000u);
            rem -= step;
        } else {
            uint32_t step = (rem > 1000u) ? 1000u : rem;
            (void)sleep(1u);
            rem -= step;
        }
    }
}

static void *loader_thread(void *arg)
{
    int retry;
    int max_retries = SD_SHIM_RETRIES;
    (void)arg;

    /* 最多等待启动缓冲让 HmiMain 完成启动与 XML 集成；若已 activate 或退出则提前结束 */
    shim_sleep_interruptible(SD_SHIM_WAIT_MS, 1);

    /* P1-1: 安全模式 (g_vt_hooked == 0) 下启动等待结束后放开激活门控，防止永久不刷新 */
    if (!g_quit && !g_vt_hooked && !g_ui_activated) {
        g_ui_activated = 1;
        arm_rhmi_data_updates(g_app);
        shim_trace("loader safe-mode ui activated");
    }

    /* 等待硬盘核心引擎路径挂载就绪 */
    for (retry = 0; retry < max_retries && !g_quit; ++retry) {
        if (access(SD_SHIM_CORE_LIB, 0) == 0) {
            void *h;
            if (g_quit) return (void *)0;
            shim_trace("loader hdd ready");
            h = dlopen(SD_SHIM_CORE_LIB, 2 /* RTLD_NOW */);
            if (h && !g_quit) {
                sd_core_bind_fn bind_fn = (sd_core_bind_fn)dlsym(h, "sd_core_bind");
                if (bind_fn && !g_quit) {
                    const sd_core_ops_t *ops = bind_fn(&g_host_ops);
                    if (ops && ops->abi_version == SD_CORE_ABI_VERSION) {
                        int locked = 0;
                        /* P0-2: 持 UI 锁检查 g_quit；若已开始销毁则立刻释放局部 ops 且不再触碰 app */
                        ui_lock(&locked);
                        if (g_quit) {
                            ui_unlock(locked);
                            if (ops->destroy) {
                                ops->destroy();
                            }
                            return (void *)0;
                        }
                        g_core = ops;
                        g_load_err_msg = (const char *)0;
                        ui_unlock(locked);

                        shim_trace("loader core bound v2");
                        if (!g_quit) {
                            push_rhmi_cached_to_core_ops(ops);
                        }
                        publish_visibility();
                        return (void *)0;
                    }
                    if (ops && ops->destroy) {
                        ops->destroy();
                    }
                }
            }
            if (!g_quit) {
                g_load_err_msg = "Core library load error";
                shim_trace("loader core load error");
                shim_update_text_utf8(g_app, SD_MODEL_LINE_FUEL, g_load_err_msg);
            }
            return (void *)0;
        }
        shim_sleep_interruptible(SD_SHIM_POLL_MS, 0);
    }

    if (!g_quit && !g_core) {
        g_load_err_msg = "Core missing: /mnt/hbdebug/sdata";
        shim_trace("loader core missing");
        shim_update_text_utf8(g_app, SD_MODEL_LINE_FUEL, g_load_err_msg);
    }
    return (void *)0;
}

static void init_static_mutexes_once(void)
{
    if (!g_ui_mtx_ready) {
#ifdef __QNXNTO__
        memset(g_ui_mtx, 0, sizeof(g_ui_mtx));
        g_ui_lock_owner = 0u;
        g_ui_lock_depth = 0;
        g_ui_mtx_ready = (pthread_mutex_init(g_ui_mtx, (const void *)0) == 0) ? 1 : 0;
#else
        g_ui_lock_owned = 0;
        g_ui_lock_depth = 0;
        g_ui_mtx_ready = (pthread_mutex_init(&g_ui_mtx, (const void *)0) == 0) ? 1 : 0;
#endif
    }
    if (!g_log_mtx_ready) {
#ifdef __QNXNTO__
        memset(g_log_mtx, 0, sizeof(g_log_mtx));
        g_log_mtx_ready = (pthread_mutex_init(g_log_mtx, (const void *)0) == 0) ? 1 : 0;
#else
        g_log_mtx_ready = (pthread_mutex_init(&g_log_mtx, (const void *)0) == 0) ? 1 : 0;
#endif
    }
}

static void *sd_create(void *dispatcher, const char *name,
                       const void *dependencies, const void *parameters)
{
    void *self;
    fn_new_t op_new;
    void *app;
    bmw_bstr_c_t bname;
    sd_tid_t tid;

    init_static_mutexes_once();
    {
        int locked = 0;
        log_lock(&locked);
        g_early_len = 0u;
        g_early_flushed = 0;
        log_unlock(locked);
    }
    shim_trace("sd_create enter");

    if (!name || name[0] == '\0') {
        shim_trace("sd_create fail: empty name");
        return (void *)0;
    }
    self = dlopen((const char *)0, 2 /* RTLD_NOW */);
    if (!self) {
        shim_trace("sd_create fail: dlopen(NULL)");
        return (void *)0;
    }
    op_new = (fn_new_t)dlsym(self, "_Znwj");
    if (!op_new) {
        void *ecpp = dlopen("libecpp-ne.so.4", 2 /* RTLD_NOW */);
        if (ecpp) {
            op_new = (fn_new_t)dlsym(ecpp, "_Znwj");
            if (op_new) {
                shim_trace("sd_create: _Znwj resolved via libecpp-ne.so.4");
            }
        }
    }
    if (!op_new) {
        shim_trace("sd_create fail: _Znwj not found");
        return (void *)0;
    }

    /* 分配 512 字节清零空间（远大于原生 PluginApp >= 268 B） */
    app = op_new(512u);
    if (!app) {
        shim_trace("sd_create fail: op_new(512) returned NULL");
        return (void *)0;
    }
    memset(app, 0, 512u);

    bname.data = (void *)0;
    _ZN3bmw11BasicStringIcEC1EPKc(&bname, name);
    _ZN3bmw9PluginAppC1ERNS_11IDispatcherENS_11BasicStringIcEERKNS_6BundleES7_(
        app, dispatcher, &bname, dependencies, parameters);
    _ZN3bmw11BasicStringIcED1Ev(&bname);

    g_quit = 0;
    g_ui_activated = 0;
    g_visible_page = 0u;
    g_bad_focus_logged = 0;
    g_load_err_msg = (const char *)0;
    g_data_sub_armed = 0;
    g_has_rhmi_range = 0;
    g_range_logged = 0;
    g_loader_started = 0;
    g_core = (const sd_core_ops_t *)0;
    g_app = app;

    /* 运行时 6 符号 + 主虚表边界 (-4) 强校验，布局不符则跳过虚表 hook 进入安全模式 */
    g_vt_hooked = 0;
    g_orig_vt = *(void ***)app;
    if (g_orig_vt) {
        void *sym_start = dlsym(self, "_ZN3bmw9PluginApp5startEv");
        void *sym_act   = dlsym(self, "_ZN3bmw9PluginApp8activateEv");
        void *sym_init  = dlsym(self, "_ZN3bmw9PluginApp4initEv");
        void *sym_err   = dlsym(self, "_ZN3bmw9PluginApp7onErrorEjRKNS_11BasicStringIcEE");
        void *sym_oinit = dlsym(self, "_ZN3bmw9PluginApp6onInitEv");
        void *sym_hmsg  = dlsym(self, "_ZN3bmw9PluginApp13handleMessageERKNS_7MessageE");

        if (sym_start && sym_act && sym_init && sym_err && sym_oinit && sym_hmsg &&
            g_orig_vt[2]  == sym_start &&
            g_orig_vt[4]  == sym_act   &&
            g_orig_vt[6]  == sym_init  &&
            g_orig_vt[19] == sym_err   &&
            g_orig_vt[20] == sym_oinit &&
            g_orig_vt[22] == sym_hmsg  &&
            g_orig_vt[23] == (void *)(uintptr_t)0xfffffffcu) {
            memcpy(g_vt_buf, g_orig_vt - 2, sizeof(g_vt_buf));
            g_vt_buf[2 + 2]  = (void *)&vt_start;
            g_vt_buf[2 + 4]  = (void *)&vt_activate;
            g_vt_buf[2 + 6]  = (void *)&vt_init;
            g_vt_buf[2 + 19] = (void *)&vt_on_error;
            g_vt_buf[2 + 20] = (void *)&vt_on_init;
            *(void ***)app = &g_vt_buf[2];
            g_vt_hooked = 1;
        } else {
            shim_trace("VT layout differs -> skip vtable hook (safe mode)");
        }
    }

    g_host_ops.abi_version = SD_CORE_ABI_VERSION;
    g_host_ops.user = app;
    g_host_ops.update_text_utf8 = &shim_update_text_utf8;
    g_host_ops.log_line = &shim_log_line;
    g_host_ops.trigger_event = &shim_trigger_event;

    /* 主页面、二级菜单及首个可聚焦按钮 (id=65) 焦点回调 */
    add_sub_handler(app, SD_PAGE_MAIN,     1u, &on_main_focus);
    add_sub_handler(app, SD_PAGE_TOP_MENU, 1u, &on_top_focus);
    add_sub_handler(app, 60u,              1u, &on_component_focus);
    add_sub_handler(app, 65u,              1u, &on_component_focus);

    /* 主页面与二级菜单按钮动作回调 */
    add_action_handler(app, SD_ACT_TOGGLE_BG,     &on_act_toggle_bg);
    add_action_handler(app, SD_ACT_TOGGLE_LANG,   &on_act_toggle_lang);
    add_action_handler(app, SD_ACT_TOGGLE_SPLIT,  &on_act_toggle_split);
    add_action_handler(app, SD_ACT_OPEN_TOP_MENU, &on_act_open_top);
    add_action_handler(app, SD_ACT_TOP_OPT_OFF,   &on_act_top_off);
    add_action_handler(app, SD_ACT_TOP_OPT_WT,    &on_act_top_wt);
    add_action_handler(app, SD_ACT_TOP_OPT_OIL,   &on_act_top_oil);
    add_action_handler(app, SD_ACT_TOP_OPT_RPM,   &on_act_top_rpm);
    add_action_handler(app, SD_ACT_TOP_OPT_VOLT,  &on_act_top_volt);
    add_action_handler(app, SD_ACT_TOP_OPT_FUEL,  &on_act_top_fuel);

    resolve_dynamic_helpers(self);
    add_data_handler(app, SD_DATA_TANKRANGE, &on_data_tankrange);

    shim_trace("sd_create v7 ok");

    memset(&tid, 0, sizeof(tid));
    if (pthread_create(&tid, (const void *)0, &loader_thread, (void *)0) == 0) {
        g_loader_tid = tid;
        g_loader_started = 1;
    } else {
        shim_trace("sd_create thread error");
    }
    return app;
}

static void sd_destroy(void *app)
{
    const sd_core_ops_t *core_to_destroy = (const sd_core_ops_t *)0;
    int locked = 0;
    if (!app) return;

    g_quit = 1;
    shim_trace("sd_destroy");

    /* P0-2: 必须先等待 loader_thread 彻底退出，再销毁 core 与释放 PluginApp，杜绝并发 UAF */
    if (g_loader_started) {
        (void)pthread_join(g_loader_tid, (void **)0);
        g_loader_started = 0;
    }

    ui_lock(&locked);
    core_to_destroy = g_core;
    g_core = (const sd_core_ops_t *)0;
    ui_unlock(locked);

    if (core_to_destroy && core_to_destroy->destroy) {
        core_to_destroy->destroy();
    }

    ui_lock(&locked);
    g_app = (void *)0;
    ui_unlock(locked);

    if (g_vt_hooked && g_orig_vt) {
        *(void ***)app = g_orig_vt;
        g_vt_hooked = 0;
    }
    {
        void **cur_vt = *(void ***)app;
        if (cur_vt && cur_vt[1]) {
            ((fn_vt_void_t)cur_vt[1])(app);
        }
    }
}

typedef struct cic_plugin_app_info {
    uint32_t opaque[3];
    void   *(*create)(void *, const char *, const void *, const void *);
    void    (*destroy)(void *);
} cic_plugin_app_info_t;

#ifdef __QNXNTO__
/* 编译期强断言：HmiMain 要求的 pluginAppInfo 描述符必须严格为 20 字节 */
typedef char sd_desc_must_be_20_bytes[(sizeof(cic_plugin_app_info_t) == 20u) ? 1 : -1];
#endif

cic_plugin_app_info_t pluginAppInfo = {
    { 0u, 0u, 0u },
    &sd_create,
    &sd_destroy
};
#endif /* __QNXNTO__ || SDATA_SHIM_HOST_TEST */
