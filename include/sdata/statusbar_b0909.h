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

/*
 * CIC.C1A (B1203-490-1143A Build 72) 离线 SH-4 反汇编实证符号、内部函数与偏移表。
 * 与 B0909 完全隔离，运行时通过 11+1 导出符号指纹精确匹配后才会启用。
 */
#define SDATA_B1203_BUILD_STR "CIC_L6_1203_Release B1203-490-1143A Build 72 - Rev:66393(+LC) 2011/10/21 15:40:11"

/* 11+1 导出符号虚拟地址（全部 4 字节对齐） */
#define SDATA_B1203_ZTV_STATUSBAR_CTRL    0x091f5844u /* _ZTV23CHmiStatusbarController (80B) */
#define SDATA_B1203_ZTV_STATUSBAR_NORMAL  0x09203894u /* _ZTV22CPeerL6StatusbarNormal (460B, 主虚表 32 words) */
#define SDATA_B1203_ZTV_STATUSBAR_MAP     0x09203a90u /* _ZTV19CPeerL6StatusbarMap (456B, 主虚表 31 words) */
#define SDATA_B1203_SYM_CTRL_DIR          0x092f43c8u /* _ZN18CHmiControllerBase22m_pControllerDirectoryE (28B) */
#define SDATA_B1203_ZTV_CGFXLABEL         0x0921004cu /* _ZTV9CGfxLabel (92B, 23 words) */
#define SDATA_B1203_ZTV_CHMILIST          0x091ccfa4u /* _ZTV8CHmiList (480B, 120 words) */
#define SDATA_B1203_ZTV_BC2_CTRL          0x091a99fcu /* _ZTV28CVehBoardComputer2Controller (80B) */
#define SDATA_B1203_ZTV_SPLITSCREEN_CTRL  0x091f52a8u /* _ZTV22CSplitscreenController (104B) */
#define SDATA_B1203_ZTV_LOCAL_CONN        0x09248c44u /* _ZTV24CLocalPluginAppConnector (164B) */
#define SDATA_B1203_ZTV_GEN_MSGR          0x0925b1fcu /* _ZTV16CHmiGenMessenger (16B) */
#define SDATA_B1203_ZTV_CHMITIMER         0x0923f888u /* _ZTV9CHmiTimer (56B) */
#define SDATA_B1203_ZTV_COMM_ADAPTER      0x09248db4u /* _ZTV17CLocalCommAdapter */

/* 内部未导出函数（全部经 SH-4 objdump 反汇编确认） */
#define SDATA_B1203_FN_HMISTR_CTOR        0x081fba78u
#define SDATA_B1203_FN_HMISTR_DTOR        0x081fb5b0u
#define SDATA_B1203_FN_HMISTR_ISEMPTY     0x08286570u
#define SDATA_B1203_FN_HMISTR_ASSIGN_U16  0x08200cb4u /* void(hstr, uint32_t wlen, const uint16_t *wbuf) */
#define SDATA_B1203_FN_ASTR_CTOR          0x081f6008u
#define SDATA_B1203_FN_ASTR_DTOR          0x081fb558u
#define SDATA_B1203_FN_CTRLDIR_FIND       0x089686b8u /* int(dir, key, void *out_pair[2]) */
#define SDATA_B1203_FN_TIMER_SET          0x0822338cu /* 8 参薄包装，同 B0909 ABI */
#define SDATA_B1203_FN_TIMER_KILL         0x08249294u /* 6 参薄包装，同 B0909 ABI */
#define SDATA_B1203_FN_BAR_NORMAL_UPD     0x08a64a34u /* void Normal::updateTime(void *peer_norm) */
#define SDATA_B1203_FN_BAR_MAP_UPD        0x08a687ccu /* void Map::updateTime(void *peer_map) */
#define SDATA_B1203_FN_BAR_TRIGGER_UPD    0x08ad070cu /* 2 参 void triggerUpdate(void *peer_plus_4, int arg0) */
#define SDATA_B1203_FN_LISTLOCK_CTOR      0x0822a540u /* CListLock 12B */
#define SDATA_B1203_FN_LISTLOCK_DTOR      0x081f65a4u
#define SDATA_B1203_FN_LISTCELL_CTOR      0x08905970u /* CHmiListCellData 24B */
#define SDATA_B1203_FN_LISTCELL_DTOR      0x08905c84u
#define SDATA_B1203_FN_LIST_SET_TEXT      0x088f88ccu /* CHmiList::setText (slot[58]) */
#define SDATA_B1203_FN_LIST_FIND_CMD      0x088f9cb0u /* CHmiList::findCmd (slot[74]) */

