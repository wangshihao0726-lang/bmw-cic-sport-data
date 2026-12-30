/*
 * BMW E92 CIC Sport Data 车机硬盘核心引擎 (libsportdata_core.so, v7)。
 *
 * 特性：
 *   - 实车通过原生 QNX Channel (mtp03-out / mtp03-in) 直连 B0909 GMTP v1
 *   - 严格只读 4-ECU (JBE/MSV80/GS1912/KOMBI) 自动探测与动态锁存轮询（5 项精确指标，已彻底移除车速）
 *   - 主界面 9 行独立中文排版 + 顶部时钟栏二级单选菜单（最多 1 项，持久化至 top_bar.cfg）
 *   - 右侧分屏常驻显示（通过「旅程电脑」专用分屏列表，持久化至 split_bar.cfg）
 *   - 顶栏与右侧分屏均由 hmi_native_b0909.c 在 HMI GUI 主线程 500ms 定时器内安全刷新
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "sdata/hmi_native_b0909.h"
#include "sdata/math_u32.h"
#include "sdata/moip_ro.h"
#include "sdata/plat.h"
#include "sdata/sd_core_abi.h"
#include "sdata/statusbar_b0909.h"
#include "sdata/telemetry.h"

#ifdef SDATA_HOST_TEST
typedef struct sd_core_test_cfg {
    uint16_t    tcp_port;
    uint16_t    hsfz_port;
    const char *data_dir;
    int         use_qnx_channel;
    uint32_t    poll_interval_ms;
    uint32_t    timeout_ms;
    uint16_t    native_port;
} sd_core_test_cfg_t;

void sd_core_set_test_cfg(const sd_core_test_cfg_t *cfg);
#endif

#define SD_PROBE_TO_LOG_MAX      32u
#define SD_HSFZ_DEFAULT_PORT     6801u
#define SD_HSFZ_CTRL_DATA        0x0001u
#define SD_HSFZ_CTRL_ACK         0x0002u
#define SD_HSFZ_CTRL_ALIVE       0x0012u
#define SD_HSFZ_MAX_PAYLOAD      256u

/* Hold a foreground session. In the background, allow a full sample round
 * to finish before making room for other diagnostic clients. */
#define SD_BG_BATCH_MS 5000u
#define SD_BG_GAP_MS   2000u
#define SD_SILENT_ROUNDS 3u
#define SD_REOPEN_COOLDOWN_MS 30000u
#define SD_LATE_IDENT_MS       5000u
enum { POLL_IDLE, POLL_BACKGROUND, POLL_FOREGROUND };
enum { OPEN_FULL, RESUME_BATCH, RESUME_DDE };
enum engine_map { MAP_UNIVERSAL, MAP_DDE606, MAP_N62, MAP_DDE7_KWP, MAP_DDE7_UDS, MAP_MSS60 };

typedef struct sd_core_state {
    sd_host_ops_t     host;
    sdata_thread_t    worker;
    volatile int      running;
    volatile int      rescan_req;
    volatile int      snapshot_req;
    int               page_focused;
    int               page_focus_seen;
    uint32_t          ui_valid;
    char              ui_text[16][96];     /* Nine main rows and seven top-menu models. */
    int               poll_background;
    volatile int      poll_mode;
    int               no_bar, no_split;
    int               split_enabled;
    int               lang;

    sdata_telemetry_t tel;
    sdata_pid_map_t   map;
    sdata_autoprobe_t ap;
    sdata_b0909_bar_t bar;
    sdata_moip_t      moip;

    int               ecu_online[4];
    int               ecu_online_count;
    uint8_t           dme_vendor;
    uint32_t          mss60_ident_ms;      /* Last incomplete reconfirmation. */
    int               stock_s65_template; /* Exact legacy S65/S85 candidate only. */
    enum engine_map   engine_map;         /* Built-in map selected by a positive ECU identity. */
    uint8_t           cached_tester;       /* 实测直达 0x12 后记住的路由 tester，重连优先 */
    uint16_t          cached_tx_dev_id;    /* 命中 0x12 的目标 DeviceID，重连同一 tester 时恢复 */
    uint8_t           tcp_preferred;       /* Only after a silent native route and a live TCP route. */
    uint8_t           route_hit_ecu;       /* 本次建连探路命中的目标 ECU (0x12/0x40/0x10/0x00) */
    int               reg_logged;          /* 防止重复打印 registry 06: 刷屏 */
    uint8_t           raw_trace_logged;    /* 限制每开机最多打印 1 次未识别原始帧 hex */
    uint8_t           dme_f150_prof;       /* SDATA_F150_PROF_* */
    uint32_t          dme_f150_idx;        /* 0x12 22 F1 50 24-bit 诊断索引 */
    int               f_4000_hit_logged;
    int               f303_oil_defined;    /* 1 表示 2C 01 F3 03 44 02 01 02 已定义 */
    int               f303_oil_disabled;   /* 1 表示连续 3 次定义/读取拒答后停用 */
    int               f303_oil_hit_logged;
    uint8_t           f303_oil_fails;
    uint32_t          f303_oil_next_ms;
    int               hits_logged;
    int               consec_io_errs;
    int               consec_most_errs;
    uint8_t           silent_rounds;
    uint8_t           dde_silent_rounds;
    uint8_t           block_failed_rounds; /* #20: one physical 224000 request per round. */
    uint32_t          dde_ident_ms;
    uint32_t          dde_ident_delay;
    uint8_t           reopen_attempted;
    uint8_t           recovery_logs;
    uint8_t           retrying;
    uint32_t          last_reopen_ms;
    uint32_t          qnx_open_fails;
    uint32_t          open_fail_logged;
    int               qnx_allowed;
    int               ever_connected;
    uint8_t           ch_fail_logged[SDATA_CH_COUNT];
    int               conn_log_valid;
    uint32_t          last_conn_log_ms;
    uint32_t          snapshots_saved;
    uint32_t          probe_to_logged;
    int               probe_to_cap_logged;
    uint32_t          last_cds_seq;
    uint16_t          hsfz_port;
    int               hsfz_next_valid;
    uint32_t          hsfz_next_ms;
    uint32_t          hsfz_fail_backoff_ms;
    int               hsfz_ok_logged;
    int               hsfz_fail_logged;
    int               moip_volt_wait_valid;
    uint32_t          moip_volt_wait_since_ms;
    char              hint[96];

    /* 路径与运行时配置（实车默认 /mnt/hbdebug/sdata 与 mtp03 原生通道） */
    char              data_dir[128];
    char              path_pid_map[160];
    char              path_hmi_profile[160];
    char              path_lang_cfg[160];
    int               ru_en_only;
    char              path_top_cfg[160];
    char              path_old_top_cfg[160];
    char              path_split_cfg[160];
    char              path_poll_cfg[160];
    char              path_no_bar[160], path_no_split[160];
    char              path_snapshot[160];
    char              path_probe_hits[160];
    char              path_scan_done[160];
    char              path_enable_wide_scan[160];
    char              path_log[160];
    int               skip_wide_scan;
    uint16_t          tcp_port;
    int               use_qnx_channel;
    uint32_t          poll_interval_ms;
} sd_core_state_t;

static sd_core_state_t g_sd;
/* Keep the original candidate map for a change of ECU. Never rewrite an
 * owner's pid_map.ini or relax the supplier filter for other engines. */
static sdata_pid_map_t g_s65_template;
/* 永久静态互斥锁：置于 g_sd 外且关机不销毁，防止 AppFramework 残余回调或重绑触发 UAF */
static sdata_mutex_t   g_sd_mtx;
static volatile int    g_sd_mtx_inited = 0;

/* 仅由唯一后台工作线程 worker_main 访问，避免占用 QNX SH-4 线程栈 */
static char               g_snap_buf[2560];
static sdata_diag_frame_t g_worker_rsp;

#ifdef SDATA_HOST_TEST
static sd_core_test_cfg_t g_test_cfg;
static int g_has_test_cfg = 0;

void sd_core_set_test_cfg(const sd_core_test_cfg_t *cfg)
{
    if (!cfg) {
        g_has_test_cfg = 0;
        memset(&g_test_cfg, 0, sizeof(g_test_cfg));
        return;
    }
    memcpy(&g_test_cfg, cfg, sizeof(*cfg));
    g_has_test_cfg = 1;
}
#endif

static void make_path(char *out, size_t cap, const char *dir, const char *name)
{
    out[0] = '\0';
    sdata_str_append(out, cap, dir);
    sdata_str_append(out, cap, "/");
    sdata_str_append(out, cap, name);
}

static void core_log(const char *msg)
{
    char line[288];
    if (!msg) return;
    line[0] = '\0';
    sdata_append_u32(line, sizeof(line), sdata_clock_ms());
    sdata_str_append(line, sizeof(line), " ");
    sdata_str_append(line, sizeof(line), msg);
    sdata_str_append(line, sizeof(line), "\n");
    (void)sdata_file_append_all(g_sd.path_log, (const uint8_t *)line, sdata_str_len(line));
    if (g_sd.host.log_line) {
        g_sd.host.log_line(g_sd.host.user, msg);
    }
}

static void native_log_cb(const char *msg)
{
    core_log(msg);
}

static void load_top_bar_cfg(void)
{
    char buf[32];
    size_t n = 0u;
    if (sdata_file_read_all(g_sd.path_top_cfg, buf, sizeof(buf), &n) == 0 && n > 0u) {
        if (buf[0] >= '0' && buf[0] <= '5') {
            int m = (int)(buf[0] - '0');
            g_sd.bar.mode = m;
            g_sd.bar.enabled = (m != SDATA_BAR_OFF) ? 1 : 0;
            return;
        }
    }
    /* 兼容读取旧版 top_temp.cfg */
    if (sdata_file_read_all(g_sd.path_old_top_cfg, buf, sizeof(buf), &n) == 0 && n > 0u) {
        if (buf[0] == '0') {
            g_sd.bar.mode = SDATA_BAR_OFF;
            g_sd.bar.enabled = 0;
            return;
        }
    }
    g_sd.bar.mode = SDATA_BAR_WT;
    g_sd.bar.enabled = 1;
}

static void save_top_bar_cfg(void)
{
    int m = g_sd.bar.mode;
    uint8_t v[2];
    if (m < SDATA_BAR_OFF || m >= SDATA_BAR_MODE_COUNT) m = SDATA_BAR_OFF;
    v[0] = (uint8_t)('0' + m);
    v[1] = (uint8_t)'\n';
    (void)sdata_file_write_all(g_sd.path_top_cfg, v, sizeof(v));
}

static void load_split_cfg(void)
{
    char buf[32];
    size_t n = 0u;
    if (sdata_file_read_all(g_sd.path_split_cfg, buf, sizeof(buf), &n) == 0 && n > 0u) {
        if (buf[0] == '0') {
            g_sd.split_enabled = 0;
            return;
        }
        if (buf[0] == '1') {
            g_sd.split_enabled = 1;
            return;
        }
    }
    g_sd.split_enabled = 1;
}

static void save_split_cfg(void)
{
    const uint8_t v[2] = { g_sd.split_enabled ? (uint8_t)'1' : (uint8_t)'0', (uint8_t)'\n' };
    (void)sdata_file_write_all(g_sd.path_split_cfg, v, sizeof(v));
}

/* Absent on upgrades from 1.1.1. If an existing preference is unreadable,
 * be conservative and do not start diagnostics until the page opens. */
static void load_poll_cfg(void)
{
    char buf[8];
    size_t n = 0u;
    if (!sdata_file_exists(g_sd.path_poll_cfg)) {
        g_sd.poll_background = 1;
        return;
    }
    g_sd.poll_background = sdata_file_read_all(g_sd.path_poll_cfg, buf, sizeof(buf), &n) == 0 &&
                           buf[0] == '1' && (n == 1u || (n == 2u && buf[1] == '\n'));
}

/* Called with g_sd_mtx held. The worker owns sockets and QNX handles, even
 * when the user leaves during connection setup or a diagnostic request. */
static void update_poll_mode_locked(void)
{
    int display = (g_sd.bar.enabled && !g_sd.no_bar) || (g_sd.split_enabled && !g_sd.no_split);
    int mode = g_sd.page_focused ? POLL_FOREGROUND :
               (g_sd.poll_background && display ? POLL_BACKGROUND : POLL_IDLE);
    if (mode == POLL_IDLE && g_sd.poll_mode != POLL_IDLE) {
        sdata_moip_request_abort(&g_sd.moip);
    }
    g_sd.poll_mode = mode;
}

static int poll_cancelled(void)
{
    return !g_sd.running || g_sd.rescan_req || g_sd.moip.abort_flag || g_sd.poll_mode == POLL_IDLE;
}

static const char *poll_label(int lang, int enabled)
{
    if (lang == SDATA_LANG_RU) return enabled ? "Фоновый опрос    Вкл." : "Фоновый опрос    Выкл.";
    if (lang == SDATA_LANG_EN) return enabled ? "Background polling    On" : "Background polling    Off";
    if (lang == SDATA_LANG_ZH_TW) return enabled ? "背景資料擷取    開啟" : "背景資料擷取    關閉";
    return enabled ? "后台数据采集    开启" : "后台数据采集    关闭";
}

static void load_lang_cfg(void)
{
    char buf[32];
    size_t n = 0u;
    if (sdata_file_read_all(g_sd.path_lang_cfg, buf, sizeof(buf), &n) == 0 && n > 0u) {
        /* A hand-made lang.cfg can have a UTF-8 BOM on Windows. */
        size_t pos = n >= 3u && (uint8_t)buf[0] == 0xefu && (uint8_t)buf[1] == 0xbbu &&
                     (uint8_t)buf[2] == 0xbfu ? 3u : 0u;
        while (pos < n && (buf[pos] == ' ' || buf[pos] == '\t' || buf[pos] == '\r' || buf[pos] == '\n')) {
            ++pos;
        }
        if (pos < n) {
            char c0 = buf[pos];
            if (c0 == '3' || ((c0 == 'r' || c0 == 'R') && pos + 1u < n &&
                (buf[pos + 1u] == 'u' || buf[pos + 1u] == 'U') &&
                (pos + 2u == n || buf[pos + 2u] == '-' || buf[pos + 2u] == '_' ||
                 buf[pos + 2u] == ' ' || buf[pos + 2u] == '\t' || buf[pos + 2u] == '\n' || buf[pos + 2u] == '\r'))) {
                g_sd.lang = SDATA_LANG_RU;
                return;
            }
            if (c0 == '2' || c0 == 't' || c0 == 'T') {
                g_sd.lang = SDATA_LANG_ZH_TW;
                return;
            }
            if (c0 == 'z' || c0 == 'Z') {
                size_t j;
                for (j = pos + 2u; j < n && buf[j] != '\0' && buf[j] != '\n' && buf[j] != '\r'; ++j) {
                    char cj = buf[j];
                    if (cj == 't' || cj == 'T' || cj == 'h' || cj == 'H') {
                        g_sd.lang = SDATA_LANG_ZH_TW;
                        return;
                    }
                }
                g_sd.lang = SDATA_LANG_ZH;
                return;
            }
            if (c0 == 'e' || c0 == 'E' || c0 == '1') {
                g_sd.lang = SDATA_LANG_EN;
                return;
            }
            if (c0 == '0') {
                g_sd.lang = SDATA_LANG_ZH;
                return;
            }
        }
    }
    g_sd.lang = SDATA_LANG_ZH;
}

static void save_lang_cfg(void)
{
    const uint8_t *v;
    if (g_sd.lang == SDATA_LANG_EN) {
        v = (const uint8_t *)"en\n";
    } else if (g_sd.lang == SDATA_LANG_ZH_TW) {
        v = (const uint8_t *)"tw\n";
    } else if (g_sd.lang == SDATA_LANG_RU) {
        v = (const uint8_t *)"ru\n";
    } else {
        v = (const uint8_t *)"zh\n";
    }
    (void)sdata_file_write_all(g_sd.path_lang_cfg, v, 3u);
}

/* updateModel can synchronously deliver a focus change. Stop the current
 * batch at that boundary. Never hold either mutex across a host call.
 * Keep initial publication for hosts without usable page notifications. */
static int publish_model(uint32_t id, const char *text)
{
    uint32_t row, bit;
    int busy;
    if (!g_sd.running || !g_sd.host.update_text_utf8) return 0;
    if (id >= SD_MODEL_LINE_WT && id <= SD_MODEL_BTN_BG) row = id - SD_MODEL_LINE_WT;
    else if (id >= SD_MODEL_OPT_OFF && id <= SD_MODEL_OPT_HINT) row = 9u + id - SD_MODEL_OPT_OFF;
    else return 0;
    bit = 1u << row;
    busy = sdata_native_split_busy();
    sdata_mutex_lock(&g_sd_mtx);
    if (!g_sd.running || busy || (g_sd.page_focus_seen && !g_sd.page_focused)) {
        /* Right focus can change without an RHMI blur. Replay on return. */
        g_sd.ui_valid = 0u;
        sdata_mutex_unlock(&g_sd_mtx);
        return 0;
    }
    if ((g_sd.ui_valid & bit) && sdata_str_eq(g_sd.ui_text[row], text)) {
        sdata_mutex_unlock(&g_sd_mtx);
        return 1;
    }
    sdata_str_copy(g_sd.ui_text[row], sizeof(g_sd.ui_text[row]), text);
    g_sd.ui_valid |= bit;
    sdata_mutex_unlock(&g_sd_mtx);
    g_sd.host.update_text_utf8(g_sd.host.user, id, text);
    /* The callback can overlap another update. If a different value was
     * published while this call was in flight, force a redraw next time. */
    sdata_mutex_lock(&g_sd_mtx);
    if (!sdata_str_eq(g_sd.ui_text[row], text)) g_sd.ui_valid &= ~bit;
    sdata_mutex_unlock(&g_sd_mtx);
    return 1;
}

#if defined(__GNUC__)
__attribute__((noinline))
#endif
static void push_top_menu_models(int bar_mode, int lang)
{
    char opts[6][64];
    char hint[96];
    int i;
    if (!g_sd.running || !g_sd.host.update_text_utf8) return;
    sdata_format_top_menu_lang(bar_mode, lang, opts, hint);
    for (i = 0; i < 6; ++i) {
        if (!publish_model(SD_MODEL_OPT_OFF + (uint32_t)i, opts[i])) return;
    }
    (void)publish_model(SD_MODEL_OPT_HINT, hint);
}

