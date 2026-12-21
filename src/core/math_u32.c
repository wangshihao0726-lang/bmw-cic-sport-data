/*
 * SH-4 无 libgcc 整数除法/取模及轻量级字符串/数字格式化实现。
 */
#include "sdata/math_u32.h"

uint32_t sdata_udiv32(uint32_t n, uint32_t d)
{
    uint32_t q = 0u;
    uint32_t r = 0u;
    int i;
    if (d == 0u) return 0u;
    for (i = 31; i >= 0; --i) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) {
            r -= d;
            q |= (1u << i);
        }
    }
    return q;
}

uint32_t sdata_umod32(uint32_t n, uint32_t d)
{
    uint32_t r = 0u;
    int i;
    if (d == 0u) return 0u;
    for (i = 31; i >= 0; --i) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) {
            r -= d;
        }
    }
    return r;
}

int32_t sdata_sdiv32(int32_t n, int32_t d)
{
    uint32_t un, ud, uq;
    int neg = 0;
    if (d == 0) return 0;
    if (n < 0) {
        neg = !neg;
        un = (uint32_t)(-(n + 1)) + 1u;
    } else {
        un = (uint32_t)n;
    }
    if (d < 0) {
        neg = !neg;
        ud = (uint32_t)(-(d + 1)) + 1u;
    } else {
        ud = (uint32_t)d;
    }
    uq = sdata_udiv32(un, ud);
    if (neg) return (int32_t)(0u - uq);
    return (int32_t)uq;
}

int32_t sdata_smod32(int32_t n, int32_t d)
{
    uint32_t un, ud, ur;
    int neg = 0;
    if (d == 0) return 0;
    if (n < 0) {
        neg = 1;
        un = (uint32_t)(-(n + 1)) + 1u;
    } else {
        un = (uint32_t)n;
    }
    if (d < 0) {
        ud = (uint32_t)(-(d + 1)) + 1u;
    } else {
        ud = (uint32_t)d;
    }
    ur = sdata_umod32(un, ud);
    if (neg) return (int32_t)(0u - ur);
    return (int32_t)ur;
}

size_t sdata_str_len(const char *s)
{
    size_t n = 0u;
    if (!s) return 0u;
    while (s[n] != '\0') ++n;
    return n;
}

int sdata_str_eq(const char *a, const char *b)
{
    size_t i = 0u;
    if (!a || !b) return 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) return 0;
        ++i;
    }
    return a[i] == b[i];
}

