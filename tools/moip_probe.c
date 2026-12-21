/*
 * BMW E92 CIC MOIP 1.2 严格只读探针 CLI (moip_probe)。
 *
 * 零 <stdio.h> / <stdlib.h> 依赖，同一份源码可同时在宿主机和 QNX 6.3.2 SH-4 (-ffreestanding -nostdinc) 编译。
 *
 * 用法:
 *   moip_probe [-p port] [-t tester-hex] [--settle ms] [--log file] --scan-e92
 *   moip_probe [-p port] [-t tester-hex] [--settle ms] [--log file] --e92-discovery
 *   moip_probe [-p port] [-t tester-hex] [--settle ms] [--log file] --e92-full-scan
 *   moip_probe [-p port] [-t tester-hex] [--settle ms] [--log file] <ecu-hex> <req-hex>...
 *
 * 严格只读：所有请求强制经过 sdata_diag_allowed()，拒绝 0x14 与任何写入服务。
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "sdata/math_u32.h"
#include "sdata/moip_ro.h"
#include "sdata/plat.h"
#include "sdata/telemetry.h"

static void emit_line(const char *log_path, const char *line)
{
    size_t len;
    if (!line) return;
    len = sdata_str_len(line);
    sdata_stdout_write(line, len);
    sdata_stdout_write("\n", 1u);
    if (log_path) {
        (void)sdata_file_append_all(log_path, (const uint8_t *)line, len);
        (void)sdata_file_append_all(log_path, (const uint8_t *)"\n", 1u);
    }
}

static void emit_err(const char *msg)
{
    if (!msg) return;
    sdata_stdout_write(msg, sdata_str_len(msg));
    sdata_stdout_write("\n", 1u);
}

static void append_hex_u16(char *dst, size_t cap, uint16_t v)
{
    sdata_append_hex_u8(dst, cap, (uint8_t)((v >> 8) & 0xffu));
    sdata_append_hex_u8(dst, cap, (uint8_t)(v & 0xffu));
}

static void log_registry_testers(const sdata_moip_t *m, const char *log_path)
{
    char line[256];
    char list[128];
    unsigned k;
    list[0] = '\0';
    for (k = 0u; k < (unsigned)m->reg_tester_count; ++k) {
        if (k > 0u) sdata_append_char(list, sizeof(list), ',');
        sdata_append_hex_u8(list, sizeof(list), m->reg_testers[k]);
    }
    if (list[0] == '\0') sdata_str_copy(list, sizeof(list), "NONE");

    line[0] = '\0';
    sdata_str_append(line, sizeof(line), "MOIP_REGISTRY testers=");
    sdata_str_append(line, sizeof(line), list);
    emit_line(log_path, line);
}

static void log_full_registry(const sdata_moip_t *m, const char *log_path)
{
    char line[256];
    unsigned k, col = 0u;
    if (!m || m->reg_entry_count == 0u) return;

    line[0] = '\0';
    sdata_str_append(line, sizeof(line), "MOIP_REG_ALL count=");
    sdata_append_u32(line, sizeof(line), (uint32_t)m->reg_entry_count);
    emit_line(log_path, line);

    line[0] = '\0';
    for (k = 0u; k < (unsigned)m->reg_entry_count; ++k) {
        if (col == 0u) {
            sdata_str_copy(line, sizeof(line), "MOIP_REG_CHUNK ");
        } else {
            sdata_append_char(line, sizeof(line), ' ');
        }
        append_hex_u16(line, sizeof(line), m->reg_entries[k].device_id);
        sdata_append_char(line, sizeof(line), ':');
        sdata_append_hex_u8(line, sizeof(line), m->reg_entries[k].fblock);
        sdata_append_char(line, sizeof(line), '/');
        sdata_append_hex_u8(line, sizeof(line), m->reg_entries[k].inst);
        ++col;
        if (col == 12u) {
            emit_line(log_path, line);
            col = 0u;
        }
    }
    if (col > 0u) {
        emit_line(log_path, line);
    }
}

static void log_raw_traces(const sdata_moip_t *m, const char *log_path)
{
    char line[256];
    unsigned k;
    if (!m || m->raw_trace_count == 0u) return;
    for (k = 0u; k < (unsigned)m->raw_trace_count; ++k) {
        const sdata_moip_raw_trace_t *tr = &m->raw_traces[k];
        line[0] = '\0';
        sdata_str_append(line, sizeof(line), "MOIP_RAW_TRACE len=");
        sdata_append_u32(line, sizeof(line), (uint32_t)tr->total_len);
        sdata_str_append(line, sizeof(line), " hex=");
        sdata_append_hex_bytes(line, sizeof(line), tr->bytes, (size_t)tr->saved_len, ' ');
        emit_line(log_path, line);
    }
}

static void log_open_status(const sdata_moip_t *m, const sdata_moip_cfg_t *cfg,
                            int opened, uint32_t elapsed_ms, const char *log_path)
{
    char head[320];
    head[0] = '\0';
    sdata_str_append(head, sizeof(head), "MOIP_OPEN port=");
    sdata_append_u32(head, sizeof(head), (uint32_t)cfg->port);
    sdata_str_append(head, sizeof(head), " tester=");
    sdata_append_hex_u8(head, sizeof(head), cfg->tester);
    sdata_str_append(head, sizeof(head), " rc=");
    sdata_append_i32(head, sizeof(head), opened);
    sdata_str_append(head, sizeof(head), " ms=");
    sdata_append_u32(head, sizeof(head), elapsed_ms);
    sdata_str_append(head, sizeof(head), " ver=");
    sdata_append_u32(head, sizeof(head), (uint32_t)m->ver_major);
    sdata_append_char(head, sizeof(head), '.');
    sdata_append_u32(head, sizeof(head), (uint32_t)m->ver_minor);
    sdata_str_append(head, sizeof(head), " network=");
    sdata_append_i32(head, sizeof(head), m->network);
    sdata_str_append(head, sizeof(head), " listed=");
    sdata_append_i32(head, sizeof(head), m->listed);
    sdata_str_append(head, sizeof(head), " proto=");
    sdata_str_append(head, sizeof(head), m->proto_gmtp ? "GMTP" : "MOIP");
    sdata_str_append(head, sizeof(head), " dev=");
    append_hex_u16(head, sizeof(head), m->device_id);
    sdata_str_append(head, sizeof(head), " real=");
    append_hex_u16(head, sizeof(head), m->real_device_id);
    sdata_str_append(head, sizeof(head), " hb=");
    sdata_append_u32(head, sizeof(head), m->hb_replied);
    emit_line(log_path, head);
}

static int tester_was_tried(const uint8_t *tried, unsigned tried_count, uint8_t t)
{
    unsigned k;
    for (k = 0u; k < tried_count; ++k) {
        if (tried[k] == t) return 1;
    }
    return 0;
}

static int pick_next_tester(const uint8_t *cands, unsigned cand_count,
                            const uint8_t *tried, unsigned tried_count,
                            uint8_t *out)
{
    static const uint8_t prio[9] = {
        0xfau, 0xf4u, 0xf1u, 0xf2u, 0xf3u, 0xf5u, 0xf6u, 0xf8u, 0xf9u
    };
    unsigned p, k;
    if (!cands || cand_count == 0u || !out) return 0;

    for (p = 0u; p < 9u; ++p) {
        uint8_t want = prio[p];
        if (tester_was_tried(tried, tried_count, want)) continue;
        for (k = 0u; k < cand_count; ++k) {
            if (cands[k] == want) {
                *out = want;
                return 1;
            }
        }
    }
    for (k = 0u; k < cand_count; ++k) {
        if (!tester_was_tried(tried, tried_count, cands[k])) {
            *out = cands[k];
            return 1;
        }
    }
    return 0;
}

/* 单线程 CLI 静态大缓冲，避免 SH-4 主线程栈深超过 2 KB 且防止长帧日志截断 */
static sdata_moip_t       g_probe_moip;
static sdata_diag_frame_t g_probe_reply;
static char               g_probe_req_hex[SDATA_DIAG_MAX_REQ * 2u + 4u];
static char               g_probe_line[SDATA_DIAG_MAX_RSP * 3u + SDATA_DIAG_MAX_REQ * 2u + 128u];