#if defined(__GNUC__)
__attribute__((noinline))
#endif
static void push_ui(void)
{
    char lines[8][96];
    char top_slot[24];
    char split_title[48];
    char col1[5][32];
    char col2[5][16];
    int bar_mode, split_en, lang, nat_st, i;
    const char *poll_text;
    uint32_t now_ms = sdata_clock_ms();

    if (!g_sd.running || !g_sd_mtx_inited) return;
    nat_st = sdata_native_get_status();

    sdata_mutex_lock(&g_sd_mtx);
    if (!g_sd.running) {
        sdata_mutex_unlock(&g_sd_mtx);
        return;
    }
    sdata_telemetry_expire(&g_sd.tel, now_ms);
    bar_mode = g_sd.bar.mode;
    split_en = g_sd.split_enabled;
    lang     = g_sd.lang;
    sdata_format_main_lines_lang(&g_sd.tel, bar_mode, split_en, lang, nat_st, lines);
    (void)sdata_bar_format_slot(bar_mode, &g_sd.tel, top_slot, sizeof(top_slot));
    sdata_format_split_title_lang(&g_sd.tel, lang, split_title, sizeof(split_title));
    sdata_format_split_rows_lang(&g_sd.tel, lang, col1, col2);
    poll_text = poll_label(lang, g_sd.poll_background);
    if (g_sd.poll_mode == POLL_IDLE) {
        top_slot[0] = '\0';
        split_en = 0;
    }

    /* Keep publication ordered with page exits. These only copy into the
     * native display cache. Release the core lock before calling the host. */
    sdata_native_set_lang(lang);
    sdata_native_publish(top_slot, split_en, col1, col2);
    sdata_native_publish_split_title(split_title);
    sdata_mutex_unlock(&g_sd_mtx);

    /* The eight formatted main rows are consecutive models 590..597. */
    for (i = 0; i < 8; ++i) {
        if (!publish_model(SD_MODEL_LINE_WT + (uint32_t)i, lines[i])) return;
    }
    if (!publish_model(SD_MODEL_BTN_BG, poll_text)) return;

    push_top_menu_models(bar_mode, lang);
}

static void save_snapshot_now(void)
{
    size_t n;
    uint32_t now_ms = sdata_clock_ms();
    int ok;

    sdata_mutex_lock(&g_sd_mtx);
    n = sdata_telemetry_format_snapshot(&g_sd.tel, &g_sd.map, g_sd.bar.enabled, now_ms, g_snap_buf, sizeof(g_snap_buf));
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), "bar_mode=");
    sdata_append_i32(g_snap_buf, sizeof(g_snap_buf), g_sd.bar.mode);
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), " split=");
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), g_sd.split_enabled ? "ON" : "OFF");
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), " ecu_online=");
    sdata_append_i32(g_snap_buf, sizeof(g_snap_buf), g_sd.ecu_online_count);
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), " locked=");
    sdata_append_i32(g_snap_buf, sizeof(g_snap_buf), sdata_autoprobe_locked_count(&g_sd.ap));
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), " dme_vendor=0x");
    sdata_append_hex_u8(g_snap_buf, sizeof(g_snap_buf), g_sd.dme_vendor);
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), " proto=");
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), g_sd.moip.proto_gmtp ? "GMTP_V1" : "MOIP_1_2");
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), " transport=");
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), g_sd.use_qnx_channel ? "QNX_MTP03" : "TCP_LOOPBACK");
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), " hb=");
    sdata_append_u32(g_snap_buf, sizeof(g_snap_buf), g_sd.moip.hb_replied);
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), " lang=");
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf),
                     (g_sd.lang == SDATA_LANG_EN) ? "en"
                     : (g_sd.lang == SDATA_LANG_ZH_TW) ? "tw"
                     : (g_sd.lang == SDATA_LANG_RU) ? "ru" : "zh");
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), " native_status=");
    sdata_append_i32(g_snap_buf, sizeof(g_snap_buf), sdata_native_get_status());
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), " native_profile=");
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), sdata_native_get_profile_name());
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), " cds_seq=");
    sdata_append_u32(g_snap_buf, sizeof(g_snap_buf), g_sd.last_cds_seq);
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), " src=wt:");
    sdata_append_u32(g_snap_buf, sizeof(g_snap_buf), (uint32_t)g_sd.tel.ch[SDATA_CH_WT].source);
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), ",oil:");
    sdata_append_u32(g_snap_buf, sizeof(g_snap_buf), (uint32_t)g_sd.tel.ch[SDATA_CH_OIL].source);
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), ",rpm:");
    sdata_append_u32(g_snap_buf, sizeof(g_snap_buf), (uint32_t)g_sd.tel.ch[SDATA_CH_RPM].source);
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), ",v:");
    sdata_append_u32(g_snap_buf, sizeof(g_snap_buf), (uint32_t)g_sd.tel.ch[SDATA_CH_VOLT].source);
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), ",f:");
    sdata_append_u32(g_snap_buf, sizeof(g_snap_buf), (uint32_t)g_sd.tel.ch[SDATA_CH_FUEL].source);
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), ",spd:");
    sdata_append_u32(g_snap_buf, sizeof(g_snap_buf), (uint32_t)g_sd.tel.ch[SDATA_CH_SPD].source);
    sdata_str_append(g_snap_buf, sizeof(g_snap_buf), "\n");
    if (sdata_file_exists(SD_CPL_ROUTE_LOCK) || sdata_file_exists(SD_CPL_ROUTE_LOCK_LEGACY)) {
        sdata_str_append(g_snap_buf, sizeof(g_snap_buf), "carplay_route=ACTIVE\n");
    }
    n = sdata_str_len(g_snap_buf);
    sdata_mutex_unlock(&g_sd_mtx);

    ok = (sdata_file_write_all(g_sd.path_snapshot, (const uint8_t *)g_snap_buf, n) == 0) ? 1 : 0;

    sdata_mutex_lock(&g_sd_mtx);
    if (ok) {
        ++g_sd.snapshots_saved;
        g_sd.hint[0] = '\0';
        sdata_str_append(g_sd.hint, sizeof(g_sd.hint), "Snapshot saved (#");
        sdata_append_u32(g_sd.hint, sizeof(g_sd.hint), g_sd.snapshots_saved);
        sdata_str_append(g_sd.hint, sizeof(g_sd.hint), ")");
    } else {
        sdata_str_copy(g_sd.hint, sizeof(g_sd.hint), "Snapshot write failed");
    }
    sdata_mutex_unlock(&g_sd_mtx);
    push_ui();
}

/* 仅由唯一工作线程 worker_main 访问，放在静态段避免占用 QNX 线程栈 */
static char g_probe_log_line[384];

static void log_probe_hit(uint8_t ecu, const uint8_t *req, size_t req_len,
                          const uint8_t *rsp, size_t rsp_len)
{
    g_probe_log_line[0] = '\0';
    sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), "HIT ecu=0x");
    sdata_append_hex_u8(g_probe_log_line, sizeof(g_probe_log_line), ecu);
    sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " req=");
    sdata_append_hex_bytes(g_probe_log_line, sizeof(g_probe_log_line), req, req_len, '\0');
    sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " len=");
    sdata_append_u32(g_probe_log_line, sizeof(g_probe_log_line), (uint32_t)rsp_len);
    sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " rsp=");
    sdata_append_hex_bytes(g_probe_log_line, sizeof(g_probe_log_line), rsp, (rsp_len > 64u) ? 64u : rsp_len, ' ');
    sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), "\n");
    (void)sdata_file_append_all(g_sd.path_probe_hits, (const uint8_t *)g_probe_log_line, sdata_str_len(g_probe_log_line));
}

static void log_probe_status(uint8_t ecu, const uint8_t *req, size_t req_len,
                             int rc, uint8_t nrc, const uint8_t *rsp, size_t rsp_len)
{
    const char *tag;
    if (rc == 0) {
        log_probe_hit(ecu, req, req_len, rsp, rsp_len);
        return;
    }
    if (rc == 2) {
        if (g_sd.probe_to_logged >= SD_PROBE_TO_LOG_MAX) {
            if (!g_sd.probe_to_cap_logged) {
                static const uint8_t k_sup[] = "TO_SUPPRESSED limit=32 (further timeout logs omitted this session)\n";
                g_sd.probe_to_cap_logged = 1;
                (void)sdata_file_append_all(g_sd.path_probe_hits, k_sup, sizeof(k_sup) - 1u);
            }
            return;
        }
        ++g_sd.probe_to_logged;
    }
    if (rc == 1) tag = "NRC ecu=0x";
    else if (rc == 2) tag = "TO ecu=0x";
    else if (rc == 3) tag = "MERR ecu=0x";
    else tag = "IOERR ecu=0x";
    g_probe_log_line[0] = '\0';
    sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), tag);
    sdata_append_hex_u8(g_probe_log_line, sizeof(g_probe_log_line), ecu);
    sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " req=");
    sdata_append_hex_bytes(g_probe_log_line, sizeof(g_probe_log_line), req, req_len, '\0');
    if (rc == 1) {
        sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " nrc=0x");
        sdata_append_hex_u8(g_probe_log_line, sizeof(g_probe_log_line), nrc);
    } else if (rc == 3) {
        sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " err=0x");
        sdata_append_hex_u8(g_probe_log_line, sizeof(g_probe_log_line), g_sd.moip.most_error);
        sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " info=0x");
        sdata_append_hex_u8(g_probe_log_line, sizeof(g_probe_log_line), g_sd.moip.most_info);
    }
    sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), "\n");
    (void)sdata_file_append_all(g_sd.path_probe_hits, (const uint8_t *)g_probe_log_line, sdata_str_len(g_probe_log_line));
}

static void log_locked_fail_event(const char *tag, uint8_t ch, uint8_t ecu,
                                  const uint8_t *req, size_t req_len,
                                  uint8_t nrc_or_err, uint8_t info,
                                  const uint8_t *rsp, size_t rsp_len)
{
    g_probe_log_line[0] = '\0';
    sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), tag);
    sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " ch=");
    sdata_append_u32(g_probe_log_line, sizeof(g_probe_log_line), (uint32_t)ch);
    sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " ecu=0x");
    sdata_append_hex_u8(g_probe_log_line, sizeof(g_probe_log_line), ecu);
    sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " req=");
    sdata_append_hex_bytes(g_probe_log_line, sizeof(g_probe_log_line), req, req_len, '\0');
    if (rsp && rsp_len > 0u) {
        sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " len=");
        sdata_append_u32(g_probe_log_line, sizeof(g_probe_log_line), (uint32_t)rsp_len);
        sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " rsp=");
        sdata_append_hex_bytes(g_probe_log_line, sizeof(g_probe_log_line), rsp, (rsp_len > 64u) ? 64u : rsp_len, ' ');
    } else if (nrc_or_err != 0u || info != 0u) {
        sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " code=0x");
        sdata_append_hex_u8(g_probe_log_line, sizeof(g_probe_log_line), nrc_or_err);
        if (info != 0u) {
            sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), " info=0x");
            sdata_append_hex_u8(g_probe_log_line, sizeof(g_probe_log_line), info);
        }
    }
    sdata_str_append(g_probe_log_line, sizeof(g_probe_log_line), "\n");
    (void)sdata_file_append_all(g_sd.path_probe_hits, (const uint8_t *)g_probe_log_line, sdata_str_len(g_probe_log_line));
}

typedef struct scan_range {
    uint8_t  ecu;
    uint8_t  svc;
    uint16_t start;
    uint16_t end;
} scan_range_t;

static int is_known_4ecu(uint8_t ecu)
{
    return (ecu == SDATA_ECU_JBE || ecu == SDATA_ECU_KOMBI ||
            ecu == SDATA_ECU_MSV80 || ecu == SDATA_ECU_GS1912) ? 1 : 0;
}

static int is_ecu_online(uint8_t ecu)
{
    if (ecu == SDATA_ECU_JBE)    return g_sd.ecu_online[0];
    if (ecu == SDATA_ECU_KOMBI)  return g_sd.ecu_online[1];
    if (ecu == SDATA_ECU_MSV80)  return g_sd.ecu_online[2];
    if (ecu == SDATA_ECU_GS1912) return g_sd.ecu_online[3];
    return 0;
}

static void discover_real_dids(void)
{
    static const scan_range_t ranges[] = {
        /* DME/DDE (0x12) 通用 OBD-UDS 标准段 */
        { SDATA_ECU_DME,    0x22u, 0xf400u, 0xf460u },
        /* MSV80 (0x12) */
        { SDATA_ECU_MSV80,  0x22u, 0x4000u, 0x403fu },
        { SDATA_ECU_MSV80,  0x22u, 0x5800u, 0x585fu },
        { SDATA_ECU_MSV80,  0x22u, 0x5900u, 0x592fu },
        { SDATA_ECU_MSV80,  0x22u, 0x4200u, 0x421fu },
        { SDATA_ECU_MSV80,  0x22u, 0x4300u, 0x431fu },
        { SDATA_ECU_MSV80,  0x22u, 0x4600u, 0x461fu },
        { SDATA_ECU_MSV80,  0x21u, 0x0000u, 0x003fu },
        /* GS1912 (0x18) */
        { SDATA_ECU_GS1912, 0x21u, 0x0000u, 0x003fu },
        { SDATA_ECU_GS1912, 0x22u, 0x2000u, 0x201fu },
        { SDATA_ECU_GS1912, 0x22u, 0x4000u, 0x401fu },
        /* KOMBI (0x60) */
        { SDATA_ECU_KOMBI,  0x21u, 0x0000u, 0x003fu },
        { SDATA_ECU_KOMBI,  0x22u, 0x1000u, 0x101fu },
        { SDATA_ECU_KOMBI,  0x22u, 0x2000u, 0x201fu },
        { SDATA_ECU_KOMBI,  0x22u, 0xd100u, 0xd11fu },
        /* JBE (0x00) */
        { SDATA_ECU_JBE,    0x21u, 0x0000u, 0x001fu }
    };
    const uint8_t done_mark[3] = { (uint8_t)'O', (uint8_t)'K', (uint8_t)'\n' };
    unsigned ri;
    uint32_t scanned = 0u;
    uint32_t hits = 0u;
    int io_errs = 0;

    /* 默认跳过宽范围扫描，避免新装或手动挡车型开机卡顿；仅在显式创建 enable_wide_scan 文件时执行 */
    if (g_sd.skip_wide_scan ||
        !sdata_file_exists(g_sd.path_enable_wide_scan) ||
        sdata_file_exists(g_sd.path_scan_done)) {
        return;
    }

    for (ri = 0u; ri < (sizeof(ranges) / sizeof(ranges[0])) && !poll_cancelled(); ++ri) {
        uint16_t id;
        int range_to = 0;
        /* 跳过未在线 ECU（如手动挡无 0x18 变速箱电脑），避免盲等超时 */
        if (!is_ecu_online(ranges[ri].ecu)) {
            continue;
        }
        for (id = ranges[ri].start; id <= ranges[ri].end && !poll_cancelled(); ++id) {
            uint8_t req[3];
            size_t req_len;
            uint8_t nrc = 0u;
            int rc;

            if (g_sd.snapshot_req) {
                g_sd.snapshot_req = 0;
                save_snapshot_now();
            }

            if (ranges[ri].svc == 0x22u) {
                req[0] = 0x22u;
                req[1] = (uint8_t)((id >> 8) & 0xffu);
                req[2] = (uint8_t)(id & 0xffu);
                req_len = 3u;
            } else {
                req[0] = 0x21u;
                req[1] = (uint8_t)(id & 0xffu);
                req_len = 2u;
            }

            /* 严格只读白名单校验（仅 0x21 / 0x22） */
            if (!sdata_ecu_addr_allowed(ranges[ri].ecu) || !sdata_diag_allowed(req, req_len)) {
                continue;
            }

            rc = sdata_diag_query(&g_sd.moip, (const sdata_moip_cfg_t *)0, ranges[ri].ecu, req, req_len,
                                  &g_worker_rsp, &nrc, 450u, 700u);
            if (poll_cancelled()) return;
            ++scanned;
            if (rc == 0) {
                io_errs = 0;
                range_to = 0;
                ++hits;
                log_probe_hit(ranges[ri].ecu, req, req_len, g_worker_rsp.bytes, g_worker_rsp.size);
            } else if (rc == 1) {
                io_errs = 0;
                range_to = 0;
            } else if (rc == 2) {
                io_errs = 0;
                ++range_to;
                if (range_to >= 3) {
                    break;
                }
            } else {
                ++io_errs;
                sdata_mutex_lock(&g_sd_mtx);
                g_sd.tel.moip_connected = 0;
                g_sd.tel.moip_state = 4;
                sdata_mutex_unlock(&g_sd_mtx);
                if (io_errs >= 1) {
                    return;
                }
            }

            if ((scanned & 31u) == 0u) {
                sdata_mutex_lock(&g_sd_mtx);
                g_sd.hint[0] = '\0';
                sdata_str_append(g_sd.hint, sizeof(g_sd.hint), "Scanning ECU... (");
                sdata_append_u32(g_sd.hint, sizeof(g_sd.hint), hits);
                sdata_str_append(g_sd.hint, sizeof(g_sd.hint), " hits)");
                sdata_mutex_unlock(&g_sd_mtx);
                push_ui();
            }
            if (id == 0xffffu) break;
        }
    }

    if (!poll_cancelled()) {
        (void)sdata_file_write_all(g_sd.path_scan_done, done_mark, sizeof(done_mark));
        core_log("Initial read-only DID discovery complete");
        sdata_mutex_lock(&g_sd_mtx);
        g_sd.hint[0] = '\0';
        sdata_mutex_unlock(&g_sd_mtx);
        push_ui();
    }
}

static void append_hex_u24(char *dst, size_t cap, uint32_t v)
{
    sdata_append_hex_u8(dst, cap, (uint8_t)((v >> 16) & 0xffu));
    sdata_append_hex_u8(dst, cap, (uint8_t)((v >> 8) & 0xffu));
    sdata_append_hex_u8(dst, cap, (uint8_t)(v & 0xffu));
}

static void log_dme_f150_info(uint32_t idx24, uint8_t vendor)
{
    char msg[96];
    msg[0] = '\0';
    sdata_str_append(msg, sizeof(msg), "DME UDS F150 idx=0x");
    append_hex_u24(msg, sizeof(msg), idx24);
    sdata_str_append(msg, sizeof(msg), " vendor=0x");
    sdata_append_hex_u8(msg, sizeof(msg), vendor);
    if (vendor == SDATA_DME_VENDOR_SIEMENS) {
        sdata_str_append(msg, sizeof(msg), " (Siemens)");
    } else if (vendor == SDATA_DME_VENDOR_BOSCH) {
        sdata_str_append(msg, sizeof(msg), " (Bosch)");
    }
    core_log(msg);
}

#ifdef SDATA_HOST_TEST
#define SD_SETTLE_QNX_MS        200u
#define SD_SETTLE_TCP_MS        200u
#define SD_OPEN_DEADLINE_MS     6000u
#define SD_PROBE_DME_RSP_MS     350u
#define SD_PROBE_DME_PEND_MS    700u
#define SD_PROBE_GW_RSP_MS      300u
#define SD_PROBE_GW_PEND_MS     600u
#define SD_IDENT_RSP_MS         500u
#define SD_IDENT_PEND_MS        1000u
#else
#define SD_SETTLE_QNX_MS        2000u
#define SD_SETTLE_TCP_MS        2000u
#define SD_OPEN_DEADLINE_MS     8000u
#define SD_PROBE_DME_RSP_MS     1500u
#define SD_PROBE_DME_PEND_MS    3000u
#define SD_PROBE_GW_RSP_MS      1000u
#define SD_PROBE_GW_PEND_MS     2000u
#define SD_IDENT_RSP_MS         1500u
#define SD_IDENT_PEND_MS        3000u
#endif

