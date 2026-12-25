/*
 * BMW E92 330i (N52 / MSV80 / GS1912 / KOMBI) 遥测模型、可配置 PID 解析与快照格式化。
 */
#include "sdata/telemetry.h"
#include "sdata/hmi_native_b0909.h"
#include "sdata/math_u32.h"
#include "sdata/plat.h"
#include "sdata/moip_ro.h"
#include "sdata/statusbar_b0909.h"
#include <string.h>

static int32_t elapsed_ms(uint32_t now_ms, uint32_t then_ms)
{
    return (int32_t)(now_ms - then_ms);
}

void sdata_telemetry_init(sdata_telemetry_t *t, uint32_t timeout_ms)
{
    if (!t) return;
    memset(t, 0, sizeof(*t));
    t->timeout_ms = (timeout_ms > 0u) ? timeout_ms : SDATA_DEFAULT_TIMEOUT_MS;
    t->moip_tester = SDATA_MOIP_DEFAULT_TESTER;
    sdata_str_copy(t->last_clock, sizeof(t->last_clock), "--:--");
}

void sdata_telemetry_set_num(sdata_telemetry_t *t, unsigned ch, int32_t value,
                             uint8_t source, uint32_t now_ms)
{
    if (!t || ch >= SDATA_CH_COUNT) return;
    t->ch[ch].valid = 1;
    t->ch[ch].source = source;
    t->ch[ch].value = value;
    t->ch[ch].updated_ms = now_ms;
    if (t->ch[ch].updates < 99999999u) ++t->ch[ch].updates;
}

void sdata_telemetry_set_gear(sdata_telemetry_t *t, const char *gear,
                              uint8_t source, uint32_t now_ms)
{
    if (!t || !gear) return;
    t->ch[SDATA_CH_GEAR].valid = 1;
    t->ch[SDATA_CH_GEAR].source = source;
    sdata_str_copy(t->ch[SDATA_CH_GEAR].text, sizeof(t->ch[SDATA_CH_GEAR].text), gear);
    t->ch[SDATA_CH_GEAR].updated_ms = now_ms;
    if (t->ch[SDATA_CH_GEAR].updates < 99999999u) ++t->ch[SDATA_CH_GEAR].updates;
}

void sdata_telemetry_expire(sdata_telemetry_t *t, uint32_t now_ms)
{
    unsigned i;
    if (!t) return;
    for (i = 0u; i < SDATA_CH_COUNT; ++i) {
        if (t->ch[i].valid && t->ch[i].source != SDATA_SRC_RHMI) {
            if (elapsed_ms(now_ms, t->ch[i].updated_ms) >= (int32_t)t->timeout_ms) {
                t->ch[i].valid = 0;
                t->ch[i].source = SDATA_SRC_NONE;
                t->ch[i].text[0] = '\0';
            }
        }
    }
}

void sdata_telemetry_set_raw(sdata_telemetry_t *t, uint8_t ecu, const uint8_t *rsp, size_t len)
{
    size_t n;
    if (!t || !rsp) return;
    n = (len > sizeof(t->last_raw_rsp)) ? sizeof(t->last_raw_rsp) : len;
    t->last_raw_ecu = ecu;
    t->last_raw_len = (uint16_t)n;
    memcpy(t->last_raw_rsp, rsp, n);
}

static int ecu_slot(uint8_t ecu)
{
    if (ecu == SDATA_ECU_JBE)    return 0;
    if (ecu == SDATA_ECU_MSV80)  return 1;
    if (ecu == SDATA_ECU_GS1912) return 2;
    if (ecu == SDATA_ECU_KOMBI)  return 3;
    return -1;
}

void sdata_telemetry_set_ecu_ident(sdata_telemetry_t *t, uint8_t ecu, const uint8_t *rsp, size_t len)
{
    int slot = ecu_slot(ecu);
    size_t n;
    if (!t || !rsp || slot < 0) return;
    t->ecu_ident[slot][0] = '\0';
    n = (len > 12u) ? 12u : len;
    sdata_append_hex_bytes(t->ecu_ident[slot], sizeof(t->ecu_ident[slot]), rsp, n, ' ');
}

static void decode_bmw_gear(uint8_t code, char out[8])
{
    switch (code) {
    case 0x00u: sdata_str_copy(out, 8u, "P"); break;
    case 0x01u: sdata_str_copy(out, 8u, "R"); break;
    case 0x02u: sdata_str_copy(out, 8u, "N"); break;
    case 0x03u: sdata_str_copy(out, 8u, "D"); break;
    case 0x11u: sdata_str_copy(out, 8u, "D1"); break;
    case 0x12u: sdata_str_copy(out, 8u, "D2"); break;
    case 0x13u: sdata_str_copy(out, 8u, "D3"); break;
    case 0x14u: sdata_str_copy(out, 8u, "D4"); break;
    case 0x15u: sdata_str_copy(out, 8u, "D5"); break;
    case 0x16u: sdata_str_copy(out, 8u, "D6"); break;
    case 0x21u: sdata_str_copy(out, 8u, "S1"); break;
    case 0x22u: sdata_str_copy(out, 8u, "S2"); break;
    case 0x23u: sdata_str_copy(out, 8u, "S3"); break;
    case 0x24u: sdata_str_copy(out, 8u, "S4"); break;
    case 0x25u: sdata_str_copy(out, 8u, "S5"); break;
    case 0x26u: sdata_str_copy(out, 8u, "S6"); break;
    case 0x31u: sdata_str_copy(out, 8u, "M1"); break;
    case 0x32u: sdata_str_copy(out, 8u, "M2"); break;
    case 0x33u: sdata_str_copy(out, 8u, "M3"); break;
    case 0x34u: sdata_str_copy(out, 8u, "M4"); break;
    case 0x35u: sdata_str_copy(out, 8u, "M5"); break;
    case 0x36u: sdata_str_copy(out, 8u, "M6"); break;
    default:
        out[0] = '0';
        out[1] = 'x';
        out[2] = '\0';
        sdata_append_hex_u8(out, 8u, code);
        break;
    }
}

/* DDE606, D60M57/D62M57 measurement definitions. Signed rounding uses
 * millionths for temperatures. No floating point or 64-bit divide on SH-4. */
static int decode_dde606_word(const sdata_pid_rule_t *rule, uint32_t raw, int32_t *out)
{
    int32_t micro;
    if (raw == 0xffffu) return 0;
    switch (rule->channel) {
    case SDATA_CH_WT:
    case SDATA_CH_OIL:
        if (rule->channel == SDATA_CH_WT && rule->req[3] == 0x05u) {
            if (raw >= 0xffu) return 0;
            micro = (int32_t)raw * 1000244 - 41083355;  /* CTSCD_tClntLin */
        } else {
            micro = (int32_t)raw * 16787 - 50138440;    /* ITKUM / ITOEL */
        }
        *out = sdata_sdiv32(micro + (micro < 0 ? -500000 : 500000), 1000000);
        return 1;
    case SDATA_CH_RPM:
        /* 0.125002 rpm per count, reduced by two to fit uint32_t. */
        *out = (int32_t)sdata_udiv32(raw * 62501u + 250000u, 500000u);
        return 1;
    case SDATA_CH_SPD:
        *out = (int32_t)sdata_udiv32(raw * 3815u + 500000u, 1000000u);
        return 1;
    default:
        return 0;
    }
}

int sdata_pid_decode_and_apply(const sdata_pid_rule_t *rule,
                               const uint8_t *rsp, size_t len,
                               sdata_telemetry_t *t, uint32_t now_ms)
{
    uint32_t raw = 0u;
    int32_t raw_s = 0;
    int is_signed = 0;
    int32_t val;
    if (!rule || !rule->enabled || !rsp || !t || rule->req_len == 0u) return 0;
    if (len == 0u || rsp[0] != (uint8_t)(rule->req[0] + 0x40u)) return 0;
    /* 若请求为 0x22 <hi> <lo>（UDS ReadDataByIdentifier），要求正响应回显相同 DID */
    if (rule->req[0] == 0x22u && rule->req_len >= 3u) {
        if (len < 3u || rsp[1] != rule->req[1] || rsp[2] != rule->req[2]) return 0;
    }
    /* 若请求为 0x21 <lid>（KWP ReadDataByLocalIdentifier），要求正响应回显相同 LID */
    if (rule->req[0] == 0x21u && rule->req_len >= 2u) {
        if (len < 2u || rsp[1] != rule->req[1]) return 0;
    }
    if (rule->req[0] == 0x2cu && rule->req_len >= 2u && rule->req[1] == 0x10u) {
        if (len < 2u || rsp[1] != 0x10u) return 0;
    }
    /* 响应长度范围校验，防止异构车型将未知大块随机字节误锁为温度/转速 */
    if (rule->min_rsp_len > 0u && len < (size_t)rule->min_rsp_len) return 0;
    if (rule->max_rsp_len > 0u && len > (size_t)rule->max_rsp_len) return 0;
    if (rule->offset >= len) return 0;

    if (rule->channel == SDATA_CH_GEAR) {
        char gbuf[8];
        memset(gbuf, 0, sizeof(gbuf));
        if (rule->enc == SDATA_ENC_GEAR_ASCII) {
            size_t i = 0u;
            while (rule->offset + i < len && i < 6u) {
                char c = (char)rsp[rule->offset + i];
                if (c < 0x20 || c > 0x7e) break;
                gbuf[i++] = c;
            }
            if (i == 0u) return 0;
        } else {
            decode_bmw_gear(rsp[rule->offset], gbuf);
        }
        sdata_telemetry_set_gear(t, gbuf, SDATA_SRC_MOIP, now_ms);
        return 1;
    }

    switch (rule->enc) {
    case SDATA_ENC_U8:
        raw = rsp[rule->offset];
        /* #9. The M57 also answers 224000. Its FF padding used to pass
         * the gasoline conversion as 143 C and lock out other rules. */
        if (raw == 0xffu && rule->ecu == SDATA_ECU_DME &&
            (rule->channel == SDATA_CH_WT || rule->channel == SDATA_CH_OIL) &&
            rule->req_len == 3u && rule->req[0] == 0x22u &&
            rule->req[1] == 0x40u && rule->req[2] == 0u) return 0;
        break;
    case SDATA_ENC_DDE606_BE:
    case SDATA_ENC_U16_BE:
        if (rule->offset + 1u >= len) return 0;
        raw = ((uint32_t)rsp[rule->offset] << 8) | (uint32_t)rsp[rule->offset + 1u];
        break;
    case SDATA_ENC_U16_LE:
        if (rule->offset + 1u >= len) return 0;
        raw = ((uint32_t)rsp[rule->offset + 1u] << 8) | (uint32_t)rsp[rule->offset];
        break;
    case SDATA_ENC_MSS60_DK:
    case SDATA_ENC_S16_BE:
        if (rule->offset + 1u >= len) return 0;
        raw = ((uint32_t)rsp[rule->offset] << 8) | (uint32_t)rsp[rule->offset + 1u];
        raw_s = (int32_t)(int16_t)(uint16_t)raw;
        is_signed = 1;
        break;
    default:
        return 0;
    }

    /* 限制 |scale_num| <= 32767，确保最大 u16(65535)/s16(-32768) * scale_num 永不触发 int32 溢出 UB */
    if (rule->scale_num < -32767 || rule->scale_num > 32767) return 0;
    if (rule->enc == SDATA_ENC_MSS60_DK) {
        /* TMOT / TOEL in tenths of kelvin. Reject sentinels and out-of-range
         * readings before rounding, including temperatures below zero. */
        int32_t dc = raw_s - 2732;
        if (dc < -400 || dc > (rule->channel == SDATA_CH_WT ? 1500 : 1800)) return 0;
        val = sdata_sdiv32(dc + (dc < 0 ? -5 : 5), 10);
    } else if (rule->enc == SDATA_ENC_DDE606_BE) {
        if (!decode_dde606_word(rule, raw, &val)) return 0;
    } else {
        int32_t den = (rule->scale_den == 0) ? 1 : rule->scale_den;
        int32_t prod = is_signed ? (raw_s * rule->scale_num) : ((int32_t)raw * rule->scale_num);
        val = sdata_sdiv32(prod, den) + rule->offset_val;
    }

    if (rule->min_valid > rule->max_valid) return 0;
    if (rule->min_valid < rule->max_valid) {
        if (val < rule->min_valid || val > rule->max_valid) return 0;
    }

    sdata_telemetry_set_num(t, rule->channel, val, SDATA_SRC_MOIP, now_ms);
    return 1;
}