static int run_one_query_to(sdata_moip_t *m, const sdata_moip_cfg_t *cfg,
                            uint8_t ecu, const uint8_t *req, size_t req_len,
                            const char *log_path,
                            uint32_t resp_ms, uint32_t pend_ms,
                            int quiet_nrc, uint8_t *out_nrc)
{
    uint8_t nrc = 0u;
    uint32_t t0;
    int r;

    if (out_nrc) *out_nrc = 0u;

    g_probe_req_hex[0] = '\0';
    sdata_append_hex_bytes(g_probe_req_hex, sizeof(g_probe_req_hex), req, req_len, '\0');

    g_probe_line[0] = '\0';
    sdata_str_append(g_probe_line, sizeof(g_probe_line), "PROBE ecu=");
    sdata_append_hex_u8(g_probe_line, sizeof(g_probe_line), ecu);
    sdata_str_append(g_probe_line, sizeof(g_probe_line), " req=");
    sdata_str_append(g_probe_line, sizeof(g_probe_line), g_probe_req_hex);

    if (!sdata_ecu_addr_allowed(ecu)) {
        sdata_str_append(g_probe_line, sizeof(g_probe_line), " REFUSED (broadcast ecu)");
        emit_line(log_path, g_probe_line);
        return 3;
    }

    if (!sdata_diag_allowed(req, req_len)) {
        sdata_str_append(g_probe_line, sizeof(g_probe_line), " REFUSED (read-only allowlist)");
        emit_line(log_path, g_probe_line);
        return 3;
    }

    t0 = sdata_clock_ms();
    r = sdata_diag_query(m, cfg, ecu, req, req_len, &g_probe_reply, &nrc, resp_ms, pend_ms);
    if (out_nrc) *out_nrc = nrc;

    if (r == 0) {
        sdata_str_append(g_probe_line, sizeof(g_probe_line), " result=OK ms=");
        sdata_append_u32(g_probe_line, sizeof(g_probe_line), sdata_clock_ms() - t0);
        sdata_str_append(g_probe_line, sizeof(g_probe_line), " data=");
        sdata_append_hex_bytes(g_probe_line, sizeof(g_probe_line), g_probe_reply.bytes, g_probe_reply.size, ' ');
        emit_line(log_path, g_probe_line);
    } else if (r == 1) {
        if (!quiet_nrc) {
            sdata_str_append(g_probe_line, sizeof(g_probe_line), " result=NRC nrc=");
            sdata_append_hex_u8(g_probe_line, sizeof(g_probe_line), nrc);
            sdata_str_append(g_probe_line, sizeof(g_probe_line), " ms=");
            sdata_append_u32(g_probe_line, sizeof(g_probe_line), sdata_clock_ms() - t0);
            emit_line(log_path, g_probe_line);
        }
    } else if (r == 2) {
        if (!quiet_nrc) {
            sdata_str_append(g_probe_line, sizeof(g_probe_line), " result=TIMEOUT ms=");
            sdata_append_u32(g_probe_line, sizeof(g_probe_line), sdata_clock_ms() - t0);
            emit_line(log_path, g_probe_line);
        }
    } else {
        sdata_str_append(g_probe_line, sizeof(g_probe_line), " result=ERR most_err=");
        sdata_append_hex_u8(g_probe_line, sizeof(g_probe_line), m->most_error);
        sdata_str_append(g_probe_line, sizeof(g_probe_line), " info=");
        sdata_append_hex_u8(g_probe_line, sizeof(g_probe_line), m->most_info);
        sdata_str_append(g_probe_line, sizeof(g_probe_line), " ms=");
        sdata_append_u32(g_probe_line, sizeof(g_probe_line), sdata_clock_ms() - t0);
        emit_line(log_path, g_probe_line);
    }
    return (r < 0) ? 3 : r;
}

