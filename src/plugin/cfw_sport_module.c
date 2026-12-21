/*
 * BMW E92 CIC Sport Data - CFW V1 (CicFwDataModuleV1) 原生模块。
 *
 * 设计要点：
 *   1. 所有网络 I/O 与周期轮询均运行在独立后台线程，绝不阻塞 HMI 线程。
 *   2. 严格只读 MOIP 1.2 (06/F7, 失败回退 06/FA)，拒绝 0x14 与所有写入服务。
 *   3. 共享状态通过 sdata_mutex 保护，持有锁期间绝不调用 host->refresh() / 网络 I/O。
 *   4. 所有全局变量为零初始化 POD，无静态构造器 (.ctors)。
 */
#include <stddef.h>
#include <string.h>
#include "cicfw/module.h"
#include "sdata/math_u32.h"
#include "sdata/moip_ro.h"
#include "sdata/plat.h"
#include "sdata/telemetry.h"
#include "sdata/ui_model.h"

/* CFW 公开保留模型 ID（对齐上游 src/bootstrap/reserved.h） */
#define SDATA_RHMI_ID_SPEED     231u
#define SDATA_RHMI_ID_TANKRANGE 236u
#define SDATA_RHMI_ID_DATETIME  241u

typedef struct sdata_app {
    const CicFwHostV1 *host;
    sdata_mutex_t      lock;
    sdata_thread_t     worker;
    volatile int       stop;
    int                visible;
    int                lock_ready;
    uint32_t           poll_interval_ms;
    uint32_t           resp_timeout_ms;
    uint32_t           pending_timeout_ms;
    sdata_moip_cfg_t   moip_cfg;
    sdata_moip_t       moip;
    sdata_telemetry_t  tel;
    sdata_pid_map_t    pid_map;
    sdata_ui_state_t   ui;
    char               data_dir[160];
    char               pid_map_path[192];
    char               snapshot_path[192];
    char               snap_buf[1536];
    sdata_diag_frame_t worker_rsp;
    int                enable_candidates;
} sdata_app_t;

static sdata_app_t g_app;

#ifdef SDATA_HOST_TEST
static sdata_moip_cfg_t g_test_cfg;
static int              g_test_cfg_set;
static char             g_test_data_dir[160];
static uint32_t         g_test_poll_ms;
static uint32_t         g_test_timeout_ms;

void sdata_module_test_configure(const sdata_moip_cfg_t *cfg,
                                 const char *data_dir,
                                 uint32_t poll_ms,
                                 uint32_t timeout_ms)
{
    if (cfg) {
        g_test_cfg = *cfg;
        g_test_cfg_set = 1;
    } else {
        g_test_cfg_set = 0;
    }
    if (data_dir) {
        sdata_str_copy(g_test_data_dir, sizeof(g_test_data_dir), data_dir);
    } else {
        g_test_data_dir[0] = '\0';
    }
    g_test_poll_ms = poll_ms;
    g_test_timeout_ms = timeout_ms;
}
#endif

static void host_log_safe(const CicFwHostV1 *h, const char *msg)
{
    if (!h || !msg) return;
    if (h->struct_size >= offsetof(CicFwHostV1, log) + sizeof(h->log) && h->log) {
        h->log(h->ctx, msg);
    }
}

static void host_refresh_safe(const CicFwHostV1 *h)
{
    if (!h) return;
    if (h->struct_size >= offsetof(CicFwHostV1, refresh) + sizeof(h->refresh) && h->refresh) {
        h->refresh(h->ctx);
    }
}

static void build_paths(sdata_app_t *a, const CicFwHostV1 *h)
{
    const char *base = (const char *)0;
    if (h->struct_size >= offsetof(CicFwHostV1, data_dir) + sizeof(h->data_dir) && h->data_dir && h->data_dir[0]) {
        base = h->data_dir;
    } else if (h->struct_size >= offsetof(CicFwHostV1, dir) + sizeof(h->dir) && h->dir && h->dir[0]) {
        base = h->dir;
    }
#ifdef SDATA_HOST_TEST
    if (g_test_data_dir[0] != '\0') base = g_test_data_dir;
#endif
    if (!base) base = "/tmp";
    sdata_str_copy(a->data_dir, sizeof(a->data_dir), base);

    sdata_str_copy(a->pid_map_path, sizeof(a->pid_map_path), base);
    sdata_str_append(a->pid_map_path, sizeof(a->pid_map_path), "/pid_map.ini");

    sdata_str_copy(a->snapshot_path, sizeof(a->snapshot_path), base);
    sdata_str_append(a->snapshot_path, sizeof(a->snapshot_path), "/sport_data_snapshot.txt");
}

