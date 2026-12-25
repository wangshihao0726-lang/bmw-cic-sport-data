/*
 * B0909-500-0920E 顶部时钟栏文本合成器（v7 支持 6 选 1 单选模式）。
 */
#include "sdata/statusbar_b0909.h"
#include "sdata/math_u32.h"
#include <string.h>

void sdata_bar_init(sdata_b0909_bar_t *bar)
{
    if (!bar) return;
    memset(bar, 0, sizeof(*bar));
    bar->mode = SDATA_BAR_WT;
    bar->enabled = 1;
    bar->live_write_arm = 0; /* 默认锁定只读 DRY-RUN */
    sdata_str_copy(bar->preview, sizeof(bar->preview), "--:--");
}

int sdata_bar_verify_fingerprint(const char *build_str, const char *sha256_hex)
{
    if (!build_str || !sha256_hex) return 0;
    return sdata_str_eq(build_str, SDATA_B0909_BUILD_STR) &&
           sdata_str_eq(sha256_hex, SDATA_B0909_SHA256);
}

const char *sdata_bar_mode_label(int mode, int lang)
{
    if (lang == SDATA_LANG_EN) {
        switch (mode) {
        case SDATA_BAR_OFF:  return "Off";
        case SDATA_BAR_WT:   return "Coolant";
        case SDATA_BAR_OIL:  return "Oil Temp";
        case SDATA_BAR_RPM:  return "RPM";
        case SDATA_BAR_VOLT: return "Voltage";
        case SDATA_BAR_FUEL: return "Fuel";
        default:             return "Off";
        }
    }
    if (lang == SDATA_LANG_RU) {
        switch (mode) {
        case SDATA_BAR_WT:   return "Темп. ОЖ";
        case SDATA_BAR_OIL:  return "Темп. масла";
        case SDATA_BAR_RPM:  return "Обороты";
        case SDATA_BAR_VOLT: return "Напряжение";
        case SDATA_BAR_FUEL: return "Остаток топлива";
        default:             return "Выкл.";
        }
    }
    if (lang == SDATA_LANG_ZH_TW) {
        switch (mode) {
        case SDATA_BAR_OFF:  return "\xe9\x97\x9c\xe9\x96\x89";             /* 關閉 */
        case SDATA_BAR_WT:   return "\xe5\x86\xb7\xe5\x8d\xbb\xe6\xb0\xb4\xe6\xba\xab"; /* 冷卻水溫 */
        case SDATA_BAR_OIL:  return "\xe6\xa9\x9f\xe6\xb2\xb9\xe6\xba\xab\xe5\xba\xa6"; /* 機油溫度 */
        case SDATA_BAR_RPM:  return "\xe5\xbc\x95\xe6\x93\x8e\xe8\xbd\x89\xe9\x80\x9f"; /* 引擎轉速 */
        case SDATA_BAR_VOLT: return "\xe9\x9b\xbb\xe7\x93\xb6\xe9\x9b\xbb\xe5\xa3\x93"; /* 電瓶電壓 */
        case SDATA_BAR_FUEL: return "\xe5\x89\xa9\xe9\xa4\x98\xe6\xb2\xb9\xe9\x87\x8f"; /* 剩餘油量 */
        default:             return "\xe9\x97\x9c\xe9\x96\x89";
        }
    }
    switch (mode) {
    case SDATA_BAR_OFF:  return "\xe5\x85\xb3\xe9\x97\xad";             /* 关闭 */
    case SDATA_BAR_WT:   return "\xe5\x86\xb7\xe5\x8d\xb4\xe6\xb0\xb4\xe6\xb8\xa9"; /* 冷却水温 */
    case SDATA_BAR_OIL:  return "\xe6\x9c\xba\xe6\xb2\xb9\xe6\xb8\xa9\xe5\xba\xa6"; /* 机油温度 */
    case SDATA_BAR_RPM:  return "\xe5\xbc\x95\xe6\x93\x8e\xe8\xbd\xac\xe9\x80\x9f"; /* 引擎转速 */
    case SDATA_BAR_VOLT: return "\xe7\x94\xb5\xe7\x93\xb6\xe7\x94\xb5\xe5\x8e\x8b"; /* 电瓶电压 */
    case SDATA_BAR_FUEL: return "\xe5\x89\xa9\xe4\xbd\x99\xe6\xb2\xb9\xe9\x87\x8f"; /* 剩余油量 */
    default:             return "\xe5\x85\xb3\xe9\x97\xad";
    }
}

const char *sdata_bar_mode_label_zh(int mode)
{
    return sdata_bar_mode_label(mode, SDATA_LANG_ZH);
}

size_t sdata_bar_format_slot(int mode, const sdata_telemetry_t *t, char *out, size_t cap)
{
    if (!out || cap == 0u) return 0u;
    out[0] = '\0';
    if (!t) return 0u;

    switch (mode) {
    case SDATA_BAR_WT:
        if (!t->ch[SDATA_CH_WT].valid) return 0u;
        sdata_append_i32(out, cap, t->ch[SDATA_CH_WT].value);
        sdata_str_append(out, cap, "\xc2\xb0" "C");
        break;
    case SDATA_BAR_OIL:
        if (!t->ch[SDATA_CH_OIL].valid) return 0u;
        sdata_append_i32(out, cap, t->ch[SDATA_CH_OIL].value);
        sdata_str_append(out, cap, "\xc2\xb0" "C");
        break;
    case SDATA_BAR_RPM:
        if (!t->ch[SDATA_CH_RPM].valid) return 0u;
        sdata_append_i32(out, cap, t->ch[SDATA_CH_RPM].value);
        break;
    case SDATA_BAR_VOLT:
        if (!t->ch[SDATA_CH_VOLT].valid) return 0u;
        sdata_append_fixed(out, cap, t->ch[SDATA_CH_VOLT].value, 1u);
        sdata_str_append(out, cap, "V");
        break;
    case SDATA_BAR_FUEL:
        if (!t->ch[SDATA_CH_FUEL].valid) return 0u;
        sdata_append_fixed(out, cap, t->ch[SDATA_CH_FUEL].value, 1u);
        sdata_str_append(out, cap, "L");
        break;
    case SDATA_BAR_OFF:
    default:
        return 0u;
    }
    return sdata_str_len(out);
}

size_t sdata_bar_format(sdata_b0909_bar_t *bar, const sdata_telemetry_t *t, char *out, size_t cap)
{
    const char *clk = "--:--";
    if (!bar || !t || !out || cap == 0u) return 0u;
    if (t->last_clock[0] != '\0') clk = t->last_clock;

    out[0] = '\0';
    sdata_str_append(out, cap, clk);
    if (bar->enabled && bar->mode != SDATA_BAR_OFF) {
        if (bar->mode == SDATA_BAR_WT && t->ch[SDATA_CH_WT].valid) {
            /* CFW 纯 ASCII 预览行对 WT 保留 "C"（与实车顶部槽位 sdata_bar_format_slot 的 UTF-8 "°C" 区分） */
            sdata_str_append(out, cap, "  ");
            sdata_append_i32(out, cap, t->ch[SDATA_CH_WT].value);
            sdata_str_append(out, cap, "C");
        } else {
            char slot[24];
            if (sdata_bar_format_slot(bar->mode, t, slot, sizeof(slot)) > 0u) {
                sdata_str_append(out, cap, "  ");
                sdata_str_append(out, cap, slot);
            }
        }
    }
    sdata_str_copy(bar->preview, sizeof(bar->preview), out);
    return sdata_str_len(out);
}