static int run_one_query(sdata_moip_t *m, const sdata_moip_cfg_t *cfg,
                         uint8_t ecu, const uint8_t *req, size_t req_len,
                         const char *log_path)
{
    return run_one_query_to(m, cfg, ecu, req, req_len, log_path, 3000u, 5000u, 0, (uint8_t *)0);
}

static void emit_ecu_header(const char *name, uint8_t ecu, const char *log_path)
{
    char note[64];
    note[0] = '\0';
    sdata_str_append(note, sizeof(note), "# ECU ");
    sdata_str_append(note, sizeof(note), name);
    sdata_str_append(note, sizeof(note), " (0x");
    sdata_append_hex_u8(note, sizeof(note), ecu);
    sdata_str_append(note, sizeof(note), ")");
    emit_line(log_path, note);
}

static void emit_scan_summary(const char *log_path, uint8_t ecu,
                              const char *prefix, uint8_t s_hi, uint8_t s_lo,
                              uint8_t e_hi, uint8_t e_lo, int has_hi,
                              uint32_t ok_cnt, uint32_t nrc_cnt, uint32_t to_cnt,
                              int aborted)
{
    char line[192];
    line[0] = '\0';
    sdata_str_append(line, sizeof(line), "SCAN_SUMMARY ecu=");
    sdata_append_hex_u8(line, sizeof(line), ecu);
    sdata_str_append(line, sizeof(line), " range=");
    sdata_str_append(line, sizeof(line), prefix);
    if (has_hi) sdata_append_hex_u8(line, sizeof(line), s_hi);
    sdata_append_hex_u8(line, sizeof(line), s_lo);
    sdata_str_append(line, sizeof(line), "..");
    sdata_str_append(line, sizeof(line), prefix);
    if (has_hi) sdata_append_hex_u8(line, sizeof(line), e_hi);
    sdata_append_hex_u8(line, sizeof(line), e_lo);
    sdata_str_append(line, sizeof(line), " ok=");
    sdata_append_u32(line, sizeof(line), ok_cnt);
    sdata_str_append(line, sizeof(line), " nrc=");
    sdata_append_u32(line, sizeof(line), nrc_cnt);
    sdata_str_append(line, sizeof(line), " to=");
    sdata_append_u32(line, sizeof(line), to_cnt);
    if (aborted) sdata_str_append(line, sizeof(line), " ABORTED_BY_TIMEOUT");
    emit_line(log_path, line);
}