static void append_hex_u16(char *dst, size_t cap, uint16_t v)
{
    sdata_append_hex_u8(dst, cap, (uint8_t)((v >> 8) & 0xffu));
    sdata_append_hex_u8(dst, cap, (uint8_t)(v & 0xffu));
}

/* Called under g_sd_mtx. Only a complete UDS index can supersede an
 * earlier engine identification. An active user map has priority. */
static enum engine_map select_f150_locked(enum engine_map previous, uint8_t vendor,
                                          uint8_t prof, uint32_t index)
{
    if (g_worker_rsp.size < 6u) return previous;
    if (vendor != SDATA_DME_VENDOR_ANY) g_sd.dme_vendor = vendor;
    g_sd.dme_f150_prof = prof;
    g_sd.dme_f150_idx = index;
    return !g_sd.map.loaded_from_file && prof == SDATA_F150_PROF_BOSCH_DIESEL
           ? MAP_DDE7_UDS : MAP_UNIVERSAL;
}

static void recovery_log(const char *msg);

/* A warm MSS60 batch or targeted DDE recheck only queries the engine.
 * Preserve KOMBI on missing replies. No F0 traffic until reconfirmed. */
static void probe_ecu_ident(int mode)
{
    static const uint8_t ecus[4] = {
        SDATA_ECU_JBE, SDATA_ECU_KOMBI, SDATA_ECU_MSV80, SDATA_ECU_GS1912
    };
    static const uint8_t req_1a80[2] = { 0x1au, 0x80u };
    static const uint8_t req_f150[3] = { 0x22u, 0xf1u, 0x50u };
    static const uint8_t req_f190[3] = { 0x22u, 0xf1u, 0x90u };
    unsigned i;
    int online = 0, complete_ident = 0;
    int dme_only = mode != OPEN_FULL;
    int dde_only = mode == RESUME_DDE;
    /* A transient loss of identification on reconnect must not turn a
     * recognized diesel into a gasoline DME. A fresh identity replaces it. */
    enum engine_map selected = g_sd.engine_map;

    sdata_mutex_lock(&g_sd_mtx);
    g_sd.moip.mss60_confirmed = 0u;
    if (dme_only) {
        online = g_sd.ecu_online_count;
        if (!dde_only) {
            online -= g_sd.ecu_online[2];
            g_sd.ecu_online[2] = 0;
        }
    } else {
        g_sd.dde_silent_rounds = 0u;
        g_sd.block_failed_rounds = 0u;
        memset(g_sd.ecu_online, 0, sizeof(g_sd.ecu_online));
        g_sd.ecu_online_count = 0;
    }
    sdata_mutex_unlock(&g_sd_mtx);

    for (i = 0u; i < 4u && !poll_cancelled(); ++i) {
        uint8_t nrc = 0u;
        uint8_t nrc_logged = 0u;
        int used_ident_req = 0; /* 0=1A80, 1=22F150, 2=22F190 */
        int nrc_req_idx = 0;
        int r;
        if (dme_only && ecus[i] != SDATA_ECU_DME) continue;
        r = sdata_diag_query(&g_sd.moip, (const sdata_moip_cfg_t *)0, ecus[i],
                                 req_1a80, sizeof(req_1a80),
                                 &g_worker_rsp, &nrc, SD_IDENT_RSP_MS, SD_IDENT_PEND_MS);
        if (poll_cancelled()) return;
        if (r < 0) {
            sdata_mutex_lock(&g_sd_mtx);
            g_sd.tel.moip_connected = 0;
            g_sd.tel.moip_state = 4;
            sdata_mutex_unlock(&g_sd_mtx);
            break;
        }
        if (ecus[i] == SDATA_ECU_DME && r == 0 &&
            (g_worker_rsp.size == 31u || g_worker_rsp.size == 60u) &&
            sdata_extract_1a80_vendor(g_worker_rsp.bytes, g_worker_rsp.size) != SDATA_DME_VENDOR_ANY)
            complete_ident = 1;
        if (dde_only && !complete_ident) {
            recovery_log("Engine recheck: no complete 1A80 reply");
            break;
        }
        /* A targeted DDE recheck can only enable the known KWP profile.
         * Revoke the old map on a conflicting complete identity, without
         * entering another engine's protocol on this connection. */
        if (dde_only && !sdata_is_dde7_kwp(g_worker_rsp.bytes, g_worker_rsp.size)) {
            selected = MAP_UNIVERSAL;
            break;
        }
        if (r == 1) {
            nrc_logged = nrc;
            nrc_req_idx = 0;
        }
        if (!dme_only && (r == 1 || r == 2 || (r == 3 && ecus[i] == SDATA_ECU_DME)) && !poll_cancelled()) {
            /* 兼容后期 F 系纯 UDS ECU：1A 80 返回 NRC 或静默超时时优先发只读 22 F1 50 识别 */
            uint8_t nrc2 = 0u;
            int r2 = sdata_diag_query(&g_sd.moip, (const sdata_moip_cfg_t *)0, ecus[i],
                                      req_f150, sizeof(req_f150),
                                      &g_worker_rsp, &nrc2, SD_IDENT_RSP_MS, SD_IDENT_PEND_MS);
            if (poll_cancelled()) return;
            if (r2 < 0) {
                sdata_mutex_lock(&g_sd_mtx);
                g_sd.tel.moip_connected = 0;
                g_sd.tel.moip_state = 4;
                sdata_mutex_unlock(&g_sd_mtx);
                break;
            }
            if (r2 == 0) {
                r = 0;
                used_ident_req = 1;
            } else {
                if (r2 == 1 && (r == 2 || r == 3)) {
                    r = 1;
                    nrc_logged = nrc2;
                    nrc_req_idx = 1;
                }
                if (!poll_cancelled()) {
                    uint8_t nrc3 = 0u;
                    int r3 = sdata_diag_query(&g_sd.moip, (const sdata_moip_cfg_t *)0, ecus[i],
                                              req_f190, sizeof(req_f190),
                                              &g_worker_rsp, &nrc3, SD_IDENT_RSP_MS, SD_IDENT_PEND_MS);
                    if (poll_cancelled()) return;
                    if (r3 < 0) {
                        sdata_mutex_lock(&g_sd_mtx);
                        g_sd.tel.moip_connected = 0;
                        g_sd.tel.moip_state = 4;
                        sdata_mutex_unlock(&g_sd_mtx);
                        break;
                    }
                    if (r3 == 0) {
                        r = 0;
                        used_ident_req = 2;
                    } else if (r3 == 1 && (r == 2 || r == 3)) {
                        r = 1;
                        nrc_logged = nrc3;
                        nrc_req_idx = 2;
                    }
                }
            }
        }
        if (r == 0 || r == 1) {
            uint8_t detected_vendor = SDATA_DME_VENDOR_ANY;
            uint8_t f150_prof = SDATA_F150_PROF_NONE;
            uint32_t f150_idx = 0u;
            sdata_mutex_lock(&g_sd_mtx);
            if (!g_sd.ecu_online[i]) ++online;
            g_sd.ecu_online[i] = 1;
            if (r == 0) {
                /* F190 confirms reachability. Keep its identifier out of snapshots and logs. */
                if (used_ident_req == 2 && g_worker_rsp.size > 3u) g_worker_rsp.size = 3u;
                sdata_telemetry_set_ecu_ident(&g_sd.tel, ecus[i], g_worker_rsp.bytes, g_worker_rsp.size);
                if (ecus[i] == SDATA_ECU_DME && used_ident_req == 0) {
                    detected_vendor = sdata_extract_1a80_vendor(g_worker_rsp.bytes, g_worker_rsp.size);
                    if (detected_vendor != SDATA_DME_VENDOR_ANY) g_sd.dme_vendor = detected_vendor;
                    if ((!g_sd.map.loaded_from_file || g_sd.stock_s65_template) &&
                        sdata_is_mss60_s65(g_worker_rsp.bytes, g_worker_rsp.size)) {
                        selected = MAP_MSS60;
                        g_sd.moip.mss60_confirmed = 1u;
                    } else if (!g_sd.map.loaded_from_file &&
                        (detected_vendor != SDATA_DME_VENDOR_ANY || selected == MAP_MSS60) &&
                        (g_worker_rsp.size == 31u || g_worker_rsp.size == 60u)) {
                        if (selected != MAP_DDE7_UDS || detected_vendor != SDATA_DME_VENDOR_BOSCH)
                            selected = MAP_UNIVERSAL;
                        if (sdata_is_dde606_m57(g_worker_rsp.bytes, g_worker_rsp.size)) selected = MAP_DDE606;
                        else if (sdata_is_dde7_kwp(g_worker_rsp.bytes, g_worker_rsp.size)) selected = MAP_DDE7_KWP;
                        else if (sdata_is_n62_tue2(g_worker_rsp.bytes, g_worker_rsp.size)) selected = MAP_N62;
                    }
                } else if (ecus[i] == SDATA_ECU_DME && used_ident_req == 1) {
                    detected_vendor = sdata_extract_f150_dme_info(g_worker_rsp.bytes, g_worker_rsp.size,
                                                                  &f150_idx, &f150_prof);
                    selected = select_f150_locked(selected, detected_vendor, f150_prof, f150_idx);
                }
            }
            sdata_mutex_unlock(&g_sd_mtx);
            if (r == 1 && !g_sd.hits_logged) {
                const uint8_t *lreq = (nrc_req_idx == 1) ? req_f150
                                    : ((nrc_req_idx == 2) ? req_f190 : req_1a80);
                size_t lreq_len = (nrc_req_idx == 0) ? sizeof(req_1a80) : sizeof(req_f150);
                log_probe_status(ecus[i], lreq, lreq_len, r, nrc_logged, (const uint8_t *)0, 0u);
            }
            if (r == 0 && !g_sd.hits_logged) {
                if (used_ident_req == 1) {
                    log_probe_hit(ecus[i], req_f150, sizeof(req_f150), g_worker_rsp.bytes, g_worker_rsp.size);
                    if (ecus[i] == SDATA_ECU_DME) {
                        log_dme_f150_info(f150_idx, detected_vendor);
                    }
                } else if (used_ident_req == 2) {
                    log_probe_hit(ecus[i], req_f190, sizeof(req_f190), g_worker_rsp.bytes, g_worker_rsp.size);
                } else {
                    log_probe_hit(ecus[i], req_1a80, sizeof(req_1a80), g_worker_rsp.bytes, g_worker_rsp.size);
                    if (ecus[i] == SDATA_ECU_DME && detected_vendor != SDATA_DME_VENDOR_ANY) {
                        if (detected_vendor == SDATA_DME_VENDOR_BOSCH) {
                            core_log("DME vendor=0x08 (Bosch)");
                        } else if (detected_vendor == SDATA_DME_VENDOR_SIEMENS) {
                            core_log("DME vendor=0x04 (Siemens)");
                        } else {
                            char vmsg[32];
                            vmsg[0] = '\0';
                            sdata_str_append(vmsg, sizeof(vmsg), "DME vendor=0x");
                            sdata_append_hex_u8(vmsg, sizeof(vmsg), detected_vendor);
                            core_log(vmsg);
                        }
                    }
                }
            }
            /* A Bosch 1A80 vendor byte cannot distinguish a gasoline DME
             * from an F-series DDE, even on the default F7 tester. */
            if (!dme_only && ecus[i] == SDATA_ECU_DME && r == 0 && used_ident_req == 0 &&
                (selected == MAP_UNIVERSAL || selected == MAP_DDE7_UDS) &&
                (detected_vendor == SDATA_DME_VENDOR_ANY || g_sd.moip.tester != SDATA_MOIP_DEFAULT_TESTER ||
                 (detected_vendor == SDATA_DME_VENDOR_BOSCH && !g_sd.map.loaded_from_file)) &&
                !poll_cancelled()) {
                uint8_t nrc_f = 0u;
                int rf = sdata_diag_query(&g_sd.moip, (const sdata_moip_cfg_t *)0, ecus[i],
                                          req_f150, sizeof(req_f150),
                                          &g_worker_rsp, &nrc_f, SD_IDENT_RSP_MS, SD_IDENT_PEND_MS);
                if (poll_cancelled()) return;
                if (rf < 0) {
                    sdata_mutex_lock(&g_sd_mtx);
                    g_sd.tel.moip_connected = 0;
                    g_sd.tel.moip_state = 4;
                    sdata_mutex_unlock(&g_sd_mtx);
                    break;
                }
                if (rf == 0) {
                    uint8_t fv = sdata_extract_f150_dme_info(g_worker_rsp.bytes, g_worker_rsp.size,
                                                             &f150_idx, &f150_prof);
                    sdata_mutex_lock(&g_sd_mtx);
                    selected = select_f150_locked(selected, fv, f150_prof, f150_idx);
                    sdata_mutex_unlock(&g_sd_mtx);
                    if (!g_sd.hits_logged) {
                        log_probe_hit(ecus[i], req_f150, sizeof(req_f150), g_worker_rsp.bytes, g_worker_rsp.size);
                        log_dme_f150_info(f150_idx, fv);
                    }
                }
            }
        }
    }
    sdata_mutex_lock(&g_sd_mtx);
    g_sd.ecu_online_count = online;
    if (g_sd.stock_s65_template && selected != MAP_MSS60) selected = MAP_UNIVERSAL;
    if (selected == MAP_MSS60 && !g_sd.moip.mss60_confirmed) {
        g_sd.mss60_ident_ms = sdata_clock_ms();
        g_sd.tel.ch[SDATA_CH_RPM].valid = 0;
        g_sd.tel.ch[SDATA_CH_WT].valid = 0;
        g_sd.tel.ch[SDATA_CH_OIL].valid = 0;
    }
    if ((!g_sd.map.loaded_from_file || g_sd.stock_s65_template) && selected != g_sd.engine_map) {
        /* Locks are indexes into the previous map. Invalidate them and
         * the previous engine values together, including any CDS fallback. */
        if (!g_sd.ru_en_only && (selected == MAP_N62 || g_sd.engine_map == MAP_N62) &&
            !sdata_file_exists(g_sd.path_lang_cfg))
            g_sd.lang = selected == MAP_N62 ? SDATA_LANG_EN : SDATA_LANG_ZH;
        switch (selected) {
        case MAP_N62:      sdata_pid_map_load_n62_tue2(&g_sd.map); break;
        case MAP_DDE606:   sdata_pid_map_load_dde606(&g_sd.map); break;
        case MAP_DDE7_KWP: sdata_pid_map_load_dde7_kwp(&g_sd.map); break;
        case MAP_DDE7_UDS: sdata_pid_map_load_dde7_uds(&g_sd.map); break;
        case MAP_MSS60:    sdata_pid_map_load_mss60_s65(&g_sd.map); break;
        default:
            if (g_sd.stock_s65_template) memcpy(&g_sd.map, &g_s65_template, sizeof(g_sd.map));
            else sdata_pid_map_load_universal_autoprobe(&g_sd.map);
            break;
        }
        if (selected != MAP_UNIVERSAL && selected != MAP_DDE7_UDS) {
            g_sd.dme_f150_prof = SDATA_F150_PROF_NONE;
            g_sd.dme_f150_idx = 0u;
        }
        sdata_autoprobe_reset(&g_sd.ap);
        for (i = 0u; i < SDATA_CH_COUNT; ++i) {
            if (i == SDATA_CH_WT || i == SDATA_CH_OIL || i == SDATA_CH_RPM || i == SDATA_CH_SPD)
                memset(&g_sd.tel.ch[i], 0, sizeof(g_sd.tel.ch[i]));
        }
        g_sd.engine_map = selected;
        g_sd.hits_logged = 0;
        if (dde_only) g_sd.retrying = 0u;
    }
    sdata_mutex_unlock(&g_sd_mtx);
    /* A gateway reply, NRC, VIN or short identity is not a DDE identity.
     * Check once after startup, then back off across background batches. */
    g_sd.dde_ident_ms = sdata_clock_ms();
    g_sd.dde_ident_delay = !complete_ident && !g_sd.map.loaded_from_file &&
        selected == MAP_UNIVERSAL && g_sd.dme_f150_prof == SDATA_F150_PROF_NONE
        ? (dde_only ? SD_REOPEN_COOLDOWN_MS : SD_LATE_IDENT_MS) : 0u;
    if (dde_only) {
        if (complete_ident)
            recovery_log(selected == MAP_DDE7_KWP ? "DDE7 KWP confirmed on recheck, retrying 2C10"
                                                   : "Engine recheck: not a supported DDE7 KWP identity");
        return;
    }
    if (g_sd.moip.mss60_confirmed && !g_sd.hits_logged)
        core_log("MSS60 S65 matched, F0 RPM=5800 WT=5802 OIL=581C");
    if (selected == MAP_N62 && !g_sd.hits_logged)
        core_log("N62_TUE2 matched, 224000 coolant and RPM only");
    if (selected == MAP_DDE7_KWP && !g_sd.hits_logged)
        core_log("DDE7 KWP matched, using 2C10 measurement profile");
    if (selected == MAP_DDE7_UDS && !g_sd.hits_logged)
        core_log("DDE7 UDS matched, standard F4 measurements only");
    if (selected == MAP_DDE606 && !g_sd.hits_logged)
        core_log("M57 DDE606 matched, using 2C10 measurement profile");

    /* 连接成功后单次记录 3 项只读电压诊断候选原始响应（仅记录日志，不参与自动锁定） */
    if (!dme_only && !g_sd.hits_logged && !poll_cancelled()) {
        static const uint8_t vreq_dme[3]   = { 0x22u, 0xf4u, 0x42u };
        static const uint8_t vreq_kombi[2] = { 0x21u, 0x21u };
        static const uint8_t vreq_cic[3]   = { 0x22u, 0x17u, 0x0cu };
        struct {
            uint8_t        ecu;
            uint8_t        req_len;
            uint8_t        need_kombi_online;
            const uint8_t *req;
        } vprobes[3];
        unsigned vi;

        /* 将最可能被老网关拒路由的 0x63 放在最后，降低干扰 */
        vprobes[0].ecu = SDATA_ECU_DME;   vprobes[0].req_len = 3u; vprobes[0].need_kombi_online = 0u; vprobes[0].req = vreq_dme;
        vprobes[1].ecu = SDATA_ECU_KOMBI; vprobes[1].req_len = 2u; vprobes[1].need_kombi_online = 1u; vprobes[1].req = vreq_kombi;
        vprobes[2].ecu = SDATA_ECU_CIC;   vprobes[2].req_len = 3u; vprobes[2].need_kombi_online = 0u; vprobes[2].req = vreq_cic;

        for (vi = 0u; vi < 3u && !poll_cancelled(); ++vi) {
            uint8_t nrc = 0u;
            int rv;
            if ((selected == MAP_N62 || selected == MAP_MSS60) && vprobes[vi].ecu == SDATA_ECU_DME) continue;
            if (vprobes[vi].need_kombi_online && !is_ecu_online(SDATA_ECU_KOMBI)) {
                continue;
            }
            if (!sdata_ecu_addr_allowed(vprobes[vi].ecu) ||
                !sdata_diag_allowed(vprobes[vi].req, (size_t)vprobes[vi].req_len)) {
                continue;
            }
            rv = sdata_diag_query(&g_sd.moip, (const sdata_moip_cfg_t *)0,
                                  vprobes[vi].ecu, vprobes[vi].req, (size_t)vprobes[vi].req_len,
                                  &g_worker_rsp, &nrc, 400u, 900u);
            if (poll_cancelled()) return;
            if (rv == 3) {
                /* 单次 MOST FBlock Error (如某网关不支持 0x63 路由)：仅记录日志，不断开健康连接 */
                log_probe_status(vprobes[vi].ecu, vprobes[vi].req, (size_t)vprobes[vi].req_len,
                                 rv, nrc, (const uint8_t *)0, 0u);
                continue;
            }
            if (rv < 0) {
                log_probe_status(vprobes[vi].ecu, vprobes[vi].req, (size_t)vprobes[vi].req_len,
                                 rv, nrc, (const uint8_t *)0, 0u);
                sdata_mutex_lock(&g_sd_mtx);
                g_sd.tel.moip_connected = 0;
                g_sd.tel.moip_state = 4;
                sdata_mutex_unlock(&g_sd_mtx);
                break;
            }
            log_probe_status(vprobes[vi].ecu, vprobes[vi].req, (size_t)vprobes[vi].req_len,
                             rv, nrc, g_worker_rsp.bytes, g_worker_rsp.size);
        }
    }
}