static void sleep_interruptible(sdata_app_t *a, uint32_t ms)
{
    uint32_t waited = 0u;
    while (waited < ms && !a->stop) {
        uint32_t step = (ms - waited > 40u) ? 40u : (ms - waited);
        sdata_sleep_ms(step);
        waited += step;
    }
}

static int save_snapshot_now(sdata_app_t *a)
{
    char path[192];
    size_t len;
    int top_on;
    int ok;

    sdata_mutex_lock(&a->lock);
    sdata_telemetry_expire(&a->tel, sdata_clock_ms());
    top_on = a->ui.bar.enabled;
    len = sdata_telemetry_format_snapshot(&a->tel, &a->pid_map, top_on,
                                          sdata_clock_ms(), a->snap_buf, sizeof(a->snap_buf));
    sdata_str_copy(path, sizeof(path), a->snapshot_path);
    sdata_mutex_unlock(&a->lock);

    ok = (len > 0u && sdata_file_write_all(path, (const uint8_t *)a->snap_buf, len) == 0) ? 1 : 0;

    sdata_mutex_lock(&a->lock);
    a->ui.last_snapshot_ok = ok;
    if (ok && a->ui.snapshots_saved < 99999999u) ++a->ui.snapshots_saved;
    sdata_mutex_unlock(&a->lock);

    host_log_safe(a->host, ok ? "sport-data: snapshot saved" : "sport-data: snapshot failed");
    return ok;
}

