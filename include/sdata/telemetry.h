/*
 * BMW E92 330i (N52 / MSV80 0x12 / GS1912 0x18 / KOMBI 0x60 / JBE 0x00)
 * 车辆遥测数据模型、可配置 PID 映射、超时撤回与 Debug Snapshot 格式化接口。
 *
 * 所有未经本车实测锁定的候选 PID / 换算公式均显式标注 UNVERIFIED_CANDIDATE。
 */
#ifndef SDATA_TELEMETRY_H
#define SDATA_TELEMETRY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 车辆 ECU 地址（含全系通用语义别名） */
#define SDATA_ECU_JBE    0x00u
#define SDATA_ECU_GW     0x00u /* JBE (E-series) / ZGW (F-series) */
#define SDATA_ECU_MSV80  0x12u
#define SDATA_ECU_DME    0x12u /* DME / DDE */
#define SDATA_ECU_GS1912 0x18u
#define SDATA_ECU_EGS    0x18u /* 6HP / 8HP / DKG */
#define SDATA_ECU_KOMBI  0x60u
#define SDATA_ECU_CIC    0x63u /* CIC head unit (HU_CIC) */

/* DME 供应商识别码（来自 0x12 1A 80 响应 rsp[18] / ID_LIEF_NR） */
#define SDATA_DME_VENDOR_ANY     0x00u
#define SDATA_DME_VENDOR_SIEMENS 0x04u /* Siemens / Continental (MSV80/MSD80/MSV70) */
#define SDATA_DME_VENDOR_BOSCH   0x08u /* Bosch (MEVD17.2/MEVD17.2.4/MEV17N46) */

/* 遥测通道索引 */
enum {
    SDATA_CH_WT = 0,     /* 冷却液温度 (°C, 整数) */
    SDATA_CH_OIL,        /* 机油温度 (°C, 整数) */
    SDATA_CH_RPM,        /* 发动机转速 (rpm, 整数) */
    SDATA_CH_THR,        /* 节气门/踏板开度 (%, 整数 0..100) */
    SDATA_CH_GEAR,       /* 实际挡位 (ASCII, 如 P/R/N/D1..D6/S1..S6/M1..M6) */
    SDATA_CH_SPD,        /* 车速 (km/h, 整数) */
    SDATA_CH_VOLT,       /* 蓄电池电压 (0.1 V 定点整数, 如 142 => 14.2V) */
    SDATA_CH_FUEL,       /* 剩余燃油 (0.1 L 定点整数, 如 385 => 38.5L) */
    SDATA_CH_COUNT
};

/* 纯软件热车/暖机状态机 */
enum {
    SDATA_THERM_NONE  = 0,
    SDATA_THERM_COLD  = 1,
    SDATA_THERM_WARM  = 2,
    SDATA_THERM_READY = 3,
    SDATA_THERM_HOT   = 4
};

/* 单通道状态标志 */
#define SDATA_SRC_NONE 0u
#define SDATA_SRC_MOIP 1u
#define SDATA_SRC_RHMI 2u
#define SDATA_SRC_CDS  3u
#define SDATA_SRC_HSFZ 4u

#define SDATA_PID_MAX_RULES 64u
#define SDATA_PID_MAX_REQ   16u
#define SDATA_DEFAULT_TIMEOUT_MS 5000u

typedef enum {
    SDATA_ENC_U8 = 0,
    SDATA_ENC_U16_BE,
    SDATA_ENC_U16_LE,
    SDATA_ENC_S16_BE,
    SDATA_ENC_GEAR_ASCII,
    SDATA_ENC_GEAR_BMW_CODE,
    SDATA_ENC_MSS60_DK,  /* Internal signed decikelvin word, not an INI encoding */
    SDATA_ENC_DDE606_BE   /* Built-in M57 measurement words, never user-selected */
} sdata_enc_t;