static void log_registry_06_once(const sdata_moip_t *m)
{
    char msg[240];
    uint8_t k;
    uint8_t count;
    int has_dev = 0;

    if (!m || g_sd.reg_logged) return;
    g_sd.reg_logged = 1;

    count = m->reg_tester_count;
    if (count > 32u) count = 32u;

    /* 第一行严格保留兼容格式: MOIP registry 06: 10 36 60 63 F0 F2 FA */
    msg[0] = '\0';
    sdata_str_append(msg, sizeof(msg), "MOIP registry 06:");
    if (count == 0u) {
        sdata_str_append(msg, sizeof(msg), " NONE");
    } else {
        for (k = 0u; k < count; ++k) {
            sdata_append_char(msg, sizeof(msg), ' ');
            sdata_append_hex_u8(msg, sizeof(msg), m->reg_testers[k]);
            if (sdata_moip_find_tester_dev_id(m, m->reg_testers[k]) != 0u) {
                has_dev = 1;
            }
        }
    }
    core_log(msg);

    /* 第二行追加各 06/xx 对应的 DeviceID 与本机地址，每开机仅输出 1 次 */
    if (has_dev || m->device_id != 0u || m->real_device_id != 0u) {
        msg[0] = '\0';
        sdata_str_append(msg, sizeof(msg), "MOIP reg06 dev:");
        for (k = 0u; k < count; ++k) {
            uint16_t did = sdata_moip_find_tester_dev_id(m, m->reg_testers[k]);
            sdata_append_char(msg, sizeof(msg), ' ');
            sdata_append_hex_u8(msg, sizeof(msg), m->reg_testers[k]);
            if (did != 0u) {
                sdata_append_char(msg, sizeof(msg), '@');
                append_hex_u16(msg, sizeof(msg), did);
            }
        }
        sdata_str_append(msg, sizeof(msg), " (self=");
        append_hex_u16(msg, sizeof(msg), m->device_id);
        sdata_str_append(msg, sizeof(msg), " real=");
        append_hex_u16(msg, sizeof(msg), m->real_device_id);
        sdata_append_char(msg, sizeof(msg), ')');
        core_log(msg);
    }
}

static void log_moip_raw_traces_once(const sdata_moip_t *m, uint8_t tester)
{
    uint8_t i;
    if (!m || m->raw_trace_count == 0u || g_sd.raw_trace_logged) return;
    g_sd.raw_trace_logged = 1u;
    for (i = 0u; i < m->raw_trace_count && i < 4u; ++i) {
        const sdata_moip_raw_trace_t *tr = &m->raw_traces[i];
        char msg[160];
        uint8_t b, lim = tr->saved_len;
        if (lim > 16u) lim = 16u;
        msg[0] = '\0';
        sdata_str_append(msg, sizeof(msg), "MOIP raw[");
        sdata_append_u32(msg, sizeof(msg), (uint32_t)i);
        sdata_str_append(msg, sizeof(msg), "] tester=0x");
        sdata_append_hex_u8(msg, sizeof(msg), tester);
        sdata_str_append(msg, sizeof(msg), " len=");
        sdata_append_u32(msg, sizeof(msg), (uint32_t)tr->total_len);
        sdata_str_append(msg, sizeof(msg), ":");
        for (b = 0u; b < lim; ++b) {
            sdata_append_char(msg, sizeof(msg), ' ');
            sdata_append_hex_u8(msg, sizeof(msg), tr->bytes[b]);
        }
        core_log(msg);
    }
}

static void log_tester_silent_msg(uint8_t tester, const sdata_moip_t *m, int has_more)
{
    char smsg[96];
    smsg[0] = '\0';
    sdata_str_append(smsg, sizeof(smsg), "Tester 0x");
    sdata_append_hex_u8(smsg, sizeof(smsg), tester);
    sdata_str_append(smsg, sizeof(smsg), " silent (merr=0x");
    sdata_append_hex_u8(smsg, sizeof(smsg), m ? m->most_error : 0u);
    sdata_append_char(smsg, sizeof(smsg), '/');
    sdata_append_hex_u8(smsg, sizeof(smsg), m ? m->most_info : 0u);
    sdata_str_append(smsg, sizeof(smsg), " raw=");
    sdata_append_u32(smsg, sizeof(smsg), m ? (uint32_t)m->raw_trace_count : 0u);
    sdata_append_char(smsg, sizeof(smsg), ')');
    if (has_more) {
        sdata_str_append(smsg, sizeof(smsg), ", trying next");
    }
    core_log(smsg);
}

static int u8_in_list(const uint8_t *arr, uint8_t cnt, uint8_t val)
{
    uint8_t k;
    for (k = 0u; k < cnt; ++k) {
        if (arr[k] == val) return 1;
    }
    return 0;
}

static uint8_t build_tester_candidates(uint8_t cached, const uint8_t *reg, uint8_t reg_cnt, uint8_t out[32])
{
    static const uint8_t k_pref[5] = { 0xf7u, 0xfau, 0xf4u, 0xf0u, 0xf2u };
    uint8_t n = 0u;
    uint8_t k;

    if (!reg || reg_cnt == 0u) return 0u;

    if (cached >= 0xe0u && cached <= 0xfeu && u8_in_list(reg, reg_cnt, cached)) {
        out[n++] = cached;
    }
    for (k = 0u; k < 5u && n < 32u; ++k) {
        uint8_t t = k_pref[k];
        if (u8_in_list(reg, reg_cnt, t) && !u8_in_list(out, n, t)) {
            out[n++] = t;
        }
    }
    for (k = 0u; k < reg_cnt && n < 32u; ++k) {
        uint8_t t = reg[k];
        if (t >= 0xe0u && t <= 0xfeu && !u8_in_list(out, n, t)) {
            out[n++] = t;
        }
    }
    return n;
}

/* 返回: 2=命中 0x12 (DME), 1=命中 0x40/0x10 备选网关, 0=全静音, -1=传输断开/退出 */
static int probe_tester_route(uint8_t *out_hit_ecu, uint16_t *out_tx_dev_id)
{
    static const uint8_t req_1a80[2] = { 0x1au, 0x80u };
    static const uint8_t req_f150[3] = { 0x22u, 0xf1u, 0x50u };
    static const uint8_t req_f190[3] = { 0x22u, 0xf1u, 0x90u };
    static const struct {
        uint8_t  ecu;
        uint8_t  req_kind;
        uint8_t  score;
        uint32_t rsp_ms;
        uint32_t pend_ms;
    } steps[] = {
        { SDATA_ECU_DME, 0u, 2u, SD_PROBE_DME_RSP_MS, SD_PROBE_DME_PEND_MS }, /* 0x12 1A 80 */
        { SDATA_ECU_DME, 1u, 2u, SD_PROBE_DME_RSP_MS, SD_PROBE_DME_PEND_MS }, /* 0x12 22 F1 50 */
        { SDATA_ECU_DME, 2u, 2u, SD_PROBE_DME_RSP_MS, SD_PROBE_DME_PEND_MS }, /* F10 route only */
        { 0x40u,         1u, 1u, SD_PROBE_GW_RSP_MS,  SD_PROBE_GW_PEND_MS  }, /* 0x40 CAS 22 F1 50 */
        { 0x10u,         1u, 1u, SD_PROBE_GW_RSP_MS,  SD_PROBE_GW_PEND_MS  }  /* 0x10 ZGW 22 F1 50 */
    };
    unsigned s;

    if (out_hit_ecu) *out_hit_ecu = 0u;
    if (out_tx_dev_id) *out_tx_dev_id = 0u;

    for (s = 0u; s < sizeof(steps) / sizeof(steps[0]); ++s) {
        uint8_t nrc = 0u;
        const uint8_t *req = steps[s].req_kind == 2u ? req_f190 :
                             (steps[s].req_kind ? req_f150 : req_1a80);
        size_t req_len = steps[s].req_kind ? sizeof(req_f150) : sizeof(req_1a80);
        int rc;
        if (poll_cancelled()) return -1;
        rc = sdata_diag_query(&g_sd.moip, (const sdata_moip_cfg_t *)0,
                              steps[s].ecu, req, req_len,
                              &g_worker_rsp, &nrc, steps[s].rsp_ms, steps[s].pend_ms);
        if (poll_cancelled()) return -1;
        if (rc < 0) return -1;
        if (rc == 0 || rc == 1) {
            if (out_hit_ecu) *out_hit_ecu = steps[s].ecu;
            if (out_tx_dev_id) *out_tx_dev_id = g_sd.moip.tx_dev_id;
            return (int)steps[s].score;
        }
    }

    /* 第二轮（仅 GMTP 远端节点兜底）：当 b[4..5]=00 00 全静音时，尝试注册表里该 06/xx 对应的远端 DeviceID */
    if (g_sd.moip.proto_gmtp && g_sd.moip.tx_dev_id == 0u) {
        uint16_t reg_dev = sdata_moip_find_tester_dev_id(&g_sd.moip, g_sd.moip.tester);
        if (reg_dev != 0u && reg_dev != g_sd.moip.device_id && reg_dev != g_sd.moip.real_device_id) {
            static const struct {
                uint8_t  ecu;
                uint8_t  score;
                uint32_t rsp_ms;
                uint32_t pend_ms;
            } dev_steps[2] = {
                { SDATA_ECU_DME, 2u, SD_PROBE_DME_RSP_MS, SD_PROBE_DME_PEND_MS },
                { 0x10u,         1u, SD_PROBE_GW_RSP_MS,  SD_PROBE_GW_PEND_MS  }
            };
            g_sd.moip.tx_dev_id = reg_dev;
            for (s = 0u; s < 2u; ++s) {
                uint8_t nrc = 0u;
                int rc;
                if (poll_cancelled()) {
                    g_sd.moip.tx_dev_id = 0u;
                    return -1;
                }
                rc = sdata_diag_query(&g_sd.moip, (const sdata_moip_cfg_t *)0,
                                      dev_steps[s].ecu, req_f150, sizeof(req_f150),
                                      &g_worker_rsp, &nrc, dev_steps[s].rsp_ms, dev_steps[s].pend_ms);
                if (poll_cancelled()) return -1;
                if (rc < 0) {
                    g_sd.moip.tx_dev_id = 0u;
                    return -1;
                }
                if (rc == 0 || rc == 1) {
                    if (out_hit_ecu) *out_hit_ecu = dev_steps[s].ecu;
                    if (out_tx_dev_id) *out_tx_dev_id = reg_dev;
                    return (int)dev_steps[s].score;
                }
            }
            g_sd.moip.tx_dev_id = 0u;
        }
    }
    return 0;
}

static void mark_session_connected(const sdata_moip_cfg_t *cfg, int use_qnx_chan,
                                   uint8_t tester, uint8_t route_ecu,
                                   uint16_t tx_dev_id, int cache_it)
{
    uint32_t now_ms = sdata_clock_ms();
    int do_log = 0;
    sdata_mutex_lock(&g_sd_mtx);
    g_sd.tel.moip_state = 2;
    g_sd.tel.moip_connected = 1;
    g_sd.tel.moip_tester = tester;
    g_sd.route_hit_ecu = route_ecu;
    if (cache_it && tester >= 0xe0u && tester <= 0xfeu) {
        g_sd.cached_tester = tester;
        g_sd.cached_tx_dev_id = tx_dev_id;
    }
    g_sd.consec_io_errs = 0;
    g_sd.consec_most_errs = 0;
    g_sd.silent_rounds = 0u;
    g_sd.f303_oil_defined = 0;
    /* 仅原生 QNX 通道成功时清零 qnx_open_fails；TCP 回退成功后绝不盲清，避免重连空等 */
    if (use_qnx_chan) {
        g_sd.qnx_open_fails = 0u;
    }
    g_sd.hint[0] = '\0';
    if (!g_sd.conn_log_valid || (uint32_t)(now_ms - g_sd.last_conn_log_ms) >= 60000u) {
        g_sd.conn_log_valid = 1;
        g_sd.last_conn_log_ms = now_ms;
        do_log = 1;
    }
    sdata_mutex_unlock(&g_sd_mtx);
    (void)cfg;
    if (do_log) {
        char msg[128];
        msg[0] = '\0';
        sdata_str_append(msg, sizeof(msg),
                         use_qnx_chan ? "Connected via native mtp03 tester=0x"
                                      : "Connected via TCP MOIP 1.2 tester=0x");
        sdata_append_hex_u8(msg, sizeof(msg), tester);
        if (route_ecu != 0u || g_sd.route_hit_ecu != 0u) {
            sdata_str_append(msg, sizeof(msg), " (route=0x");
            sdata_append_hex_u8(msg, sizeof(msg), route_ecu);
            sdata_append_char(msg, sizeof(msg), ')');
        }
        if (tx_dev_id != 0u) {
            sdata_str_append(msg, sizeof(msg), " dev=0x");
            append_hex_u16(msg, sizeof(msg), tx_dev_id);
        }
        core_log(msg);
    }
}

static int open_transport(const sdata_moip_cfg_t *cfg)
{
#ifdef SDATA_HOST_TEST
    /* Use a second loopback server to model mtp03 independently of TCP MOIP. */
    sdata_moip_cfg_t simulated;
    if (cfg->use_qnx_channel && g_test_cfg.native_port) {
        simulated = *cfg;
        simulated.use_qnx_channel = 0;
        simulated.port = g_test_cfg.native_port;
        cfg = &simulated;
    }
#endif
    return sdata_moip_open(&g_sd.moip, cfg, sdata_clock_ms() + SD_OPEN_DEADLINE_MS);
}