static void *worker_main(void *arg)
{
    sdata_app_t *a = (sdata_app_t *)arg;
    static const uint8_t ident_req[2] = { 0x1au, 0x80u };
    static const uint8_t probe_ecus[4] = {
        SDATA_ECU_JBE, SDATA_ECU_MSV80, SDATA_ECU_GS1912, SDATA_ECU_KOMBI
    };
    int ident_done = 0;

    while (!a->stop) {
        sdata_moip_cfg_t cfg;
        int visible;
        int need_open;
        int rc;
        uint32_t now;

        sdata_mutex_lock(&a->lock);
        cfg = a->moip_cfg;
        visible = a->visible;
        now = sdata_clock_ms();
        sdata_telemetry_expire(&a->tel, now);
        need_open = (a->moip.sock == SDATA_BAD_SOCK);
        sdata_mutex_unlock(&a->lock);

        if (!visible && !a->stop) {
            host_refresh_safe(a->host);
            sleep_interruptible(a, 200u);
            continue;
        }

        if (need_open) {
            sdata_mutex_lock(&a->lock);
            a->tel.moip_state = 1; /* CONN */
            a->tel.moip_connected = 0;
            a->tel.moip_tester = cfg.tester ? cfg.tester : SDATA_MOIP_DEFAULT_TESTER;
            sdata_mutex_unlock(&a->lock);
            host_refresh_safe(a->host);

            rc = sdata_moip_open(&a->moip, &cfg, sdata_clock_ms() + 3000u);
            if (rc == -3 && cfg.tester != SDATA_MOIP_FALLBACK_TESTER) {
                /* 06/F7 不在注册表时尝试 06/FA */
                cfg.tester = SDATA_MOIP_FALLBACK_TESTER;
                sdata_mutex_lock(&a->lock);
                a->moip_cfg.tester = cfg.tester;
                a->tel.moip_tester = cfg.tester;
                sdata_mutex_unlock(&a->lock);
                rc = sdata_moip_open(&a->moip, &cfg, sdata_clock_ms() + 3000u);
            }

            if (rc != 0) {
                sdata_mutex_lock(&a->lock);
                a->tel.moip_connected = 0;
                a->tel.moip_state = (rc == -2) ? 3 : 4;
                a->tel.moip_last_err = a->moip.most_error;
                if (a->tel.poll_err < 99999999u) ++a->tel.poll_err;
                sdata_telemetry_expire(&a->tel, sdata_clock_ms());
                sdata_mutex_unlock(&a->lock);
                host_refresh_safe(a->host);
                sleep_interruptible(a, 500u);
                continue;
            }

            sdata_mutex_lock(&a->lock);
            a->tel.moip_connected = 1;
            a->tel.moip_state = 2; /* SYNC */
            a->tel.moip_tester = a->moip.tester;
            sdata_mutex_unlock(&a->lock);
            ident_done = 0;
            host_refresh_safe(a->host);
        }

        /* 首次连接执行一次 4 ECU 只读 1A 80 识别探测 */
        if (!ident_done && !a->stop) {
            unsigned e;
            for (e = 0u; e < 4u && !a->stop; ++e) {
                uint8_t nrc = 0u;
                int qr = sdata_diag_query(&a->moip, (const sdata_moip_cfg_t *)0, probe_ecus[e],
                                          ident_req, sizeof(ident_req), &a->worker_rsp, &nrc,
                                          a->resp_timeout_ms, a->pending_timeout_ms);
                if (qr == 0) {
                    sdata_mutex_lock(&a->lock);
                    sdata_telemetry_set_ecu_ident(&a->tel, probe_ecus[e],
                                                  a->worker_rsp.bytes, a->worker_rsp.size);
                    sdata_mutex_unlock(&a->lock);
                } else if (qr == 2) {
                    /* 单条 ECU 超时不断连整个 MOIP 会话 */
                    sdata_mutex_lock(&a->lock);
                    if (a->tel.poll_timeouts < 99999999u) ++a->tel.poll_timeouts;
                    sdata_mutex_unlock(&a->lock);
                } else if (qr == 3) {
                    /* 单次 MOST FBlock Error 不断连健康会话 */
                    sdata_mutex_lock(&a->lock);
                    a->tel.moip_last_err = a->moip.most_error;
                    if (a->tel.poll_err < 99999999u) ++a->tel.poll_err;
                    sdata_mutex_unlock(&a->lock);
                } else if (qr < 0) {
                    sdata_mutex_lock(&a->lock);
                    a->tel.moip_connected = 0;
                    a->tel.moip_state = 4;
                    a->tel.moip_last_err = a->moip.most_error;
                    if (a->tel.poll_err < 99999999u) ++a->tel.poll_err;
                    sdata_mutex_unlock(&a->lock);
                    break;
                }
            }
            ident_done = 1;
        }

        /* 轮询当前启用且通过只读白名单的 PID 规则 */
        if (a->moip.sock != SDATA_BAD_SOCK && !a->stop) {
            uint32_t i;
            uint32_t nrules;
            sdata_mutex_lock(&a->lock);
            nrules = a->pid_map.count;
            sdata_mutex_unlock(&a->lock);

            for (i = 0u; i < nrules && !a->stop; ++i) {
                sdata_pid_rule_t rule;
                uint8_t nrc = 0u;
                int qr;

                sdata_mutex_lock(&a->lock);
                rule = a->pid_map.rules[i];
                sdata_mutex_unlock(&a->lock);
                if (!rule.enabled || !sdata_ecu_addr_allowed(rule.ecu) ||
                    !sdata_diag_allowed(rule.req, rule.req_len)) {
                    continue;
                }

                qr = sdata_diag_query(&a->moip, (const sdata_moip_cfg_t *)0, rule.ecu,
                                      rule.req, rule.req_len, &a->worker_rsp, &nrc,
                                      a->resp_timeout_ms, a->pending_timeout_ms);
                now = sdata_clock_ms();

                sdata_mutex_lock(&a->lock);
                if (qr == 0) {
                    sdata_telemetry_set_raw(&a->tel, rule.ecu,
                                            a->worker_rsp.bytes, a->worker_rsp.size);
                    (void)sdata_pid_decode_and_apply(&rule, a->worker_rsp.bytes,
                                                     a->worker_rsp.size, &a->tel, now);
                    if (a->tel.poll_ok < 99999999u) ++a->tel.poll_ok;
                    a->tel.moip_state = 2;
                    a->tel.moip_connected = 1;
                } else if (qr == 1) {
                    a->tel.moip_last_nrc = nrc;
                    if (a->tel.poll_err < 99999999u) ++a->tel.poll_err;
                } else if (qr == 2) {
                    /* 单条超时不断连健康连接，杜绝重连风暴 */
                    if (a->tel.poll_timeouts < 99999999u) ++a->tel.poll_timeouts;
                } else if (qr == 3) {
                    /* 单次 MOST FBlock Error 不断连健康会话 */
                    if (a->tel.poll_err < 99999999u) ++a->tel.poll_err;
                    a->tel.moip_last_err = a->moip.most_error;
                } else {
                    if (a->tel.poll_err < 99999999u) ++a->tel.poll_err;
                    a->tel.moip_last_err = a->moip.most_error;
                    a->tel.moip_connected = 0;
                    a->tel.moip_state = 4;
                }
                sdata_telemetry_expire(&a->tel, now);
                sdata_mutex_unlock(&a->lock);

                if (qr < 0) break;
            }
            host_refresh_safe(a->host);
        }

        sleep_interruptible(a, a->poll_interval_ms);
    }

    sdata_moip_close(&a->moip);
    return (void *)0;
}