/* 虚表规模与槽位 */
#define SDATA_B1203_ZTV_CGFXLABEL_WORDS   23u
#define SDATA_B1203_ZTV_BAR_NORMAL_WORDS  32u
#define SDATA_B1203_ZTV_BAR_MAP_WORDS     31u
#define SDATA_B1203_VT_BAR_INIT           22u
#define SDATA_B1203_VT_BAR_UPDATE         28u
#define SDATA_B1203_VT_COMP_GETPEER       48u
#define SDATA_B1203_VT_LIST_ISVIS1        11u
#define SDATA_B1203_VT_LIST_ISVIS2        25u
#define SDATA_B1203_VT_LIST_LOCK          55u
#define SDATA_B1203_VT_LIST_SETTEXT       58u
#define SDATA_B1203_VT_LIST_FINDCMD       74u

/* 对象结构偏移 */
#define SDATA_B1203_OFF_APP_CONN          68u
#define SDATA_B1203_OFF_CONN_ADAPTER      4u
#define SDATA_B1203_OFF_ADAPTER_MSGR      180u
#define SDATA_B1203_OFF_MSGR_PU           24u
#define SDATA_B1203_OFF_MSGR_PU_ALT       20u
#define SDATA_B1203_OFF_PU_TIMER          564u
#define SDATA_B1203_OFF_SBCTRL_NORM       56u
#define SDATA_B1203_OFF_SBCTRL_MAP        60u
#define SDATA_B1203_OFF_SBCTRL_ACTIVE     72u
#define SDATA_B1203_OFF_BAR_TIMEDATA      0x278u
#define SDATA_B1203_OFF_BAR_NORM_AMPM     0xb38u
#define SDATA_B1203_OFF_BAR_MAP_AMPM      0xc60u
#define SDATA_B1203_OFF_MAP_AMPM_CACHE    0x14f0u
#define SDATA_B1203_OFF_SC_OPTLIST        60u
#define SDATA_B1203_OFF_BC2_LIST          76u
#define SDATA_B1203_SPLIT_CMD_ID          12u

/* Build 72 原生 CPxyVehicle / CPxyKombiInterface 遥测函数与成员偏移 */
#define SDATA_B1203_FN_PXY_VEH_GET        0x08cd2a4cu
#define SDATA_B1203_FN_PXY_KOMBI_GET      0x08bec400u
#define SDATA_B1203_FN_ENGTEMP_GET        0x08ce02b4u
#define SDATA_B1203_FN_ENGSPEED_GET       0x08ce0cccu
#define SDATA_B1203_FN_FUEL_GET           0x08bef9c0u
#define SDATA_B1203_OFF_PXY_ENGTEMP       0x487cu
#define SDATA_B1203_OFF_PXY_ENGSPEED      0x4b88u
#define SDATA_B1203_OFF_PXY_CARSPEED      0x1c70u
#define SDATA_B1203_OFF_PXY_FUEL          0x10e0u
#define SDATA_B1203_FN_FKTIDS_GET         0x08d17f88u
#define SDATA_B1203_OFF_PXY_FKTIDS        0x0068u
#define SDATA_B1203_OFF_PXY_DYNENG        0x3bf8u

/*
 * CIC.C1A / F-series (B1203-490-1215A Build 105) 离线 SH-4 反汇编实证符号、内部函数与 Proxy 遥测表。
 * 与 B0909 / B1203 Build 72 完全隔离，运行时通过 11+1 导出符号指纹精确匹配后才会启用。
 */
#define SDATA_B1203_B105_BUILD_STR "CIC_L6_1203_Release B1203-490-1215A Build 105 - Rev:76583  2012/04/05 14:59:08"