void sdata_str_copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0u;
    if (!dst || cap == 0u) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (i + 1u < cap && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

void sdata_str_append(char *dst, size_t cap, const char *src)
{
    size_t used, i = 0u;
    if (!dst || cap == 0u || !src) return;
    used = sdata_str_len(dst);
    if (used >= cap) return;
    while (used + i + 1u < cap && src[i] != '\0') {
        dst[used + i] = src[i];
        ++i;
    }
    dst[used + i] = '\0';
}

void sdata_append_char(char *dst, size_t cap, char c)
{
    size_t used;
    if (!dst || cap == 0u) return;
    used = sdata_str_len(dst);
    if (used + 1u >= cap) return;
    dst[used] = c;
    dst[used + 1u] = '\0';
}

void sdata_append_u32(char *dst, size_t cap, uint32_t v)
{
    char tmp[16];
    unsigned i = 0u;
    if (v == 0u) {
        sdata_append_char(dst, cap, '0');
        return;
    }
    while (v > 0u && i < sizeof(tmp)) {
        uint32_t q = sdata_udiv32(v, 10u);
        uint32_t r = v - q * 10u;
        tmp[i++] = (char)('0' + r);
        v = q;
    }
    while (i > 0u) {
        sdata_append_char(dst, cap, tmp[--i]);
    }
}

void sdata_append_i32(char *dst, size_t cap, int32_t v)
{
    if (v < 0) {
        uint32_t uv = (uint32_t)(-(v + 1)) + 1u;
        sdata_append_char(dst, cap, '-');
        sdata_append_u32(dst, cap, uv);
    } else {
        sdata_append_u32(dst, cap, (uint32_t)v);
    }
}

void sdata_append_u32_pad(char *dst, size_t cap, uint32_t v, unsigned width, char pad)
{
    char tmp[16];
    unsigned i = 0u;
    if (v == 0u) {
        tmp[i++] = '0';
    } else {
        while (v > 0u && i < sizeof(tmp)) {
            uint32_t q = sdata_udiv32(v, 10u);
            uint32_t r = v - q * 10u;
            tmp[i++] = (char)('0' + r);
            v = q;
        }
    }
    while (i < width) {
        sdata_append_char(dst, cap, pad);
        --width;
    }
    while (i > 0u) {
        sdata_append_char(dst, cap, tmp[--i]);
    }
}

void sdata_append_fixed(char *dst, size_t cap, int32_t scaled, unsigned decimals)
{
    uint32_t mag;
    uint32_t div = 1u;
    unsigned i;
    if (scaled < 0) {
        sdata_append_char(dst, cap, '-');
        mag = (uint32_t)(-(scaled + 1)) + 1u;
    } else {
        mag = (uint32_t)scaled;
    }
    for (i = 0u; i < decimals; ++i) div *= 10u;
    sdata_append_u32(dst, cap, sdata_udiv32(mag, div));
    if (decimals > 0u) {
        uint32_t frac = sdata_umod32(mag, div);
        sdata_append_char(dst, cap, '.');
        sdata_append_u32_pad(dst, cap, frac, decimals, '0');
    }
}

static char hex_digit(unsigned v)
{
    v &= 0x0fu;
    return (char)(v < 10u ? ('0' + v) : ('A' + (v - 10u)));
}

void sdata_append_hex_u8(char *dst, size_t cap, uint8_t v)
{
    sdata_append_char(dst, cap, hex_digit((unsigned)v >> 4));
    sdata_append_char(dst, cap, hex_digit((unsigned)v));
}

void sdata_append_hex_bytes(char *dst, size_t cap, const uint8_t *buf, size_t len, char sep)
{
    size_t i;
    if (!buf) return;
    for (i = 0u; i < len; ++i) {
        if (i > 0u && sep != '\0') sdata_append_char(dst, cap, sep);
        sdata_append_hex_u8(dst, cap, buf[i]);
    }
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
    return -1;
}

int sdata_parse_hex_u8(const char *s, uint8_t *out)
{
    int hi, lo;
    if (!s || !out || s[0] == '\0' || s[1] == '\0' || s[2] != '\0') return -1;
    hi = hex_val(s[0]);
    lo = hex_val(s[1]);
    if (hi < 0 || lo < 0) return -1;
    *out = (uint8_t)((hi << 4) | lo);
    return 0;
}

int sdata_parse_hex_u32(const char *s, uint32_t *out)
{
    uint32_t acc = 0u;
    size_t digits = 0u;
    if (!s || !out) return -1;
    while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
    }
    while (*s != '\0') {
        int d;
        if (*s == ' ' || *s == '\t' || *s == '\r') break;
        d = hex_val(*s);
        if (d < 0 || digits >= 8u) return -1;
        acc = (acc << 4) | (uint32_t)d;
        ++digits;
        ++s;
    }
    while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
    if (*s != '\0' || digits == 0u) return -1;
    *out = acc;
    return 0;
}

int sdata_parse_hex_bytes(const char *s, uint8_t *out, size_t cap, size_t *out_len)
{
    size_t n = 0u;
    if (!s || !out || !out_len) return -1;
    while (*s != '\0') {
        int hi, lo;
        while (*s == ' ' || *s == '\t' || *s == ':' || *s == '-') ++s;
        if (*s == '\0') break;
        if (s[1] == '\0' || n >= cap) return -1;
        hi = hex_val(s[0]);
        lo = hex_val(s[1]);
        if (hi < 0 || lo < 0) return -1;
        out[n++] = (uint8_t)((hi << 4) | lo);
        s += 2;
    }
    if (n == 0u) return -1;
    *out_len = n;
    return 0;
}

