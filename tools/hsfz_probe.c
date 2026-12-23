/*
 * BMW F-series HSFZ (UDP 6811 discovery + TCP 6801) strictly read-only probe CLI.
 *
 * Zero <stdio.h> / <stdlib.h> dependencies; compiles on both host and
 * QNX 6.3.2 SH-4 (-ffreestanding -nostdinc -DSDATA_NO_THREADS).
 *
 * Usage:
 *   hsfz_probe --discover [--bind ipv4] [--dst ipv4] [--port port] [--wait ms] [--log file]
 *   hsfz_probe <ipv4> <port> [-t tester-hex] [--log file] --ping
 *   hsfz_probe <ipv4> <port> [-t tester-hex] [--log file] --scan-f
 *
 * Safety:
 *   - Every outgoing diagnostic request MUST pass sdata_ecu_addr_allowed() and
 *     sdata_diag_allowed() (read-only 1A / 21 / 22 / 2C / 3E only; 0x14 & writes rejected).
 *   - UDP 6811 sends only the standard 6-byte read-only discovery query (00 00 00 00 00 11).
 *   - Responses to 22 F1 90 (VIN) and BMWVIN fields in discovery replies are redacted.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "sdata/math_u32.h"
#include "sdata/moip_ro.h"
#include "sdata/plat.h"

#define HSFZ_MAX_PAYLOAD   4096u
#define HSFZ_MAX_PRINT_RSP 64u
#define HSFZ_MAX_DISC_REP  8u
#define HSFZ_CTRL_DATA     0x0001u
#define HSFZ_CTRL_ACK      0x0002u
#define HSFZ_CTRL_NACK     0x0010u
#define HSFZ_CTRL_ALIVE    0x0012u

static uint8_t g_hsfz_rx_buf[HSFZ_MAX_PAYLOAD];
static sdata_udp_reply_t g_disc_replies[HSFZ_MAX_DISC_REP];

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

static void append_hex_u16(char *dst, size_t cap, uint16_t v)
{
    sdata_append_hex_u8(dst, cap, (uint8_t)((v >> 8) & 0xffu));
    sdata_append_hex_u8(dst, cap, (uint8_t)(v & 0xffu));
}

static void append_ipv4_netorder(char *dst, size_t cap, uint32_t net_ip)
{
    uint8_t b[4];
    unsigned k;
    memcpy(b, &net_ip, 4u);
    for (k = 0u; k < 4u; ++k) {
        if (k > 0u) sdata_append_char(dst, cap, '.');
        sdata_append_u32(dst, cap, (uint32_t)b[k]);
    }
}

static int str_eq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b) {
        if (*a != *b) return 0;
        ++a;
        ++b;
    }
    return (*a == *b) ? 1 : 0;
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a') + 10;
    if (c >= 'A' && c <= 'F') return (int)(c - 'A') + 10;
    return -1;
}

static int parse_hex_u8(const char *s, uint8_t *out)
{
    int hi, lo;
    if (!s || !out) return -1;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    if (s[0] == '\0' || s[1] == '\0' || s[2] != '\0') return -1;
    hi = hex_nibble(s[0]);
    lo = hex_nibble(s[1]);
    if (hi < 0 || lo < 0) return -1;
    *out = (uint8_t)((hi << 4) | lo);
    return 0;
}

static int parse_u32_dec(const char *s, uint32_t *out)
{
    uint32_t v = 0u;
    size_t i = 0u;
    if (!s || !out || s[0] == '\0') return -1;
    while (s[i] != '\0') {
        if (s[i] < '0' || s[i] > '9') return -1;
        if (v > 429496729u) return -1;
        v = v * 10u + (uint32_t)(s[i] - '0');
        ++i;
    }
    *out = v;
    return 0;
}

static int parse_port_u16(const char *s, uint16_t *out)
{
    uint32_t v = 0u;
    if (parse_u32_dec(s, &v) != 0 || v == 0u || v > 65535u) return -1;
    *out = (uint16_t)v;
    return 0;
}

/* Endian-independent dotted-quad IPv4 parser returning network-order uint32_t */
static int parse_ipv4_netorder(const char *s, uint32_t *out)
{
    uint8_t b[4];
    size_t seg = 0u;
    size_t i = 0u;
    uint32_t v;

    if (!s || !out) return -1;
    for (seg = 0u; seg < 4u; ++seg) {
        size_t digits = 0u;
        uint32_t val = 0u;
        while (s[i] >= '0' && s[i] <= '9') {
            val = val * 10u + (uint32_t)(s[i] - '0');
            ++digits;
            ++i;
            if (digits > 3u || val > 255u) return -1;
        }
        if (digits == 0u) return -1;
        b[seg] = (uint8_t)val;
        if (seg < 3u) {
            if (s[i] != '.') return -1;
            ++i;
        }
    }
    if (s[i] != '\0') return -1;
    memcpy(&v, b, 4u);
    *out = v;
    return 0;
}

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static uint16_t read_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static void write_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24) & 0xffu);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static int match_bytes(const uint8_t *buf, size_t len, const char *lit)
{
    size_t k = 0u;
    while (lit[k] != '\0') {
        if (k >= len || buf[k] != (uint8_t)lit[k]) return 0;
        ++k;
    }
    return 1;
}