static int mod_init(const CicFwHostV1 *host, void **self)
{
    uint32_t timeout_ms = SDATA_DEFAULT_TIMEOUT_MS;
    if (!self || !host || host->abi_major != CICFW_MODULE_ABI_MAJOR) return -1;
    if (host->struct_size < offsetof(CicFwHostV1, refresh) + sizeof(host->refresh) || !host->refresh) {
        return -1;
    }
    if (g_app.host != (const CicFwHostV1 *)0) return -1;

    memset(&g_app, 0, sizeof(g_app));
    g_app.host = host;
    g_app.visible = 1;
    g_app.poll_interval_ms = 250u;
    g_app.resp_timeout_ms = 1200u;
    g_app.pending_timeout_ms = 3000u;
    g_app.enable_candidates = 1;
    g_app.moip_cfg.port = SDATA_MOIP_DEFAULT_PORT;
    g_app.moip_cfg.tester = SDATA_MOIP_DEFAULT_TESTER;
    g_app.moip_cfg.settle_ms = SDATA_MOIP_DEFAULT_SETTLE_MS;

#ifdef SDATA_HOST_TEST
    if (g_test_cfg_set) g_app.moip_cfg = g_test_cfg;
    if (g_test_poll_ms > 0u) g_app.poll_interval_ms = g_test_poll_ms;
    if (g_test_timeout_ms > 0u) timeout_ms = g_test_timeout_ms;
#endif

    sdata_moip_init(&g_app.moip);
    sdata_telemetry_init(&g_app.tel, timeout_ms);
    sdata_ui_init(&g_app.ui);
    build_paths(&g_app, host);

    /* 优先尝试加载用户标定后的 pid_map.ini，缺失时使用标明 UNVERIFIED_CANDIDATE 的默认表 */
    if (sdata_pid_map_load_file(&g_app.pid_map, g_app.pid_map_path) != 0) {
        sdata_pid_map_load_defaults(&g_app.pid_map, g_app.enable_candidates);
    }

    if (sdata_mutex_init(&g_app.lock) != 0) {
        memset(&g_app, 0, sizeof(g_app));
        return -1;
    }
    g_app.lock_ready = 1;

    if (sdata_thread_start(&g_app.worker, worker_main, &g_app) != 0) {
        sdata_mutex_destroy(&g_app.lock);
        memset(&g_app, 0, sizeof(g_app));
        return -1;
    }

    host_log_safe(host, "sport-data: initialized (read-only MOIP)");
    *self = &g_app;
    return 0;
}

static void mod_shutdown(void *self)
{
    sdata_app_t *a = (sdata_app_t *)self;
    if (a != &g_app || !a->host) return;
    a->stop = 1;
    sdata_moip_request_abort(&a->moip);
    /* 禁止跨线程 close(sock) 防 Double-Close 竞态：等待 worker (<=200ms 切片) 退出后再单点关闭 */
    sdata_thread_join(&a->worker);
    sdata_moip_close(&a->moip);
    if (a->lock_ready) {
        sdata_mutex_destroy(&a->lock);
        a->lock_ready = 0;
    }
    memset(&g_app, 0, sizeof(g_app));
}