static int probe_ecu_alive(sdata_moip_t *m, const sdata_moip_cfg_t *cfg,
                           uint8_t ecu, const char *log_path, int *supports_22)
{
    static const uint8_t req_1a80[2]   = { 0x1au, 0x80u };
    static const uint8_t req_22f150[3] = { 0x22u, 0xf1u, 0x50u };
    uint8_t nrc1 = 0u, nrc2 = 0u;
    int r1, r2;
    int alive = 0;

    if (supports_22) *supports_22 = 0;
    r1 = run_one_query_to(m, cfg, ecu, req_1a80, sizeof(req_1a80), log_path, 1800u, 3000u, 0, &nrc1);
    r2 = run_one_query_to(m, cfg, ecu, req_22f150, sizeof(req_22f150), log_path, 1200u, 2500u, 0, &nrc2);

    if (r1 == 0 || r1 == 1 || r2 == 0 || r2 == 1) alive = 1;
    if (supports_22 && (r2 == 0 || (r2 == 1 && nrc2 != 0x11u))) {
        *supports_22 = 1;
    }
    return alive;
}

static void scan_21_range(sdata_moip_t *m, const sdata_moip_cfg_t *cfg,
                          uint8_t ecu, unsigned start_id, unsigned end_id,
                          const char *log_path)
{
    unsigned id;
    uint32_t ok_cnt = 0u, nrc_cnt = 0u, to_cnt = 0u;
    unsigned consec_to = 0u;
    int aborted = 0;

    for (id = start_id; id <= end_id; ++id) {
        uint8_t req[2];
        int r;
        req[0] = 0x21u;
        req[1] = (uint8_t)id;
        r = run_one_query_to(m, cfg, ecu, req, 2u, log_path, 600u, 2000u, 1, (uint8_t *)0);
        if (r == 0) {
            ++ok_cnt;
            consec_to = 0u;
        } else if (r == 1) {
            ++nrc_cnt;
            consec_to = 0u;
        } else {
            ++to_cnt;
            ++consec_to;
            if (consec_to >= 3u) {
                aborted = 1;
                break;
            }
        }
    }
    emit_scan_summary(log_path, ecu, "21", 0u, (uint8_t)start_id, 0u, (uint8_t)end_id, 0,
                      ok_cnt, nrc_cnt, to_cnt, aborted);
}

static void scan_22_range(sdata_moip_t *m, const sdata_moip_cfg_t *cfg,
                          uint8_t ecu, uint8_t hi, unsigned lo_start, unsigned lo_end,
                          const char *log_path)
{
    unsigned lo;
    uint32_t ok_cnt = 0u, nrc_cnt = 0u, to_cnt = 0u;
    unsigned consec_to = 0u;
    int aborted = 0;

    for (lo = lo_start; lo <= lo_end; ++lo) {
        uint8_t req[3];
        int r;
        req[0] = 0x22u;
        req[1] = hi;
        req[2] = (uint8_t)lo;
        r = run_one_query_to(m, cfg, ecu, req, 3u, log_path, 600u, 2000u, 1, (uint8_t *)0);
        if (r == 0) {
            ++ok_cnt;
            consec_to = 0u;
        } else if (r == 1) {
            ++nrc_cnt;
            consec_to = 0u;
        } else {
            ++to_cnt;
            ++consec_to;
            if (consec_to >= 3u) {
                aborted = 1;
                break;
            }
        }
    }
    emit_scan_summary(log_path, ecu, "22", hi, (uint8_t)lo_start, hi, (uint8_t)lo_end, 1,
                      ok_cnt, nrc_cnt, to_cnt, aborted);
}