/* Format discovery reply ASCII/hex with BMWVIN value (up to 17 bytes) redacted */
static void format_disc_redacted(const uint8_t *data, size_t len,
                                 char *ascii_out, size_t ascii_cap,
                                 char *hex_out, size_t hex_cap)
{
    size_t i = 0u;
    ascii_out[0] = '\0';
    hex_out[0] = '\0';

    while (i < len) {
        if (match_bytes(data + i, len - i, "BMWVIN")) {
            size_t k;
            for (k = 0u; k < 6u; ++k) {
                sdata_append_char(ascii_out, ascii_cap, (char)data[i + k]);
                if (hex_out[0] != '\0') sdata_append_char(hex_out, hex_cap, ' ');
                sdata_append_hex_u8(hex_out, hex_cap, data[i + k]);
            }
            sdata_str_append(ascii_out, ascii_cap, "[VIN_REDACTED]");
            sdata_str_append(hex_out, hex_cap, " [VIN_REDACTED]");
            i += 6u;
            /* Skip up to 17 VIN bytes */
            for (k = 0u; k < 17u && i < len; ++k) {
                uint8_t c = data[i];
                if (c < 0x20u || c > 0x7eu) break;
                ++i;
            }
            continue;
        }
        {
            uint8_t c = data[i];
            sdata_append_char(ascii_out, ascii_cap, (c >= 0x20u && c <= 0x7eu) ? (char)c : '.');
            if (i < 48u) {
                if (hex_out[0] != '\0') sdata_append_char(hex_out, hex_cap, ' ');
                sdata_append_hex_u8(hex_out, hex_cap, c);
            }
            ++i;
        }
    }
}

static int run_discover(const char *bind_str, uint32_t bind_ip,
                        const char *dst_str, uint32_t dst_ip,
                        uint16_t port, uint32_t wait_ms,
                        const char *log_path)
{
    static const uint8_t req[6] = { 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x11u };
    char head[192];
    int n, i;

    head[0] = '\0';
    sdata_str_append(head, sizeof(head), "HSFZ_DISC_START bind=");
    sdata_str_append(head, sizeof(head), bind_str);
    sdata_str_append(head, sizeof(head), " dst=");
    sdata_str_append(head, sizeof(head), dst_str);
    sdata_str_append(head, sizeof(head), " port=");
    sdata_append_u32(head, sizeof(head), (uint32_t)port);
    sdata_str_append(head, sizeof(head), " wait=");
    sdata_append_u32(head, sizeof(head), wait_ms);
    emit_line(log_path, head);

    n = sdata_udp_broadcast_probe(bind_ip, dst_ip, port, req, sizeof(req),
                                  g_disc_replies, HSFZ_MAX_DISC_REP, wait_ms);
    if (n < 0) {
        emit_line(log_path, "HSFZ_DISC_ERR socket_or_send_failed");
        emit_line(log_path, "HSFZ_DISC_DONE count=0");
        return 1;
    }

    for (i = 0; i < n; ++i) {
        char line[512];
        char asc[160];
        char hex[220];
        format_disc_redacted(g_disc_replies[i].data, (size_t)g_disc_replies[i].len,
                             asc, sizeof(asc), hex, sizeof(hex));
        line[0] = '\0';
        sdata_str_append(line, sizeof(line), "HSFZ_DISC ip=");
        append_ipv4_netorder(line, sizeof(line), g_disc_replies[i].src_ipv4_netorder);
        sdata_str_append(line, sizeof(line), " port=");
        sdata_append_u32(line, sizeof(line), (uint32_t)g_disc_replies[i].src_port);
        sdata_str_append(line, sizeof(line), " len=");
        sdata_append_u32(line, sizeof(line), (uint32_t)g_disc_replies[i].len);
        sdata_str_append(line, sizeof(line), " ascii=");
        sdata_str_append(line, sizeof(line), asc);
        sdata_str_append(line, sizeof(line), " hex=");
        sdata_str_append(line, sizeof(line), hex);
        emit_line(log_path, line);
    }

    head[0] = '\0';
    sdata_str_append(head, sizeof(head), "HSFZ_DISC_DONE count=");
    sdata_append_u32(head, sizeof(head), (uint32_t)n);
    emit_line(log_path, head);
    return (n > 0) ? 0 : 1;
}