typedef struct sdata_pid_rule {
    int         enabled;
    int         unverified_candidate; /* 1 表示未经实车锁定 */
    uint8_t     channel;              /* SDATA_CH_* */
    uint8_t     ecu;                  /* SDATA_ECU_* */
    uint8_t     dme_vendor;           /* SDATA_DME_VENDOR_* (仅对 DME 0x12 生效) */
    uint8_t     req_len;
    uint8_t     req[SDATA_PID_MAX_REQ];
    uint8_t     offset;               /* 数据相对响应报文起始字节偏移 */
    sdata_enc_t enc;
    uint16_t    min_rsp_len;          /* 0 表示不限制最小响应长度 */
    uint16_t    max_rsp_len;          /* 0 表示不限制最大响应长度；min==max>0 表示精确长度 */
    /* 定点线性换算: value = (raw * scale_num) / scale_den + offset_val */
    int32_t     scale_num;
    int32_t     scale_den;
    int32_t     offset_val;
    int32_t     min_valid;
    int32_t     max_valid;
} sdata_pid_rule_t;

typedef struct sdata_pid_map {
    uint32_t         count;
    int              loaded_from_file;
    char             source_note[64];
    sdata_pid_rule_t rules[SDATA_PID_MAX_RULES];
} sdata_pid_map_t;

typedef struct sdata_channel_val {
    int      valid;
    uint8_t  source;
    int32_t  value;      /* 数值通道（VOLT 为 0.1V，FUEL 为 0.1L） */
    char     text[8];    /* GEAR 通道专用文本 */
    uint32_t updated_ms;
    uint32_t updates;
} sdata_channel_val_t;

typedef struct sdata_telemetry {
    sdata_channel_val_t ch[SDATA_CH_COUNT];
    uint32_t            timeout_ms;
    int                 moip_connected;
    int                 moip_state;      /* 0 空闲, 1 连接中, 2 在线, 3 网络关, 4 错误 */
    uint8_t             moip_tester;
    uint8_t             moip_last_err;
    uint8_t             moip_last_nrc;
    uint32_t            poll_ok;
    uint32_t            poll_err;
    uint32_t            poll_timeouts;
    uint32_t            rhmi_speed_events;
    uint32_t            rhmi_fuel_events;
    uint32_t            rhmi_clock_events;
    int32_t             tank_range_km;   /* 原厂 vehicle.tankrange 续航里程 (km) */
    int                 tank_range_valid;
    char                last_clock[16];  /* 如 "16:41" */
    char                ecu_ident[4][48];/* JBE/MSV80/GS1912/KOMBI 1A80 摘要 */
    uint8_t             last_raw_rsp[32];
    uint16_t            last_raw_len;
    uint8_t             last_raw_ecu;
} sdata_telemetry_t;

void sdata_telemetry_init(sdata_telemetry_t *t, uint32_t timeout_ms);
void sdata_telemetry_set_num(sdata_telemetry_t *t, unsigned ch, int32_t value, uint8_t source, uint32_t now_ms);
void sdata_telemetry_set_gear(sdata_telemetry_t *t, const char *gear, uint8_t source, uint32_t now_ms);
void sdata_telemetry_expire(sdata_telemetry_t *t, uint32_t now_ms);
void sdata_telemetry_set_raw(sdata_telemetry_t *t, uint8_t ecu, const uint8_t *rsp, size_t len);
void sdata_telemetry_set_ecu_ident(sdata_telemetry_t *t, uint8_t ecu, const uint8_t *rsp, size_t len);

/* 解码单条响应字节流并应用到遥测状态；返回 1 成功解码，0 未匹配/越界 */
int sdata_pid_decode_and_apply(const sdata_pid_rule_t *rule,
                               const uint8_t *rsp, size_t len,
                               sdata_telemetry_t *t, uint32_t now_ms);

/* 从 0x12 1A 80 应答中提取 DME 供应商标识 (ID_LIEF_NR: 0x04=Siemens, 0x08=Bosch, 0=未知) */
uint8_t sdata_extract_1a80_vendor(const uint8_t *rsp, size_t len);

/* #9. Match only the DDE606 hardware pair reported on the E61 525d. */
int sdata_is_dde606_m57(const uint8_t *rsp, size_t len);
void sdata_pid_map_load_dde606(sdata_pid_map_t *map);
int sdata_is_mss60_s65(const uint8_t *rsp, size_t len);
void sdata_pid_map_load_mss60_s65(sdata_pid_map_t *map);
int sdata_is_n62_tue2(const uint8_t *rsp, size_t len);
void sdata_pid_map_load_n62_tue2(sdata_pid_map_t *map);
int sdata_is_dde7_kwp(const uint8_t *rsp, size_t len);
/* The KWP map also has the standard UDS fallback. The UDS-only map never
 * queries a KWP measurement block or interprets a gasoline DME offset. */
