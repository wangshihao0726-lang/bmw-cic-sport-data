/*
 * Sport Data 原生文本列表渲染与交互状态机。
 */
#include "sdata/ui_model.h"
#include "sdata/math_u32.h"
#include <string.h>

void sdata_ui_init(sdata_ui_state_t *ui)
{
    if (!ui) return;
    memset(ui, 0, sizeof(*ui));
    sdata_bar_init(&ui->bar);
    ui->last_snapshot_ok = -1;
}

static void append_temp_val(char *dst, size_t cap, const sdata_channel_val_t *c)
{
    if (!c->valid) {
        sdata_str_append(dst, cap, "--");
    } else {
        sdata_append_i32(dst, cap, c->value);
        sdata_str_append(dst, cap, "C");
    }
}

static const char *moip_state_label(int st)
{
    switch (st) {
    case 1: return "CONN";
    case 2: return "SYNC";
    case 3: return "NET-OFF";
    case 4: return "ERR";
    default: return "IDLE";
    }
}

int sdata_ui_render(sdata_ui_state_t *ui, const sdata_telemetry_t *t,
                    char out[][CICFW_ROW_MAX], int max)
{
    int n, i;
    char bar_txt[32];
    if (!ui || !t || !out || max < 1) return 0;

    n = (max < SDATA_UI_ROW_COUNT) ? max : SDATA_UI_ROW_COUNT;
    for (i = 0; i < n; ++i) out[i][0] = '\0';
    if (ui->rows_calls < 99999999u) ++ui->rows_calls;

    sdata_bar_format(&ui->bar, t, bar_txt, sizeof(bar_txt));

    /* 行 0: Top Temp ON/OFF + 顶部时钟栏预览 */
    sdata_str_append(out[0], CICFW_ROW_MAX, ui->bar.enabled ? "Top Temp ON  [" : "Top Temp OFF [");
    sdata_str_append(out[0], CICFW_ROW_MAX, bar_txt);
    sdata_str_append(out[0], CICFW_ROW_MAX, "]");

    /* 行 1: WT / OIL */
    if (n > SDATA_ROW_TEMPS) {
        sdata_str_append(out[1], CICFW_ROW_MAX, "WT ");
        append_temp_val(out[1], CICFW_ROW_MAX, &t->ch[SDATA_CH_WT]);
        sdata_str_append(out[1], CICFW_ROW_MAX, " | OIL ");
        append_temp_val(out[1], CICFW_ROW_MAX, &t->ch[SDATA_CH_OIL]);
    }

    /* 行 2: RPM / THR */
    if (n > SDATA_ROW_ENGINE) {
        sdata_str_append(out[2], CICFW_ROW_MAX, "RPM ");
        if (t->ch[SDATA_CH_RPM].valid) sdata_append_i32(out[2], CICFW_ROW_MAX, t->ch[SDATA_CH_RPM].value);
        else sdata_str_append(out[2], CICFW_ROW_MAX, "--");
        sdata_str_append(out[2], CICFW_ROW_MAX, " | THR ");
        if (t->ch[SDATA_CH_THR].valid) {
            sdata_append_i32(out[2], CICFW_ROW_MAX, t->ch[SDATA_CH_THR].value);
            sdata_str_append(out[2], CICFW_ROW_MAX, "%");
        } else {
            sdata_str_append(out[2], CICFW_ROW_MAX, "--");
        }
    }

    /* 行 3: GEAR / SPD */
    if (n > SDATA_ROW_DRIVE) {
        sdata_str_append(out[3], CICFW_ROW_MAX, "GEAR ");
        if (t->ch[SDATA_CH_GEAR].valid && t->ch[SDATA_CH_GEAR].text[0] != '\0')
            sdata_str_append(out[3], CICFW_ROW_MAX, t->ch[SDATA_CH_GEAR].text);
        else
            sdata_str_append(out[3], CICFW_ROW_MAX, "--");
        sdata_str_append(out[3], CICFW_ROW_MAX, " | SPD ");
        if (t->ch[SDATA_CH_SPD].valid) {
            sdata_append_i32(out[3], CICFW_ROW_MAX, t->ch[SDATA_CH_SPD].value);
            sdata_str_append(out[3], CICFW_ROW_MAX, " km/h");
        } else {
            sdata_str_append(out[3], CICFW_ROW_MAX, "--");
        }
    }

    /* 行 4: VOLT / FUEL */
    if (n > SDATA_ROW_POWER_FUEL) {
        sdata_str_append(out[4], CICFW_ROW_MAX, "VOLT ");
        if (t->ch[SDATA_CH_VOLT].valid) {
            sdata_append_fixed(out[4], CICFW_ROW_MAX, t->ch[SDATA_CH_VOLT].value, 1u);
            sdata_str_append(out[4], CICFW_ROW_MAX, "V");
        } else {
            sdata_str_append(out[4], CICFW_ROW_MAX, "--");
        }
        sdata_str_append(out[4], CICFW_ROW_MAX, " | FUEL ");
        if (t->ch[SDATA_CH_FUEL].valid) {
            sdata_append_fixed(out[4], CICFW_ROW_MAX, t->ch[SDATA_CH_FUEL].value, 1u);
            sdata_str_append(out[4], CICFW_ROW_MAX, "L");
        } else {
            sdata_str_append(out[4], CICFW_ROW_MAX, "--");
        }
    }

    /* 行 5: MOIP 与 Bar-Clock 状态行 */
    if (n > SDATA_ROW_STATUS) {
        sdata_str_append(out[5], CICFW_ROW_MAX, ui->bar.enabled ? "ON" : "OFF");
        sdata_str_append(out[5], CICFW_ROW_MAX, " [Bar-Clock] | ");
        sdata_str_append(out[5], CICFW_ROW_MAX, moip_state_label(t->moip_state));
        sdata_str_append(out[5], CICFW_ROW_MAX, " F");
        sdata_append_hex_u8(out[5], CICFW_ROW_MAX, t->moip_tester);
    }

    /* 行 6: Save Debug Snapshot */
    if (n > SDATA_ROW_SNAPSHOT) {
        sdata_str_append(out[6], CICFW_ROW_MAX, "Save Debug Snapshot");
        if (ui->last_snapshot_ok == 1) {
            sdata_str_append(out[6], CICFW_ROW_MAX, " (OK #");
            sdata_append_u32(out[6], CICFW_ROW_MAX, ui->snapshots_saved);
            sdata_str_append(out[6], CICFW_ROW_MAX, ")");
        } else if (ui->last_snapshot_ok == 0) {
            sdata_str_append(out[6], CICFW_ROW_MAX, " (ERR)");
        }
    }

    ui->offered_rows = (uint32_t)n;
    return n;
}

int sdata_ui_select(sdata_ui_state_t *ui, int row)
{
    if (!ui || row < 0 || (uint32_t)row >= ui->offered_rows) return SDATA_UI_ACT_NONE;
    if (ui->presses < 99999999u) ++ui->presses;
    if (row == SDATA_ROW_TOP_TEMP || row == SDATA_ROW_STATUS) {
        ui->bar.enabled = !ui->bar.enabled;
        return SDATA_UI_ACT_NONE;
    }
    if (row == SDATA_ROW_SNAPSHOT) {
        return SDATA_UI_ACT_SAVE_SNAPSHOT;
    }
    return SDATA_UI_ACT_NONE;
}