static int recv_exact(sdata_sock_t sock, uint8_t *buf, size_t n, uint32_t deadline_ms)
{
    size_t got = 0u;
    while (got < n) {
        int r = sdata_tcp_recv_some(sock, buf + got, n - got, deadline_ms);
        if (r < 0) return -1;
        if (r == 0) return 0; /* timeout */
        got += (size_t)r;
    }
    return 1;
}

static int hsfz_send_alive_reply(sdata_sock_t sock, uint8_t tester, uint32_t deadline_ms)
{
    uint8_t pkt[8];
    write_be32(pkt, 2u);
    pkt[4] = 0x00u;
    pkt[5] = 0x12u;
    pkt[6] = 0x00u;
    pkt[7] = tester;
    return (sdata_tcp_send_all(sock, pkt, sizeof(pkt), deadline_ms) == (int)sizeof(pkt)) ? 0 : -1;
}

static int is_vin_req(const uint8_t *req, size_t req_len)
{
    return (req_len == 3u && req[0] == 0x22u && req[1] == 0xf1u && req[2] == 0x90u) ? 1 : 0;
}

static void log_rx_frame(const char *trace_log, uint16_t ctrl, uint32_t plen, const uint8_t *payload)
{
    char line[200];
    if (!trace_log) return;
    line[0] = '\0';
    sdata_str_append(line, sizeof(line), "RX_FRAME ctrl=0x");
    append_hex_u16(line, sizeof(line), ctrl);
    sdata_str_append(line, sizeof(line), " plen=");
    sdata_append_u32(line, sizeof(line), plen);
    if (plen > 0u && payload) {
        sdata_str_append(line, sizeof(line), " hex=");
        if (ctrl == HSFZ_CTRL_DATA && plen >= 5u &&
            payload[2] == 0x62u && payload[3] == 0xf1u && payload[4] == 0x90u) {
            sdata_append_hex_bytes(line, sizeof(line), payload, 5u, ' ');
            sdata_str_append(line, sizeof(line), " [VIN_REDACTED]");
        } else {
            size_t show_n = (plen > 24u) ? 24u : (size_t)plen;
            sdata_append_hex_bytes(line, sizeof(line), payload, show_n, ' ');
            if (plen > show_n) sdata_str_append(line, sizeof(line), " ...");
        }
    }
    emit_line(trace_log, line);
}

static void format_req_hex(char *dst, size_t cap, const uint8_t *req, size_t req_len)
{
    size_t k;
    dst[0] = '\0';
    for (k = 0u; k < req_len; ++k) {
        sdata_append_hex_u8(dst, cap, req[k]);
    }
}

/*
 * Return codes:
 *   0 = positive UDS response stored in out_rsp (up to out_cap bytes, real length in *out_len)
 *   1 = negative UDS response (NRC stored in *nrc_out)
 *   2 = timeout (no final UDS response before deadline)
 *  -1 = transport error / disconnected / oversized frame
 *  -2 = HSFZ NACK/error frame (ctrl stored in *ctrl_err_out)
 *  -3 = blocked by read-only whitelist
 */