static int try_open_with_mode(sdata_moip_cfg_t *out_cfg, int use_qnx_chan, uint16_t port, int max_testers)
{
    sdata_moip_cfg_t cfg;
    uint8_t first_t;
    uint8_t reg_all[32];
    uint8_t reg_cnt = 0u;
    uint8_t cands[32];
    uint8_t cand_n = 0u;
    uint8_t tried[32];
    uint8_t tried_n = 0u;
    uint8_t first_open_tester = 0u;
    uint8_t best_l1_tester = 0u;
    uint8_t best_l1_ecu = 0u;
    uint16_t best_l1_tx_dev_id = 0u;
    uint8_t cur_tester;
    int cur_open = 0;
    int rc;
    unsigned ci;

    if (poll_cancelled()) return -1;
    first_t = (g_sd.cached_tester >= 0xe0u && g_sd.cached_tester <= 0xfeu)
                  ? g_sd.cached_tester
                  : SDATA_MOIP_DEFAULT_TESTER;

    memset(&cfg, 0, sizeof(cfg));
    cfg.port = port;
    cfg.tester = first_t;
    cfg.use_qnx_channel = use_qnx_chan;
    cfg.qnx_rx_name = "mtp03-out";
    cfg.qnx_tx_name = "mtp03-in";
    cfg.settle_ms = use_qnx_chan ? SD_SETTLE_QNX_MS : SD_SETTLE_TCP_MS;
    /* 无缓存时允许首会话收到完整快照后直接切至首选 06/xx，消除多余 close+reopen 竞态 */
    cfg.auto_pick_preferred = (g_sd.cached_tester == 0u && max_testers > 1) ? 1 : 0;

    sdata_mutex_lock(&g_sd_mtx);
    g_sd.tel.moip_state = 1;
    g_sd.tel.moip_connected = 0;
    g_sd.tel.moip_tester = first_t;
    sdata_mutex_unlock(&g_sd_mtx);
    push_ui();

    rc = open_transport(&cfg);
    if (rc == -2) {
        sdata_mutex_lock(&g_sd_mtx);
        g_sd.tel.moip_state = 3;
        sdata_mutex_unlock(&g_sd_mtx);
        return -1;
    }
    if (rc != 0 && rc != -3) {
        return -1;
    }

    reg_cnt = g_sd.moip.reg_tester_count;
    if (reg_cnt > 32u) reg_cnt = 32u;
    if (reg_cnt > 0u) memcpy(reg_all, g_sd.moip.reg_testers, reg_cnt);
    log_registry_06_once(&g_sd.moip);

    cand_n = build_tester_candidates(g_sd.cached_tester, reg_all, reg_cnt, cands);
    if (max_testers > 0 && (int)cand_n > max_testers) {
        cand_n = (uint8_t)max_testers;
    }

    cur_tester = first_t;
    cur_open = (rc == 0) ? 1 : 0;
    if (cur_open) {
        uint8_t hit_ecu = 0u;
        uint16_t hit_dev = 0u;
        int score;

        cur_tester = g_sd.moip.tester;
        cfg.tester = cur_tester;
        first_open_tester = cur_tester;
        sdata_mutex_lock(&g_sd_mtx);
        g_sd.tel.moip_tester = cur_tester;
        sdata_mutex_unlock(&g_sd_mtx);

        if (g_sd.moip.proto_gmtp && g_sd.cached_tester != 0u && cur_tester == g_sd.cached_tester && g_sd.cached_tx_dev_id != 0u) {
            g_sd.moip.tx_dev_id = g_sd.cached_tx_dev_id;
        }

        score = probe_tester_route(&hit_ecu, &hit_dev);
        tried[tried_n++] = cur_tester;
        if (first_t != cur_tester && tried_n < 32u) {
            tried[tried_n++] = first_t;
        }
        if (score == 2) {
            *out_cfg = cfg;
            mark_session_connected(&cfg, use_qnx_chan, cur_tester, hit_ecu, hit_dev, 1);
            return 0;
        }
        if (score == 1) {
            best_l1_tester = cur_tester;
            best_l1_ecu = hit_ecu;
            best_l1_tx_dev_id = hit_dev;
        }
        if (score < 0 && poll_cancelled()) {
            sdata_moip_close(&g_sd.moip);
            return -1;
        }
        {
            int has_more = 0;
            for (ci = 0u; ci < (unsigned)cand_n; ++ci) {
                if (!u8_in_list(tried, tried_n, cands[ci])) {
                    has_more = 1;
                    break;
                }
            }
            if (score == 0) {
                log_moip_raw_traces_once(&g_sd.moip, cur_tester);
                log_tester_silent_msg(cur_tester, &g_sd.moip, has_more);
            }
            if (!has_more) {
                *out_cfg = cfg;
                mark_session_connected(&cfg, use_qnx_chan, cur_tester, hit_ecu, hit_dev, 0);
                return 0;
            }
            sdata_moip_close(&g_sd.moip);
            cur_open = 0;
        }
    } else {
        /* first_t 返回 -3 (未在注册表)，记入已尝试列表 */
        tried[tried_n++] = first_t;
    }

    for (ci = 0u; ci < (unsigned)cand_n && !poll_cancelled(); ++ci) {
        uint8_t cand = cands[ci];
        uint8_t hit_ecu = 0u;
        uint16_t hit_dev = 0u;
        int score;
        int has_more = 0;
        unsigned cj;

        if (u8_in_list(tried, tried_n, cand)) continue;
        if (tried_n < 32u) tried[tried_n++] = cand;

        memset(&cfg, 0, sizeof(cfg));
        cfg.port = port;
        cfg.tester = cand;
        cfg.use_qnx_channel = use_qnx_chan;
        cfg.qnx_rx_name = "mtp03-out";
        cfg.qnx_tx_name = "mtp03-in";
        cfg.settle_ms = use_qnx_chan ? SD_SETTLE_QNX_MS : SD_SETTLE_TCP_MS;

        sdata_mutex_lock(&g_sd_mtx);
        g_sd.tel.moip_state = 1;
        g_sd.tel.moip_connected = 0;
        g_sd.tel.moip_tester = cand;
        sdata_mutex_unlock(&g_sd_mtx);
        push_ui();

        rc = open_transport(&cfg);
        if (rc == -2) {
            sdata_mutex_lock(&g_sd_mtx);
            g_sd.tel.moip_state = 3;
            sdata_mutex_unlock(&g_sd_mtx);
            return -1;
        }
        if (rc != 0) {
            continue;
        }
        cur_tester = cand;
        cur_open = 1;
        if (first_open_tester == 0u) {
            first_open_tester = cand;
        }
        if (g_sd.moip.proto_gmtp && g_sd.cached_tester != 0u && cand == g_sd.cached_tester && g_sd.cached_tx_dev_id != 0u) {
            g_sd.moip.tx_dev_id = g_sd.cached_tx_dev_id;
        }

        score = probe_tester_route(&hit_ecu, &hit_dev);
        if (score == 2) {
            *out_cfg = cfg;
            mark_session_connected(&cfg, use_qnx_chan, cand, hit_ecu, hit_dev, 1);
            return 0;
        }
        if (score == 1 && best_l1_tester == 0u) {
            best_l1_tester = cand;
            best_l1_ecu = hit_ecu;
            best_l1_tx_dev_id = hit_dev;
        }
        if (score < 0 && poll_cancelled()) {
            sdata_moip_close(&g_sd.moip);
            return -1;
        }

        for (cj = ci + 1u; cj < (unsigned)cand_n; ++cj) {
            if (!u8_in_list(tried, tried_n, cands[cj])) {
                has_more = 1;
                break;
            }
        }
        if (score == 0) {
            log_moip_raw_traces_once(&g_sd.moip, cand);
            log_tester_silent_msg(cand, &g_sd.moip, has_more);
        }
        if (has_more) {
            sdata_moip_close(&g_sd.moip);
            cur_open = 0;
        } else {
            break;
        }
    }

    /* 兜底优先级：优先停在命中 L1 网关的 tester，其次停在第一个成功打开的首选 tester（F 系即 0xFA，绝不误停 0xF2） */
    {
        uint8_t target_fb = (best_l1_tester != 0u) ? best_l1_tester : first_open_tester;
        uint8_t target_fb_ecu = (best_l1_tester != 0u) ? best_l1_ecu : 0u;
        uint16_t target_fb_dev = (best_l1_tester != 0u) ? best_l1_tx_dev_id : 0u;

        if (target_fb == 0u) {
            if (cur_open) sdata_moip_close(&g_sd.moip);
            return -1;
        }
        if (cur_open && cur_tester == target_fb) {
            g_sd.moip.tx_dev_id = target_fb_dev;
            *out_cfg = cfg;
            mark_session_connected(&cfg, use_qnx_chan, target_fb, target_fb_ecu, target_fb_dev, 0);
            return 0;
        }
        if (cur_open) {
            sdata_moip_close(&g_sd.moip);
            cur_open = 0;
        }
        if (!poll_cancelled()) {
            memset(&cfg, 0, sizeof(cfg));
            cfg.port = port;
            cfg.tester = target_fb;
            cfg.use_qnx_channel = use_qnx_chan;
            cfg.qnx_rx_name = "mtp03-out";
            cfg.qnx_tx_name = "mtp03-in";
            cfg.settle_ms = use_qnx_chan ? SD_SETTLE_QNX_MS : SD_SETTLE_TCP_MS;
            if (open_transport(&cfg) == 0) {
                g_sd.moip.tx_dev_id = target_fb_dev;
                *out_cfg = cfg;
                mark_session_connected(&cfg, use_qnx_chan, target_fb, target_fb_ecu, target_fb_dev, 0);
                return 0;
            }
        }
    }
    return -1;
}

static int open_session(sdata_moip_cfg_t *out_cfg)
{
    int mtp_exists = 0;

    int tried_tcp = 0;
    if (g_sd.qnx_allowed) {
        if (g_sd.tcp_preferred) {
            tried_tcp = 1;
            if (try_open_with_mode(out_cfg, 0, g_sd.tcp_port, 32) == 0) {
                if (g_sd.route_hit_ecu) goto ready;
                sdata_moip_close(&g_sd.moip);
            }
            g_sd.tcp_preferred = 0u;
        }
        /* B0909 may create mtp03 late during boot. Never disable it just
         * because the native transport was absent on a previous attempt. */
        mtp_exists = sdata_file_exists("/dev/name/local/mtp03-out");
        if (try_open_with_mode(out_cfg, 1, g_sd.tcp_port, mtp_exists ? 32 : 1) == 0) {
            sdata_moip_cfg_t native;
            if (g_sd.route_hit_ecu || tried_tcp) goto ready;
            /* Some F10 gateways register a tester but never answer any ECU
             * query. Keep a responsive native gateway, even without a DME. */
            native = *out_cfg;
            sdata_moip_close(&g_sd.moip);
            tried_tcp = 1;
            if (try_open_with_mode(out_cfg, 0, g_sd.tcp_port, 32) == 0) {
                if (g_sd.route_hit_ecu) {
                    g_sd.tcp_preferred = 1u;
                    core_log("Fallback to TCP MOIP 1.2 (mtp03 silent)");
                    goto ready;
                }
                sdata_moip_close(&g_sd.moip);
            }
            /* Neither route replied. Restore the original native tester
             * for late replies and the usual telemetry recovery path. */
            native.auto_pick_preferred = 0;
            if (!poll_cancelled() && open_transport(&native) == 0) {
                *out_cfg = native;
                mark_session_connected(out_cfg, 1, native.tester, 0u, 0u, 0);
                goto ready;
            }
        }
        if (g_sd.qnx_open_fails < 1000u) ++g_sd.qnx_open_fails;
    }
    if (!tried_tcp && try_open_with_mode(out_cfg, 0, g_sd.tcp_port, 32) == 0) goto ready;

    if (poll_cancelled()) return -1;
    if (g_sd.open_fail_logged < 3u) {
        ++g_sd.open_fail_logged;
        core_log(g_sd.qnx_allowed
                     ? (mtp_exists ? "open_session failed (mtp03_exists=1)"
                                   : "open_session waiting (mtp03_exists=0)")
                     : "open_session failed (tcp_only)");
    }

    sdata_mutex_lock(&g_sd_mtx);
    g_sd.tel.moip_connected = 0;
    if (g_sd.tel.moip_state != 3) g_sd.tel.moip_state = 4;
    sdata_mutex_unlock(&g_sd_mtx);
    return -1;

ready:
    g_sd.use_qnx_channel = out_cfg->use_qnx_channel;
    g_sd.ever_connected = 1;
    return 0;
}

static int bytes_eq(const uint8_t *a, const uint8_t *b, size_t n)
{
    size_t k;
    for (k = 0u; k < n; ++k) {
        if (a[k] != b[k]) return 0;
    }
    return 1;
}

/* Compare all eight parsed rules, including bounds, lengths and flags.
 * Differences in comments or line endings are harmless. */
static int stock_s65_template(const sdata_pid_map_t *map)
{
    static const char legacy[] =
        "WT=12,22F405,3,u8,1,1,-40,-40,150,len=4\n"
        "OIL=12,22F45C,3,u8,1,1,-40,-40,180,len=4\n"
        "RPM=12,22F40C,3,u16be,1,4,0,0,9000,len=5\n"
        "VOLT=12,22F442,3,u16be,1,100,0,90,165,len=5\n"
        "VOLT=60,2121,2,u16be,1,100,0,90,165,verified,len=4\n"
        "VOLT=63,22170C,3,u16be,1,100,0,90,165,len=5\n"
        "FUEL=60,210A,8,u16be,10,128,0,0,1000,minlen=10\n"
        "FUEL=60,222010,3,u16be,1,1,0,0,1000,len=5..6\n";
    return map->count == 8u &&
           sdata_pid_map_parse_text(&g_s65_template, legacy, sizeof(legacy) - 1u) == 0 &&
           map->count == g_s65_template.count &&
           bytes_eq((const uint8_t *)map->rules, (const uint8_t *)g_s65_template.rules,
                    map->count * sizeof(map->rules[0]));
}

typedef struct sd_req_cache_entry {
    uint8_t            ecu;
    uint8_t            req_len;
    uint8_t            req[6];
    int                rc;  /* 0=OK, 1=NRC, 2=TIMEOUT */
    uint8_t            nrc;
    sdata_diag_frame_t rsp;
} sd_req_cache_entry_t;

/* 仅由唯一工作线程 worker_main 访问，放在静态段避免占用 QNX 线程栈 */
#define SD_ROUND_CACHE_CAP 24u
static sd_req_cache_entry_t g_round_cache[SD_ROUND_CACHE_CAP];

/* Only the polling worker records these transitions. Avoid a log write per
 * query during extended outages or repeated background connections. */
static void recovery_log(const char *msg)
{
    if (g_sd.recovery_logs >= 16u) return;
    ++g_sd.recovery_logs;
    core_log(msg);
}

static int begin_reopen(void)
{
    uint32_t now = sdata_clock_ms();
    if (g_sd.reopen_attempted &&
        (uint32_t)(now - g_sd.last_reopen_ms) < SD_REOPEN_COOLDOWN_MS) return 0;
    g_sd.reopen_attempted = 1u;
    g_sd.last_reopen_ms = now;
    g_sd.retrying = 1u;
    return 1;
}

/* The head unit can answer its own voltage request even when the vehicle
 * route has stopped delivering responses. An NRC is a real reply. */
static int vehicle_session_silent(int dme_failed, int kombi_failed, int replied)
{
    if (replied || !dme_failed || !kombi_failed) {
        g_sd.silent_rounds = 0u;
        return 0;
    }
    if (g_sd.silent_rounds < SD_SILENT_ROUNDS) ++g_sd.silent_rounds;
    if (g_sd.silent_rounds < SD_SILENT_ROUNDS || !begin_reopen()) return 0;
    g_sd.silent_rounds = 0u;
    recovery_log("Telemetry: DME and KOMBI unavailable, reopening diagnostic session");
    return 1;
}

/* Each single-word read reuses local identifier F0. Keep its definition and
 * read adjacent and out of the round cache. Only the initial reset may see
 * NRC 31 for a previously undefined block. Log the actual failed step. */
static int prepare_mss60(uint8_t channel, const uint8_t **last, size_t *len, uint8_t *nrc)
{
    static const uint8_t clear[] = {0x2c, 0xf0, 0x04};
    static const uint8_t defs[][8] = {
        {0x2c, 0xf0, 0x02, 1, 2, 0x58, 0x00, 1}, /* N */
        {0x2c, 0xf0, 0x02, 1, 2, 0x58, 0x02, 1}, /* TMOT */
        {0x2c, 0xf0, 0x02, 1, 2, 0x58, 0x1c, 1}  /* TOEL */
    };
    unsigned k, index;
    if (!g_sd.moip.mss60_confirmed) return -1;
    switch (channel) {
    case SDATA_CH_RPM: index = 0u; break;
    case SDATA_CH_WT:  index = 1u; break;
    case SDATA_CH_OIL: index = 2u; break;
    default: return -1;
    }
    for (k = 0u; k < 2u; ++k) {
        int rc;
        if (poll_cancelled()) return -1;
        *last = k ? defs[index] : clear;
        *len = k ? sizeof(defs[0]) : sizeof(clear);
        rc = sdata_diag_query(&g_sd.moip, NULL, SDATA_ECU_DME, *last, *len,
                              &g_worker_rsp, nrc, 800u, 1800u);
        if (rc != 0 && !(k == 0u && rc == 1 && *nrc == 0x31u)) return rc;
        if (!g_sd.hits_logged)
            log_probe_status(SDATA_ECU_DME, *last, *len, rc, *nrc, g_worker_rsp.bytes, g_worker_rsp.size);
    }
    return 0;
}