void sdata_pid_map_load_dde7_kwp(sdata_pid_map_t *map);
void sdata_pid_map_load_dde7_uds(sdata_pid_map_t *map);

/* F 系 0x12 22 F1 50 (24-bit 诊断索引) 精细引擎配置类型 */
#define SDATA_F150_PROF_NONE         0u
#define SDATA_F150_PROF_SIEMENS_GAS  1u /* MSV90 (0F13E0) / MSD87 (0F1370/0F1380) */
#define SDATA_F150_PROF_BOSCH_GAS    2u /* MEVD172 (0F13F0) / MEVD1724 (0F1810) / MEVD1725 / MEVD172Y / N55_ALP / DME_BX8 */
#define SDATA_F150_PROF_BOSCH_DIESEL 3u /* DDE7, exact ECU 12 diagnostic index */

/* 从 0x12 22 F1 50 应答 (62 F1 50 <b3 b4 b5>) 提取 DME 供应商、24-bit 诊断索引与引擎配置类型 */
uint8_t sdata_extract_f150_dme_info(const uint8_t *rsp, size_t len,
                                    uint32_t *out_index24, uint8_t *out_prof);

/* F 系汽油机 22 40 00 水温/转速只读解码（兼容任意软件版本帧长，避免 E 系 47B 硬锁漏判）
 * 返回 1 表示至少解出 WT 或 RPM 之一，0 表示帧格式不匹配。 */
int sdata_decode_f_series_4000(const uint8_t *rsp, size_t len, uint8_t f150_prof,
                               int *out_wt_valid, int32_t *out_wt_c,
                               int *out_rpm_valid, int32_t *out_rpm);

/* F 系汽油机 UDS 动态块 22 F3 03 (44 02 pos=1 len=2) 机油温度只读解码：
 *   - SIEMENS_GAS (MSV90/MSD87): s16be / 10 (°C)
 *   - BOSCH_GAS (MEVD172/MEVD1724): u16be * 3 / 4 - 48 (°C)
 * 返回 1 合法并写入 *out_oil_c (-40..180°C)，否则返回 0。 */
int sdata_decode_f303_oil_temp(const uint8_t *rsp, size_t len, uint8_t f150_prof,
                               int32_t *out_oil_c);

/* 判断规则是否与已探测到的 DME 供应商匹配（非 DME 或任一方未知均返回 1） */
int sdata_pid_rule_vendor_matches(const sdata_pid_rule_t *rule, uint8_t detected_dme_vendor);

/* 初始化默认 E92 候选探测表（默认仅启用标记清晰、严格只读的候选规则） */
void sdata_pid_map_load_defaults(sdata_pid_map_t *map, int enable_unverified_candidates);

/* 加载全系 BMW CIC 通用只读多候选自动探测表（E92 N52 实车验证规则优先 + UDS/F系后备） */
void sdata_pid_map_load_universal_autoprobe(sdata_pid_map_t *map);

/* 兼容旧接口：委托调用 sdata_pid_map_load_universal_autoprobe */
void sdata_pid_map_load_e92_autoprobe(sdata_pid_map_t *map);

#define SDATA_AUTOPROBE_UNLOCK_FAILS 10u
#define SDATA_AUTOPROBE_REVIVE_MS    15000u
#define SDATA_AUTOPROBE_RETRY_MS      2000u

/* 自动探测锁存器：为每个通道选择首个返回正响应且数值合法的候选规则并锁定 */
typedef struct sdata_autoprobe {
    uint8_t  locked[SDATA_CH_COUNT];       /* 1 表示该通道已锁存规则 */
    uint8_t  locked_rule[SDATA_CH_COUNT];  /* 锁存的 map->rules 索引 */
    uint8_t  locked_fails[SDATA_CH_COUNT]; /* 已锁通道连续失败计数，达到阈值自动解锁重探 */
    uint8_t  last_good[SDATA_CH_COUNT];    /* Last validated rule index + 1, zero until a hit */
    uint32_t last_try_ms[SDATA_CH_COUNT];  /* Last hit or targeted retry, not a sample timestamp */
    uint8_t  ch_all_dead[SDATA_CH_COUNT];  /* 1 表示该通道所有启用候选均已死锁等待冷却复活 */
    uint32_t ch_dead_since_ms[SDATA_CH_COUNT];
    uint8_t  rule_dead[SDATA_PID_MAX_RULES];/* 连续 NRC/不支持的候选自动跳过 */
    uint8_t  rule_misses[SDATA_PID_MAX_RULES];
    uint32_t probe_hits_count;
    uint32_t revive_count;
} sdata_autoprobe_t;