void sdata_pid_map_load_defaults(sdata_pid_map_t *map, int enable_unverified_candidates)
{
    if (!map) return;
    memset(map, 0, sizeof(*map));
    sdata_str_copy(map->source_note, sizeof(map->source_note),
                   enable_unverified_candidates ? "DEFAULT_UNVERIFIED_CANDIDATES" : "PROBE_ONLY_NO_ACTIVE_PIDS");

    /*
     * 重要说明：
     * 以下规则仅作占位与协议联调模板，未经本车 E92 330i (MSV80 / GS1912 / KOMBI)
     * 的 moip_probe 实车抓包校验前，全部标记 unverified_candidate = 1。
     */
    {
        sdata_pid_rule_t *r;

        /* WT 候选 (MSV80 0x12, KWP 21 0B 仅为示例占位) */
        r = &map->rules[map->count++];
        r->enabled = enable_unverified_candidates ? 1 : 0;
        r->unverified_candidate = 1;
        r->channel = SDATA_CH_WT;
        r->ecu = SDATA_ECU_MSV80;
        r->req_len = 2u; r->req[0] = 0x21u; r->req[1] = 0x0bu;
        r->offset = 2u; r->enc = SDATA_ENC_U8;
        r->scale_num = 1; r->scale_den = 1; r->offset_val = -40;
        r->min_valid = -40; r->max_valid = 150;

        /* OIL 候选 (MSV80 0x12) */
        r = &map->rules[map->count++];
        r->enabled = enable_unverified_candidates ? 1 : 0;
        r->unverified_candidate = 1;
        r->channel = SDATA_CH_OIL;
        r->ecu = SDATA_ECU_MSV80;
        r->req_len = 2u; r->req[0] = 0x21u; r->req[1] = 0x0cu;
        r->offset = 2u; r->enc = SDATA_ENC_U8;
        r->scale_num = 1; r->scale_den = 1; r->offset_val = -40;
        r->min_valid = -40; r->max_valid = 180;

        /* RPM 候选 (MSV80 0x12) */
        r = &map->rules[map->count++];
        r->enabled = enable_unverified_candidates ? 1 : 0;
        r->unverified_candidate = 1;
        r->channel = SDATA_CH_RPM;
        r->ecu = SDATA_ECU_MSV80;
        r->req_len = 2u; r->req[0] = 0x21u; r->req[1] = 0x0du;
        r->offset = 2u; r->enc = SDATA_ENC_U16_BE;
        r->scale_num = 1; r->scale_den = 4; r->offset_val = 0;
        r->min_valid = 0; r->max_valid = 9000;

        /* THR 候选 (MSV80 0x12) */
        r = &map->rules[map->count++];
        r->enabled = enable_unverified_candidates ? 1 : 0;
        r->unverified_candidate = 1;
        r->channel = SDATA_CH_THR;
        r->ecu = SDATA_ECU_MSV80;
        r->req_len = 2u; r->req[0] = 0x21u; r->req[1] = 0x0eu;
        r->offset = 2u; r->enc = SDATA_ENC_U8;
        r->scale_num = 100; r->scale_den = 255; r->offset_val = 0;
        r->min_valid = 0; r->max_valid = 100;

        /* GEAR 候选 (GS1912 0x18) */
        r = &map->rules[map->count++];
        r->enabled = enable_unverified_candidates ? 1 : 0;
        r->unverified_candidate = 1;
        r->channel = SDATA_CH_GEAR;
        r->ecu = SDATA_ECU_GS1912;
        r->req_len = 2u; r->req[0] = 0x21u; r->req[1] = 0x01u;
        r->offset = 2u; r->enc = SDATA_ENC_GEAR_BMW_CODE;
        r->scale_num = 1; r->scale_den = 1; r->offset_val = 0;

        /* VOLT 候选 (MSV80 0x12, 0.1V) */
        r = &map->rules[map->count++];
        r->enabled = enable_unverified_candidates ? 1 : 0;
        r->unverified_candidate = 1;
        r->channel = SDATA_CH_VOLT;
        r->ecu = SDATA_ECU_MSV80;
        r->req_len = 2u; r->req[0] = 0x21u; r->req[1] = 0x0fu;
        r->offset = 2u; r->enc = SDATA_ENC_U8;
        r->scale_num = 1; r->scale_den = 1; r->offset_val = 0;
        r->min_valid = 60; r->max_valid = 180;

        /* FUEL 候选 (KOMBI 0x60, 0.1L) */
        r = &map->rules[map->count++];
        r->enabled = enable_unverified_candidates ? 1 : 0;
        r->unverified_candidate = 1;
        r->channel = SDATA_CH_FUEL;
        r->ecu = SDATA_ECU_KOMBI;
        r->req_len = 2u; r->req[0] = 0x21u; r->req[1] = 0x10u;
        r->offset = 2u; r->enc = SDATA_ENC_U16_BE;
        r->scale_num = 1; r->scale_den = 1; r->offset_val = 0;
        r->min_valid = 0; r->max_valid = 1000;
    }
}

uint8_t sdata_extract_1a80_vendor(const uint8_t *rsp, size_t len)
{
    uint8_t v;
    if (!rsp || len < 19u) return SDATA_DME_VENDOR_ANY;
    if (rsp[0] != 0x5au || rsp[1] != 0x80u) return SDATA_DME_VENDOR_ANY;
    v = rsp[18];
    if (v == 0x00u || v == 0xffu) return SDATA_DME_VENDOR_ANY;
    return v;
}

uint8_t sdata_extract_f150_dme_info(const uint8_t *rsp, size_t len,
                                    uint32_t *out_index24, uint8_t *out_prof)
{
    uint32_t idx24;
    uint8_t prof = SDATA_F150_PROF_NONE;
    uint8_t vendor = SDATA_DME_VENDOR_ANY;

    if (out_index24) *out_index24 = 0u;
    if (out_prof) *out_prof = SDATA_F150_PROF_NONE;
    if (!rsp || len < 6u) return SDATA_DME_VENDOR_ANY;
    if (rsp[0] != 0x62u || rsp[1] != 0xf1u || rsp[2] != 0x50u) {
        return SDATA_DME_VENDOR_ANY;
    }

    idx24 = ((uint32_t)rsp[3] << 16) | ((uint32_t)rsp[4] << 8) | (uint32_t)rsp[5];
    if (out_index24) *out_index24 = idx24;

    switch (idx24) {
    case 0x0f13e0u: /* MSV90 (F01/F02 N52 TU) */
    case 0x0f1370u: /* MSD87 (N54) */
    case 0x0f1380u: /* MSD87_R0 (N74) */
        prof = SDATA_F150_PROF_SIEMENS_GAS;
        vendor = SDATA_DME_VENDOR_SIEMENS;
        break;
    case 0x0f13f0u: /* MEVD172 (N55) */
    case 0x0f1810u: /* MEVD1724 (N20) */
    case 0x0f17f0u: /* MEVD1725 (N13) */
    case 0x0f1910u: /* MEVD172Y (Hybrid) */
    case 0x0f2220u: /* N55_ALP */
    case 0x0f1d22u: /* DME_BX8 */
        prof = SDATA_F150_PROF_BOSCH_GAS;
        vendor = SDATA_DME_VENDOR_BOSCH;
        break;
    case 0x0f10a0u: /* DDE7 */
    case 0x0f17b0u:
    case 0x0f17b4u:
    case 0x0f17b8u:
    case 0x0f17bcu:
    case 0x0f1ef0u:
    case 0x0f1740u: /* D72N47A0, F25 / F10 */
    case 0x0f18a0u:
    case 0x0f1920u:
    case 0x0f1f70u: /* D75BX7A0 and D70BX7A0 */
    case 0x0f1f80u:
    case 0x0f1f90u:
    case 0x0f1fa0u:
        prof = SDATA_F150_PROF_BOSCH_DIESEL;
        vendor = SDATA_DME_VENDOR_BOSCH;
        break;
    default:
        prof = SDATA_F150_PROF_NONE;
        vendor = SDATA_DME_VENDOR_ANY;
        break;
    }

    if (out_prof) *out_prof = prof;
    return vendor;
}

int sdata_is_dde606_m57(const uint8_t *rsp, size_t len)
{
    /* Identification fields only, independent of VIN, chassis coding or CIC build. */
    return len == 60u && sdata_extract_1a80_vendor(rsp, len) == SDATA_DME_VENDOR_BOSCH &&
           rsp[4] == 0x07u && rsp[5] == 0x81u && rsp[6] == 0x11u && rsp[7] == 0x51u &&
           rsp[33] == 0x04u && rsp[34] == 0x71u && rsp[35] == 0x84u && rsp[36] == 0x90u;
}

/* E92 M3 (#14). Require the observed ECU part, DIAG and VAR together.
 * Supplier 56 alone is insufficient and does not authorize MSS65. */
int sdata_is_mss60_s65(const uint8_t *rsp, size_t len)
{
    return len == 31u && sdata_extract_1a80_vendor(rsp, len) == 0x56u &&
           rsp[4] == 0x07u && rsp[5] == 0x85u && rsp[6] == 0x43u && rsp[7] == 0x17u &&
           rsp[10] == 0u && rsp[11] == 0u && rsp[12] == 0x4au && rsp[13] == 0x5au;
}

/* #11 D_MOTOR 7Q diagnostic index 0020, restricted to the
 * observed part number. Do not infer this family from a 55-byte reply. */
int sdata_is_n62_tue2(const uint8_t *rsp, size_t len)
{
    return len == 31u && sdata_extract_1a80_vendor(rsp, len) == SDATA_DME_VENDOR_BOSCH &&
           rsp[4] == 0x07u && rsp[5] == 0x60u && rsp[6] == 0x09u && rsp[7] == 0x23u &&
           rsp[10] == 0u && rsp[11] == 0x20u && rsp[12] == 0x37u && rsp[13] == 0x51u;
}

int sdata_is_dde7_kwp(const uint8_t *rsp, size_t len)
{
    /* E-series 1A80. T_GRTB on ECU 12 indexes by (VAR, DIAG). Only use
     * variants whose DDE measurement definitions share the same fields.
     * Matching a Bosch supplier or a diesel UDS index alone is insufficient. */
    static const uint8_t variants[][3] = {
        {'W', 'A', 0x10}, {'W', 'A', 0x11}, {'W', 'A', 0x20}, /* D70N47A0/B0 */
        {'W', 'B', 0x10}, {'W', 'B', 0x11}, {'W', 'B', 0x30}, /* D71N47A0 */
        {'W', 'B', 0x40}, {'W', 'B', 0x60},                   /* D71N47C0 */
        {'W', 'E', 0x10}, {'Z', 'Z', 0x20},                   /* D72N47B0 */
        {'X', 'Y', 0x20},                                     /* D73N47A0 */
        {'W', 'D', 0x10}, {'W', 'D', 0x30}, {'X', 'Y', 0x10}  /* D73N57B0/C0/D0 */
    };
    unsigned i;
    if ((len != 31u && len != 60u) ||
        sdata_extract_1a80_vendor(rsp, len) != SDATA_DME_VENDOR_BOSCH || rsp[10] != 0u)
        return 0;
    for (i = 0; i < sizeof(variants) / sizeof(variants[0]); ++i) {
        if (rsp[12] == variants[i][0] && rsp[13] == variants[i][1] && rsp[11] == variants[i][2])
            return 1;
    }
    return 0;
}