/* 11+1 导出符号虚拟地址（全部 4 字节对齐） */
#define SDATA_B1203_B105_ZTV_STATUSBAR_CTRL    0x091f70f0u
#define SDATA_B1203_B105_ZTV_STATUSBAR_NORMAL  0x09205140u
#define SDATA_B1203_B105_ZTV_STATUSBAR_MAP     0x0920533cu
#define SDATA_B1203_B105_SYM_CTRL_DIR          0x092f5f78u
#define SDATA_B1203_B105_ZTV_CGFXLABEL         0x092118f8u
#define SDATA_B1203_B105_ZTV_CHMILIST          0x091ce538u
#define SDATA_B1203_B105_ZTV_BC2_CTRL          0x091aaf90u
#define SDATA_B1203_B105_ZTV_SPLITSCREEN_CTRL  0x091f6b54u
#define SDATA_B1203_B105_ZTV_LOCAL_CONN        0x0924a4f0u
#define SDATA_B1203_B105_ZTV_GEN_MSGR          0x0925caa8u
#define SDATA_B1203_B105_ZTV_CHMITIMER         0x09241134u
#define SDATA_B1203_B105_ZTV_COMM_ADAPTER      0x0924a660u

/* 16 个内部未导出函数 + 2 虚表交叉校验（全部经 SH-4 objdump 反汇编确认） */
#define SDATA_B1203_B105_FN_HMISTR_CTOR        0x081fbb38u
#define SDATA_B1203_B105_FN_HMISTR_DTOR        0x081fb670u
#define SDATA_B1203_B105_FN_HMISTR_ISEMPTY     0x0828664cu
#define SDATA_B1203_B105_FN_HMISTR_ASSIGN_U16  0x08200d74u
#define SDATA_B1203_B105_FN_ASTR_CTOR          0x081f60c8u
#define SDATA_B1203_B105_FN_ASTR_DTOR          0x081fb618u
#define SDATA_B1203_B105_FN_CTRLDIR_FIND       0x08968bc0u
#define SDATA_B1203_B105_FN_TIMER_SET          0x08249384u
#define SDATA_B1203_B105_FN_TIMER_KILL         0x08249354u
#define SDATA_B1203_B105_FN_BAR_NORMAL_UPD     0x08a64f48u
#define SDATA_B1203_B105_FN_BAR_MAP_UPD        0x08a68ce0u
#define SDATA_B1203_B105_FN_BAR_TRIGGER_UPD    0x08ad0d84u
#define SDATA_B1203_B105_FN_LISTLOCK_CTOR      0x0822a600u
#define SDATA_B1203_B105_FN_LISTLOCK_DTOR      0x081f6664u
#define SDATA_B1203_B105_FN_LISTCELL_CTOR      0x08905c34u
#define SDATA_B1203_B105_FN_LISTCELL_DTOR      0x08905f48u
#define SDATA_B1203_B105_FN_LIST_SET_TEXT      0x088f8b90u
#define SDATA_B1203_B105_FN_LIST_FIND_CMD      0x088f9f74u

/* Build 105 原生 CPxyVehicle / CPxyKombiInterface 遥测函数地址 */
#define SDATA_B1203_B105_FN_PXY_VEH_GET        0x08cd30c4u
#define SDATA_B1203_B105_FN_PXY_KOMBI_GET      0x08beca78u
#define SDATA_B1203_B105_FN_ENGTEMP_GET        0x08ce092cu
#define SDATA_B1203_B105_FN_ENGSPEED_GET       0x08ce1344u
#define SDATA_B1203_B105_FN_FUEL_GET           0x08bf0038u
#define SDATA_B1203_B105_FN_FKTIDS_GET         0x08d18600u

/*
 * CIC K10234C (B1009-500-1023AJ Build 100) 离线 SH-4 反汇编实证符号、内部函数、偏移与 Proxy 遥测表。
 * 属于 B1203 架构族，但 CHmiControllerBase 比 B1203 小 4B 且适配器/定时器偏移不同，
 * 运行时通过 11+1 导出符号指纹精确匹配后才会启用。
 */
#define SDATA_B1009_BUILD_STR "CIC_L6_1009_Release B1009-500-1023AJ Build 100 - Rev:42919(+LC)  2010/06/09 13:30:37"

/* 11+1 导出符号虚拟地址（全部 4 字节对齐） */
#define SDATA_B1009_ZTV_STATUSBAR_CTRL    0x08f1c0ccu
#define SDATA_B1009_ZTV_STATUSBAR_NORMAL  0x08f296a4u
#define SDATA_B1009_ZTV_STATUSBAR_MAP     0x08f2989cu
#define SDATA_B1009_SYM_CTRL_DIR          0x08ffc450u
#define SDATA_B1009_ZTV_CGFXLABEL         0x08f34a14u
#define SDATA_B1009_ZTV_CHMILIST          0x08ef7ca0u /* 508B, 127 words; 前 75 槽与 B1203 一致 */
#define SDATA_B1009_ZTV_BC2_CTRL          0x08ed42bcu
#define SDATA_B1009_ZTV_SPLITSCREEN_CTRL  0x08f1bb30u
#define SDATA_B1009_ZTV_LOCAL_CONN        0x08f64d38u
#define SDATA_B1009_ZTV_GEN_MSGR          0x08f6d298u
#define SDATA_B1009_ZTV_CHMITIMER         0x08f62f9cu
#define SDATA_B1009_ZTV_COMM_ADAPTER      0x08f64ea8u