static int hsfz_query(sdata_sock_t sock, uint8_t tester, uint8_t target,
                      const uint8_t *req, size_t req_len,
                      uint8_t *out_rsp, size_t out_cap, size_t *out_len,
                      uint8_t *nrc_out, uint16_t *ctrl_err_out,
                      int *saw_reply_out, uint32_t timeout_ms,
                      const char *trace_log)
{
    uint8_t tx[8 + SDATA_DIAG_MAX_REQ];
    uint32_t deadline_ms;
    int pend_count = 0;

    if (!req || req_len == 0u || req_len > SDATA_DIAG_MAX_REQ) return -3;
    if (!sdata_ecu_addr_allowed(target) || !sdata_diag_allowed(req, req_len)) return -3;

    if (out_len) *out_len = 0u;
    if (nrc_out) *nrc_out = 0u;
    if (ctrl_err_out) *ctrl_err_out = 0u;
    if (saw_reply_out) *saw_reply_out = 0;

    write_be32(tx, (uint32_t)(2u + req_len));
    tx[4] = 0x00u;
    tx[5] = (uint8_t)HSFZ_CTRL_DATA;
    tx[6] = tester;
    tx[7] = target;
    memcpy(tx + 8u, req, req_len);

    deadline_ms = sdata_clock_ms() + timeout_ms;
    if (sdata_tcp_send_all(sock, tx, 8u + req_len, deadline_ms) != (int)(8u + req_len)) {
        return -1;
    }

    for (;;) {
        uint8_t hdr[6];
        uint32_t plen;
        uint16_t ctrl;
        int rr;

        rr = recv_exact(sock, hdr, sizeof(hdr), deadline_ms);
        if (rr < 0) return -1;
        if (rr == 0) return 2;

        plen = read_be32(hdr);
        ctrl = read_be16(hdr + 4u);
        if (plen > HSFZ_MAX_PAYLOAD) return -1;

        if (plen > 0u) {
            rr = recv_exact(sock, g_hsfz_rx_buf, (size_t)plen, deadline_ms);
            if (rr < 0) return -1;
            if (rr == 0) return 2;
        }

        log_rx_frame(trace_log, ctrl, plen, g_hsfz_rx_buf);

        if (ctrl == HSFZ_CTRL_ACK) {
            if (saw_reply_out) *saw_reply_out = 1;
            continue;
        }
        if (ctrl == HSFZ_CTRL_ALIVE) {
            if (saw_reply_out) *saw_reply_out = 1;
            if (hsfz_send_alive_reply(sock, tester, deadline_ms) != 0) return -1;
            continue;
        }
        if (ctrl == HSFZ_CTRL_NACK || ctrl == 0x0040u || ctrl == 0x0041u || ctrl == 0x0042u) {
            if (saw_reply_out) *saw_reply_out = 1;
            if (ctrl_err_out) *ctrl_err_out = ctrl;
            return -2;
        }
        if (ctrl == HSFZ_CTRL_DATA) {
            if (plen >= 3u && g_hsfz_rx_buf[0] == target && g_hsfz_rx_buf[1] == tester) {
                const uint8_t *uds = g_hsfz_rx_buf + 2u;
                size_t uds_len = (size_t)(plen - 2u);
                if (saw_reply_out) *saw_reply_out = 1;
                if (uds_len >= 3u && uds[0] == 0x7fu && uds[2] == 0x78u) {
                    if (pend_count < 3) {
                        ++pend_count;
                        deadline_ms = sdata_clock_ms() + 1500u;
                        continue;
                    }
                    if (nrc_out) *nrc_out = 0x78u;
                    return 1;
                }
                if (uds_len >= 3u && uds[0] == 0x7fu) {
                    if (nrc_out) *nrc_out = uds[2];
                    return 1;
                }
                if (out_len) *out_len = uds_len;
                if (out_rsp && out_cap > 0u) {
                    size_t copy_n = (uds_len > out_cap) ? out_cap : uds_len;
                    memcpy(out_rsp, uds, copy_n);
                }
                return 0;
            }
            continue;
        }
        if (saw_reply_out) *saw_reply_out = 1;
    }
}