int sdata_decode_f_series_4000(const uint8_t *rsp, size_t len, uint8_t f150_prof,
                               int *out_wt_valid, int32_t *out_wt_c,
                               int *out_rpm_valid, int32_t *out_rpm)
{
    int wt_ok = 0;
    int rpm_ok = 0;
    int32_t wt_c = 0;
    int32_t rpm_v = 0;

    if (out_wt_valid) *out_wt_valid = 0;
    if (out_wt_c) *out_wt_c = 0;
    if (out_rpm_valid) *out_rpm_valid = 0;
    if (out_rpm) *out_rpm = 0;

    if (!rsp || len < 27u) return 0;
    if (rsp[0] != 0x62u || rsp[1] != 0x40u || rsp[2] != 0x00u) return 0;

    if (f150_prof == SDATA_F150_PROF_SIEMENS_GAS) {
        if (len < 27u) return 0;
        rpm_v = (int32_t)(((uint32_t)rsp[10] << 8) | (uint32_t)rsp[11]);
        if (rpm_v >= 0 && rpm_v <= 9000) rpm_ok = 1;
        wt_c = sdata_sdiv32((int32_t)rsp[19] * 3, 4) - 48;
        if (rsp[19] != 0xffu && wt_c >= -40 && wt_c <= 150) wt_ok = 1;
    } else if (f150_prof == SDATA_F150_PROF_BOSCH_GAS) {
        uint32_t raw_rpm;
        if (len < 31u) return 0;
        raw_rpm = ((uint32_t)rsp[13] << 8) | (uint32_t)rsp[14];
        rpm_v = sdata_sdiv32((int32_t)raw_rpm, 4);
        if (rpm_v >= 0 && rpm_v <= 9000) rpm_ok = 1;
        wt_c = sdata_sdiv32((int32_t)rsp[22] * 3, 4) - 48;
        if (rsp[22] != 0xffu && wt_c >= -40 && wt_c <= 150) wt_ok = 1;
    } else {
        return 0;
    }

    if (wt_ok) {
        if (out_wt_valid) *out_wt_valid = 1;
        if (out_wt_c) *out_wt_c = wt_c;
    }
    if (rpm_ok) {
        if (out_rpm_valid) *out_rpm_valid = 1;
        if (out_rpm) *out_rpm = rpm_v;
    }
    return (wt_ok || rpm_ok) ? 1 : 0;
}

int sdata_decode_f303_oil_temp(const uint8_t *rsp, size_t len, uint8_t f150_prof,
                               int32_t *out_oil_c)
{
    int32_t val;
    if (!rsp || !out_oil_c || len != 5u) return 0;
    if (rsp[0] != 0x62u || rsp[1] != 0xf3u || rsp[2] != 0x03u) return 0;

    if (f150_prof == SDATA_F150_PROF_SIEMENS_GAS) {
        int32_t raw_s = (int32_t)(int16_t)(uint16_t)(((uint16_t)rsp[3] << 8) | (uint16_t)rsp[4]);
        val = sdata_sdiv32(raw_s, 10);
    } else if (f150_prof == SDATA_F150_PROF_BOSCH_GAS) {
        uint32_t raw_u = ((uint32_t)rsp[3] << 8) | (uint32_t)rsp[4];
        val = sdata_sdiv32((int32_t)raw_u * 3, 4) - 48;
    } else {
        return 0;
    }

    if (val < -40 || val > 180) return 0;
    *out_oil_c = val;
    return 1;
}

int sdata_pid_rule_vendor_matches(const sdata_pid_rule_t *rule, uint8_t detected_dme_vendor)
{
    if (!rule) return 0;
    if (rule->ecu != SDATA_ECU_DME ||
        rule->dme_vendor == SDATA_DME_VENDOR_ANY ||
        detected_dme_vendor == SDATA_DME_VENDOR_ANY) {
        return 1;
    }
    return (rule->dme_vendor == detected_dme_vendor) ? 1 : 0;
}

static void add_u22_vendor_rule(sdata_pid_map_t *map, uint8_t ch, uint8_t ecu,
                                uint8_t dme_vendor,
                                uint8_t hi, uint8_t lo, uint8_t off, sdata_enc_t enc,
                                uint16_t min_rsp_len, uint16_t max_rsp_len,
                                int32_t snum, int32_t sden, int32_t oval,
                                int32_t vmin, int32_t vmax)
{
    sdata_pid_rule_t *r;
    if (!map || map->count >= SDATA_PID_MAX_RULES) return;
    r = &map->rules[map->count++];
    r->enabled = 1;
    r->unverified_candidate = 1;
    r->channel = ch;
    r->ecu = ecu;
    r->dme_vendor = dme_vendor;
    r->req_len = 3u;
    r->req[0] = 0x22u;
    r->req[1] = hi;
    r->req[2] = lo;
    r->offset = off;
    r->enc = enc;
    r->min_rsp_len = min_rsp_len;
    r->max_rsp_len = max_rsp_len;
    r->scale_num = snum;
    r->scale_den = sden;
    r->offset_val = oval;
    r->min_valid = vmin;
    r->max_valid = vmax;
}

static void add_u22_rule(sdata_pid_map_t *map, uint8_t ch, uint8_t ecu,
                         uint8_t hi, uint8_t lo, uint8_t off, sdata_enc_t enc,
                         uint16_t min_rsp_len, uint16_t max_rsp_len,
                         int32_t snum, int32_t sden, int32_t oval,
                         int32_t vmin, int32_t vmax)
{
    add_u22_vendor_rule(map, ch, ecu, SDATA_DME_VENDOR_ANY,
                        hi, lo, off, enc, min_rsp_len, max_rsp_len,
                        snum, sden, oval, vmin, vmax);
}

static void add_u21_rule(sdata_pid_map_t *map, uint8_t ch, uint8_t ecu,
                         uint8_t lid, uint8_t off, sdata_enc_t enc,
                         uint16_t min_rsp_len, uint16_t max_rsp_len,
                         int32_t snum, int32_t sden, int32_t oval,
                         int32_t vmin, int32_t vmax)
{
    sdata_pid_rule_t *r;
    if (!map || map->count >= SDATA_PID_MAX_RULES) return;
    r = &map->rules[map->count++];
    r->enabled = 1;
    r->unverified_candidate = 1;
    r->channel = ch;
    r->ecu = ecu;
    r->req_len = 2u;
    r->req[0] = 0x21u;
    r->req[1] = lid;
    r->offset = off;
    r->enc = enc;
    r->min_rsp_len = min_rsp_len;
    r->max_rsp_len = max_rsp_len;
    r->scale_num = snum;
    r->scale_den = sden;
    r->offset_val = oval;
    r->min_valid = vmin;
    r->max_valid = vmax;
}

static void add_voltage_and_fuel(sdata_pid_map_t *map, int include_dme);

void sdata_pid_map_load_universal_autoprobe(sdata_pid_map_t *map)
{
    if (!map) return;
    memset(map, 0, sizeof(*map));
    sdata_str_copy(map->source_note, sizeof(map->source_note), "UNIVERSAL_CIC_AUTOPROBE");

    /*
     * 全系 BMW CIC 通用只读多候选探测表（全部经过 sdata_diag_allowed()，仅 0x22 / 0x21）：
     *   - 优先带精确响应长度保护的 SAE 标准 UDS (22 F4 05/5C len=4, 22 F4 0C/42 len=5)；
     *   - 通过 0x12 1A 80 rsp[18] (ID_LIEF_NR: 0x04=Siemens, 0x08=Bosch) 自动区分供应商，
     *     彻底防止 Bosch MEVD17.2/MEVD17.2.4 (43B/47B) 与 Siemens MSV80 (47B) 交叉误锁；
     *   - E92 N52 MSV80 22 40 00 严格收紧为 len=47..47 + vendor=siemens，零退化；
     *   - 已永久移除误作机油温度的 22 58 1D（实为排气凸轮轴目标角），并补齐 Bosch
     *     MEVD17.2/MEVD17.2.4/MEV17N46 官方机油温度 (22 58 22 / 22 44 08 / 22 44 02)
     *     与转速 (22 40 00 off=13 / 22 48 07 / 22 58 19 / 22 58 0C)；
     *   - FUEL 上限 1000 (100.0L) 覆盖 X5/X6/7 系大油箱车型。
     */
    /* WT 冷却液温度 (°C, -40..150) — 保持 rules[0]=22F405, rules[1]=MSV80 224000 */
    add_u22_vendor_rule(map, SDATA_CH_WT, SDATA_ECU_DME, SDATA_DME_VENDOR_ANY,     0xf4u, 0x05u,  3u, SDATA_ENC_U8,  4u,  4u,  1, 1, -40, -40, 150);
    add_u22_vendor_rule(map, SDATA_CH_WT, SDATA_ECU_DME, SDATA_DME_VENDOR_SIEMENS, 0x40u, 0x00u, 19u, SDATA_ENC_U8, 47u, 47u,  3, 4, -48, -40, 150);
    add_u22_vendor_rule(map, SDATA_CH_WT, SDATA_ECU_DME, SDATA_DME_VENDOR_BOSCH,   0x40u, 0x00u, 22u, SDATA_ENC_U8, 43u, 47u,  3, 4, -48, -40, 150);
    add_u22_vendor_rule(map, SDATA_CH_WT, SDATA_ECU_DME, SDATA_DME_VENDOR_BOSCH,   0x58u, 0x05u,  3u, SDATA_ENC_U8,  4u,  4u,  3, 4, -48, -40, 150);
    add_u22_vendor_rule(map, SDATA_CH_WT, SDATA_ECU_DME, SDATA_DME_VENDOR_BOSCH,   0x43u, 0x00u,  3u, SDATA_ENC_U8,  4u,  4u,  3, 4, -48, -40, 150);

    /* OIL 机油温度 (°C, -40..180) — 已移除错误的 22 58 1D（凸轮轴目标角） */
    add_u22_vendor_rule(map, SDATA_CH_OIL, SDATA_ECU_DME, SDATA_DME_VENDOR_ANY,     0xf4u, 0x5cu,  3u, SDATA_ENC_U8,     4u,  4u, 1,  1, -40, -40, 180);
    add_u22_vendor_rule(map, SDATA_CH_OIL, SDATA_ECU_DME, SDATA_DME_VENDOR_SIEMENS, 0x40u, 0x00u, 30u, SDATA_ENC_U8,    47u, 47u, 3,  4, -48, -40, 180);
    add_u22_vendor_rule(map, SDATA_CH_OIL, SDATA_ECU_DME, SDATA_DME_VENDOR_BOSCH,   0x58u, 0x22u,  3u, SDATA_ENC_U8,     4u,  4u, 1,  1, -60, -40, 180);
    add_u22_vendor_rule(map, SDATA_CH_OIL, SDATA_ECU_DME, SDATA_DME_VENDOR_ANY,     0x44u, 0x08u,  3u, SDATA_ENC_S16_BE, 5u,  5u, 1, 10,   0, -40, 180);
    add_u22_vendor_rule(map, SDATA_CH_OIL, SDATA_ECU_DME, SDATA_DME_VENDOR_BOSCH,   0x44u, 0x02u,  3u, SDATA_ENC_U16_BE, 5u,  5u, 3,  4, -48, -40, 180);

    /* RPM 发动机转速 (rpm, 0..9000) */
    add_u22_vendor_rule(map, SDATA_CH_RPM, SDATA_ECU_DME, SDATA_DME_VENDOR_ANY,     0xf4u, 0x0cu,  3u, SDATA_ENC_U16_BE, 5u,  5u,  1, 4, 0, 0, 9000);
    add_u22_vendor_rule(map, SDATA_CH_RPM, SDATA_ECU_DME, SDATA_DME_VENDOR_SIEMENS, 0x40u, 0x00u, 10u, SDATA_ENC_U16_BE,47u, 47u,  1, 1, 0, 0, 9000);
    add_u22_vendor_rule(map, SDATA_CH_RPM, SDATA_ECU_DME, SDATA_DME_VENDOR_BOSCH,   0x40u, 0x00u, 13u, SDATA_ENC_U16_BE,43u, 47u,  1, 4, 0, 0, 9000);
    add_u22_vendor_rule(map, SDATA_CH_RPM, SDATA_ECU_DME, SDATA_DME_VENDOR_BOSCH,   0x48u, 0x07u,  3u, SDATA_ENC_U16_BE, 5u,  5u,  1, 4, 0, 0, 9000);
    add_u22_vendor_rule(map, SDATA_CH_RPM, SDATA_ECU_DME, SDATA_DME_VENDOR_BOSCH,   0x58u, 0x19u,  3u, SDATA_ENC_S16_BE, 5u,  5u,  1, 2, 0, 0, 9000);
    add_u22_vendor_rule(map, SDATA_CH_RPM, SDATA_ECU_DME, SDATA_DME_VENDOR_BOSCH,   0x58u, 0x0cu,  3u, SDATA_ENC_U8,     4u,  4u, 40, 1, 0, 0, 9000);

    add_voltage_and_fuel(map, 1);
    /* SPD 实时车速 (km/h, 0..320) — SAE 标准 UDS 22 F4 0D (1B, 精确 4B 响应)，追加在末尾保索引兼容 */
    add_u22_vendor_rule(map, SDATA_CH_SPD, SDATA_ECU_DME, SDATA_DME_VENDOR_ANY, 0xf4u, 0x0du, 3u, SDATA_ENC_U8, 4u, 4u, 1, 1, 0, 0, 320);
}