static int mod_rows(void *self, char rows[][CICFW_ROW_MAX], int max)
{
    sdata_app_t *a = (sdata_app_t *)self;
    int n;
    if (a != &g_app || !a->host || !rows || max < 1) return 0;
    sdata_mutex_lock(&a->lock);
    sdata_telemetry_expire(&a->tel, sdata_clock_ms());
    n = sdata_ui_render(&a->ui, &a->tel, rows, max);
    sdata_mutex_unlock(&a->lock);
    return n;
}

static int mod_select(void *self, int row)
{
    sdata_app_t *a = (sdata_app_t *)self;
    int act;
    if (a != &g_app || !a->host) return CICFW_SEL_STAY;
    sdata_mutex_lock(&a->lock);
    act = sdata_ui_select(&a->ui, row);
    sdata_mutex_unlock(&a->lock);
    if (act == SDATA_UI_ACT_SAVE_SNAPSHOT) {
        (void)save_snapshot_now(a);
    }
    return CICFW_SEL_STAY;
}

static void try_parse_rhmi_clock(sdata_telemetry_t *t, const unsigned char *buf, int n)
{
    int i;
    if (n < 5) return;
    for (i = 0; i + 4 < n; ++i) {
        if (buf[i] >= '0' && buf[i] <= '2' &&
            buf[i + 1] >= '0' && buf[i + 1] <= '9' &&
            !(buf[i] == '2' && buf[i + 1] > '3') &&
            buf[i + 2] == ':' &&
            buf[i + 3] >= '0' && buf[i + 3] <= '5' &&
            buf[i + 4] >= '0' && buf[i + 4] <= '9') {
            t->last_clock[0] = (char)buf[i];
            t->last_clock[1] = (char)buf[i + 1];
            t->last_clock[2] = ':';
            t->last_clock[3] = (char)buf[i + 3];
            t->last_clock[4] = (char)buf[i + 4];
            t->last_clock[5] = '\0';
            break;
        }
    }
}

static int32_t mod_event(void *self, uint32_t kind, uint32_t id, const void *parcel)
{
    sdata_app_t *a = (sdata_app_t *)self;
    const CicFwHostV1 *h;
    if (a != &g_app || !a->host) return 0;
    h = a->host;

    if (kind == CICFW_MOD_EV_VISIBILITY) {
        sdata_mutex_lock(&a->lock);
        a->visible = (id != 0u) ? 1 : 0;
        sdata_mutex_unlock(&a->lock);
        return 1;
    }

    if (kind == CICFW_MOD_EV_FOCUS) {
        sdata_mutex_lock(&a->lock);
        a->visible = 1;
        sdata_mutex_unlock(&a->lock);
        return 1;
    }

    if (kind == CICFW_MOD_EV_DATA_UPDATE) {
        unsigned char pbuf[128];
        int pn = -1;
        if (parcel && h->struct_size >= offsetof(CicFwHostV1, parcel_bytes) + sizeof(h->parcel_bytes) && h->parcel_bytes) {
            pn = h->parcel_bytes(h->ctx, parcel, pbuf, (unsigned)sizeof(pbuf));
            if (pn > (int)sizeof(pbuf)) pn = (int)sizeof(pbuf);
        }
        sdata_mutex_lock(&a->lock);
        if (id == SDATA_RHMI_ID_SPEED) {
            if (a->tel.rhmi_speed_events < 99999999u) ++a->tel.rhmi_speed_events;
        } else if (id == SDATA_RHMI_ID_TANKRANGE) {
            if (a->tel.rhmi_fuel_events < 99999999u) ++a->tel.rhmi_fuel_events;
        } else if (id == SDATA_RHMI_ID_DATETIME) {
            if (a->tel.rhmi_clock_events < 99999999u) ++a->tel.rhmi_clock_events;
            if (pn > 0) try_parse_rhmi_clock(&a->tel, pbuf, pn);
        }
        sdata_mutex_unlock(&a->lock);
        return 1;
    }

    return 0;
}

static const CicFwDataModuleV1 g_descriptor = {
    {
        CICFW_MODULE_ABI_MAJOR,
        (uint32_t)sizeof(CicFwDataModuleV1),
        mod_init,
        mod_shutdown,
        mod_rows,
        mod_select,
        mod_event
    },
    CICFW_DATA_SPEED | CICFW_DATA_TANKRANGE | CICFW_DATA_DATETIME
};

const CicFwModuleV1 *cicfw_module_query(void)
{
    return &g_descriptor.base;
}