static void poll_rules_round(void)
{
    uint32_t i;
    uint32_t nrules = g_sd.map.count;
    uint32_t cache_n = 0u;
    int transport_lost = 0;
    int dme_failed = 0, kombi_failed = 0, vehicle_replied = 0;
    int dde_failed = 0, dme_replied = 0;
    unsigned block_misses = 0u;
    int cluster_ok = 0;

    sdata_mutex_lock(&g_sd_mtx);
    sdata_autoprobe_prepare_round(&g_sd.ap, &g_sd.map, sdata_clock_ms(), g_sd.dme_vendor);
    sdata_mutex_unlock(&g_sd_mtx);

    for (i = 0u; i < nrules && !poll_cancelled(); ++i) {
        const sdata_pid_rule_t *r = &g_sd.map.rules[i];
        const uint8_t *attempt = r->req;
        size_t attempt_len = r->req_len;
        int f0 = g_sd.engine_map == MAP_MSS60 && r->ecu == SDATA_ECU_DME;
        const sdata_diag_frame_t *rsp_ptr = (const sdata_diag_frame_t *)0;
        uint8_t nrc = 0u;
        int rc = -1;
        int from_cache = 0;
        uint32_t ci;

        if (!r->enabled || r->channel >= SDATA_CH_COUNT) continue;
        if (f0) {
            if (!g_sd.moip.mss60_confirmed) continue;
            /* The worker owns last_try_ms. Avoid polling temperatures at
             * the RPM sampling rate without racing the UI expiry path. */
            if (r->channel != SDATA_CH_RPM && g_sd.ap.locked[r->channel] &&
                (uint32_t)(sdata_clock_ms() - g_sd.ap.last_try_ms[r->channel]) < 1000u) continue;
        }
        /* 若该通道已由更高优先级候选或已锁定规则占据，跳过其余候选 */
        if (g_sd.ap.locked[r->channel] && g_sd.ap.locked_rule[r->channel] != (uint8_t)i) {
            continue;
        }
        /* 未锁定且已判定不支持的候选跳过 */
        if (!g_sd.ap.locked[r->channel] && g_sd.ap.rule_dead[i]) {
            continue;
        }
        /* A missed identity reply after reconnect must not permanently
         * exclude an ECU that already supplied this reading. */
        if (!g_sd.ap.locked[r->channel] && g_sd.ap.last_good[r->channel] != i + 1u &&
            g_sd.ecu_online_count > 0 &&
            is_known_4ecu(r->ecu) && !is_ecu_online(r->ecu)) {
            continue;
        }
        /* 若已识别 DME 供应商 (Bosch 0x08 / Siemens 0x04)，未锁定时跳过不匹配供应商的候选 */
        if (!g_sd.ap.locked[r->channel] && !sdata_pid_rule_vendor_matches(r, g_sd.dme_vendor)) {
            continue;
        }
        /* F 系 MSV90/MSD87 的 22 40 00 不含机油温度，跳过以避免误锁未知 b[30]（不影响 E 系 MSV80） */
        if (r->channel == SDATA_CH_OIL && r->ecu == SDATA_ECU_DME &&
            r->req_len == 3u && r->req[0] == 0x22u && r->req[1] == 0x40u && r->req[2] == 0x00u &&
            g_sd.dme_f150_prof == SDATA_F150_PROF_SIEMENS_GAS) {
            continue;
        }
        /* 若 F 系动态块 22 F3 03 已稳定提供机油温度，跳过常规油温候选复活盲探 */
        if (!g_sd.ap.locked[SDATA_CH_OIL] && r->channel == SDATA_CH_OIL &&
            g_sd.f303_oil_defined && g_sd.tel.ch[SDATA_CH_OIL].valid &&
            g_sd.tel.ch[SDATA_CH_OIL].source == SDATA_SRC_MOIP) {
            continue;
        }
        /* 若 F 系无 MOST 诊断 (ecu_online_count == 0) 且原生 CDS / 本地 HSFZ 已实时供数，跳过无用盲等 */
        if (!g_sd.ap.locked[r->channel] && g_sd.ecu_online_count == 0 &&
            g_sd.tel.ch[r->channel].valid &&
            (g_sd.tel.ch[r->channel].source == SDATA_SRC_CDS ||
             (r->channel == SDATA_CH_VOLT && g_sd.tel.ch[r->channel].source == SDATA_SRC_HSFZ))) {
            continue;
        }
        /* 绝对防线：每条请求发包前再过 ECU 地址与只读白名单 */
        if (!sdata_ecu_addr_allowed(r->ecu) || !sdata_diag_allowed(r->req, r->req_len)) {
            continue;
        }

        if (g_sd.snapshot_req) {
            g_sd.snapshot_req = 0;
            save_snapshot_now();
        }

        /* 同轮同包复用缓存（正响应、NRC、超时与单次 MOST 错误均缓存，杜绝同轮重复发包） */
        for (ci = 0u; !f0 && ci < cache_n; ++ci) {
            if (g_round_cache[ci].ecu == r->ecu &&
                g_round_cache[ci].req_len == r->req_len &&
                bytes_eq(g_round_cache[ci].req, r->req, r->req_len)) {
                rc = g_round_cache[ci].rc;
                nrc = g_round_cache[ci].nrc;
                rsp_ptr = &g_round_cache[ci].rsp;
                from_cache = 1;
                break;
            }
        }

        if (!from_cache) {
            rc = f0 ? prepare_mss60(r->channel, &attempt, &attempt_len, &nrc) : 0;
            if (poll_cancelled()) return;
            if (rc == 0) {
                attempt = r->req;
                attempt_len = r->req_len;
                rc = sdata_diag_query(&g_sd.moip, NULL, r->ecu, attempt, attempt_len,
                                      &g_worker_rsp, &nrc, 800u, 1800u);
                if (poll_cancelled()) return;
            }
            /* An overdue reply for one F0 definition cannot be distinguished
             * from the next. Finish KOMBI, then reopen before any new F0. */
            if (f0 && (rc == 2 || rc == 3)) {
                g_sd.moip.mss60_confirmed = 0u;
                transport_lost = 1;
            }
            rsp_ptr = &g_worker_rsp;
            if (!f0 && (rc == 0 || rc == 1 || rc == 2 || rc == 3) && cache_n < SD_ROUND_CACHE_CAP && r->req_len <= 6u) {
                g_round_cache[cache_n].ecu = r->ecu;
                g_round_cache[cache_n].req_len = r->req_len;
                memcpy(g_round_cache[cache_n].req, r->req, r->req_len);
                g_round_cache[cache_n].rc = rc;
                g_round_cache[cache_n].nrc = nrc;
                if (rc == 0) {
                    g_round_cache[cache_n].rsp = g_worker_rsp;
                } else {
                    g_round_cache[cache_n].rsp.size = 0u;
                }
                ++cache_n;
            }
        }

        /* #20: the same cached GMTP failure can appear as three channel
         * failures. Only recover the default, previously working Siemens
         * block. Other DME requests (including unrelated NRCs) do not
         * establish whether this shared block is still responding. */
        if (r->ecu == SDATA_ECU_KOMBI && rc == 0) cluster_ok = 1;
        if (r->ecu == SDATA_ECU_DME && r->channel <= SDATA_CH_RPM &&
            g_sd.moip.proto_gmtp && g_sd.engine_map == MAP_UNIVERSAL &&
            !g_sd.map.loaded_from_file && g_sd.dme_vendor == SDATA_DME_VENDOR_SIEMENS &&
            g_sd.dme_f150_prof == SDATA_F150_PROF_NONE &&
            g_sd.ap.last_good[r->channel] == i + 1u &&
            r->req_len == 3u && r->req[0] == 0x22u && r->req[1] == 0x40u && r->req[2] == 0u &&
            (rc == 2 || rc == 3 || (rc == 1 && nrc == 0x12u))) {
            block_misses |= 1u << r->channel;
        }

        /* Count distinct previously responsive ECUs, not the number of
         * channels decoded from a shared engine block. */
        if (r->ecu == SDATA_ECU_DME || r->ecu == SDATA_ECU_KOMBI) {
            if (rc == 0 || rc == 1) {
                vehicle_replied = 1;
                if (r->ecu == SDATA_ECU_DME) dme_replied = 1;
            }
            if ((rc == 2 || rc == 3) && g_sd.ap.last_good[r->channel] == i + 1u) {
                if (r->ecu == SDATA_ECU_DME) {
                    dme_failed = 1;
                    if (g_sd.engine_map == MAP_DDE7_KWP && r->req[0] == 0x2cu &&
                        r->req[1] == 0x10u && r->channel != SDATA_CH_SPD) dde_failed = 1;
                } else kombi_failed = 1;
            }
        }
        if (rc == 0) {
            uint32_t now_ms = sdata_clock_ms();
            int locked_ok;
            int log_bad = 0;
            int log_skip = 0;
            sdata_mutex_lock(&g_sd_mtx);
            g_sd.consec_io_errs = 0;
            g_sd.consec_most_errs = 0;
            if (!from_cache) {
                ++g_sd.tel.poll_ok;
                sdata_telemetry_set_raw(&g_sd.tel, r->ecu, rsp_ptr->bytes, rsp_ptr->size);
            }
            locked_ok = sdata_autoprobe_try_lock(&g_sd.ap, &g_sd.map, i, rsp_ptr->bytes, rsp_ptr->size, &g_sd.tel, now_ms);
            if (!locked_ok) {
                /* 修复 rc==0 但长度/数值校验失败未记 miss 导致 350ms 死循环发包，以及已锁通道失配自愈 */
                if (!g_sd.ap.locked[r->channel]) {
                    sdata_autoprobe_mark_miss(&g_sd.ap, i);
                    if (!g_sd.hits_logged && !from_cache) {
                        log_skip = 1;
                    }
                } else {
                    if (g_sd.ch_fail_logged[r->channel] < 3u) {
                        ++g_sd.ch_fail_logged[r->channel];
                        log_bad = 1;
                    }
                    sdata_autoprobe_note_locked_fail(&g_sd.ap, &g_sd.map, r->channel, i);
                }
            }
            sdata_mutex_unlock(&g_sd_mtx);
            if (log_bad) {
                log_locked_fail_event("BAD", r->channel, r->ecu, r->req, r->req_len,
                                      0u, 0u, rsp_ptr->bytes, rsp_ptr->size);
            } else if (log_skip) {
                log_locked_fail_event("SKIP", r->channel, r->ecu, r->req, r->req_len,
                                      0u, 0u, rsp_ptr->bytes, rsp_ptr->size);
            }
            if (locked_ok && !g_sd.hits_logged) {
                log_probe_hit(r->ecu, r->req, r->req_len, rsp_ptr->bytes, rsp_ptr->size);
            }
        } else if (rc == 1) {
            int log_nrc = 0;
            int log_probe_nrc = 0;
            sdata_mutex_lock(&g_sd_mtx);
            g_sd.consec_io_errs = 0;
            g_sd.consec_most_errs = 0;
            if (!from_cache) {
                ++g_sd.tel.poll_err;
                g_sd.tel.moip_last_nrc = nrc;
            }
            if (!g_sd.ap.locked[r->channel]) {
                sdata_autoprobe_mark_miss(&g_sd.ap, i);
                if (!g_sd.hits_logged && !from_cache) {
                    log_probe_nrc = 1;
                }
            } else {
                if (g_sd.ch_fail_logged[r->channel] < 3u) {
                    ++g_sd.ch_fail_logged[r->channel];
                    log_nrc = 1;
                }
                sdata_autoprobe_note_locked_fail(&g_sd.ap, &g_sd.map, r->channel, i);
            }
            sdata_mutex_unlock(&g_sd_mtx);
            if (log_nrc) {
                log_locked_fail_event("LOCK_NRC", r->channel, r->ecu, attempt, attempt_len,
                                      nrc, 0u, (const uint8_t *)0, 0u);
            } else if (log_probe_nrc) {
                log_probe_status(r->ecu, attempt, attempt_len, rc, nrc, (const uint8_t *)0, 0u);
            }
        } else if (rc == 2) {
            int log_to = 0;
            int log_probe_to = 0;
            sdata_mutex_lock(&g_sd_mtx);
            g_sd.consec_most_errs = 0;
            if (!from_cache) {
                ++g_sd.tel.poll_timeouts;
            }
            if (!g_sd.ap.locked[r->channel]) {
                sdata_autoprobe_mark_miss(&g_sd.ap, i);
                if (!g_sd.hits_logged && !from_cache) {
                    log_probe_to = 1;
                }
            } else {
                if (g_sd.ch_fail_logged[r->channel] < 3u) {
                    ++g_sd.ch_fail_logged[r->channel];
                    log_to = 1;
                }
                sdata_autoprobe_note_locked_fail(&g_sd.ap, &g_sd.map, r->channel, i);
            }
            sdata_mutex_unlock(&g_sd_mtx);
            if (log_to) {
                log_locked_fail_event("LOCK_TO", r->channel, r->ecu, attempt, attempt_len,
                                      0u, 0u, (const uint8_t *)0, 0u);
            } else if (log_probe_to) {
                log_probe_status(r->ecu, attempt, attempt_len, rc, nrc, (const uint8_t *)0, 0u);
            }
        } else if (rc == 3) {
            int log_merr = 0;
            int log_probe_merr = 0;
            int too_many = 0;
            uint8_t merr = g_sd.moip.most_error;
            uint8_t minfo = g_sd.moip.most_info;
            sdata_mutex_lock(&g_sd_mtx);
            g_sd.consec_io_errs = 0;
            if (!from_cache) {
                ++g_sd.tel.poll_err;
                g_sd.tel.moip_last_err = merr;
                ++g_sd.consec_most_errs;
                if (g_sd.consec_most_errs >= 4) {
                    too_many = 1;
                }
            }
            if (!g_sd.ap.locked[r->channel]) {
                sdata_autoprobe_mark_miss(&g_sd.ap, i);
                if (!g_sd.hits_logged && !from_cache) {
                    log_probe_merr = 1;
                }
            } else {
                if (g_sd.ch_fail_logged[r->channel] < 3u) {
                    ++g_sd.ch_fail_logged[r->channel];
                    log_merr = 1;
                }
                sdata_autoprobe_note_locked_fail(&g_sd.ap, &g_sd.map, r->channel, i);
            }
            sdata_mutex_unlock(&g_sd_mtx);
            if (log_merr) {
                log_locked_fail_event("LOCK_MERR", r->channel, r->ecu, attempt, attempt_len,
                                      merr, minfo, (const uint8_t *)0, 0u);
            } else if (log_probe_merr) {
                log_probe_status(r->ecu, attempt, attempt_len, rc, nrc, (const uint8_t *)0, 0u);
            }
            if (too_many) {
                transport_lost = 1;
                break;
            }
        } else {
            ++g_sd.consec_io_errs;
            transport_lost = 1;
            break;
        }
    }

    if (cluster_ok && block_misses == ((1u << SDATA_CH_WT) | (1u << SDATA_CH_OIL) |
                                      (1u << SDATA_CH_RPM))) {
        if (g_sd.block_failed_rounds < SD_SILENT_ROUNDS) ++g_sd.block_failed_rounds;
    } else {
        g_sd.block_failed_rounds = 0u;
    }

    /* A cached 2C10 reply may feed both RPM and coolant. Count at most
     * one failed round and carry it over a voluntary background gap. */
    if (dme_replied) g_sd.dde_silent_rounds = 0u;
    else if (dde_failed && vehicle_replied && g_sd.dde_silent_rounds < SD_SILENT_ROUNDS)
        ++g_sd.dde_silent_rounds;

    if (!transport_lost && !poll_cancelled() &&
        vehicle_session_silent(dme_failed, kombi_failed, vehicle_replied)) {
        transport_lost = 1;
    }

    /* F 系汽油机 (MSV90 / MSD87 / MEVD172 / MEVD1724) UDS 22 40 00 与动态块 2C F303 机油温度采集 */
    if (!transport_lost && !poll_cancelled() && is_ecu_online(SDATA_ECU_DME) &&
        (g_sd.dme_f150_prof == SDATA_F150_PROF_SIEMENS_GAS ||
         g_sd.dme_f150_prof == SDATA_F150_PROF_BOSCH_GAS)) {
        /* 1) F 系 22 40 00 水温/转速补充解码（兼容任意软件版本帧长） */
        if (!g_sd.ap.locked[SDATA_CH_WT] || !g_sd.ap.locked[SDATA_CH_RPM]) {
            static const uint8_t req_4000[3] = { 0x22u, 0x40u, 0x00u };
            const sdata_diag_frame_t *rsp_ptr = (const sdata_diag_frame_t *)0;
            int rc4 = -1;
            uint8_t nrc4 = 0u;
            uint32_t ci;

            for (ci = 0u; ci < cache_n; ++ci) {
                if (g_round_cache[ci].ecu == SDATA_ECU_DME &&
                    g_round_cache[ci].req_len == 3u &&
                    bytes_eq(g_round_cache[ci].req, req_4000, 3u)) {
                    rc4 = g_round_cache[ci].rc;
                    nrc4 = g_round_cache[ci].nrc;
                    rsp_ptr = &g_round_cache[ci].rsp;
                    break;
                }
            }
            if (!rsp_ptr && sdata_ecu_addr_allowed(SDATA_ECU_DME) && sdata_diag_allowed(req_4000, 3u)) {
                rc4 = sdata_diag_query(&g_sd.moip, (const sdata_moip_cfg_t *)0,
                                       SDATA_ECU_DME, req_4000, sizeof(req_4000),
                                       &g_worker_rsp, &nrc4, 800u, 1800u);
                if (poll_cancelled()) return;
                rsp_ptr = &g_worker_rsp;
            }
            if (rc4 < 0) {
                transport_lost = 1;
            } else if (rc4 == 0 && rsp_ptr) {
                int wt_ok = 0, rpm_ok = 0;
                int32_t wt_c = 0, rpm_v = 0;
                if (sdata_decode_f_series_4000(rsp_ptr->bytes, rsp_ptr->size, g_sd.dme_f150_prof,
                                               &wt_ok, &wt_c, &rpm_ok, &rpm_v)) {
                    uint32_t now_ms = sdata_clock_ms();
                    int first_hit = 0;
                    sdata_mutex_lock(&g_sd_mtx);
                    g_sd.consec_io_errs = 0;
                    g_sd.consec_most_errs = 0;
                    ++g_sd.tel.poll_ok;
                    if (wt_ok && !g_sd.ap.locked[SDATA_CH_WT]) {
                        sdata_telemetry_set_num(&g_sd.tel, SDATA_CH_WT, wt_c, SDATA_SRC_MOIP, now_ms);
                    }
                    if (rpm_ok && !g_sd.ap.locked[SDATA_CH_RPM]) {
                        sdata_telemetry_set_num(&g_sd.tel, SDATA_CH_RPM, rpm_v, SDATA_SRC_MOIP, now_ms);
                    }
                    if (!g_sd.f_4000_hit_logged) {
                        g_sd.f_4000_hit_logged = 1;
                        first_hit = 1;
                    }
                    sdata_mutex_unlock(&g_sd_mtx);
                    if (first_hit) {
                        log_probe_hit(SDATA_ECU_DME, req_4000, sizeof(req_4000), rsp_ptr->bytes, rsp_ptr->size);
                        core_log("F-series 224000 WT/RPM active");
                    }
                }
            }
            (void)nrc4;
        }

        /* 2) F 系只读动态块 2C 03 F3 03 -> 2C 01 F3 03 44 02 01 02 -> 22 F3 03 机油温度采集 */
        if (!transport_lost && !poll_cancelled() &&
            !g_sd.ap.locked[SDATA_CH_OIL] && !g_sd.f303_oil_disabled) {
            static const uint8_t req_2c03[4] = { 0x2cu, 0x03u, 0xf3u, 0x03u };
            static const uint8_t req_2c01[8] = { 0x2cu, 0x01u, 0xf3u, 0x03u, 0x44u, 0x02u, 0x01u, 0x02u };
            static const uint8_t req_f303[3] = { 0x22u, 0xf3u, 0x03u };
            uint32_t now_ms = sdata_clock_ms();

            if (!g_sd.f303_oil_defined && g_sd.f303_oil_next_ms != 0u &&
                (int32_t)(now_ms - g_sd.f303_oil_next_ms) < 0) {
                /* 退避等待中，跳过 */
            } else {
                if (!g_sd.f303_oil_defined &&
                    sdata_ecu_addr_allowed(SDATA_ECU_DME) &&
                    sdata_diag_allowed(req_2c03, sizeof(req_2c03)) &&
                    sdata_diag_allowed(req_2c01, sizeof(req_2c01))) {
                    uint8_t nrc_c = 0u;
                    int r_clr = sdata_diag_query(&g_sd.moip, (const sdata_moip_cfg_t *)0,
                                                 SDATA_ECU_DME, req_2c03, sizeof(req_2c03),
                                                 &g_worker_rsp, &nrc_c, 700u, 1400u);
                    if (poll_cancelled()) return;
                    if (r_clr < 0) {
                        transport_lost = 1;
                    } else if (r_clr == 0 || (r_clr == 1 && nrc_c == 0x31u)) {
                        /* 2C 03 F3 03 成功或 NRC 0x31（块未定义）均视作可继续定义 */
                        uint8_t nrc_d = 0u;
                        int r_def = sdata_diag_query(&g_sd.moip, (const sdata_moip_cfg_t *)0,
                                                     SDATA_ECU_DME, req_2c01, sizeof(req_2c01),
                                                     &g_worker_rsp, &nrc_d, 700u, 1400u);
                        if (poll_cancelled()) return;
                        if (r_def < 0) {
                            transport_lost = 1;
                        } else if (r_def == 0) {
                            g_sd.f303_oil_defined = 1;
                            g_sd.f303_oil_next_ms = 0u;
                        } else {
                            if (g_sd.f303_oil_fails < 255u) ++g_sd.f303_oil_fails;
                            if (g_sd.f303_oil_fails >= 3u) {
                                g_sd.f303_oil_disabled = 1;
                            } else {
                                g_sd.f303_oil_next_ms = sdata_clock_ms() + 15000u;
                            }
                            log_probe_status(SDATA_ECU_DME, req_2c01, sizeof(req_2c01),
                                             r_def, nrc_d, (const uint8_t *)0, 0u);
                        }
                    } else {
                        if (g_sd.f303_oil_fails < 255u) ++g_sd.f303_oil_fails;
                        if (g_sd.f303_oil_fails >= 3u) {
                            g_sd.f303_oil_disabled = 1;
                        } else {
                            g_sd.f303_oil_next_ms = sdata_clock_ms() + 15000u;
                        }
                        log_probe_status(SDATA_ECU_DME, req_2c03, sizeof(req_2c03),
                                         r_clr, nrc_c, (const uint8_t *)0, 0u);
                    }
                }

                if (!transport_lost && g_sd.f303_oil_defined && !poll_cancelled() &&
                    sdata_ecu_addr_allowed(SDATA_ECU_DME) &&
                    sdata_diag_allowed(req_f303, sizeof(req_f303))) {
                    uint8_t nrc_r = 0u;
                    int r_oil = sdata_diag_query(&g_sd.moip, (const sdata_moip_cfg_t *)0,
                                                 SDATA_ECU_DME, req_f303, sizeof(req_f303),
                                                 &g_worker_rsp, &nrc_r, 700u, 1400u);
                    if (poll_cancelled()) return;
                    if (r_oil < 0) {
                        transport_lost = 1;
                    } else if (r_oil == 0) {
                        int32_t oil_c = 0;
                        if (sdata_decode_f303_oil_temp(g_worker_rsp.bytes, g_worker_rsp.size,
                                                       g_sd.dme_f150_prof, &oil_c)) {
                            uint32_t ok_ms = sdata_clock_ms();
                            int first_oil = 0;
                            sdata_mutex_lock(&g_sd_mtx);
                            g_sd.consec_io_errs = 0;
                            g_sd.consec_most_errs = 0;
                            ++g_sd.tel.poll_ok;
                            g_sd.f303_oil_fails = 0u;
                            sdata_telemetry_set_num(&g_sd.tel, SDATA_CH_OIL, oil_c, SDATA_SRC_MOIP, ok_ms);
                            if (!g_sd.f303_oil_hit_logged) {
                                g_sd.f303_oil_hit_logged = 1;
                                first_oil = 1;
                            }
                            sdata_mutex_unlock(&g_sd_mtx);
                            if (first_oil) {
                                log_probe_hit(SDATA_ECU_DME, req_f303, sizeof(req_f303),
                                              g_worker_rsp.bytes, g_worker_rsp.size);
                                core_log("F-series F303 oil temp active");
                            }
                        }
                    } else if (r_oil == 1) {
                        /* 如 ECU 重置导致块失效回 NRC，重新退避并允许下次重定义，绝不断开健康会话 */
                        g_sd.f303_oil_defined = 0;
                        if (g_sd.f303_oil_fails < 255u) ++g_sd.f303_oil_fails;
                        if (g_sd.f303_oil_fails >= 3u) {
                            g_sd.f303_oil_disabled = 1;
                        } else {
                            g_sd.f303_oil_next_ms = sdata_clock_ms() + 15000u;
                        }
                        log_probe_status(SDATA_ECU_DME, req_f303, sizeof(req_f303),
                                         r_oil, nrc_r, (const uint8_t *)0, 0u);
                    } else {
                        if (g_sd.f303_oil_fails < 255u) ++g_sd.f303_oil_fails;
                        if (g_sd.f303_oil_fails >= 5u) {
                            g_sd.f303_oil_defined = 0;
                        }
                    }
                }
            }
        }
    }

    if (transport_lost) {
        sdata_moip_close(&g_sd.moip);
        sdata_mutex_lock(&g_sd_mtx);
        g_sd.tel.moip_connected = 0;
        g_sd.tel.moip_state = 4;
        g_sd.f303_oil_defined = 0;
        sdata_mutex_unlock(&g_sd_mtx);
    } else if (!poll_cancelled()) {
        int missing = 0, failed = 0;
        for (i = 0u; i < SDATA_CH_COUNT; ++i) {
            if (!g_sd.ap.last_good[i]) continue;
            if (!g_sd.ap.locked[i]) missing = 1;
            if (g_sd.ap.locked_fails[i]) failed = 1;
        }
        if (g_sd.retrying && !missing && !failed && vehicle_replied) {
            recovery_log("Telemetry: previously available readings restored");
            g_sd.retrying = 0u;
        } else if (missing && !g_sd.retrying) {
            recovery_log("Telemetry: lost measurement lock, retrying last valid request");
            g_sd.retrying = 1u;
        }
    }
}