static void add_voltage_and_fuel(sdata_pid_map_t *map, int include_dme)
{
    /*
     * VOLT 系统电压 (0.1V 定点, 90..165 => 9.0..16.5V)：
     *   - 先试 DME 标准 UDS 22 F4 42 (mV, 5B, F 系 / MEVD172 优先)；
     *   - 再试 E 系 KOMBI 0x60 21 21 (mV, 4B，实车双工况 3-ECU 交叉验证：
     *       怠速 61 21 38 BA = 14522 mV => 14.5V，同期 GS1912 21 0C=0x8C, MSV80 b27=0x8E..0x91；
     *       熄火 61 21 2E 5F = 11871 mV => 11.8V，同期 GS1912 21 0C=0x72, MSV80 b27=0x74)；
     *   - 最后回退 CIC 本机 (0x63) 22 17 0C (mV, 5B, 实车 fs0.img 符号实证)；
     *   - 原 GS1912 0x18 21 02 已实车冷/温/热抓包证实为 6HP 变速箱油温 (ATF)，已永久移除。
     */
    if (include_dme)
        add_u22_rule(map, SDATA_CH_VOLT, SDATA_ECU_DME,   0xf4u, 0x42u, 3u, SDATA_ENC_U16_BE, 5u, 5u, 1, 100, 0, 90, 165);
    add_u21_rule(map, SDATA_CH_VOLT, SDATA_ECU_KOMBI, 0x21u,        2u, SDATA_ENC_U16_BE, 4u, 4u, 1, 100, 0, 90, 165);
    add_u22_rule(map, SDATA_CH_VOLT, SDATA_ECU_CIC,   0x17u, 0x0cu, 3u, SDATA_ENC_U16_BE, 5u, 5u, 1, 100, 0, 90, 165);

    /* FUEL 剩余燃油 (0.1L 定点, 0..1000 => 0.0..100.0L) */
    add_u21_rule(map, SDATA_CH_FUEL, SDATA_ECU_KOMBI, 0x0au,      8u, SDATA_ENC_U16_BE,10u,  0u, 10, 128,   0,   0, 1000);
    add_u22_rule(map, SDATA_CH_FUEL, SDATA_ECU_KOMBI, 0xd1u, 0x0du,3u, SDATA_ENC_U16_BE,5u,  6u,  1,  10,   0,   0, 1000);
    add_u22_rule(map, SDATA_CH_FUEL, SDATA_ECU_KOMBI, 0x20u, 0x10u,3u, SDATA_ENC_U16_BE,5u,  6u,  1,   1,   0,   0, 1000);
}

/* MSS60 STATUS_MESSWERTBLOCK_LESEN. Each 21 F0 follows its own
 * acknowledged one-word definition. The limit applies to display only. */
void sdata_pid_map_load_mss60_s65(sdata_pid_map_t *map)
{
    if (!map) return;
    memset(map, 0, sizeof(*map));
    sdata_str_copy(map->source_note, sizeof(map->source_note), "S65_MSS60_KWP_F0");
    add_u21_rule(map, SDATA_CH_RPM, SDATA_ECU_DME, 0xf0u, 2u, SDATA_ENC_S16_BE, 4u, 4u, 1, 1, 0, 0, 9000);
    add_u21_rule(map, SDATA_CH_WT, SDATA_ECU_DME, 0xf0u, 2u, SDATA_ENC_MSS60_DK, 4u, 4u, 1, 10, 0, -40, 150);
    add_u21_rule(map, SDATA_CH_OIL, SDATA_ECU_DME, 0xf0u, 2u, SDATA_ENC_MSS60_DK, 4u, 4u, 1, 10, 0, -40, 180);
    add_voltage_and_fuel(map, 0);
}

void sdata_pid_map_load_n62_tue2(sdata_pid_map_t *map)
{
    if (!map) return;
    memset(map, 0, sizeof(*map));
    sdata_str_copy(map->source_note, sizeof(map->source_note), "N62_TUE2_224000");
    /* STATUS_MESSWERTE. Offsets include 62 40 00. The per-round cache
     * shares one read between both channels. Byte 17 is intake air.
     * No supported read-only oil measurement is available on this DME. */
    add_u22_vendor_rule(map, SDATA_CH_WT, SDATA_ECU_DME, SDATA_DME_VENDOR_BOSCH,
                        0x40u, 0x00u, 18u, SDATA_ENC_U8, 55u, 55u, 3, 4, -48, -40, 150);
    add_u22_vendor_rule(map, SDATA_CH_RPM, SDATA_ECU_DME, SDATA_DME_VENDOR_BOSCH,
                        0x40u, 0x00u, 10u, SDATA_ENC_U16_BE, 55u, 55u, 1, 4, 0, 0, 9000);
    add_voltage_and_fuel(map, 0);
}

/* 2C 10 returns a big-endian word per requested value after 6C 10.
 * Each measurement ID here fits in the low byte. Reject other frame sizes. */
static void add_dde606(sdata_pid_map_t *map, uint8_t ch, uint8_t first,
                       uint8_t second, uint8_t off, int32_t low, int32_t high)
{
    sdata_pid_rule_t *r;
    if (map->count >= SDATA_PID_MAX_RULES) return;
    r = &map->rules[map->count++];
    r->enabled = 1;
    r->unverified_candidate = 1;
    r->channel = ch;
    r->ecu = SDATA_ECU_DME;
    r->dme_vendor = SDATA_DME_VENDOR_BOSCH;
    r->req_len = second ? 6u : 4u;
    r->req[0] = 0x2cu;
    r->req[1] = 0x10u;
    r->req[3] = first;
    r->req[5] = second;
    r->offset = off;
    r->enc = SDATA_ENC_DDE606_BE;
    r->min_rsp_len = r->max_rsp_len = r->req_len;
    r->min_valid = low;
    r->max_valid = high;
}

void sdata_pid_map_load_dde606(sdata_pid_map_t *map)
{
    if (!map) return;
    memset(map, 0, sizeof(*map));
    sdata_str_copy(map->source_note, sizeof(map->source_note), "M57_DDE606_2C10");
    /* Share one RPM + coolant frame via the per-round cache. Each channel
     * can fall back independently if the controller rejects the pair. */
    add_dde606(map, SDATA_CH_WT,  0x9eu, 0x95u, 4u, -40, 150);
    add_dde606(map, SDATA_CH_RPM, 0x9eu, 0x95u, 2u,   0, 6500);
    add_dde606(map, SDATA_CH_WT,  0x95u, 0u,    2u, -40, 150);
    add_dde606(map, SDATA_CH_WT,  0x05u, 0u,    2u, -40, 150);
    add_dde606(map, SDATA_CH_RPM, 0x9eu, 0u,    2u,   0, 6500);
    add_dde606(map, SDATA_CH_OIL, 0xc1u, 0u,    2u, -40, 180);
    add_dde606(map, SDATA_CH_SPD, 0xe5u, 0u,    2u,   0, 250);
    add_voltage_and_fuel(map, 1);
}

/* Standard read-only rules shared by the E-series DDE fallback and the
 * F-series UDS-only map. Preserve exact response lengths and reject padding. */
#define DDE7_STD_RULES \
        "RPM=12,22F40C,3,u16be,1,4,0,0,6500,len=5\n" \
        "WT=12,22F405,3,u8,1,1,-40,-40,150,len=4\n" \
        "OIL=12,22F45C,3,u8,1,1,-40,-40,170,len=4\n" \
        "SPD=12,22F40D,3,u8,1,1,0,0,254,len=4\n" \
        "VOLT=60,2121,2,u16be,1,100,0,90,165,len=4\n" \
        "VOLT=12,22F442,3,u16be,1,100,0,90,165,len=5\n" \
        "VOLT=63,22170C,3,u16be,1,100,0,90,165,len=5\n" \
        "FUEL=60,210A,8,u16be,10,128,0,0,1000,minlen=10\n" \
        "FUEL=60,22D10D,3,u16be,1,10,0,0,1000,len=5..6\n" \
        "FUEL=60,222010,3,u16be,1,1,0,0,1000,len=5..6\n"

static void load_dde7_rules(sdata_pid_map_t *map, const char *rules, size_t size, const char *name)
{
    if (!map) return;
    if (sdata_pid_map_parse_text(map, rules, size) != 0) {
        memset(map, 0, sizeof(*map));
        return;
    }
    map->loaded_from_file = 0;
    sdata_str_copy(map->source_note, sizeof(map->source_note), name);
}

void sdata_pid_map_load_dde7_kwp(sdata_pid_map_t *map)
{
    /* #2. 6C 10 only echoes the block type. Distinguish blocks by size,
     * and share one read per round between RPM and coolant. */
    static const char rules[] =
        "RPM=12,2C1018810547,2,u16be,1,2,0,0,6500,len=6\n"
        "WT=12,2C1018810547,4,u16be,1,100,-100,-40,150,len=6\n"
        "RPM=12,2C10000C0005,2,u16be,1,4,0,0,6500,len=5\n"
        "WT=12,2C10000C0005,4,u8,1,1,-40,-40,150,len=5\n"
        "OIL=12,2C100458,2,u16be,1,100,-100,-40,170,len=4\n"
        "SPD=12,2C10000D,2,u8,1,1,0,0,254,len=3\n"
        DDE7_STD_RULES;
    load_dde7_rules(map, rules, sizeof(rules) - 1u, "DDE7_KWP_2C10");
}

void sdata_pid_map_load_dde7_uds(sdata_pid_map_t *map)
{
    static const char rules[] = DDE7_STD_RULES;
    load_dde7_rules(map, rules, sizeof(rules) - 1u, "DDE7_UDS_F4");
}
#undef DDE7_STD_RULES

void sdata_pid_map_load_e92_autoprobe(sdata_pid_map_t *map)
{
    sdata_pid_map_load_universal_autoprobe(map);
}

void sdata_autoprobe_init(sdata_autoprobe_t *ap)
{
    if (!ap) return;
    memset(ap, 0, sizeof(*ap));
}

void sdata_autoprobe_reset(sdata_autoprobe_t *ap)
{
    sdata_autoprobe_init(ap);
}

int sdata_autoprobe_locked_count(const sdata_autoprobe_t *ap)
{
    int cnt = 0;
    unsigned i;
    if (!ap) return 0;
    for (i = 0u; i < SDATA_CH_COUNT; ++i) {
        if (ap->locked[i]) ++cnt;
    }
    return cnt;
}