static void probe_common_idents(sdata_moip_t *m, const sdata_moip_cfg_t *cfg,
                                uint8_t ecu, const char *log_path)
{
    static const struct {
        uint8_t len;
        uint8_t bytes[3];
    } reqs[4] = {
        { 2u, { 0x1au, 0x86u, 0x00u } },
        { 2u, { 0x1au, 0x87u, 0x00u } },
        { 3u, { 0x22u, 0xf1u, 0x86u } },
        { 3u, { 0x22u, 0xf1u, 0x90u } }
    };
    unsigned j;
    for (j = 0u; j < 4u; ++j) {
        (void)run_one_query_to(m, cfg, ecu, reqs[j].bytes, reqs[j].len, log_path, 1200u, 2500u, 0, (uint8_t *)0);
    }
}

static void run_e92_discovery(sdata_moip_t *m, const sdata_moip_cfg_t *cfg, const char *log_path)
{
    static const struct {
        uint8_t ecu;
        const char *name;
        int probe_local;
    } targets[4] = {
        { SDATA_ECU_JBE,    "JBE",    0 },
        { SDATA_ECU_KOMBI,  "KOMBI",  1 },
        { SDATA_ECU_MSV80,  "MSV80",  1 },
        { SDATA_ECU_GS1912, "GS1912", 1 }
    };
    static const struct {
        uint8_t len;
        uint8_t bytes[3];
    } id_reqs[6] = {
        { 2u, { 0x1au, 0x80u, 0x00u } },
        { 2u, { 0x1au, 0x86u, 0x00u } },
        { 2u, { 0x1au, 0x87u, 0x00u } },
        { 3u, { 0x22u, 0xf1u, 0x50u } },
        { 3u, { 0x22u, 0xf1u, 0x86u } },
        { 3u, { 0x22u, 0xf1u, 0x90u } }
    };
    static const uint8_t local_ids[11] = {
        0x01u, 0x02u, 0x03u, 0x04u, 0x05u,
        0x0bu, 0x0cu, 0x0du, 0x0eu, 0x0fu, 0x10u
    };
    unsigned k, j;

    for (k = 0u; k < 4u; ++k) {
        emit_ecu_header(targets[k].name, targets[k].ecu, log_path);
        for (j = 0u; j < 6u; ++j) {
            (void)run_one_query(m, cfg, targets[k].ecu, id_reqs[j].bytes, id_reqs[j].len, log_path);
        }
        if (targets[k].probe_local) {
            for (j = 0u; j < 11u; ++j) {
                uint8_t req[2];
                req[0] = 0x21u;
                req[1] = local_ids[j];
                (void)run_one_query(m, cfg, targets[k].ecu, req, 2u, log_path);
            }
        }
    }
}