int sdata_parse_i32(const char *s, int32_t *out)
{
    int neg = 0;
    uint32_t acc = 0u;
    size_t digits = 0u;
    if (!s || !out) return -1;
    while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
    if (*s == '-') {
        neg = 1;
        ++s;
    } else if (*s == '+') {
        ++s;
    }
    while (*s >= '0' && *s <= '9') {
        uint32_t d = (uint32_t)(*s - '0');
        uint32_t max_last = neg ? 8u : 7u;
        if (acc > 214748364u || (acc == 214748364u && d > max_last)) return -1;
        acc = acc * 10u + d;
        ++digits;
        ++s;
    }
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    if (digits == 0u || *s != '\0') return -1;
    if (neg) {
        *out = (int32_t)(0u - acc);
    } else {
        *out = (int32_t)acc;
    }
    return 0;
}

int sdata_parse_u32(const char *s, uint32_t *out)
{
    uint32_t acc = 0u;
    size_t digits = 0u;
    if (!s || !out) return -1;
    while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
    while (*s >= '0' && *s <= '9') {
        uint32_t d = (uint32_t)(*s - '0');
        /* 精确检查 UINT32_MAX (4294967295)，防止 4294967296..4294967299 回绕溢出 */
        if (acc > 429496729u || (acc == 429496729u && d > 5u)) return -1;
        acc = acc * 10u + d;
        ++digits;
        ++s;
    }
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    if (digits == 0u || *s != '\0') return -1;
    *out = acc;
    return 0;
}

size_t sdata_utf8_to_utf16(const char *utf8, uint16_t *out, size_t cap)
{
    size_t i = 0u;
    size_t w = 0u;
    if (!out || cap == 0u) return 0u;
    if (!utf8) {
        out[0] = 0u;
        return 0u;
    }
    while (utf8[i] != '\0' && w + 1u < cap) {
        uint8_t c0 = (uint8_t)utf8[i];
        uint32_t cp = 0x3fu; /* '?' */
        if (c0 < 0x80u) {
            cp = c0;
            i += 1u;
        } else if ((c0 & 0xe0u) == 0xc0u && utf8[i + 1u] != '\0') {
            uint8_t c1 = (uint8_t)utf8[i + 1u];
            if ((c1 & 0xc0u) == 0x80u) {
                cp = ((uint32_t)(c0 & 0x1fu) << 6) | (uint32_t)(c1 & 0x3fu);
                i += 2u;
            } else {
                i += 1u;
            }
        } else if ((c0 & 0xf0u) == 0xe0u && utf8[i + 1u] != '\0' && utf8[i + 2u] != '\0') {
            uint8_t c1 = (uint8_t)utf8[i + 1u];
            uint8_t c2 = (uint8_t)utf8[i + 2u];
            if ((c1 & 0xc0u) == 0x80u && (c2 & 0xc0u) == 0x80u) {
                cp = ((uint32_t)(c0 & 0x0fu) << 12) |
                     ((uint32_t)(c1 & 0x3fu) << 6) |
                     (uint32_t)(c2 & 0x3fu);
                i += 3u;
            } else {
                i += 1u;
            }
        } else {
            /* 跳过 4 字节序列或非法字节 */
            if ((c0 & 0xf8u) == 0xf0u && utf8[i + 1u] != '\0' &&
                utf8[i + 2u] != '\0' && utf8[i + 3u] != '\0') {
                i += 4u;
            } else {
                i += 1u;
            }
        }
        if (cp > 0xffffu) cp = 0x3fu;
        out[w++] = (uint16_t)cp;
    }
    out[w] = 0u;
    return w;
}