void sdata_autoprobe_mark_miss(sdata_autoprobe_t *ap, uint32_t rule_idx)
{
    if (!ap || rule_idx >= SDATA_PID_MAX_RULES) return;
    if (ap->rule_misses[rule_idx] < 255u) ++ap->rule_misses[rule_idx];
    if (ap->rule_misses[rule_idx] >= 2u) {
        ap->rule_dead[rule_idx] = 1u;
    }
}

void sdata_autoprobe_note_locked_fail(sdata_autoprobe_t *ap, const sdata_pid_map_t *map,
                                      uint8_t ch, uint32_t rule_idx)
{
    uint32_t i;
    int has_other = 0;
    if (!ap || ch >= SDATA_CH_COUNT || rule_idx >= SDATA_PID_MAX_RULES) return;
    if (!ap->locked[ch] || ap->locked_rule[ch] != (uint8_t)rule_idx) return;
    if (ap->locked_fails[ch] < 255u) ++ap->locked_fails[ch];
    if (ap->locked_fails[ch] < SDATA_AUTOPROBE_UNLOCK_FAILS) return;

    /* 连续失败达阈值：自动解锁该通道并复活同通道其他候选，实现自愈重探 */
    ap->locked[ch] = 0u;
    ap->locked_rule[ch] = 0u;
    ap->locked_fails[ch] = 0u;
    if (map) {
        for (i = 0u; i < map->count && i < SDATA_PID_MAX_RULES; ++i) {
            if (i != rule_idx && map->rules[i].enabled && map->rules[i].channel == ch) {
                ap->rule_dead[i] = 0u;
                ap->rule_misses[i] = 0u;
                has_other = 1;
            }
        }
    }
    if (has_other) {
        ap->rule_dead[rule_idx] = 1u;
        ap->rule_misses[rule_idx] = 2u;
    } else {
        ap->rule_dead[rule_idx] = 0u;
        ap->rule_misses[rule_idx] = 0u;
    }
}

static int revive_candidates(sdata_autoprobe_t *ap, const sdata_pid_map_t *map,
                             uint32_t now_ms, uint32_t revive_ms, uint8_t vendor)
{
    uint32_t eff_ms;
    unsigned ch;
    int revived = 0;

    if (!ap || !map) return 0;
    eff_ms = (revive_ms > 0u) ? revive_ms : SDATA_AUTOPROBE_REVIVE_MS;

    for (ch = 0u; ch < SDATA_CH_COUNT; ++ch) {
        uint32_t i, total = 0u, alive = 0u;
        if (ap->locked[ch]) {
            ap->ch_all_dead[ch] = 0u;
            ap->ch_dead_since_ms[ch] = 0u;
            continue;
        }
        for (i = 0u; i < map->count && i < SDATA_PID_MAX_RULES; ++i) {
            if (map->rules[i].enabled && map->rules[i].channel == (uint8_t)ch &&
                sdata_pid_rule_vendor_matches(&map->rules[i], vendor)) {
                ++total;
                if (!ap->rule_dead[i]) ++alive;
            }
        }
        if (total > 0u && alive == 0u) {
            if (!ap->ch_all_dead[ch]) {
                ap->ch_all_dead[ch] = 1u;
                ap->ch_dead_since_ms[ch] = now_ms;
            } else if ((uint32_t)(now_ms - ap->ch_dead_since_ms[ch]) >= eff_ms) {
                for (i = 0u; i < map->count && i < SDATA_PID_MAX_RULES; ++i) {
                    if (map->rules[i].enabled && map->rules[i].channel == (uint8_t)ch &&
                        sdata_pid_rule_vendor_matches(&map->rules[i], vendor)) {
                        ap->rule_dead[i] = 0u;
                        ap->rule_misses[i] = 0u;
                    }
                }
                ap->ch_all_dead[ch] = 0u;
                ap->ch_dead_since_ms[ch] = 0u;
                if (ap->revive_count < 99999999u) ++ap->revive_count;
                ++revived;
            }
        } else {
            ap->ch_all_dead[ch] = 0u;
            ap->ch_dead_since_ms[ch] = 0u;
        }
    }
    return revived;
}

int sdata_autoprobe_maybe_revive(sdata_autoprobe_t *ap, const sdata_pid_map_t *map,
                                 uint32_t now_ms, uint32_t revive_ms)
{
    return revive_candidates(ap, map, now_ms, revive_ms, SDATA_DME_VENDOR_ANY);
}

void sdata_autoprobe_prepare_round(sdata_autoprobe_t *ap, const sdata_pid_map_t *map,
                                   uint32_t now_ms, uint8_t vendor)
{
    unsigned ch;
    if (!ap || !map) return;
    /* A Siemens car never tries Bosch-only entries (and vice versa).
     * They cannot count as viable alternatives to a lost measurement. */
    (void)revive_candidates(ap, map, now_ms, SDATA_AUTOPROBE_REVIVE_MS, vendor);
    for (ch = 0; ch < SDATA_CH_COUNT; ++ch) {
        uint32_t i;
        if (ap->locked[ch] || !ap->last_good[ch]) continue;
        i = (uint32_t)ap->last_good[ch] - 1u;
        if (i >= map->count || i >= SDATA_PID_MAX_RULES || !ap->rule_dead[i] ||
            !map->rules[i].enabled || map->rules[i].channel != ch ||
            !sdata_pid_rule_vendor_matches(&map->rules[i], vendor)) continue;
        if ((uint32_t)(now_ms - ap->last_try_ms[ch]) < SDATA_AUTOPROBE_RETRY_MS) continue;
        /* Permit one attempt with the known working request. Another miss
         * returns it to cooldown. Only a decoded reply can restore a value. */
        ap->rule_dead[i] = 0u;
        ap->rule_misses[i] = 1u;
        ap->last_try_ms[ch] = now_ms;
    }
}

int sdata_autoprobe_try_lock(sdata_autoprobe_t *ap, const sdata_pid_map_t *map,
                             uint32_t rule_idx, const uint8_t *rsp, size_t len,
                             sdata_telemetry_t *t, uint32_t now_ms)
{
    const sdata_pid_rule_t *r;
    if (!ap || !map || !t || rule_idx >= map->count || rule_idx >= SDATA_PID_MAX_RULES) return 0;
    r = &map->rules[rule_idx];
    if (!r->enabled || r->channel >= SDATA_CH_COUNT) return 0;
    if (!sdata_pid_decode_and_apply(r, rsp, len, t, now_ms)) {
        return 0;
    }
    ap->locked[r->channel] = 1u;
    ap->locked_rule[r->channel] = (uint8_t)rule_idx;
    ap->last_good[r->channel] = (uint8_t)(rule_idx + 1u);
    ap->last_try_ms[r->channel] = now_ms;
    ap->locked_fails[r->channel] = 0u;
    ap->ch_all_dead[r->channel] = 0u;
    ap->ch_dead_since_ms[r->channel] = 0u;
    ap->rule_misses[rule_idx] = 0u;
    ap->rule_dead[rule_idx] = 0u;
    if (ap->probe_hits_count < 99999999u) ++ap->probe_hits_count;
    return 1;
}

/* append_deg_temp 已随 v6 独立中文行排版移除 */

void sdata_format_native_lines(const sdata_telemetry_t *t,
                               int top_temp_on,
                               int bar_native_sync,
                               int ecu_online_count,
                               int locked_channels,
                               const char *hint,
                               char lines[6][96])
{
    unsigned i;
    (void)top_temp_on;
    (void)bar_native_sync;
    (void)ecu_online_count;
    (void)locked_channels;
    (void)hint;
    if (!t || !lines) return;
    for (i = 0u; i < 6u; ++i) lines[i][0] = '\0';

    /* 行 0: 冷却水温      93 °C */
    sdata_str_append(lines[0], 96u, "\xe5\x86\xb7\xe5\x8d\xb4\xe6\xb0\xb4\xe6\xb8\xa9      ");
    if (t->ch[SDATA_CH_WT].valid) {
        sdata_append_i32(lines[0], 96u, t->ch[SDATA_CH_WT].value);
        sdata_str_append(lines[0], 96u, " \xc2\xb0" "C");
    } else {
        sdata_str_append(lines[0], 96u, "--");
    }

    /* 行 1: 机油温度      85 °C */
    sdata_str_append(lines[1], 96u, "\xe6\x9c\xba\xe6\xb2\xb9\xe6\xb8\xa9\xe5\xba\xa6      ");
    if (t->ch[SDATA_CH_OIL].valid) {
        sdata_append_i32(lines[1], 96u, t->ch[SDATA_CH_OIL].value);
        sdata_str_append(lines[1], 96u, " \xc2\xb0" "C");
    } else {
        sdata_str_append(lines[1], 96u, "--");
    }

    /* 行 2: 引擎转速      733 rpm */
    sdata_str_append(lines[2], 96u, "\xe5\xbc\x95\xe6\x93\x8e\xe8\xbd\xac\xe9\x80\x9f      ");
    if (t->ch[SDATA_CH_RPM].valid) {
        sdata_append_i32(lines[2], 96u, t->ch[SDATA_CH_RPM].value);
        sdata_str_append(lines[2], 96u, " rpm");
    } else {
        sdata_str_append(lines[2], 96u, "--");
    }

    /* 行 3: 实时车速      0 km/h */
    sdata_str_append(lines[3], 96u, "\xe5\xae\x9e\xe6\x97\xb6\xe8\xbd\xa6\xe9\x80\x9f      ");
    if (t->ch[SDATA_CH_SPD].valid) {
        sdata_append_i32(lines[3], 96u, t->ch[SDATA_CH_SPD].value);
        sdata_str_append(lines[3], 96u, " km/h");
    } else {
        sdata_str_append(lines[3], 96u, "--");
    }

    /* 行 4: 电瓶电压      13.3 V */
    sdata_str_append(lines[4], 96u, "\xe7\x94\xb5\xe7\x93\xb6\xe7\x94\xb5\xe5\x8e\x8b      ");
    if (t->ch[SDATA_CH_VOLT].valid) {
        sdata_append_fixed(lines[4], 96u, t->ch[SDATA_CH_VOLT].value, 1u);
        sdata_str_append(lines[4], 96u, " V");
    } else {
        sdata_str_append(lines[4], 96u, "--");
    }

    /* 行 5: 剩余油量      14.8 L  (185 km) */
    sdata_str_append(lines[5], 96u, "\xe5\x89\xa9\xe4\xbd\x99\xe6\xb2\xb9\xe9\x87\x8f      ");
    if (t->ch[SDATA_CH_FUEL].valid) {
        sdata_append_fixed(lines[5], 96u, t->ch[SDATA_CH_FUEL].value, 1u);
        sdata_str_append(lines[5], 96u, " L");
    } else {
        sdata_str_append(lines[5], 96u, "--");
    }
    if (t->tank_range_valid && t->tank_range_km > 0) {
        sdata_str_append(lines[5], 96u, "  (");
        sdata_append_i32(lines[5], 96u, t->tank_range_km);
        sdata_str_append(lines[5], 96u, " km)");
    }
}

int sdata_thermal_state(const sdata_telemetry_t *t)
{
    int wt_ok, oil_ok;
    int32_t wt, oil;

    if (!t) return SDATA_THERM_NONE;
    wt_ok  = t->ch[SDATA_CH_WT].valid ? 1 : 0;
    oil_ok = t->ch[SDATA_CH_OIL].valid ? 1 : 0;
    if (!wt_ok && !oil_ok) return SDATA_THERM_NONE;

    wt  = t->ch[SDATA_CH_WT].value;
    oil = t->ch[SDATA_CH_OIL].value;

    if ((wt_ok && wt >= 112) || (oil_ok && oil >= 125)) {
        return SDATA_THERM_HOT;
    }
    if (oil_ok) {
        if (oil < 50 || (wt_ok && wt < 50)) return SDATA_THERM_COLD;
        if (oil < 75 || (wt_ok && wt < 75)) return SDATA_THERM_WARM;
        return SDATA_THERM_READY;
    }
    if (wt < 50) return SDATA_THERM_COLD;
    if (wt < 75) return SDATA_THERM_WARM;
    return SDATA_THERM_READY;
}