static int run_e92_full_scan(sdata_moip_t *m, const sdata_moip_cfg_t *cfg, const char *log_path)
{
    int sup22 = 0;
    int alive_ecus = 0;

    /* 1. JBE (0x00) */
    emit_ecu_header("JBE", SDATA_ECU_JBE, log_path);
    if (probe_ecu_alive(m, cfg, SDATA_ECU_JBE, log_path, &sup22)) {
        ++alive_ecus;
        probe_common_idents(m, cfg, SDATA_ECU_JBE, log_path);
        scan_21_range(m, cfg, SDATA_ECU_JBE, 0x00u, 0x3fu, log_path);
    } else {
        emit_line(log_path, "ECU_SKIP ecu=00 reason=OFFLINE");
    }

    /* 2. KOMBI (0x60) */
    emit_ecu_header("KOMBI", SDATA_ECU_KOMBI, log_path);
    if (probe_ecu_alive(m, cfg, SDATA_ECU_KOMBI, log_path, &sup22)) {
        ++alive_ecus;
        probe_common_idents(m, cfg, SDATA_ECU_KOMBI, log_path);
        scan_21_range(m, cfg, SDATA_ECU_KOMBI, 0x00u, 0xffu, log_path);
        if (sup22) {
            static const uint8_t kombi_f4[4] = { 0x05u, 0x0du, 0x2fu, 0x42u };
            unsigned j;
            for (j = 0u; j < 4u; ++j) {
                uint8_t req[3];
                req[0] = 0x22u; req[1] = 0xf4u; req[2] = kombi_f4[j];
                (void)run_one_query_to(m, cfg, SDATA_ECU_KOMBI, req, 3u, log_path, 800u, 2000u, 0, (uint8_t *)0);
            }
            scan_22_range(m, cfg, SDATA_ECU_KOMBI, 0x10u, 0x00u, 0x3fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_KOMBI, 0x20u, 0x00u, 0x3fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_KOMBI, 0x30u, 0x00u, 0x3fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_KOMBI, 0xd1u, 0x00u, 0x3fu, log_path);
        }
    } else {
        emit_line(log_path, "ECU_SKIP ecu=60 reason=OFFLINE");
    }

    /* 3. MSV80 (0x12) */
    emit_ecu_header("MSV80", SDATA_ECU_MSV80, log_path);
    if (probe_ecu_alive(m, cfg, SDATA_ECU_MSV80, log_path, &sup22)) {
        ++alive_ecus;
        probe_common_idents(m, cfg, SDATA_ECU_MSV80, log_path);
        if (!sup22) {
            static const uint8_t req_f405[3] = { 0x22u, 0xf4u, 0x05u };
            uint8_t nrc_f4 = 0u;
            int rf = run_one_query_to(m, cfg, SDATA_ECU_MSV80, req_f405, sizeof(req_f405), log_path, 800u, 2000u, 0, &nrc_f4);
            if (rf == 0 || (rf == 1 && nrc_f4 != 0x11u)) {
                sup22 = 1;
            }
        }
        if (sup22) {
            scan_22_range(m, cfg, SDATA_ECU_MSV80, 0xf4u, 0x00u, 0x60u, log_path);
        }
        scan_21_range(m, cfg, SDATA_ECU_MSV80, 0x00u, 0xffu, log_path);
        if (sup22) {
            scan_22_range(m, cfg, SDATA_ECU_MSV80, 0x58u, 0x00u, 0x7fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_MSV80, 0x59u, 0x00u, 0x3fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_MSV80, 0x5au, 0x00u, 0x3fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_MSV80, 0x40u, 0x00u, 0x7fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_MSV80, 0x42u, 0x00u, 0x3fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_MSV80, 0x43u, 0x00u, 0x3fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_MSV80, 0x44u, 0x00u, 0x3fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_MSV80, 0x45u, 0x00u, 0x3fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_MSV80, 0x46u, 0x00u, 0x3fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_MSV80, 0x10u, 0x00u, 0x1fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_MSV80, 0x0bu, 0x00u, 0x1fu, log_path);
        }
    } else {
        emit_line(log_path, "ECU_SKIP ecu=12 reason=OFFLINE");
    }

    /* 4. GS1912 (0x18) */
    emit_ecu_header("GS1912", SDATA_ECU_GS1912, log_path);
    if (probe_ecu_alive(m, cfg, SDATA_ECU_GS1912, log_path, &sup22)) {
        ++alive_ecus;
        probe_common_idents(m, cfg, SDATA_ECU_GS1912, log_path);
        scan_21_range(m, cfg, SDATA_ECU_GS1912, 0x00u, 0xffu, log_path);
        if (sup22) {
            scan_22_range(m, cfg, SDATA_ECU_GS1912, 0x20u, 0x00u, 0x3fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_GS1912, 0x30u, 0x00u, 0x3fu, log_path);
            scan_22_range(m, cfg, SDATA_ECU_GS1912, 0x40u, 0x00u, 0x3fu, log_path);
        }
    } else {
        emit_line(log_path, "ECU_SKIP ecu=18 reason=OFFLINE");
    }
    return alive_ecus;
}

