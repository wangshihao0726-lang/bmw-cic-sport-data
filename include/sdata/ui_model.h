/*
 * Sport Data 原生文本列表 UI 状态机与行渲染接口。
 * 完全平台无关，可在宿主机测试驱动与 CIC CFW 原生模块中共用。
 */
#ifndef SDATA_UI_MODEL_H
#define SDATA_UI_MODEL_H

#include <stdint.h>
#include "cicfw/module.h"
#include "sdata/telemetry.h"
#include "sdata/statusbar_b0909.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SDATA_UI_ROW_COUNT 7

enum {
    SDATA_ROW_TOP_TEMP = 0,
    SDATA_ROW_TEMPS,
    SDATA_ROW_ENGINE,
    SDATA_ROW_DRIVE,
    SDATA_ROW_POWER_FUEL,
    SDATA_ROW_STATUS,
    SDATA_ROW_SNAPSHOT
};

enum {
    SDATA_UI_ACT_NONE = 0,
    SDATA_UI_ACT_SAVE_SNAPSHOT = 1
};

typedef struct sdata_ui_state {
    sdata_b0909_bar_t bar;
    uint32_t          presses;
    uint32_t          rows_calls;
    uint32_t          snapshots_saved;
    int               last_snapshot_ok; /* -1 尚未保存, 0 失败, 1 成功 */
    uint32_t          offered_rows;
} sdata_ui_state_t;

void sdata_ui_init(sdata_ui_state_t *ui);
int  sdata_ui_render(sdata_ui_state_t *ui, const sdata_telemetry_t *t,
                     char out[][CICFW_ROW_MAX], int max);
/* 返回 SDATA_UI_ACT_* 动作提示由外层模块执行文件 I/O */
int  sdata_ui_select(sdata_ui_state_t *ui, int row);

#ifdef __cplusplus
}
#endif

#endif /* SDATA_UI_MODEL_H */