const char *sdata_thermal_label(int state, int lang)
{
    if (lang == SDATA_LANG_EN) {
        switch (state) {
        case SDATA_THERM_COLD:  return "Cold";
        case SDATA_THERM_WARM:  return "Warmup";
        case SDATA_THERM_READY: return "Ready";
        case SDATA_THERM_HOT:   return "Hot!";
        default:                return "";
        }
    }
    if (lang == SDATA_LANG_RU) {
        switch (state) {
        case SDATA_THERM_COLD:  return "Холодный";
        case SDATA_THERM_WARM:  return "Прогрев";
        case SDATA_THERM_READY: return "Готов";
        case SDATA_THERM_HOT:   return "Перегрев!";
        default:                return "";
        }
    }
    if (lang == SDATA_LANG_ZH_TW) {
        switch (state) {
        case SDATA_THERM_COLD:  return "\xe5\x86\xb7\xe8\xbb\x8a";         /* 冷車 */
        case SDATA_THERM_WARM:  return "\xe6\x9a\x96\xe6\xa9\x9f";         /* 暖機 */
        case SDATA_THERM_READY: return "\xe5\xb0\xb1\xe7\xb7\x92";         /* 就緒 */
        case SDATA_THERM_HOT:   return "\xe9\xab\x98\xe6\xba\xab!";        /* 高溫! */
        default:                return "";
        }
    }
    switch (state) {
    case SDATA_THERM_COLD:  return "\xe5\x86\xb7\xe8\xbd\xa6";         /* 冷车 */
    case SDATA_THERM_WARM:  return "\xe6\x9a\x96\xe6\x9c\xba";         /* 暖机 */
    case SDATA_THERM_READY: return "\xe5\xb0\xb1\xe7\xbb\xaa";         /* 就绪 */
    case SDATA_THERM_HOT:   return "\xe9\xab\x98\xe6\xb8\xa9!";        /* 高温! */
    default:                return "";
    }
}

void sdata_format_split_title_lang(const sdata_telemetry_t *t,
                                   int lang,
                                   char *out, size_t cap)
{
    int therm;
    const char *base;
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (lang == SDATA_LANG_EN || lang == SDATA_LANG_RU) {
        base = "Sport Data";
    } else if (lang == SDATA_LANG_ZH_TW) {
        base = "\xe9\x81\x8b\xe5\x8b\x95\xe6\x95\xb8\xe6\x93\x9a"; /* 運動數據 */
    } else {
        base = "\xe8\xbf\x90\xe5\x8a\xa8\xe6\x95\xb0\xe6\x8d\xae"; /* 运动数据 */
    }
    sdata_str_append(out, cap, base);
    therm = sdata_thermal_state(t);
    if (therm != SDATA_THERM_NONE) {
        sdata_str_append(out, cap, " \xc2\xb7 "); /* · */
        sdata_str_append(out, cap, sdata_thermal_label(therm, lang));
    }
}

void sdata_format_main_lines_lang(const sdata_telemetry_t *t,
                                  int bar_mode,
                                  int split_enabled,
                                  int lang,
                                  int native_status,
                                  char lines[8][96])
{
    unsigned i;
    int is_en = (lang == SDATA_LANG_EN) ? 1 : 0;
    int is_tw = (lang == SDATA_LANG_ZH_TW) ? 1 : 0;
    int is_ru = (lang == SDATA_LANG_RU);
    int no_prof = (native_status == SDATA_NATIVE_NO_PROFILE) ? 1 : 0;
    int therm;
    if (!t || !lines) return;
    for (i = 0u; i < 8u; ++i) lines[i][0] = '\0';
    therm = sdata_thermal_state(t);

    /* CIC uses a proportional font. On the 8.8-inch split layout, padding
     * Russian rows to a fixed character column clips the trailing values. */
    /* 行 0: WT (+ 热车状态徽标) */
    sdata_str_append(lines[0], 96u, is_en ? "Coolant Temp  "
                                  : is_ru ? "Темп. ОЖ  "
                                  : is_tw ? "\xe5\x86\xb7\xe5\x8d\xbb\xe6\xb0\xb4\xe6\xba\xab      "
                                          : "\xe5\x86\xb7\xe5\x8d\xb4\xe6\xb0\xb4\xe6\xb8\xa9      ");
    if (t->ch[SDATA_CH_WT].valid) {
        sdata_append_i32(lines[0], 96u, t->ch[SDATA_CH_WT].value);
        sdata_str_append(lines[0], 96u, " \xc2\xb0" "C");
        if (therm != SDATA_THERM_NONE) {
            sdata_str_append(lines[0], 96u, is_ru ? " " : "  [");
            sdata_str_append(lines[0], 96u, sdata_thermal_label(therm, lang));
            if (!is_ru) sdata_str_append(lines[0], 96u, "]");
        }
    } else {
        sdata_str_append(lines[0], 96u, "--");
    }

    /* 行 1: OIL */
    sdata_str_append(lines[1], 96u, is_en ? "Oil Temp      "
                                  : is_ru ? "Темп. масла      "
                                  : is_tw ? "\xe6\xa9\x9f\xe6\xb2\xb9\xe6\xba\xab\xe5\xba\xa6      "
                                          : "\xe6\x9c\xba\xe6\xb2\xb9\xe6\xb8\xa9\xe5\xba\xa6      ");
    if (t->ch[SDATA_CH_OIL].valid) {
        sdata_append_i32(lines[1], 96u, t->ch[SDATA_CH_OIL].value);
        sdata_str_append(lines[1], 96u, " \xc2\xb0" "C");
    } else {
        sdata_str_append(lines[1], 96u, "--");
    }

    /* 行 2: RPM */
    sdata_str_append(lines[2], 96u, is_en ? "Engine RPM    "
                                  : is_ru ? "Обороты          "
                                  : is_tw ? "\xe5\xbc\x95\xe6\x93\x8e\xe8\xbd\x89\xe9\x80\x9f      "
                                          : "\xe5\xbc\x95\xe6\x93\x8e\xe8\xbd\xac\xe9\x80\x9f      ");
    if (t->ch[SDATA_CH_RPM].valid) {
        sdata_append_i32(lines[2], 96u, t->ch[SDATA_CH_RPM].value);
        sdata_str_append(lines[2], 96u, is_ru ? " об/мин" : " rpm");
    } else {
        sdata_str_append(lines[2], 96u, "--");
    }

    /* 行 3: VOLT (+ 实时车速，若车速无效则保持原样) */
    sdata_str_append(lines[3], 96u, is_en ? "Battery Volt  "
                                  : is_ru ? "Напряжение       "
                                  : is_tw ? "\xe9\x9b\xbb\xe7\x93\xb6\xe9\x9b\xbb\xe5\xa3\x93      "
                                          : "\xe7\x94\xb5\xe7\x93\xb6\xe7\x94\xb5\xe5\x8e\x8b      ");
    if (t->ch[SDATA_CH_VOLT].valid) {
        sdata_append_fixed(lines[3], 96u, t->ch[SDATA_CH_VOLT].value, 1u);
        sdata_str_append(lines[3], 96u, is_ru ? " В" : " V");
    } else {
        sdata_str_append(lines[3], 96u, "--");
    }
    if (t->ch[SDATA_CH_SPD].valid) {
        sdata_str_append(lines[3], 96u, "  |  ");
        sdata_append_i32(lines[3], 96u, t->ch[SDATA_CH_SPD].value);
        sdata_str_append(lines[3], 96u, is_ru ? " км/ч" : " km/h");
    }

    /* 行 4: FUEL */
    sdata_str_append(lines[4], 96u, is_en ? "Fuel Level    "
                                  : is_ru ? "Топливо   "
                                  : is_tw ? "\xe5\x89\xa9\xe9\xa4\x98\xe6\xb2\xb9\xe9\x87\x8f      "
                                          : "\xe5\x89\xa9\xe4\xbd\x99\xe6\xb2\xb9\xe9\x87\x8f      ");
    if (t->ch[SDATA_CH_FUEL].valid) {
        sdata_append_fixed(lines[4], 96u, t->ch[SDATA_CH_FUEL].value, 1u);
        sdata_str_append(lines[4], 96u, is_ru ? " л" : " L");
    } else {
        sdata_str_append(lines[4], 96u, "--");
    }
    if (t->tank_range_valid && t->tank_range_km > 0) {
        sdata_str_append(lines[4], 96u, is_ru ? " (" : "  (");
        sdata_append_i32(lines[4], 96u, t->tank_range_km);
        sdata_str_append(lines[4], 96u, is_ru ? " км)" : " km)");
    }

    /* 行 5: 顶栏显示 */
    if (is_ru) {
        const char *mode = bar_mode == SDATA_BAR_FUEL ? "Топливо" : sdata_bar_mode_label(bar_mode, lang);
        sdata_str_append(lines[5], 96u, "Верх. строка  ");
        sdata_str_append(lines[5], 96u, no_prof ? "Нет проф." : mode);
        sdata_str_append(lines[5], 96u, " >");
    } else if (is_en) {
        sdata_str_append(lines[5], 96u, "Top Bar       ");
        if (no_prof) {
            sdata_str_append(lines[5], 96u, "Needs Profile >");
        } else {
            sdata_str_append(lines[5], 96u, sdata_bar_mode_label(bar_mode, SDATA_LANG_EN));
            sdata_str_append(lines[5], 96u, " >");
        }
    } else if (is_tw) {
        sdata_str_append(lines[5], 96u, "\xe9\xa0\x82\xe6\xac\x84\xe9\xa1\xaf\xe7\xa4\xba      ");
        if (no_prof) {
            sdata_str_append(lines[5], 96u, "\xe9\x9c\x80\xe5\x8c\xb9\xe9\x85\x8dProfile >");
        } else {
            sdata_str_append(lines[5], 96u, sdata_bar_mode_label(bar_mode, SDATA_LANG_ZH_TW));
            sdata_str_append(lines[5], 96u, " >");
        }
    } else {
        sdata_str_append(lines[5], 96u, "\xe9\xa1\xb6\xe6\xa0\x8f\xe6\x98\xbe\xe7\xa4\xba      ");
        if (no_prof) {
            sdata_str_append(lines[5], 96u, "\xe9\x9c\x80\xe5\x8c\xb9\xe9\x85\x8dProfile >");
        } else {
            sdata_str_append(lines[5], 96u, sdata_bar_mode_label(bar_mode, SDATA_LANG_ZH));
            sdata_str_append(lines[5], 96u, " >");
        }
    }

    /* 行 6: 右侧分屏 */
    if (is_ru) {
        sdata_str_append(lines[6], 96u, "Раздел. экран  ");
        sdata_str_append(lines[6], 96u, no_prof ? "Нет проф." : split_enabled ? "Вкл." : "Выкл.");
    } else if (is_en) {
        sdata_str_append(lines[6], 96u, "Splitscreen   ");
        if (no_prof) {
            sdata_str_append(lines[6], 96u, "Needs Profile");
        } else if (split_enabled) {
            sdata_str_append(lines[6], 96u, "ON");
        } else {
            sdata_str_append(lines[6], 96u, "OFF");
        }
    } else if (is_tw) {
        sdata_str_append(lines[6], 96u, "\xe5\x8f\xb3\xe5\x81\xb4\xe5\x88\x86\xe5\xb1\x8f      ");
        if (no_prof) {
            sdata_str_append(lines[6], 96u, "\xe9\x9c\x80\xe5\x8c\xb9\xe9\x85\x8dProfile");
        } else if (split_enabled) {
            sdata_str_append(lines[6], 96u, "\xe5\xb7\xb2\xe9\x96\x8b\xe5\x95\x9f");
        } else {
            sdata_str_append(lines[6], 96u, "\xe5\xb7\xb2\xe9\x97\x9c\xe9\x96\x89");
        }
    } else {
        sdata_str_append(lines[6], 96u, "\xe5\x8f\xb3\xe4\xbe\xa7\xe5\x88\x86\xe5\xb1\x8f      ");
        if (no_prof) {
            sdata_str_append(lines[6], 96u, "\xe9\x9c\x80\xe5\x8c\xb9\xe9\x85\x8dProfile");
        } else if (split_enabled) {
            sdata_str_append(lines[6], 96u, "\xe5\xb7\xb2\xe5\xbc\x80\xe5\x90\xaf");
        } else {
            sdata_str_append(lines[6], 96u, "\xe5\xb7\xb2\xe5\x85\xb3\xe9\x97\xad");
        }
    }

    /* 行 7: 语言切换 */
    if (is_ru) {
        sdata_str_copy(lines[7], 96u, "Язык             Русский >");
    } else if (is_en) {
        sdata_str_copy(lines[7], 96u, "Language      English >");
    } else if (is_tw) {
        sdata_str_copy(lines[7], 96u, "\xe4\xbb\x8b\xe9\x9d\xa2\xe8\xaa\x9e\xe8\xa8\x80      \xe7\xb9\x81\xe9\xab\x94\xe4\xb8\xad\xe6\x96\x87 >");
    } else {
        sdata_str_copy(lines[7], 96u, "\xe7\x95\x8c\xe9\x9d\xa2\xe8\xaf\xad\xe8\xa8\x80      \xe7\xae\x80\xe4\xbd\x93\xe4\xb8\xad\xe6\x96\x87 >");
    }
}