void sdata_autoprobe_init(sdata_autoprobe_t *ap);
void sdata_autoprobe_reset(sdata_autoprobe_t *ap);
int  sdata_autoprobe_locked_count(const sdata_autoprobe_t *ap);
void sdata_autoprobe_mark_miss(sdata_autoprobe_t *ap, uint32_t rule_idx);
void sdata_autoprobe_note_locked_fail(sdata_autoprobe_t *ap, const sdata_pid_map_t *map,
                                      uint8_t ch, uint32_t rule_idx);
int  sdata_autoprobe_maybe_revive(sdata_autoprobe_t *ap, const sdata_pid_map_t *map,
                                  uint32_t now_ms, uint32_t revive_ms);
void sdata_autoprobe_prepare_round(sdata_autoprobe_t *ap, const sdata_pid_map_t *map,
                                   uint32_t now_ms, uint8_t vendor);
int  sdata_autoprobe_try_lock(sdata_autoprobe_t *ap, const sdata_pid_map_t *map,
                              uint32_t rule_idx, const uint8_t *rsp, size_t len,
                              sdata_telemetry_t *t, uint32_t now_ms);

/* 格式化面向原厂 HmiMain PluginApp 界面的 6 行标签文本（兼容旧 CFW/测试） */
void sdata_format_native_lines(const sdata_telemetry_t *t,
                               int top_temp_on,
                               int bar_native_sync,
                               int ecu_online_count,
                               int locked_channels,
                               const char *hint,
                               char lines[6][96]);

/* v7 主界面 7 行排版（兼容旧接口，默认简体中文） */
void sdata_format_v7_main_lines(const sdata_telemetry_t *t,
                                int bar_mode,
                                int split_enabled,
                                char lines[7][96]);

/* 多语言主界面 8 行排版（5 行数据 + 顶栏入口 + 右侧分屏开关 + 语言切换按钮） */
void sdata_format_main_lines_lang(const sdata_telemetry_t *t,
                                  int bar_mode,
                                  int split_enabled,
                                  int lang,
                                  int native_status,
                                  char lines[8][96]);

/* v7 顶栏显示二级单选菜单（兼容旧接口，默认简体中文） */
void sdata_format_v7_top_menu(int bar_mode,
                              char opts[6][64],
                              char hint[96]);

/* 多语言顶栏显示二级单选菜单 */
void sdata_format_top_menu_lang(int bar_mode,
                                int lang,
                                char opts[6][64],
                                char hint[96]);

/* v7 右侧分屏「旅程电脑」5 行数据（兼容旧接口，默认简体中文） */
void sdata_format_v7_split_rows(const sdata_telemetry_t *t,
                                char col1[5][32],
                                char col2[5][16]);

/* 多语言右侧分屏 5 行数据（col1 纯数字防截断，col2 单位与短标签） */
void sdata_format_split_rows_lang(const sdata_telemetry_t *t,
                                  int lang,
                                  char col1[5][32],
                                  char col2[5][16]);

/* 纯软件热车状态计算与多语言标签（冷车/暖机/就绪/高温!） */
int         sdata_thermal_state(const sdata_telemetry_t *t);
const char *sdata_thermal_label(int state, int lang);

/* 格式化右侧分屏顶部标题栏（例：运动数据 · 暖机 / Sport Data · Ready） */
void sdata_format_split_title_lang(const sdata_telemetry_t *t,
                                   int lang,
                                   char *out, size_t cap);

/* 从 pid_map.ini 文本缓冲区解析规则（支持主机/SH4 无 stdio 解析） */
int  sdata_pid_map_parse_text(sdata_pid_map_t *map, const char *text, size_t len);

/* 尝试从文件加载 pid_map.ini；失败返回 -1（不改变原 map） */
int  sdata_pid_map_load_file(sdata_pid_map_t *map, const char *path);

/* 格式化 Debug Snapshot（无 snprintf） */
size_t sdata_telemetry_format_snapshot(const sdata_telemetry_t *t,
                                       const sdata_pid_map_t *map,
                                       int top_temp_on,
                                       uint32_t now_ms,
                                       char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* SDATA_TELEMETRY_H */