/* 仅由唯一工作线程 worker_main 访问，放在静态段避免占用 QNX 线程栈 */
static uint8_t g_hsfz_rx_buf[SD_HSFZ_MAX_PAYLOAD];

static int apply_native_cds_fallback(void)
{
    sdata_native_cds_sample_t cds;
    uint32_t now_ms;
    int updated = 0;

    if (!sdata_native_read_cds(&cds)) return 0;
    if (cds.seq == g_sd.last_cds_seq) return 0;
    now_ms = sdata_clock_ms();

    sdata_mutex_lock(&g_sd_mtx);
    g_sd.last_cds_seq = cds.seq;

    /* 严格遵循 MOIP 优先：仅当对应通道无有效数据或非 MOIP 来源时才写入原生 CDS */
    if (g_sd.engine_map != MAP_N62 && g_sd.engine_map != MAP_MSS60 && cds.wt_valid && (!g_sd.tel.ch[SDATA_CH_WT].valid || g_sd.tel.ch[SDATA_CH_WT].source != SDATA_SRC_MOIP)) {
        sdata_telemetry_set_num(&g_sd.tel, SDATA_CH_WT, cds.wt_c, SDATA_SRC_CDS, now_ms);
        updated = 1;
    }
    if (g_sd.engine_map != MAP_N62 && g_sd.engine_map != MAP_MSS60 && cds.oil_valid && (!g_sd.tel.ch[SDATA_CH_OIL].valid || g_sd.tel.ch[SDATA_CH_OIL].source != SDATA_SRC_MOIP)) {
        sdata_telemetry_set_num(&g_sd.tel, SDATA_CH_OIL, cds.oil_c, SDATA_SRC_CDS, now_ms);
        updated = 1;
    }
    if (g_sd.engine_map != MAP_N62 && g_sd.engine_map != MAP_MSS60 && cds.rpm_valid && (!g_sd.tel.ch[SDATA_CH_RPM].valid || g_sd.tel.ch[SDATA_CH_RPM].source != SDATA_SRC_MOIP)) {
        sdata_telemetry_set_num(&g_sd.tel, SDATA_CH_RPM, cds.rpm, SDATA_SRC_CDS, now_ms);
        updated = 1;
    }
    if (cds.fuel_valid && (!g_sd.tel.ch[SDATA_CH_FUEL].valid || g_sd.tel.ch[SDATA_CH_FUEL].source != SDATA_SRC_MOIP)) {
        sdata_telemetry_set_num(&g_sd.tel, SDATA_CH_FUEL, cds.fuel_01l, SDATA_SRC_CDS, now_ms);
        updated = 1;
    }
    if (cds.spd_valid && (!g_sd.tel.ch[SDATA_CH_SPD].valid || g_sd.tel.ch[SDATA_CH_SPD].source != SDATA_SRC_MOIP)) {
        sdata_telemetry_set_num(&g_sd.tel, SDATA_CH_SPD, cds.spd_kmh, SDATA_SRC_CDS, now_ms);
        updated = 1;
    }
    if (cds.range_valid && (!g_sd.tel.tank_range_valid || g_sd.tel.rhmi_fuel_events == 0u)) {
        g_sd.tel.tank_range_km = cds.range_km;
        g_sd.tel.tank_range_valid = 1;
        updated = 1;
    }
    sdata_mutex_unlock(&g_sd_mtx);
    return updated;
}

static int hsfz_recv_exact(sdata_sock_t s, uint8_t *buf, size_t need, uint32_t deadline_ms)
{
    size_t got = 0u;
    while (got < need) {
        uint32_t now = sdata_clock_ms();
        int32_t left = (int32_t)(deadline_ms - now);
        int r;
        if (left <= 0 || poll_cancelled()) return -1;
        r = sdata_tcp_recv_some(s, buf + got, need - got, left > 150 ? now + 150u : deadline_ms);
        if (r < 0) return r;
        if (r == 0) continue;
        got += (size_t)r;
    }
    return 1;
}

static void hsfz_schedule_fail_backoff(uint32_t now_ms)
{
    if (g_sd.hsfz_fail_backoff_ms < 5000u) {
        g_sd.hsfz_fail_backoff_ms = 5000u;
    } else if (g_sd.hsfz_fail_backoff_ms < 15000u) {
        g_sd.hsfz_fail_backoff_ms = 15000u;
    } else {
        g_sd.hsfz_fail_backoff_ms = 30000u;
    }
    g_sd.hsfz_next_valid = 1;
    g_sd.hsfz_next_ms = now_ms + g_sd.hsfz_fail_backoff_ms;
}

/*
 * 本机 127.0.0.1:6801 (0x63 CIC 主机自身) 只读 HSFZ 电压回退通道：
 *   - 仅在 VOLT 未由 MOIP 锁定有效，且 (ecu_online_count == 0 或 连续 >=4s 未获 MOIP 电压) 时触发
 *   - 严格短连接、发包前必过 sdata_ecu_addr_allowed + sdata_diag_allowed
 *   - 成功 2000ms 轮询；失败 5s -> 15s -> 30s 指数退避，绝不阻塞外部 E-Sys / ISTA / BimmerCode
 */
static int poll_local_cic_volt_hsfz(void)
{
    static const uint8_t k_loopback[4] = { 127u, 0u, 0u, 1u };
    static const uint8_t k_req[3] = { 0x22u, 0x17u, 0x0cu };
    static const uint8_t k_hsfz_tx[11] = {
        0x00u, 0x00u, 0x00u, 0x05u,
        0x00u, 0x01u,
        0xf4u, SDATA_ECU_CIC,
        0x22u, 0x17u, 0x0cu
    };
    static const uint8_t k_alive_rsp[8] = {
        0x00u, 0x00u, 0x00u, 0x02u,
        0x00u, 0x12u,
        0x00u, 0xf4u
    };
    uint32_t loopback_ip = 0u;
    uint32_t now_ms;
    uint32_t deadline_ms;
    int moip_volt_active = 0;
    int allow_now = 0;
    sdata_sock_t sock = SDATA_BAD_SOCK;
    int updated = 0;
    int got_nrc = 0;
    uint8_t nrc_code = 0u;

    if (poll_cancelled() || g_sd.hsfz_port == 0u) return 0;
    if (!sdata_ecu_addr_allowed(SDATA_ECU_CIC) || !sdata_diag_allowed(k_req, sizeof(k_req))) return 0;

    now_ms = sdata_clock_ms();
    sdata_mutex_lock(&g_sd_mtx);
    moip_volt_active = (g_sd.ap.locked[SDATA_CH_VOLT] ||
                        (g_sd.tel.ch[SDATA_CH_VOLT].valid && g_sd.tel.ch[SDATA_CH_VOLT].source == SDATA_SRC_MOIP))
                       ? 1 : 0;
    if (moip_volt_active) {
        g_sd.moip_volt_wait_valid = 0;
        sdata_mutex_unlock(&g_sd_mtx);
        return 0;
    }
    if (g_sd.ecu_online_count == 0) {
        allow_now = 1;
    } else if (!g_sd.moip_volt_wait_valid) {
        g_sd.moip_volt_wait_valid = 1;
        g_sd.moip_volt_wait_since_ms = now_ms;
    } else if ((uint32_t)(now_ms - g_sd.moip_volt_wait_since_ms) >= 4000u) {
        allow_now = 1;
    }
    sdata_mutex_unlock(&g_sd_mtx);

    if (!allow_now || poll_cancelled()) return 0;
    if (g_sd.hsfz_next_valid && (int32_t)(now_ms - g_sd.hsfz_next_ms) < 0) return 0;

    memcpy(&loopback_ip, k_loopback, 4u);
    sock = sdata_tcp_connect_ipv4(loopback_ip, g_sd.hsfz_port, 400u);
    if (poll_cancelled()) {
        if (sock != SDATA_BAD_SOCK) sdata_tcp_close(sock);
        return 0;
    }
    if (sock == SDATA_BAD_SOCK) {
        hsfz_schedule_fail_backoff(now_ms);
        if (!g_sd.hsfz_fail_logged) {
            g_sd.hsfz_fail_logged = 1;
            core_log("HSFZ 127.0.0.1:6801 connect failed (backing off)");
        }
        return 0;
    }

    deadline_ms = now_ms + 2500u;
    if (sdata_tcp_send_all(sock, k_hsfz_tx, sizeof(k_hsfz_tx), sdata_clock_ms() + 400u) <= 0) {
        sdata_tcp_close(sock);
        hsfz_schedule_fail_backoff(sdata_clock_ms());
        return 0;
    }

    for (;;) {
        uint8_t hdr[6];
        uint32_t plen;
        uint16_t ctrl;
        int rr = hsfz_recv_exact(sock, hdr, sizeof(hdr), deadline_ms);
        if (rr <= 0) break;
        plen = ((uint32_t)hdr[0] << 24) |
               ((uint32_t)hdr[1] << 16) |
               ((uint32_t)hdr[2] << 8)  |
               (uint32_t)hdr[3];
        ctrl = (uint16_t)(((uint32_t)hdr[4] << 8) | (uint32_t)hdr[5]);
        if (plen > SD_HSFZ_MAX_PAYLOAD) {
            break;
        }
        if (plen > 0u) {
            if (hsfz_recv_exact(sock, g_hsfz_rx_buf, (size_t)plen, deadline_ms) <= 0) {
                break;
            }
        }
        if (ctrl == SD_HSFZ_CTRL_ACK) {
            continue;
        }
        if (ctrl == SD_HSFZ_CTRL_ALIVE) {
            (void)sdata_tcp_send_all(sock, k_alive_rsp, sizeof(k_alive_rsp), sdata_clock_ms() + 400u);
            continue;
        }
        if (ctrl == SD_HSFZ_CTRL_DATA && plen >= 5u &&
            g_hsfz_rx_buf[0] == SDATA_ECU_CIC && g_hsfz_rx_buf[1] == 0xf4u) {
            if (plen >= 7u &&
                g_hsfz_rx_buf[2] == 0x62u &&
                g_hsfz_rx_buf[3] == 0x17u &&
                g_hsfz_rx_buf[4] == 0x0cu) {
                uint32_t mv = ((uint32_t)g_hsfz_rx_buf[5] << 8) | (uint32_t)g_hsfz_rx_buf[6];
                int32_t volt_01v = (int32_t)sdata_udiv32(mv, 100u);
                if (volt_01v >= 90 && volt_01v <= 165) {
                    uint32_t done_ms = sdata_clock_ms();
                    sdata_mutex_lock(&g_sd_mtx);
                    if (!g_sd.tel.ch[SDATA_CH_VOLT].valid || g_sd.tel.ch[SDATA_CH_VOLT].source != SDATA_SRC_MOIP) {
                        sdata_telemetry_set_num(&g_sd.tel, SDATA_CH_VOLT, volt_01v, SDATA_SRC_HSFZ, done_ms);
                        updated = 1;
                    }
                    sdata_mutex_unlock(&g_sd_mtx);
                    g_sd.hsfz_fail_backoff_ms = 0u;
                    g_sd.hsfz_next_valid = 1;
                    g_sd.hsfz_next_ms = done_ms + 2000u;
                    if (!g_sd.hsfz_ok_logged) {
                        char lbuf[96];
                        g_sd.hsfz_ok_logged = 1;
                        lbuf[0] = '\0';
                        sdata_str_append(lbuf, sizeof(lbuf), "HSFZ 127.0.0.1:6801 0x63 22170C volt=");
                        sdata_append_i32(lbuf, sizeof(lbuf), volt_01v);
                        sdata_str_append(lbuf, sizeof(lbuf), " (0.1V)");
                        core_log(lbuf);
                    }
                    break;
                }
            } else if (g_hsfz_rx_buf[2] == 0x7fu) {
                got_nrc = 1;
                nrc_code = (plen >= 5u) ? g_hsfz_rx_buf[4] : 0u;
                break;
            }
        }
    }

    sdata_tcp_close(sock);
    if (poll_cancelled()) return 0;
    if (!updated) {
        hsfz_schedule_fail_backoff(sdata_clock_ms());
        if (got_nrc && !g_sd.hsfz_fail_logged) {
            char lbuf[96];
            g_sd.hsfz_fail_logged = 1;
            lbuf[0] = '\0';
            sdata_str_append(lbuf, sizeof(lbuf), "HSFZ 127.0.0.1:6801 0x63 22170C NRC=0x");
            sdata_append_hex_u8(lbuf, sizeof(lbuf), nrc_code);
            core_log(lbuf);
        }
    }
    return updated;
}

/* Only the worker closes connections. The abort stays latched across a
 * quick exit/re-entry until the old session has actually been released. */
static void release_session(int paused)
{
    sdata_moip_close(&g_sd.moip);
    sdata_mutex_lock(&g_sd_mtx);
    g_sd.tel.moip_connected = 0;
    g_sd.tel.moip_state = 0;
    if (paused) {
        unsigned i;
        g_sd.hsfz_next_valid = 0;
        g_sd.moip_volt_wait_valid = 0;
        g_sd.f303_oil_defined = 0;
        for (i = 0u; i < SDATA_CH_COUNT; ++i) {
            if (g_sd.tel.ch[i].source == SDATA_SRC_RHMI) continue;
            g_sd.tel.ch[i].valid = 0;
            g_sd.tel.ch[i].source = SDATA_SRC_NONE;
            g_sd.tel.ch[i].text[0] = '\0';
        }
        if (g_sd.running) sdata_moip_clear_abort(&g_sd.moip);
    }
    sdata_mutex_unlock(&g_sd_mtx);
}

/* After a voluntary gap, repeat the normal handshake and registry checks on
 * the last route, without repeating ECU discovery or redefining F303.
 * If registration fails, let the normal backoff and route search take over. */
static int resume_batch(sdata_moip_cfg_t *cfg, uint16_t tx_dev)
{
    cfg->auto_pick_preferred = 0;
    if (open_transport(cfg) != 0)
        return -1;
    g_sd.moip.tx_dev_id = tx_dev;
    sdata_mutex_lock(&g_sd_mtx);
    g_sd.silent_rounds = 0u;
    g_sd.tel.moip_state = 2;
    g_sd.tel.moip_connected = 1;
    sdata_mutex_unlock(&g_sd_mtx);
    return 0;
}

/* Sleep only while the same policy still applies. Focus gain should not
 * have to wait out a background gap or a failed connection's backoff. */
static void poll_wait(uint32_t delay, int mode)
{
    uint32_t slept = 0u;
    while (!poll_cancelled() && !g_sd.snapshot_req && g_sd.poll_mode == mode && slept < delay) {
        sdata_sleep_ms(50u);
        slept += 50u;
    }
}