void sdata_format_v7_main_lines(const sdata_telemetry_t *t,
                                int bar_mode,
                                int split_enabled,
                                char lines[7][96])
{
    char tmp[8][96];
    unsigned i;
    if (!t || !lines) return;
    sdata_format_main_lines_lang(t, bar_mode, split_enabled, SDATA_LANG_ZH, SDATA_NATIVE_IDLE, tmp);
    for (i = 0u; i < 7u; ++i) {
        sdata_str_copy(lines[i], 96u, tmp[i]);
    }
}

void sdata_format_top_menu_lang(int bar_mode,
                                int lang,
                                char opts[6][64],
                                char hint[96])
{
    int i;
    int is_en = (lang == SDATA_LANG_EN) ? 1 : 0;
    int is_tw = (lang == SDATA_LANG_ZH_TW) ? 1 : 0;
    if (!opts || !hint) return;
    for (i = 0; i < 6; ++i) {
        opts[i][0] = '\0';
        if (i == bar_mode) {
            sdata_str_append(opts[i], 64u, "\xe2\x9c\x93 ");
        } else {
            sdata_str_append(opts[i], 64u, "   ");
        }
        sdata_str_append(opts[i], 64u, sdata_bar_mode_label(i, lang));
    }
    hint[0] = '\0';
    if (lang == SDATA_LANG_RU) {
        sdata_str_copy(hint, 96u, "Выберите параметр рядом с часами и нажмите BACK");
    } else if (is_en) {
        sdata_str_copy(hint, 96u, "Show 1 item next to clock; press Back after selecting");
    } else if (is_tw) {
        sdata_str_copy(hint, 96u,
            "\xe9\xa0\x82\xe9\x83\xa8\xe6\x99\x82\xe9\x96\x93\xe6\x97\x81\xe6\x9c\x80\xe5\xa4\x9a\xe9\xa1\xaf\xe7\xa4\xba 1 \xe9\xa0\x85\xef\xbc\x8c\xe9\x81\xb8\xe5\xbe\x8c\xe6\x8c\x89\xe8\xbf\x94\xe5\x9b\x9e\xe9\x8d\xb5\xe7\x94\x9f\xe6\x95\x88");
    } else {
        sdata_str_copy(hint, 96u,
            "\xe9\xa1\xb6\xe9\x83\xa8\xe6\x97\xb6\xe9\x97\xb4\xe6\x97\x81\xe6\x9c\x80\xe5\xa4\x9a\xe6\x98\xbe\xe7\xa4\xba 1 \xe9\xa1\xb9\xef\xbc\x8c\xe9\x80\x89\xe5\x90\x8e\xe6\x8c\x89\xe8\xbf\x94\xe5\x9b\x9e\xe9\x94\xae\xe7\x94\x9f\xe6\x95\x88");
    }
}

void sdata_format_v7_top_menu(int bar_mode,
                              char opts[6][64],
                              char hint[96])
{
    sdata_format_top_menu_lang(bar_mode, SDATA_LANG_ZH, opts, hint);
}

void sdata_format_split_rows_lang(const sdata_telemetry_t *t,
                                  int lang,
                                  char col1[5][32],
                                  char col2[5][16])
{
    unsigned i;
    int is_en = (lang == SDATA_LANG_EN) ? 1 : 0;
    int is_tw = (lang == SDATA_LANG_ZH_TW) ? 1 : 0;
    int is_ru = (lang == SDATA_LANG_RU);
    if (!t || !col1 || !col2) return;
    for (i = 0u; i < 5u; ++i) {
        col1[i][0] = '\0';
        col2[i][0] = '\0';
    }

    if (t->ch[SDATA_CH_WT].valid) sdata_append_i32(col1[0], 32u, t->ch[SDATA_CH_WT].value);
    else sdata_str_copy(col1[0], 32u, "--");
    sdata_str_copy(col2[0], 16u, is_en ? "\xc2\xb0" "C WT"
                               : is_ru ? "°C ОЖ"
                               : is_tw ? "\xc2\xb0" "C \xe6\xb0\xb4\xe6\xba\xab"
                                       : "\xc2\xb0" "C \xe6\xb0\xb4\xe6\xb8\xa9");

    if (t->ch[SDATA_CH_OIL].valid) sdata_append_i32(col1[1], 32u, t->ch[SDATA_CH_OIL].value);
    else sdata_str_copy(col1[1], 32u, "--");
    sdata_str_copy(col2[1], 16u, is_en ? "\xc2\xb0" "C OIL"
                               : is_ru ? "°C масло"
                               : is_tw ? "\xc2\xb0" "C \xe6\xa9\x9f\xe6\xb2\xb9"
                                       : "\xc2\xb0" "C \xe6\x9c\xba\xe6\xb2\xb9");

    if (t->ch[SDATA_CH_RPM].valid) sdata_append_i32(col1[2], 32u, t->ch[SDATA_CH_RPM].value);
    else sdata_str_copy(col1[2], 32u, "--");
    sdata_str_copy(col2[2], 16u, is_en ? "rpm"
                               : is_ru ? "об/мин"
                               : is_tw ? "rpm \xe8\xbd\x89\xe9\x80\x9f"
                                       : "rpm \xe8\xbd\xac\xe9\x80\x9f");

    if (t->ch[SDATA_CH_VOLT].valid) sdata_append_fixed(col1[3], 32u, t->ch[SDATA_CH_VOLT].value, 1u);
    else sdata_str_copy(col1[3], 32u, "--");
    sdata_str_copy(col2[3], 16u, is_en ? "V BAT"
                               : is_ru ? "В АКБ"
                               : is_tw ? "V \xe9\x9b\xbb\xe5\xa3\x93"
                                       : "V \xe7\x94\xb5\xe5\x8e\x8b");

    if (t->ch[SDATA_CH_FUEL].valid) sdata_append_fixed(col1[4], 32u, t->ch[SDATA_CH_FUEL].value, 1u);
    else sdata_str_copy(col1[4], 32u, "--");
    sdata_str_copy(col2[4], 16u, is_en ? "L FUEL"
                               : is_ru ? "л топл."
                               : is_tw ? "L \xe6\xb2\xb9\xe9\x87\x8f"
                                       : "L \xe6\xb2\xb9\xe9\x87\x8f");
}

void sdata_format_v7_split_rows(const sdata_telemetry_t *t,
                                char col1[5][32],
                                char col2[5][16])
{
    sdata_format_split_rows_lang(t, SDATA_LANG_ZH, col1, col2);
}

static int parse_channel_name(const char *name, uint8_t *out_ch)
{
    if (sdata_str_eq(name, "WT"))   { *out_ch = SDATA_CH_WT; return 0; }
    if (sdata_str_eq(name, "OIL"))  { *out_ch = SDATA_CH_OIL; return 0; }
    if (sdata_str_eq(name, "RPM"))  { *out_ch = SDATA_CH_RPM; return 0; }
    if (sdata_str_eq(name, "THR"))  { *out_ch = SDATA_CH_THR; return 0; }
    if (sdata_str_eq(name, "GEAR")) { *out_ch = SDATA_CH_GEAR; return 0; }
    if (sdata_str_eq(name, "SPD"))  { *out_ch = SDATA_CH_SPD; return 0; }
    if (sdata_str_eq(name, "VOLT")) { *out_ch = SDATA_CH_VOLT; return 0; }
    if (sdata_str_eq(name, "FUEL")) { *out_ch = SDATA_CH_FUEL; return 0; }
    return -1;
}

static int parse_enc_name(const char *name, sdata_enc_t *out_enc)
{
    if (sdata_str_eq(name, "u8"))          { *out_enc = SDATA_ENC_U8; return 0; }
    if (sdata_str_eq(name, "u16be"))       { *out_enc = SDATA_ENC_U16_BE; return 0; }
    if (sdata_str_eq(name, "u16le"))       { *out_enc = SDATA_ENC_U16_LE; return 0; }
    if (sdata_str_eq(name, "s16be"))       { *out_enc = SDATA_ENC_S16_BE; return 0; }
    if (sdata_str_eq(name, "gear_ascii"))  { *out_enc = SDATA_ENC_GEAR_ASCII; return 0; }
    if (sdata_str_eq(name, "gear_bmw"))    { *out_enc = SDATA_ENC_GEAR_BMW_CODE; return 0; }
    return -1;
}

static void trim_ws(char *s)
{
    size_t len, start = 0u;
    if (!s) return;
    while (s[start] == ' ' || s[start] == '\t' || s[start] == '\r') ++start;
    if (start > 0u) {
        size_t i = 0u;
        while (s[start + i] != '\0') {
            s[i] = s[start + i];
            ++i;
        }
        s[i] = '\0';
    }
    len = sdata_str_len(s);
    while (len > 0u && (s[len - 1u] == ' ' || s[len - 1u] == '\t' || s[len - 1u] == '\r')) {
        s[--len] = '\0';
    }
}

static char *find_char(char *s, char c)
{
    while (s && *s != '\0') {
        if (*s == c) return s;
        ++s;
    }
    return (char *)0;
}

/* 静态工作缓冲（避免在 QNX SH-4 线程栈上分配 3.7KB+4KB 局部数组导致栈溢出） */
static sdata_pid_map_t s_pid_parse_tmp;
static char            s_pid_file_buf[8192];