static void log_query_result(const char *log_path, uint8_t target,
                             const uint8_t *req, size_t req_len,
                             int rc, const uint8_t *rsp, size_t rsp_len,
                             uint8_t nrc, uint16_t ctrl_err)
{
    char line[320];
    char rhex[40];

    format_req_hex(rhex, sizeof(rhex), req, req_len);
    line[0] = '\0';

    if (rc == 0) {
        sdata_str_append(line, sizeof(line), "OK ecu=0x");
        sdata_append_hex_u8(line, sizeof(line), target);
        sdata_str_append(line, sizeof(line), " req=");
        sdata_str_append(line, sizeof(line), rhex);
        sdata_str_append(line, sizeof(line), " len=");
        sdata_append_u32(line, sizeof(line), (uint32_t)rsp_len);
        if (is_vin_req(req, req_len) && rsp_len >= 3u &&
            rsp[0] == 0x62u && rsp[1] == 0xf1u && rsp[2] == 0x90u) {
            sdata_str_append(line, sizeof(line), " hdr=62 F1 90 [VIN_REDACTED]");
        } else {
            size_t show_n = (rsp_len > HSFZ_MAX_PRINT_RSP) ? HSFZ_MAX_PRINT_RSP : rsp_len;
            sdata_str_append(line, sizeof(line), " hex=");
            sdata_append_hex_bytes(line, sizeof(line), rsp, show_n, ' ');
            if (rsp_len > show_n) sdata_str_append(line, sizeof(line), " ...");
        }
    } else if (rc == 1) {
        sdata_str_append(line, sizeof(line), "NRC ecu=0x");
        sdata_append_hex_u8(line, sizeof(line), target);
        sdata_str_append(line, sizeof(line), " req=");
        sdata_str_append(line, sizeof(line), rhex);
        sdata_str_append(line, sizeof(line), " nrc=0x");
        sdata_append_hex_u8(line, sizeof(line), nrc);
    } else if (rc == 2) {
        sdata_str_append(line, sizeof(line), "TO ecu=0x");
        sdata_append_hex_u8(line, sizeof(line), target);
        sdata_str_append(line, sizeof(line), " req=");
        sdata_str_append(line, sizeof(line), rhex);
    } else if (rc == -2) {
        sdata_str_append(line, sizeof(line), "HSFZ_ERR ctrl=0x");
        append_hex_u16(line, sizeof(line), ctrl_err);
        sdata_str_append(line, sizeof(line), " ecu=0x");
        sdata_append_hex_u8(line, sizeof(line), target);
        sdata_str_append(line, sizeof(line), " req=");
        sdata_str_append(line, sizeof(line), rhex);
    } else if (rc == -3) {
        sdata_str_append(line, sizeof(line), "BLOCKED ecu=0x");
        sdata_append_hex_u8(line, sizeof(line), target);
        sdata_str_append(line, sizeof(line), " req=");
        sdata_str_append(line, sizeof(line), rhex);
    } else {
        sdata_str_append(line, sizeof(line), "IO_ERR ecu=0x");
        sdata_append_hex_u8(line, sizeof(line), target);
        sdata_str_append(line, sizeof(line), " req=");
        sdata_str_append(line, sizeof(line), rhex);
    }
    emit_line(log_path, line);
}

typedef struct hsfz_probe_item {
    uint8_t ecu;
    uint8_t len;
    uint8_t req[3];
} hsfz_probe_item_t;

static int run_ping(sdata_sock_t sock, const char *ip_str, uint16_t port,
                    uint8_t tester, const char *log_path)
{
    static const uint8_t ecus[3] = { 0x10u, 0x12u, 0x63u };
    static const uint8_t req_f190[3] = { 0x22u, 0xf1u, 0x90u };
    uint8_t rsp[HSFZ_MAX_PRINT_RSP];
    char line[160];
    unsigned i;
    int any_reply = 0;

    line[0] = '\0';
    sdata_str_append(line, sizeof(line), "HSFZ_CONNECTED ip=");
    sdata_str_append(line, sizeof(line), ip_str);
    sdata_str_append(line, sizeof(line), " port=");
    sdata_append_u32(line, sizeof(line), (uint32_t)port);
    sdata_str_append(line, sizeof(line), " tester=0x");
    sdata_append_hex_u8(line, sizeof(line), tester);
    emit_line(log_path, line);

    for (i = 0u; i < 3u; ++i) {
        size_t rsp_len = 0u;
        uint8_t nrc = 0u;
        uint16_t ctrl_err = 0u;
        int saw_reply = 0;
        int rc = hsfz_query(sock, tester, ecus[i], req_f190, sizeof(req_f190),
                            rsp, sizeof(rsp), &rsp_len, &nrc, &ctrl_err,
                            &saw_reply, 1200u, log_path);
        if (saw_reply || rc == 0 || rc == 1 || rc == -2) any_reply = 1;
        log_query_result(log_path, ecus[i], req_f190, sizeof(req_f190),
                         rc, rsp, rsp_len, nrc, ctrl_err);
        if (rc == -1) break;
    }

    line[0] = '\0';
    sdata_str_append(line, sizeof(line), "HSFZ_REPLY=");
    sdata_str_append(line, sizeof(line), any_reply ? "1" : "0");
    emit_line(log_path, line);
    emit_line(log_path, "HSFZ_REACHABLE=1");
    return 0;
}