static void *worker_main(void *arg)
{
    sdata_moip_cfg_t cfg;
    uint32_t backoff_ms = 1000u;
    uint32_t conn_ok_ms = 0u;
    uint32_t flags_ms = sdata_clock_ms();
    int resume = OPEN_FULL;
    uint16_t resume_dev = 0u;
    (void)arg;
    memset(&cfg, 0, sizeof(cfg));

    /* 初始配置与 PID 映射已在 sd_core_bind() 启动线程前加载完毕，避免与外部回调并发写竞态 */
    push_ui();

    while (g_sd.running) {
        /* 幂等挂载 HMI GUI 主线程 500ms 定时器（驱动顶部时间旁框与右侧分屏） */
        sdata_native_try_arm();

        if ((uint32_t)(sdata_clock_ms() - flags_ms) >= 1000u) {
            int no_bar = sdata_file_exists(g_sd.path_no_bar);
            int no_split = sdata_file_exists(g_sd.path_no_split);
            flags_ms = sdata_clock_ms();
            if (g_sd.no_bar != no_bar || g_sd.no_split != no_split) {
                sdata_mutex_lock(&g_sd_mtx);
                g_sd.no_bar = no_bar;
                g_sd.no_split = no_split;
                update_poll_mode_locked();
                sdata_mutex_unlock(&g_sd_mtx);
                push_ui();
            }
        }
        if (g_sd.moip.abort_flag) {
            release_session(1);
            resume = OPEN_FULL;
            backoff_ms = 1000u;
            if (g_sd.running) core_log("Polling paused: diagnostic session released");
            push_ui();
        }
        if (!g_sd.running) break;
        if (g_sd.poll_mode == POLL_IDLE) {
            sdata_sleep_ms(100u);
            continue;
        }

        if (g_sd.snapshot_req) {
            g_sd.snapshot_req = 0;
            save_snapshot_now();
        }

        if (g_sd.rescan_req) {
            resume = OPEN_FULL;
            g_sd.rescan_req = 0;
            release_session(0);
            sdata_mutex_lock(&g_sd_mtx);
            sdata_autoprobe_reset(&g_sd.ap);
            g_sd.hits_logged = 0;
            g_sd.probe_to_logged = 0u;
            g_sd.probe_to_cap_logged = 0;
            g_sd.hsfz_next_valid = 0;
            g_sd.hsfz_fail_backoff_ms = 0u;
            g_sd.moip_volt_wait_valid = 0;
            g_sd.consec_io_errs = 0;
            g_sd.consec_most_errs = 0;
            memset(g_sd.ch_fail_logged, 0, sizeof(g_sd.ch_fail_logged));
            memset(g_sd.ecu_online, 0, sizeof(g_sd.ecu_online));
            g_sd.ecu_online_count = 0;
            g_sd.dme_vendor = SDATA_DME_VENDOR_ANY;
            g_sd.cached_tester = 0u;
            g_sd.tcp_preferred = 0u;
            g_sd.route_hit_ecu = 0u;
            g_sd.reg_logged = 0;
            g_sd.dme_f150_prof = SDATA_F150_PROF_NONE;
            g_sd.dme_f150_idx = 0u;
            g_sd.f_4000_hit_logged = 0;
            g_sd.f303_oil_defined = 0;
            g_sd.f303_oil_disabled = 0;
            g_sd.f303_oil_hit_logged = 0;
            g_sd.f303_oil_fails = 0u;
            g_sd.f303_oil_next_ms = 0u;
            sdata_str_copy(g_sd.hint, sizeof(g_sd.hint), "Rescanning 4 ECUs...");
            sdata_mutex_unlock(&g_sd_mtx);
            backoff_ms = 500u;
            push_ui();
        }

        if (poll_cancelled()) continue;
        if (!g_sd.tel.moip_connected) {
            uint32_t max_backoff = g_sd.ever_connected ? 15000u : 3000u;
            int warm = resume;
            int mode = g_sd.poll_mode;
            int result;
            resume = OPEN_FULL;
            result = warm ? resume_batch(&cfg, resume_dev) : open_session(&cfg);
            if (poll_cancelled()) continue;
            if (result == 0) {
                conn_ok_ms = sdata_clock_ms();
                /* F0 definitions require a fresh identity on every connection,
                 * including a voluntary background polling gap. */
                if (!warm || g_sd.engine_map == MAP_MSS60) {
                    sdata_mutex_lock(&g_sd_mtx);
                    g_sd.consec_most_errs = 0;
                    (void)sdata_autoprobe_maybe_revive(&g_sd.ap, &g_sd.map, conn_ok_ms, 1u);
                    sdata_mutex_unlock(&g_sd_mtx);
                    probe_ecu_ident(warm);
                    if (g_sd.tel.moip_connected && !poll_cancelled()) {
                        if (g_sd.engine_map == MAP_UNIVERSAL) discover_real_dids();
                    }
                } else if (warm == RESUME_DDE) {
                    probe_ecu_ident(RESUME_DDE);
                }
                if (poll_cancelled()) continue;
                push_ui();
            } else {
                (void)apply_native_cds_fallback();
                (void)poll_local_cic_volt_hsfz();
                if (poll_cancelled()) continue;
                push_ui();
                poll_wait(backoff_ms, mode);
                if (backoff_ms < max_backoff) {
                    backoff_ms *= 2u;
                    if (backoff_ms > max_backoff) backoff_ms = max_backoff;
                }
                continue;
            }
        }

        if (g_sd.tel.moip_connected && g_sd.engine_map == MAP_MSS60 && !g_sd.moip.mss60_confirmed &&
            (uint32_t)(sdata_clock_ms() - g_sd.mss60_ident_ms) >= 3000u && !poll_cancelled()) {
            probe_ecu_ident(RESUME_BATCH);
        }
        if (g_sd.tel.moip_connected && g_sd.dde_ident_delay &&
            (uint32_t)(sdata_clock_ms() - g_sd.dde_ident_ms) >= g_sd.dde_ident_delay) {
            int missing;
            sdata_mutex_lock(&g_sd_mtx);
            /* Generic RPM can work before the KWP temperature profile is known. */
            missing = !g_sd.tel.ch[SDATA_CH_WT].valid && !g_sd.tel.ch[SDATA_CH_OIL].valid;
            sdata_mutex_unlock(&g_sd_mtx);
            if (missing) probe_ecu_ident(RESUME_DDE);
            else g_sd.dde_ident_ms = sdata_clock_ms();
            if (poll_cancelled()) continue;
        }
        if (g_sd.tel.moip_connected) {
            poll_rules_round();
        }
        if (poll_cancelled()) continue;
        (void)apply_native_cds_fallback();
        (void)poll_local_cic_volt_hsfz();
        if (poll_cancelled()) continue;
        {
            uint32_t max_backoff = g_sd.ever_connected ? 15000u : 3000u;
            if (g_sd.tel.moip_connected && (uint32_t)(sdata_clock_ms() - conn_ok_ms) >= 30000u) {
                backoff_ms = 1000u;
            } else if (!g_sd.tel.moip_connected && backoff_ms < max_backoff) {
                backoff_ms *= 2u;
                if (backoff_ms > max_backoff) backoff_ms = max_backoff;
            }
        }
        if (!g_sd.hits_logged && g_sd.tel.moip_connected && g_sd.ecu_online_count > 0) {
            g_sd.hits_logged = 1;
        }
        push_ui();

        if (g_sd.tel.moip_connected && g_sd.dde_silent_rounds >= SD_SILENT_ROUNDS && begin_reopen()) {
            /* Keep KOMBI's known route. Re-register it and recheck the DDE
             * without scanning all testers or clearing working readings. */
            g_sd.dde_silent_rounds = 0u;
            resume = RESUME_DDE;
            recovery_log("DDE7: 2C10 silent, reopening on current tester");
        } else if (g_sd.tel.moip_connected && g_sd.block_failed_rounds >= SD_SILENT_ROUNDS &&
                   begin_reopen()) {
            /* Repeat the ordinary registration on the same route. Preserve
             * KOMBI and the normal expiry of old engine samples. */
            g_sd.block_failed_rounds = 0u;
            resume = RESUME_BATCH;
            recovery_log("Siemens: 224000 unavailable, reopening on current tester");
        } else if (g_sd.poll_mode == POLL_BACKGROUND && g_sd.tel.moip_connected &&
                   (uint32_t)(sdata_clock_ms() - conn_ok_ms) >= SD_BG_BATCH_MS) {
            resume = RESUME_BATCH;
        }
        if (resume != OPEN_FULL) {
            cfg.tester = g_sd.moip.tester;
            resume_dev = g_sd.moip.tx_dev_id;
            release_session(0);
            if (g_sd.poll_mode == POLL_BACKGROUND) poll_wait(SD_BG_GAP_MS, POLL_BACKGROUND);
        } else {
            poll_wait(g_sd.poll_interval_ms, g_sd.poll_mode);
        }
    }

    sdata_moip_close(&g_sd.moip);
    return (void *)0;
}

static void on_action(uint32_t action_id)
{
    if (!g_sd.running || !g_sd_mtx_inited) return;
    if (action_id == SD_ACT_OPEN_TOP_MENU) {
        int bar_mode, lang;
        sdata_mutex_lock(&g_sd_mtx);
        if (!g_sd.running) {
            sdata_mutex_unlock(&g_sd_mtx);
            return;
        }
        bar_mode = g_sd.bar.mode;
        lang = g_sd.lang;
        g_sd.ui_valid = 0u;
        sdata_mutex_unlock(&g_sd_mtx);
        push_top_menu_models(bar_mode, lang);
        if (g_sd.running && g_sd.host.trigger_event) {
            g_sd.host.trigger_event(g_sd.host.user, SD_EVT_OPEN_TOP_MENU);
        }
        return;
    }
    if (action_id == SD_ACT_TOGGLE_BG) {
        uint8_t v[2];
        int enabled, saved;
        sdata_mutex_lock(&g_sd_mtx);
        if (!g_sd.running) {
            sdata_mutex_unlock(&g_sd_mtx);
            return;
        }
        enabled = !g_sd.poll_background;
        g_sd.poll_background = enabled;
        update_poll_mode_locked();
        v[0] = enabled ? '1' : '0';
        v[1] = '\n';
        saved = sdata_file_write_all(g_sd.path_poll_cfg, v, sizeof(v));
        sdata_mutex_unlock(&g_sd_mtx);
        if (saved != 0) core_log("poll_bg.cfg write failed, setting is temporary");
        core_log(enabled ? "Background polling on" : "Foreground only");
        push_ui();
        return;
    }
    if (action_id == SD_ACT_TOGGLE_LANG) {
        int new_lang;
        sdata_mutex_lock(&g_sd_mtx);
        if (!g_sd.running) {
            sdata_mutex_unlock(&g_sd_mtx);
            return;
        }
        if (g_sd.ru_en_only)
            g_sd.lang = g_sd.lang == SDATA_LANG_EN ? SDATA_LANG_RU : SDATA_LANG_EN;
        else if (++g_sd.lang >= SDATA_LANG_COUNT)
            g_sd.lang = SDATA_LANG_ZH;
        new_lang = g_sd.lang;
        save_lang_cfg();
        sdata_mutex_unlock(&g_sd_mtx);
        sdata_native_set_lang(new_lang);
        push_ui();
        return;
    }
    if (action_id >= SD_ACT_TOP_OPT_OFF && action_id <= SD_ACT_TOP_OPT_FUEL) {
        int new_mode = (int)(action_id - SD_ACT_TOP_OPT_OFF);
        sdata_mutex_lock(&g_sd_mtx);
        if (!g_sd.running) {
            sdata_mutex_unlock(&g_sd_mtx);
            return;
        }
        g_sd.bar.mode = new_mode;
        g_sd.bar.enabled = (new_mode != SDATA_BAR_OFF) ? 1 : 0;
        update_poll_mode_locked();
        save_top_bar_cfg();
        sdata_mutex_unlock(&g_sd_mtx);
        push_ui();
        return;
    }
    if (action_id == SD_ACT_TOGGLE_SPLIT) {
        sdata_mutex_lock(&g_sd_mtx);
        if (!g_sd.running) {
            sdata_mutex_unlock(&g_sd_mtx);
            return;
        }
        g_sd.split_enabled = !g_sd.split_enabled;
        update_poll_mode_locked();
        save_split_cfg();
        sdata_mutex_unlock(&g_sd_mtx);
        /* Change the overlay only. Native right-focus input owns navigation. */
        push_ui();
        return;
    }
}

static void on_page_focus(int focused)
{
    if (!g_sd.running || !g_sd_mtx_inited) return;
    sdata_mutex_lock(&g_sd_mtx);
    if (!g_sd.running) {
        sdata_mutex_unlock(&g_sd_mtx);
        return;
    }
    g_sd.page_focused = focused != 0;
    if (focused) g_sd.page_focus_seen = 1;
    g_sd.ui_valid = 0u;
    update_poll_mode_locked();
    sdata_mutex_unlock(&g_sd_mtx);
    push_ui();
}

static void on_rhmi_data(uint32_t model_id, const char *utf8_val)
{
    int32_t v = 0;
    int updated = 0;
    if (!g_sd.running || !g_sd_mtx_inited) return;
    if (!utf8_val || utf8_val[0] == '\0') return;
    if (sdata_parse_i32(utf8_val, &v) != 0) return;

    sdata_mutex_lock(&g_sd_mtx);
    if (!g_sd.running) {
        sdata_mutex_unlock(&g_sd_mtx);
        return;
    }
    if (model_id == SD_DATA_TANKRANGE) {
        ++g_sd.tel.rhmi_fuel_events;
        if (v >= 0 && v <= 2000) {
            g_sd.tel.tank_range_km = v;
            g_sd.tel.tank_range_valid = 1;
            updated = 1;
        }
    } else if (model_id == SD_DATA_MILEAGE) {
        ++g_sd.tel.rhmi_clock_events;
    }
    sdata_mutex_unlock(&g_sd_mtx);
    if (updated) push_ui();
}

static void core_destroy(void)
{
    if (!g_sd.running && !g_sd.worker.active) return;
    if (g_sd_mtx_inited) {
        sdata_mutex_lock(&g_sd_mtx);
        g_sd.running = 0;
        sdata_moip_request_abort(&g_sd.moip);
        sdata_mutex_unlock(&g_sd_mtx);
    } else {
        g_sd.running = 0;
        sdata_moip_request_abort(&g_sd.moip);
    }
    if (g_sd.worker.active) {
        sdata_thread_join(&g_sd.worker);
    }
    sdata_native_shutdown();
    sdata_moip_close(&g_sd.moip);
    /* 静态全局 g_sd_mtx 永不调用 pthread_mutex_destroy，彻底避免关机残余回调 UAF */
}

static const sd_core_ops_t g_core_ops = {
    SD_CORE_ABI_VERSION,
    &on_action,
    &on_page_focus,
    &on_rhmi_data,
    &core_destroy
};

const sd_core_ops_t *sd_core_bind(const sd_host_ops_t *host)
{
#ifdef SDATA_HOST_TEST
    uint32_t timeout_ms = SDATA_DEFAULT_TIMEOUT_MS;
#else
    uint32_t timeout_ms = 15000u; /* 实车放宽至 15 秒，避免总线偶发延迟导致顶栏短暂闪白 */
#endif
    int loaded_custom_map = 0;
    if (!host || host->abi_version != SD_CORE_ABI_VERSION) return (const sd_core_ops_t *)0;

    /* 无论 running 是否已被置 0，只要旧工作线程尚未 join 完毕就必须先等其完全停止 */
    if (g_sd.running || g_sd.worker.active) {
        core_destroy();
    }

    if (!g_sd_mtx_inited) {
        if (sdata_mutex_init(&g_sd_mtx) != 0) {
            return (const sd_core_ops_t *)0;
        }
        g_sd_mtx_inited = 1;
    }

    sdata_mutex_lock(&g_sd_mtx);
    memset(&g_sd, 0, sizeof(g_sd));
    memcpy(&g_sd.host, host, sizeof(*host));
    sdata_bar_init(&g_sd.bar);
    g_sd.split_enabled = 1;
    sdata_autoprobe_init(&g_sd.ap);
    sdata_moip_init(&g_sd.moip);

    sdata_str_copy(g_sd.data_dir, sizeof(g_sd.data_dir), SD_DATA_DIR);
    g_sd.tcp_port = SDATA_MOIP_DEFAULT_PORT;
    g_sd.hsfz_port = SD_HSFZ_DEFAULT_PORT;
    g_sd.qnx_allowed = sdata_qnx_chan_supported();
    g_sd.use_qnx_channel = g_sd.qnx_allowed;
    g_sd.poll_interval_ms = 350u;
    g_sd.skip_wide_scan = 0;

#ifdef SDATA_HOST_TEST
    g_sd.skip_wide_scan = 1;
    g_sd.hsfz_port = 0u;
    if (g_has_test_cfg) {
        if (g_test_cfg.data_dir && g_test_cfg.data_dir[0] != '\0') {
            sdata_str_copy(g_sd.data_dir, sizeof(g_sd.data_dir), g_test_cfg.data_dir);
        }
        if (g_test_cfg.tcp_port > 0u) g_sd.tcp_port = g_test_cfg.tcp_port;
        if (g_test_cfg.hsfz_port > 0u) g_sd.hsfz_port = g_test_cfg.hsfz_port;
        g_sd.qnx_allowed = g_test_cfg.use_qnx_channel;
        g_sd.use_qnx_channel = g_test_cfg.use_qnx_channel;
        if (g_test_cfg.poll_interval_ms > 0u) g_sd.poll_interval_ms = g_test_cfg.poll_interval_ms;
        if (g_test_cfg.timeout_ms > 0u) timeout_ms = g_test_cfg.timeout_ms;
    }
#endif

    sdata_telemetry_init(&g_sd.tel, timeout_ms);
    make_path(g_sd.path_pid_map,     sizeof(g_sd.path_pid_map),     g_sd.data_dir, "pid_map.ini");
    make_path(g_sd.path_hmi_profile, sizeof(g_sd.path_hmi_profile), g_sd.data_dir, "hmi_profile.ini");
    make_path(g_sd.path_lang_cfg,    sizeof(g_sd.path_lang_cfg),    g_sd.data_dir, "lang.cfg");
    make_path(g_sd.path_top_cfg,     sizeof(g_sd.path_top_cfg),     g_sd.data_dir, "top_bar.cfg");
    make_path(g_sd.path_old_top_cfg, sizeof(g_sd.path_old_top_cfg), g_sd.data_dir, "top_temp.cfg");
    make_path(g_sd.path_split_cfg,   sizeof(g_sd.path_split_cfg),   g_sd.data_dir, "split_bar.cfg");
    make_path(g_sd.path_poll_cfg,    sizeof(g_sd.path_poll_cfg),    g_sd.data_dir, "poll_bg.cfg");
    make_path(g_sd.path_no_bar,      sizeof(g_sd.path_no_bar),      g_sd.data_dir, "nobar.off");
    make_path(g_sd.path_no_split,    sizeof(g_sd.path_no_split),    g_sd.data_dir, "nosplit.off");
    make_path(g_sd.path_snapshot,    sizeof(g_sd.path_snapshot),    g_sd.data_dir, "snapshot.txt");
    make_path(g_sd.path_probe_hits,  sizeof(g_sd.path_probe_hits),  g_sd.data_dir, "probe_hits.txt");
    make_path(g_sd.path_scan_done,        sizeof(g_sd.path_scan_done),        g_sd.data_dir, "did_scan.done");
    make_path(g_sd.path_enable_wide_scan, sizeof(g_sd.path_enable_wide_scan), g_sd.data_dir, "enable_wide_scan");
    make_path(g_sd.path_log,              sizeof(g_sd.path_log),              g_sd.data_dir, "sdata.log");

    /* 在启动工作线程和对外暴露回调前同步完成初始配置加载，彻底根除初始化期无锁数据竞态 */
    (void)sdata_mkdir_p(g_sd.data_dir);
    load_top_bar_cfg();
    load_split_cfg();
    load_poll_cfg();
    g_sd.no_bar = sdata_file_exists(g_sd.path_no_bar);
    g_sd.no_split = sdata_file_exists(g_sd.path_no_split);
    update_poll_mode_locked();
    load_lang_cfg();
    {
        char marker[160];
        make_path(marker, sizeof(marker), g_sd.data_dir, "ru_en.on");
        g_sd.ru_en_only = sdata_file_exists(marker);
        if (g_sd.ru_en_only && g_sd.lang != SDATA_LANG_EN)
            g_sd.lang = SDATA_LANG_RU;
    }
    if (sdata_pid_map_load_file(&g_sd.map, g_sd.path_pid_map) == 0) {
        loaded_custom_map = 1;
        g_sd.stock_s65_template = stock_s65_template(&g_sd.map);
    } else {
        sdata_pid_map_load_universal_autoprobe(&g_sd.map);
    }

    sdata_native_init(host->user, &native_log_cb);
    sdata_native_set_profile_path(g_sd.path_hmi_profile);
    sdata_native_set_lang(g_sd.lang);
    g_sd.running = 1;
    sdata_str_copy(g_sd.hint, sizeof(g_sd.hint), "Connecting mtp03...");
    sdata_mutex_unlock(&g_sd_mtx);

    core_log("v1.1.11");
    core_log(g_sd.poll_background ? "v1.1.11 background polling on" : "v1.1.11 foreground only");
    core_log(loaded_custom_map ? "Loaded custom pid_map.ini"
                               : "Loaded built-in universal BMW CIC autoprobe table");

    if (sdata_thread_start(&g_sd.worker, &worker_main, (void *)0) != 0) {
        sdata_mutex_lock(&g_sd_mtx);
        g_sd.running = 0;
        sdata_mutex_unlock(&g_sd_mtx);
        sdata_native_shutdown();
        return (const sd_core_ops_t *)0;
    }
    return &g_core_ops;
}