static int parse_len_opt_token(const char *tok, sdata_pid_rule_t *rule)
{
    uint32_t v = 0u;
    if (!tok || !rule) return -1;
    if (sdata_str_eq(tok, "verified")) {
        rule->unverified_candidate = 0;
        return 0;
    }
    if (tok[0] == 'l' && tok[1] == 'e' && tok[2] == 'n' && tok[3] == '=') {
        const char *val = tok + 4;
        const char *dots = val;
        while (*dots != '\0' && !(dots[0] == '.' && dots[1] == '.')) ++dots;
        if (dots[0] == '.' && dots[1] == '.') {
            char lo_buf[16];
            size_t lo_n = (size_t)(dots - val);
            uint32_t lo = 0u, hi = 0u;
            if (lo_n == 0u || lo_n >= sizeof(lo_buf)) return -1;
            memcpy(lo_buf, val, lo_n);
            lo_buf[lo_n] = '\0';
            if (sdata_parse_u32(lo_buf, &lo) != 0 || sdata_parse_u32(dots + 2, &hi) != 0) return -1;
            if (lo > SDATA_DIAG_MAX_RSP || hi > SDATA_DIAG_MAX_RSP || (hi > 0u && lo > hi)) return -1;
            rule->min_rsp_len = (uint16_t)lo;
            rule->max_rsp_len = (uint16_t)hi;
            return 0;
        }
        if (sdata_parse_u32(val, &v) != 0 || v == 0u || v > SDATA_DIAG_MAX_RSP) return -1;
        rule->min_rsp_len = (uint16_t)v;
        rule->max_rsp_len = (uint16_t)v;
        return 0;
    }
    if (tok[0] == 'm' && tok[1] == 'i' && tok[2] == 'n' &&
        tok[3] == 'l' && tok[4] == 'e' && tok[5] == 'n' && tok[6] == '=') {
        if (sdata_parse_u32(tok + 7, &v) != 0 || v > SDATA_DIAG_MAX_RSP) return -1;
        rule->min_rsp_len = (uint16_t)v;
        return 0;
    }
    if (tok[0] == 'm' && tok[1] == 'a' && tok[2] == 'x' &&
        tok[3] == 'l' && tok[4] == 'e' && tok[5] == 'n' && tok[6] == '=') {
        if (sdata_parse_u32(tok + 7, &v) != 0 || v > SDATA_DIAG_MAX_RSP) return -1;
        rule->max_rsp_len = (uint16_t)v;
        return 0;
    }
    if (tok[0] == 'v' && tok[1] == 'e' && tok[2] == 'n' &&
        tok[3] == 'd' && tok[4] == 'o' && tok[5] == 'r' && tok[6] == '=') {
        const char *vn = tok + 7;
        if (sdata_str_eq(vn, "bosch") || sdata_str_eq(vn, "BOSCH")) {
            rule->dme_vendor = SDATA_DME_VENDOR_BOSCH;
            return 0;
        }
        if (sdata_str_eq(vn, "siemens") || sdata_str_eq(vn, "SIEMENS") ||
            sdata_str_eq(vn, "continental") || sdata_str_eq(vn, "CONTINENTAL")) {
            rule->dme_vendor = SDATA_DME_VENDOR_SIEMENS;
            return 0;
        }
        if (sdata_str_eq(vn, "any") || sdata_str_eq(vn, "ANY")) {
            rule->dme_vendor = SDATA_DME_VENDOR_ANY;
            return 0;
        }
        return -1;
    }
    return -1;
}

/*
 * pid_map.ini 格式（每行一条规则，严格只读校验）：
 *   CH=ECU,REQHEX,OFFSET,ENC,SCALE_NUM,SCALE_DEN,OFFSET_VAL,MIN,MAX[,verified][,len=N|minlen=N|maxlen=N]
 * 示例:
 *   WT=12,224000,19,u8,3,4,-48,-40,150,verified,minlen=40
 *   WT=12,22F405,3,u8,1,1,-40,-40,150,len=4
 */
int sdata_pid_map_parse_text(sdata_pid_map_t *map, const char *text, size_t len)
{
    size_t pos = 0u;
    if (!map || !text) return -1;
    memset(&s_pid_parse_tmp, 0, sizeof(s_pid_parse_tmp));
    s_pid_parse_tmp.loaded_from_file = 1;
    sdata_str_copy(s_pid_parse_tmp.source_note, sizeof(s_pid_parse_tmp.source_note), "PID_MAP_INI");

    while (pos < len) {
        char line[160];
        size_t li = 0u;
        char *eq;
        char *toks[13];
        unsigned nt = 0u, ti;
        char *p;
        sdata_pid_rule_t rule;
        size_t req_len = 0u;
        int32_t v;
        int opt_bad = 0;

        while (pos < len && text[pos] != '\n') {
            if (li + 1u < sizeof(line)) line[li++] = text[pos];
            ++pos;
        }
        if (pos < len && text[pos] == '\n') ++pos;
        line[li] = '\0';
        trim_ws(line);
        if (line[0] == '\0' || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;

        eq = find_char(line, '=');
        if (!eq) continue;
        *eq = '\0';
        trim_ws(line);
        memset(&rule, 0, sizeof(rule));
        if (parse_channel_name(line, &rule.channel) != 0) continue;

        p = eq + 1;
        while (nt < 13u) {
            char *comma = find_char(p, ',');
            if (comma) *comma = '\0';
            trim_ws(p);
            toks[nt++] = p;
            if (!comma) break;
            p = comma + 1;
        }
        if (nt < 9u) continue;
        if (sdata_parse_hex_u8(toks[0], &rule.ecu) != 0) continue;
        /* 禁止广播地址 0xDF / 0xFF，防全车并发回包风暴 */
        if (!sdata_ecu_addr_allowed(rule.ecu)) continue;
        if (sdata_parse_hex_bytes(toks[1], rule.req, sizeof(rule.req), &req_len) != 0) continue;
        /* 关键安全校验：配置文件中的请求同样必须通过严格只读白名单！ */
        if (!sdata_diag_allowed(rule.req, req_len)) continue;
        rule.req_len = (uint8_t)req_len;

        if (sdata_parse_i32(toks[2], &v) != 0 || v < 0 || v > 250) continue;
        rule.offset = (uint8_t)v;
        if (parse_enc_name(toks[3], &rule.enc) != 0) continue;
        if (sdata_parse_i32(toks[4], &rule.scale_num) != 0) continue;
        /* 限制 |scale_num| <= 32767 防 int32 乘法溢出 UB */
        if (rule.scale_num < -32767 || rule.scale_num > 32767) continue;
        if (sdata_parse_i32(toks[5], &rule.scale_den) != 0 || rule.scale_den == 0) continue;
        if (sdata_parse_i32(toks[6], &rule.offset_val) != 0) continue;
        if (sdata_parse_i32(toks[7], &rule.min_valid) != 0) continue;
        if (sdata_parse_i32(toks[8], &rule.max_valid) != 0) continue;
        if (rule.channel != SDATA_CH_GEAR && rule.min_valid > rule.max_valid) continue;

        rule.unverified_candidate = 1;
        for (ti = 9u; ti < nt; ++ti) {
            if (toks[ti][0] == '\0') continue;
            if (parse_len_opt_token(toks[ti], &rule) != 0) {
                opt_bad = 1;
                break;
            }
        }
        if (opt_bad) continue;
        if (rule.max_rsp_len > 0u && rule.min_rsp_len > rule.max_rsp_len) continue;
        rule.enabled = 1;

        if (s_pid_parse_tmp.count < SDATA_PID_MAX_RULES) {
            memcpy(&s_pid_parse_tmp.rules[s_pid_parse_tmp.count], &rule, sizeof(rule));
            ++s_pid_parse_tmp.count;
        }
    }

    if (s_pid_parse_tmp.count == 0u) return -1;
    memcpy(map, &s_pid_parse_tmp, sizeof(*map));
    return 0;
}

int sdata_pid_map_load_file(sdata_pid_map_t *map, const char *path)
{
    size_t n = 0u;
    if (!map || !path) return -1;
    if (sdata_file_read_all(path, s_pid_file_buf, sizeof(s_pid_file_buf), &n) != 0) return -1;
    /* 若文件触及缓冲上限，截断至最后一个换行符，防止半行被错误解析 */
    if (n >= sizeof(s_pid_file_buf) - 1u) {
        while (n > 0u && s_pid_file_buf[n - 1u] != '\n') --n;
        s_pid_file_buf[n] = '\0';
    }
    return sdata_pid_map_parse_text(map, s_pid_file_buf, n);
}

static void append_ch_snap(char *out, size_t cap, const char *label,
                           const sdata_channel_val_t *c, unsigned fixed_dec)
{
    sdata_str_append(out, cap, label);
    sdata_str_append(out, cap, "=");
    if (!c->valid) {
        sdata_str_append(out, cap, "--");
    } else if (c->text[0] != '\0') {
        sdata_str_append(out, cap, c->text);
    } else if (fixed_dec > 0u) {
        sdata_append_fixed(out, cap, c->value, fixed_dec);
    } else {
        sdata_append_i32(out, cap, c->value);
    }
    sdata_str_append(out, cap, " src=");
    sdata_str_append(out, cap, c->source == SDATA_SRC_MOIP ? "MOIP" :
                               (c->source == SDATA_SRC_RHMI ? "RHMI" : "NONE"));
    sdata_str_append(out, cap, " upd=");
    sdata_append_u32(out, cap, c->updates);
    sdata_str_append(out, cap, "\n");
}

size_t sdata_telemetry_format_snapshot(const sdata_telemetry_t *t,
                                       const sdata_pid_map_t *map,
                                       int top_temp_on,
                                       uint32_t now_ms,
                                       char *out, size_t cap)
{
    if (!t || !out || cap == 0u) return 0u;
    out[0] = '\0';
    sdata_str_append(out, cap, "=== E92 CIC Sport Data Snapshot (READ-ONLY) ===\n");
    sdata_str_append(out, cap, "ms="); sdata_append_u32(out, cap, now_ms);
    sdata_str_append(out, cap, " top_temp="); sdata_str_append(out, cap, top_temp_on ? "ON" : "OFF");
    sdata_str_append(out, cap, " clock="); sdata_str_append(out, cap, t->last_clock);
    sdata_str_append(out, cap, "\nmoip_state="); sdata_append_i32(out, cap, t->moip_state);
    sdata_str_append(out, cap, " conn="); sdata_append_i32(out, cap, t->moip_connected);
    sdata_str_append(out, cap, " tester=0x"); sdata_append_hex_u8(out, cap, t->moip_tester);
    sdata_str_append(out, cap, " ok="); sdata_append_u32(out, cap, t->poll_ok);
    sdata_str_append(out, cap, " err="); sdata_append_u32(out, cap, t->poll_err);
    sdata_str_append(out, cap, " to="); sdata_append_u32(out, cap, t->poll_timeouts);
    sdata_str_append(out, cap, " nrc=0x"); sdata_append_hex_u8(out, cap, t->moip_last_nrc);
    sdata_str_append(out, cap, " most_err=0x"); sdata_append_hex_u8(out, cap, t->moip_last_err);
    sdata_str_append(out, cap, "\n");
    if (map) {
        sdata_str_append(out, cap, "pid_map=");
        sdata_str_append(out, cap, map->source_note);
        sdata_str_append(out, cap, " rules=");
        sdata_append_u32(out, cap, map->count);
        sdata_str_append(out, cap, "\n");
    }

    append_ch_snap(out, cap, "WT",   &t->ch[SDATA_CH_WT],   0u);
    append_ch_snap(out, cap, "OIL",  &t->ch[SDATA_CH_OIL],  0u);
    append_ch_snap(out, cap, "RPM",  &t->ch[SDATA_CH_RPM],  0u);
    append_ch_snap(out, cap, "THR",  &t->ch[SDATA_CH_THR],  0u);
    append_ch_snap(out, cap, "GEAR", &t->ch[SDATA_CH_GEAR], 0u);
    append_ch_snap(out, cap, "SPD",  &t->ch[SDATA_CH_SPD],  0u);
    append_ch_snap(out, cap, "VOLT", &t->ch[SDATA_CH_VOLT], 1u);
    append_ch_snap(out, cap, "FUEL", &t->ch[SDATA_CH_FUEL], 1u);

    sdata_str_append(out, cap, "rhmi spd="); sdata_append_u32(out, cap, t->rhmi_speed_events);
    sdata_str_append(out, cap, " fuel="); sdata_append_u32(out, cap, t->rhmi_fuel_events);
    sdata_str_append(out, cap, " clk="); sdata_append_u32(out, cap, t->rhmi_clock_events);
    sdata_str_append(out, cap, "\n");

    sdata_str_append(out, cap, "thermal=");
    sdata_append_i32(out, cap, sdata_thermal_state(t));
    sdata_str_append(out, cap, "\n");

    if (t->last_raw_len > 0u) {
        sdata_str_append(out, cap, "last_raw ecu=0x");
        sdata_append_hex_u8(out, cap, t->last_raw_ecu);
        sdata_str_append(out, cap, " data=");
        sdata_append_hex_bytes(out, cap, t->last_raw_rsp, t->last_raw_len, ' ');
        sdata_str_append(out, cap, "\n");
    }
    return sdata_str_len(out);
}