static int run_scan_f(sdata_sock_t sock, const char *ip_str, uint16_t port,
                      uint8_t tester, const char *log_path)
{
    static const uint8_t id_ecus[5] = { 0x10u, 0x12u, 0x18u, 0x60u, 0x63u };
    static const uint8_t req_f190[3] = { 0x22u, 0xf1u, 0x90u };
    static const uint8_t req_1a80[2] = { 0x1au, 0x80u };
    static const hsfz_probe_item_t items[] = {
        /* 0x12 DME / DDE */
        { 0x12u, 3u, { 0x22u, 0xf4u, 0x05u } },
        { 0x12u, 3u, { 0x22u, 0xf4u, 0x5cu } },
        { 0x12u, 3u, { 0x22u, 0xf4u, 0x0cu } },
        { 0x12u, 3u, { 0x22u, 0xf4u, 0x42u } },
        { 0x12u, 3u, { 0x22u, 0x40u, 0x00u } },
        { 0x12u, 3u, { 0x22u, 0x58u, 0x05u } },
        { 0x12u, 3u, { 0x22u, 0x43u, 0x00u } },
        { 0x12u, 3u, { 0x22u, 0x58u, 0x22u } },
        { 0x12u, 3u, { 0x22u, 0x44u, 0x08u } },
        { 0x12u, 3u, { 0x22u, 0x44u, 0x02u } },
        { 0x12u, 3u, { 0x22u, 0x48u, 0x07u } },
        { 0x12u, 3u, { 0x22u, 0x58u, 0x19u } },
        { 0x12u, 3u, { 0x22u, 0x58u, 0x0cu } },
        { 0x12u, 3u, { 0x22u, 0x42u, 0x00u } },
        { 0x12u, 3u, { 0x22u, 0x42u, 0x01u } },
        { 0x12u, 3u, { 0x22u, 0x58u, 0x00u } },
        { 0x12u, 3u, { 0x22u, 0x58u, 0x10u } },
        /* 0x60 KOMBI */
        { 0x60u, 2u, { 0x21u, 0x0au, 0x00u } },
        { 0x60u, 2u, { 0x21u, 0x21u, 0x00u } },
        { 0x60u, 3u, { 0x22u, 0xd1u, 0x0du } },
        { 0x60u, 3u, { 0x22u, 0xd1u, 0x07u } },
        { 0x60u, 3u, { 0x22u, 0xd1u, 0x11u } },
        { 0x60u, 3u, { 0x22u, 0x20u, 0x10u } },
        { 0x60u, 3u, { 0x22u, 0x20u, 0x01u } },
        { 0x60u, 3u, { 0x22u, 0x20u, 0x02u } },
        { 0x60u, 3u, { 0x22u, 0x20u, 0x03u } },
        { 0x60u, 3u, { 0x22u, 0xf4u, 0x42u } },
        /* 0x63 CIC & 0x10 ZGW */
        { 0x63u, 3u, { 0x22u, 0x17u, 0x0cu } },
        { 0x10u, 3u, { 0x22u, 0xf4u, 0x42u } },
        { 0x10u, 3u, { 0x22u, 0x17u, 0x0cu } },
    };
    uint8_t rsp[HSFZ_MAX_PRINT_RSP];
    char line[192];
    uint32_t ok_cnt = 0u, nrc_cnt = 0u, to_cnt = 0u, nack_cnt = 0u;
    int io_err = 0;
    unsigned i;

    line[0] = '\0';
    sdata_str_append(line, sizeof(line), "HSFZ_SCAN_START ip=");
    sdata_str_append(line, sizeof(line), ip_str);
    sdata_str_append(line, sizeof(line), " port=");
    sdata_append_u32(line, sizeof(line), (uint32_t)port);
    sdata_str_append(line, sizeof(line), " tester=0x");
    sdata_append_hex_u8(line, sizeof(line), tester);
    emit_line(log_path, line);

    for (i = 0u; i < 5u && !io_err; ++i) {
        size_t rsp_len = 0u;
        uint8_t nrc = 0u;
        uint16_t ctrl_err = 0u;
        int rc = hsfz_query(sock, tester, id_ecus[i], req_f190, sizeof(req_f190),
                            rsp, sizeof(rsp), &rsp_len, &nrc, &ctrl_err, NULL, 900u, NULL);
        log_query_result(log_path, id_ecus[i], req_f190, sizeof(req_f190),
                         rc, rsp, rsp_len, nrc, ctrl_err);
        if (rc == 0) ++ok_cnt;
        else if (rc == 1) ++nrc_cnt;
        else if (rc == 2) ++to_cnt;
        else if (rc == -2) ++nack_cnt;
        else if (rc == -1) { io_err = 1; break; }

        rc = hsfz_query(sock, tester, id_ecus[i], req_1a80, sizeof(req_1a80),
                        rsp, sizeof(rsp), &rsp_len, &nrc, &ctrl_err, NULL, 800u, NULL);
        log_query_result(log_path, id_ecus[i], req_1a80, sizeof(req_1a80),
                         rc, rsp, rsp_len, nrc, ctrl_err);
        if (rc == 0) ++ok_cnt;
        else if (rc == 1) ++nrc_cnt;
        else if (rc == 2) ++to_cnt;
        else if (rc == -2) ++nack_cnt;
        else if (rc == -1) { io_err = 1; break; }
    }

    if (!io_err && ok_cnt == 0u && nrc_cnt == 0u) {
        emit_line(log_path, "HSFZ_SCAN_EARLY_STOP reason=NO_ECU_ALIVE");
    } else {
        for (i = 0u; i < (unsigned)(sizeof(items) / sizeof(items[0])) && !io_err; ++i) {
            size_t rsp_len = 0u;
            uint8_t nrc = 0u;
            uint16_t ctrl_err = 0u;
            int rc = hsfz_query(sock, tester, items[i].ecu, items[i].req, (size_t)items[i].len,
                                rsp, sizeof(rsp), &rsp_len, &nrc, &ctrl_err, NULL, 800u, NULL);
            log_query_result(log_path, items[i].ecu, items[i].req, (size_t)items[i].len,
                             rc, rsp, rsp_len, nrc, ctrl_err);
            if (rc == 0) ++ok_cnt;
            else if (rc == 1) ++nrc_cnt;
            else if (rc == 2) ++to_cnt;
            else if (rc == -2) ++nack_cnt;
            else if (rc == -1) { io_err = 1; break; }
        }
    }

    line[0] = '\0';
    sdata_str_append(line, sizeof(line), "HSFZ_SCAN_DONE ok=");
    sdata_append_u32(line, sizeof(line), ok_cnt);
    sdata_str_append(line, sizeof(line), " nrc=");
    sdata_append_u32(line, sizeof(line), nrc_cnt);
    sdata_str_append(line, sizeof(line), " nack=");
    sdata_append_u32(line, sizeof(line), nack_cnt);
    sdata_str_append(line, sizeof(line), " to=");
    sdata_append_u32(line, sizeof(line), to_cnt);
    sdata_str_append(line, sizeof(line), " io_err=");
    sdata_append_u32(line, sizeof(line), (uint32_t)io_err);
    emit_line(log_path, line);
    return (ok_cnt > 0u || nrc_cnt > 0u) ? 0 : 2;
}