/* 16 个内部未导出函数 + 2 虚表交叉校验（全部经 SH-4 objdump 反汇编确认） */
#define SDATA_B1009_FN_HMISTR_CTOR        0x081b8b40u
#define SDATA_B1009_FN_HMISTR_DTOR        0x081b871cu
#define SDATA_B1009_FN_HMISTR_ISEMPTY     0x0823a208u
#define SDATA_B1009_FN_HMISTR_ASSIGN_U16  0x081bdab0u
#define SDATA_B1009_FN_ASTR_CTOR          0x081b3700u
#define SDATA_B1009_FN_ASTR_DTOR          0x081b86c4u
#define SDATA_B1009_FN_CTRLDIR_FIND       0x0889fdc0u
#define SDATA_B1009_FN_TIMER_SET          0x08202c40u
#define SDATA_B1009_FN_TIMER_KILL         0x08202c10u
#define SDATA_B1009_FN_BAR_NORMAL_UPD     0x089896f0u
#define SDATA_B1009_FN_BAR_MAP_UPD        0x0898d3f4u
#define SDATA_B1009_FN_BAR_TRIGGER_UPD    0x089df764u
#define SDATA_B1009_FN_LISTLOCK_CTOR      0x081e424cu
#define SDATA_B1009_FN_LISTLOCK_DTOR      0x081b3ab4u
#define SDATA_B1009_FN_LISTCELL_CTOR      0x088432fcu
#define SDATA_B1009_FN_LISTCELL_DTOR      0x08843618u
#define SDATA_B1009_FN_LIST_SET_TEXT      0x08837794u
#define SDATA_B1009_FN_LIST_FIND_CMD      0x0883892cu

/* 与 B1203 不同的 7 个实证对象结构偏移（其余偏移与虚表槽位与 B1203 完全一致） */
#define SDATA_B1009_OFF_ADAPTER_MSGR      156u
#define SDATA_B1009_OFF_PU_TIMER          548u
#define SDATA_B1009_OFF_SBCTRL_NORM       52u
#define SDATA_B1009_OFF_SBCTRL_MAP        56u
#define SDATA_B1009_OFF_SBCTRL_ACTIVE     68u
#define SDATA_B1009_OFF_SC_OPTLIST        56u
#define SDATA_B1009_OFF_BC2_LIST          72u

/* B1009 原生 CPxyVehicle / CPxyKombiInterface 遥测函数与成员偏移 */
#define SDATA_B1009_FN_PXY_VEH_GET        0x08bd38e8u
#define SDATA_B1009_FN_PXY_KOMBI_GET      0x08af3cacu
#define SDATA_B1009_FN_ENGTEMP_GET        0x08c0e4f8u /* 基类无关 0-arg sendGet (同 CFktIDs::sendGet) */
#define SDATA_B1009_FN_ENGSPEED_GET       0x08c0e4f8u
#define SDATA_B1009_FN_FUEL_GET           0x00000000u /* B1009 未编译 1-arg CRangeTankStatus::sendGet，走 vptr[13] 订阅 */
#define SDATA_B1009_FN_FKTIDS_GET         0x08c0e4f8u
#define SDATA_B1009_OFF_PXY_ENGTEMP       0x4374u
#define SDATA_B1009_OFF_PXY_ENGSPEED      0x4680u
#define SDATA_B1009_OFF_PXY_CARSPEED      0x1c70u
#define SDATA_B1009_OFF_PXY_FUEL          0x10e0u
#define SDATA_B1009_OFF_PXY_FKTIDS        0x0068u
#define SDATA_B1009_OFF_PXY_DYNENG        0x3890u

/* 界面语言 */
enum {
    SDATA_LANG_ZH    = 0, /* 简体中文 */
    SDATA_LANG_EN    = 1, /* English */
    SDATA_LANG_ZH_TW = 2, /* 繁體中文 */
    SDATA_LANG_RU    = 3, /* Русский */
    SDATA_LANG_COUNT = 4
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
