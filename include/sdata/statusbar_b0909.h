/*
 * 面向本车实车提取 HmiMain (CIC_L6_Release B0909-500-0920E Build 84 - Rev:29470)
 * 的 CPeerL6StatusBar 顶部时钟栏与 CVehBoardComputer2Controller 分屏指纹定义及文本合成器。
 */
#ifndef SDATA_STATUSBAR_B0909_H
#define SDATA_STATUSBAR_B0909_H

#include <stddef.h>
#include <stdint.h>
#include "sdata/telemetry.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 本车 HmiMain SHA-256 与构建标识 */
#define SDATA_B0909_BUILD_STR "CIC_L6_Release B0909-500-0920E Build 84 - Rev:29470(+LC)"
#define SDATA_B0909_SHA256    "0c71ff5ad87ea370f0ae713ca028aebd9e852135e46196af9e4095b195b28ac7"

/* 已从本车 HmiMain 动态符号表及反汇编实证的虚拟地址 */
#define SDATA_B0909_SYM_ACTIVE_STATUSBAR  0x08c4e9d4u
#define SDATA_B0909_SYM_UI_CHANGE_MASK    0x08c4ea48u
#define SDATA_B0909_SYM_FONT              0x08d035f0u
#define SDATA_B0909_SYM_TIME_HOURS_LBL    0x08d035f4u
#define SDATA_B0909_SYM_TIME_SEP_LBL      0x08d035f8u
#define SDATA_B0909_SYM_TIME_MIN_LBL      0x08d035fcu
#define SDATA_B0909_SYM_TIME_AMPM_LBL     0x08d03600u
#define SDATA_B0909_SYM_NAVI_HOURS_LBL    0x08d03614u
#define SDATA_B0909_SYM_NAVI_MIN_LBL      0x08d0361cu
#define SDATA_B0909_SYM_NAVI_AMPM_LBL     0x08d03620u
#define SDATA_B0909_SYM_CURRENT_PU        0x08a1c9f4u
#define SDATA_B0909_SYM_EXECUTOR_ADD      0x08a1f9d8u
#define SDATA_B0909_SYM_CHMILABEL_VTABLE  0x08c23c88u

/* v7 实证虚表基址 (对象运行时 vptr = _ZTV* + 8) */
#define SDATA_B0909_ZTV_CGFXLABEL         0x08c586ecu
#define SDATA_B0909_ZTV_CGFXLABEL_WORDS   43u         /* _ZTV9CGfxLabel 总大小 172 字节 = 43 个 32 位词 */
#define SDATA_B0909_ZTV_CHMILIST          0x08c23a6cu
#define SDATA_B0909_ZTV_BC2_CTRL          0x08c00544u
#define SDATA_B0909_ZTV_SPLITSCREEN_CTRL  0x08c42c18u /* _ZTV22CSplitscreenController (vptr=+8=0x08c42c20) */
#define SDATA_B0909_ZTV_LOCAL_CONN        0x08bea754u
#define SDATA_B0909_ZTV_LOCAL_MSGR        0x08bea7e0u
#define SDATA_B0909_ZTV_CHMITIMER         0x08c7b76cu

/* v7 实证 HmiMain 内部函数地址 (全部经过 B0909 反汇编确认) */
#define SDATA_B0909_FN_HMISTR_CTOR        0x08182040u
#define SDATA_B0909_FN_HMISTR_RESERVE     0x0842521cu
#define SDATA_B0909_FN_HMISTR_COMMIT      0x08a04080u
#define SDATA_B0909_FN_HMISTR_ISEMPTY     0x081f14a4u
#define SDATA_B0909_FN_HMISTR_DTOR        0x0818206cu
#define SDATA_B0909_FN_CGFXLABEL_SETTEXT  0x0881d034u /* CGfxLabel::setText (vptr[23], _ZTV+100) */
#define SDATA_B0909_FN_BAR_REPOS_TIME     0x087c52a4u
#define SDATA_B0909_FN_BAR_TRIGGER_UPD    0x087c50d0u
#define SDATA_B0909_FN_FIND_CTRL          0x08716158u
#define SDATA_B0909_FN_LISTLOCK_CTOR      0x081a7cbau
#define SDATA_B0909_FN_LISTLOCK_DTOR      0x081a7c84u
#define SDATA_B0909_FN_LIST_FIND_CMD      0x086cb8c8u
#define SDATA_B0909_FN_LIST_SET_TEXT      0x086ca6a0u
#define SDATA_B0909_FN_TIMER_SET          0x0874ddbcu
#define SDATA_B0909_FN_TIMER_KILL         0x0874dd8cu
#define SDATA_B0909_SYM_CTRL_DIR          0x08d013d0u
#define SDATA_B0909_FN_ASTR_CTOR          0x0818e004u
#define SDATA_B0909_FN_ASTR_DTOR          0x08181fe8u
#define SDATA_B0909_FN_CTRLDIR_FIND       0x08716474u

/* 界面语言 */
enum {
    SDATA_LANG_ZH = 0,
    SDATA_LANG_EN = 1
};

/* 顶部时间旁框 6 选 1 单选模式 */
typedef enum {
    SDATA_BAR_OFF = 0,
    SDATA_BAR_WT  = 1,
    SDATA_BAR_OIL = 2,
    SDATA_BAR_RPM = 3,
    SDATA_BAR_VOLT = 4,
    SDATA_BAR_FUEL = 5,
    SDATA_BAR_MODE_COUNT = 6
} sdata_bar_mode_t;

typedef struct sdata_b0909_bar {
    int  mode;           /* SDATA_BAR_* (0..5)，默认 SDATA_BAR_WT */
    int  enabled;        /* 与 (mode != SDATA_BAR_OFF) 保持一致，兼容旧测试/模块 */
    int  live_write_arm; /* 显式安全锁：默认 0 (CFW 模块保持 DRY-RUN) */
    char preview[32];    /* 合成预览文本，例如 "16:41  49°C" */
} sdata_b0909_bar_t;

void sdata_bar_init(sdata_b0909_bar_t *bar);
int  sdata_bar_verify_fingerprint(const char *build_str, const char *sha256_hex);
/* 返回顶栏单选模式对应多语言名称 */
const char *sdata_bar_mode_label(int mode, int lang);
/* 返回顶栏单选模式对应简体中文名称（兼容旧接口） */
const char *sdata_bar_mode_label_zh(int mode);
/* 生成写入 CPeerL6StatusBar::m_TimeAmPmLabel 的紧凑 UTF-8 文本（OFF 或无效时返回空串） */
size_t sdata_bar_format_slot(int mode, const sdata_telemetry_t *t, char *out, size_t cap);
/* 合成顶部时钟栏完整预览文本（兼容 CFW 模块与旧单元测试） */
size_t sdata_bar_format(sdata_b0909_bar_t *bar, const sdata_telemetry_t *t, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* SDATA_STATUSBAR_B0909_H */