int main(int argc, char **argv)
{
    const char *ip_str = NULL;
    const char *log_path = NULL;
    uint32_t ipv4 = 0u;
    uint16_t port = 0u;
    uint8_t tester = 0xf4u;
    int mode = 0; /* 1=ping, 2=scan-f, 3=discover */
    sdata_sock_t sock;
    int i, rc;

    if (argc < 2) {
        emit_line(NULL, "USAGE: hsfz_probe --discover [--bind ip] [--dst ip] [--port p] [--wait ms] [--log f]");
        emit_line(NULL, "       hsfz_probe <ipv4> <port> [-t tester-hex] [--log file] [--ping | --scan-f]");
        return 2;
    }

    if (str_eq(argv[1], "--discover")) {
        const char *bind_str = "0.0.0.0";
        const char *dst_str = "169.254.255.255";
        uint32_t bind_ip = 0u;
        uint32_t dst_ip = 0u;
        uint16_t disc_port = 6811u;
        uint32_t wait_ms = 2500u;

        if (parse_ipv4_netorder(dst_str, &dst_ip) != 0) return 2;
        for (i = 2; i < argc; ++i) {
            if (str_eq(argv[i], "--bind") && i + 1 < argc) {
                bind_str = argv[++i];
                if (parse_ipv4_netorder(bind_str, &bind_ip) != 0) {
                    emit_line(NULL, "ERR: invalid --bind IPv4");
                    return 2;
                }
            } else if (str_eq(argv[i], "--dst") && i + 1 < argc) {
                dst_str = argv[++i];
                if (parse_ipv4_netorder(dst_str, &dst_ip) != 0) {
                    emit_line(NULL, "ERR: invalid --dst IPv4");
                    return 2;
                }
            } else if (str_eq(argv[i], "--port") && i + 1 < argc) {
                if (parse_port_u16(argv[++i], &disc_port) != 0) {
                    emit_line(NULL, "ERR: invalid --port");
                    return 2;
                }
            } else if (str_eq(argv[i], "--wait") && i + 1 < argc) {
                if (parse_u32_dec(argv[++i], &wait_ms) != 0 || wait_ms > 15000u) {
                    emit_line(NULL, "ERR: invalid --wait ms");
                    return 2;
                }
            } else if (str_eq(argv[i], "--log") && i + 1 < argc) {
                log_path = argv[++i];
            } else {
                emit_line(NULL, "ERR: unknown --discover argument");
                return 2;
            }
        }
        return run_discover(bind_str, bind_ip, dst_str, dst_ip, disc_port, wait_ms, log_path);
    }

    if (argc < 4) {
        emit_line(NULL, "USAGE: hsfz_probe <ipv4> <port> [-t tester-hex] [--log file] [--ping | --scan-f]");
        return 2;
    }

    ip_str = argv[1];
    if (parse_ipv4_netorder(ip_str, &ipv4) != 0) {
        emit_line(NULL, "ERR: invalid IPv4 address");
        return 2;
    }
    if (parse_port_u16(argv[2], &port) != 0) {
        emit_line(NULL, "ERR: invalid TCP port");
        return 2;
    }

    for (i = 3; i < argc; ++i) {
        if (str_eq(argv[i], "-t") && i + 1 < argc) {
            if (parse_hex_u8(argv[++i], &tester) != 0) {
                emit_line(NULL, "ERR: invalid tester hex byte");
                return 2;
            }
        } else if (str_eq(argv[i], "--log") && i + 1 < argc) {
            log_path = argv[++i];
        } else if (str_eq(argv[i], "--ping")) {
            mode = 1;
        } else if (str_eq(argv[i], "--scan-f")) {
            mode = 2;
        } else {
            emit_line(NULL, "ERR: unknown argument");
            return 2;
        }
    }

    if (mode == 0) {
        emit_line(NULL, "ERR: must specify --discover, --ping, or --scan-f");
        return 2;
    }

    sock = sdata_tcp_connect_ipv4(ipv4, port, 1500u);
    if (sock == SDATA_BAD_SOCK) {
        char line[128];
        line[0] = '\0';
        sdata_str_append(line, sizeof(line), "HSFZ_REACHABLE=0 ip=");
        sdata_str_append(line, sizeof(line), ip_str);
        sdata_str_append(line, sizeof(line), " port=");
        sdata_append_u32(line, sizeof(line), (uint32_t)port);
        emit_line(log_path, line);
        return 1;
    }

    if (mode == 1) {
        rc = run_ping(sock, ip_str, port, tester, log_path);
    } else {
        rc = run_scan_f(sock, ip_str, port, tester, log_path);
    }
    sdata_tcp_close(sock);
    return rc;
}