int main(int argc, char **argv)
{
    sdata_moip_cfg_t cfg;
    const char *log_path = (const char *)0;
    int scan_e92 = 0;
    int discovery_e92 = 0;
    int full_scan_e92 = 0;
    int tester_explicit = 0;
    int i = 1;
    int opened;
    uint32_t t0;
    uint32_t total_hb_prev = 0u;
    uint8_t cands[32];
    unsigned cand_count = 0u;
    uint8_t tried[16];
    unsigned tried_count = 0u;
    int rc = 0;
    char done_line[96];

    memset(&cfg, 0, sizeof(cfg));
    cfg.port = SDATA_MOIP_DEFAULT_PORT;
    cfg.tester = SDATA_MOIP_DEFAULT_TESTER;
    cfg.settle_ms = SDATA_MOIP_DEFAULT_SETTLE_MS;

    while (i < argc) {
        if (sdata_str_eq(argv[i], "-p") && i + 1 < argc) {
            uint32_t p = 0u;
            if (sdata_parse_u32(argv[i + 1], &p) != 0 || p > 65535u) {
                emit_err("invalid port");
                return 3;
            }
            cfg.port = (uint16_t)p;
            i += 2;
        } else if (sdata_str_eq(argv[i], "-t") && i + 1 < argc) {
            if (sdata_parse_hex_u8(argv[i + 1], &cfg.tester) != 0) {
                emit_err("invalid tester hex");
                return 3;
            }
            tester_explicit = 1;
            i += 2;
        } else if (sdata_str_eq(argv[i], "--settle") && i + 1 < argc) {
            int32_t ms = 0;
            if (sdata_parse_i32(argv[i + 1], &ms) != 0) {
                emit_err("invalid settle ms");
                return 3;
            }
            if (ms <= 0) cfg.no_settle = 1;
            else cfg.settle_ms = (uint32_t)ms;
            i += 2;
        } else if (sdata_str_eq(argv[i], "--log") && i + 1 < argc) {
            log_path = argv[i + 1];
            i += 2;
        } else if (sdata_str_eq(argv[i], "--qnx-chan")) {
            cfg.use_qnx_channel = 1;
            cfg.qnx_rx_name = "mtp03-out";
            cfg.qnx_tx_name = "mtp03-in";
            i += 1;
        } else if (sdata_str_eq(argv[i], "--scan-e92")) {
            scan_e92 = 1;
            i += 1;
        } else if (sdata_str_eq(argv[i], "--e92-discovery")) {
            discovery_e92 = 1;
            i += 1;
        } else if (sdata_str_eq(argv[i], "--e92-full-scan")) {
            full_scan_e92 = 1;
            i += 1;
        } else {
            break;
        }
    }

    if (!scan_e92 && !discovery_e92 && !full_scan_e92 && argc - i < 2) {
        emit_err("usage: moip_probe [-p port] [-t tester] [--qnx-chan] [--settle ms] [--log file] --scan-e92|--e92-discovery|--e92-full-scan|<ecu-hex> <req-hex>...");
        return 3;
    }

    if (log_path) {
        (void)sdata_file_write_all(log_path, (const uint8_t *)"", 0u);
    }

    sdata_moip_init(&g_probe_moip);
    t0 = sdata_clock_ms();
    opened = sdata_moip_open(&g_probe_moip, &cfg, t0 + 10000u);
    if (tried_count < sizeof(tried)) tried[tried_count++] = cfg.tester;
    cand_count = (unsigned)g_probe_moip.reg_tester_count;
    if (cand_count > sizeof(cands)) cand_count = sizeof(cands);
    if (cand_count > 0u) memcpy(cands, g_probe_moip.reg_testers, cand_count);

    if (opened == -3 && !tester_explicit &&
        (scan_e92 || discovery_e92 || full_scan_e92)) {
        uint8_t next_tester = SDATA_MOIP_FALLBACK_TESTER;
        log_open_status(&g_probe_moip, &cfg, opened, sdata_clock_ms() - t0, log_path);
        log_registry_testers(&g_probe_moip, log_path);
        log_full_registry(&g_probe_moip, log_path);
        log_raw_traces(&g_probe_moip, log_path);
        if (!pick_next_tester(cands, cand_count, tried, tried_count, &next_tester)) {
            next_tester = SDATA_MOIP_FALLBACK_TESTER;
        }
        if (!tester_was_tried(tried, tried_count, next_tester)) {
            total_hb_prev += g_probe_moip.hb_replied;
            cfg.tester = next_tester;
            if (tried_count < sizeof(tried)) tried[tried_count++] = cfg.tester;
            t0 = sdata_clock_ms();
            opened = sdata_moip_open(&g_probe_moip, &cfg, t0 + 10000u);
            if (g_probe_moip.reg_tester_count > 0u) {
                cand_count = (unsigned)g_probe_moip.reg_tester_count;
                if (cand_count > sizeof(cands)) cand_count = sizeof(cands);
                memcpy(cands, g_probe_moip.reg_testers, cand_count);
            }
        }
    }

    log_open_status(&g_probe_moip, &cfg, opened, sdata_clock_ms() - t0, log_path);
    log_registry_testers(&g_probe_moip, log_path);
    log_full_registry(&g_probe_moip, log_path);

    if (opened != 0) {
        log_raw_traces(&g_probe_moip, log_path);
        done_line[0] = '\0';
        sdata_str_append(done_line, sizeof(done_line), "MOIP_DONE hb_replied=");
        sdata_append_u32(done_line, sizeof(done_line), total_hb_prev + g_probe_moip.hb_replied);
        emit_line(log_path, done_line);
        return 4;
    }

    if (full_scan_e92) {
        int alive = run_e92_full_scan(&g_probe_moip, &cfg, log_path);
        unsigned extra = 0u;
        while (!tester_explicit && alive == 0 && cand_count > 1u && extra < 2u) {
            uint8_t next_tester = 0u;
            if (!pick_next_tester(cands, cand_count, tried, tried_count, &next_tester)) {
                break;
            }
            ++extra;
            total_hb_prev += g_probe_moip.hb_replied;
            sdata_moip_close(&g_probe_moip);
            log_raw_traces(&g_probe_moip, log_path);
            cfg.tester = next_tester;
            if (tried_count < sizeof(tried)) tried[tried_count++] = cfg.tester;
            t0 = sdata_clock_ms();
            opened = sdata_moip_open(&g_probe_moip, &cfg, t0 + 10000u);
            log_open_status(&g_probe_moip, &cfg, opened, sdata_clock_ms() - t0, log_path);
            log_registry_testers(&g_probe_moip, log_path);
            log_full_registry(&g_probe_moip, log_path);
            if (opened != 0) break;
            alive = run_e92_full_scan(&g_probe_moip, &cfg, log_path);
        }
        rc = 0;
    } else if (discovery_e92) {
        run_e92_discovery(&g_probe_moip, &cfg, log_path);
        rc = 0;
    } else if (scan_e92) {
        static const struct {
            uint8_t ecu;
            const char *name;
        } targets[4] = {
            { SDATA_ECU_JBE,    "JBE"    },
            { SDATA_ECU_KOMBI,  "KOMBI"  },
            { SDATA_ECU_MSV80,  "MSV80"  },
            { SDATA_ECU_GS1912, "GS1912" }
        };
        static const uint8_t req_1a80[2] = { 0x1au, 0x80u };
        unsigned k;
        for (k = 0u; k < 4u; ++k) {
            emit_ecu_header(targets[k].name, targets[k].ecu, log_path);
            (void)run_one_query(&g_probe_moip, &cfg, targets[k].ecu, req_1a80, sizeof(req_1a80), log_path);
        }
        rc = 0;
    } else {
        uint8_t ecu = 0u;
        if (sdata_parse_hex_u8(argv[i], &ecu) != 0 || !sdata_ecu_addr_allowed(ecu)) {
            emit_err("invalid or broadcast ecu hex");
            sdata_moip_close(&g_probe_moip);
            return 3;
        }
        ++i;
        for (; i < argc; ++i) {
            uint8_t req[SDATA_DIAG_MAX_REQ];
            size_t rlen = 0u;
            if (sdata_parse_hex_bytes(argv[i], req, sizeof(req), &rlen) != 0) {
                char bad[160];
                bad[0] = '\0';
                sdata_str_append(bad, sizeof(bad), "PROBE req=");
                sdata_str_append(bad, sizeof(bad), argv[i]);
                sdata_str_append(bad, sizeof(bad), " BAD_HEX");
                emit_line(log_path, bad);
                rc = 3;
                continue;
            }
            rc = run_one_query(&g_probe_moip, &cfg, ecu, req, rlen, log_path);
        }
    }

    log_raw_traces(&g_probe_moip, log_path);
    done_line[0] = '\0';
    sdata_str_append(done_line, sizeof(done_line), "MOIP_DONE hb_replied=");
    sdata_append_u32(done_line, sizeof(done_line), total_hb_prev + g_probe_moip.hb_replied);
    emit_line(log_path, done_line);
    sdata_moip_close(&g_probe_moip);
    return rc;
}
