/*
 * 通用 BMW CIC HmiMain 固件 Profile 定义与动态匹配解析接口。
 *
 * 用于在不硬编码特定 HmiMain 构建地址的前提下，通过运行时 11 符号指纹严格匹配
 * 内置或外部 /mnt/hbdebug/sdata/hmi_profile.ini，实现跨 CIC 固件版本安全启用
 * 顶部时间旁框与右侧分屏功能；未知固件自动安全降级，绝不崩溃或重启。
 */
#ifndef SDATA_HMI_PROFILE_H
#define SDATA_HMI_PROFILE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SDATA_HMI_SYM_COUNT        11u
#define SDATA_ZTV_LBL_MAX_WORDS    64u
#define SDATA_HMI_MAX_OFF          8192u

#define SDATA_HMI_ARCH_B0909       1u
#define SDATA_HMI_ARCH_B1203       2u

typedef struct sdata_hmi_profile {
    char     name[48];
    uint32_t hmi_arch;

    /* 11 个用于严格固件指纹校验的导出符号虚拟地址 */
    uint32_t sym_active_statusbar;
    uint32_t sym_time_ampm_lbl;
    uint32_t sym_navi_ampm_lbl;
    uint32_t sym_ctrl_dir;
    uint32_t ztv_cgfxlabel;
    uint32_t ztv_chmilist;
    uint32_t ztv_bc2_ctrl;
    uint32_t ztv_splitscreen_ctrl;
    uint32_t ztv_local_conn;
    uint32_t ztv_local_msgr;
    uint32_t ztv_chmitimer;
    uint32_t ztv_comm_adapter;

    /* 12 个 HmiMain 未导出内部函数地址（B0909 必填全非零；B1203 使用 assign_u16 替代 reserve/commit） */
    uint32_t fn_hmistr_ctor;
    uint32_t fn_hmistr_reserve;
    uint32_t fn_hmistr_commit;
    uint32_t fn_hmistr_isempty;
    uint32_t fn_hmistr_dtor;
    uint32_t fn_hmistr_assign_utf16;
    uint32_t fn_bar_repos_time;
    uint32_t fn_bar_map_upd_time;
    uint32_t fn_bar_trigger_upd;
    uint32_t fn_timer_set;
    uint32_t fn_timer_kill;
    uint32_t fn_astr_ctor;
    uint32_t fn_astr_dtor;
    uint32_t fn_ctrldir_find;

    /* B1203 列表单元格包装器（CHmiList::setText 第 2 参为 24B CHmiListCellData*） */
    uint32_t fn_listcell_ctor;
    uint32_t fn_listcell_dtor;

    /* 可选校验/覆盖函数地址（填 0 时运行时直接从虚表槽读取/调用） */
    uint32_t fn_cgfxlabel_settext;
    uint32_t fn_list_find_cmd;
    uint32_t fn_list_set_text;
    uint32_t fn_listlock_ctor;
    uint32_t fn_listlock_dtor;

    /* 可配置虚表规模、槽位与对象结构偏移（均有 B0909/B1203 实证默认值） */
    uint32_t ztv_cgfxlabel_words;
    uint32_t ztv_bar_normal_words;
    uint32_t ztv_bar_map_words;
    uint32_t vt_lbl_settext;
    uint32_t vt_lbl_gettext;
    uint32_t vt_bar_init;
    uint32_t vt_bar_update;
    uint32_t vt_comp_getpeer;
    uint32_t vt_list_isvis1;
    uint32_t vt_list_isvis2;
    uint32_t vt_list_lock;
    uint32_t vt_list_settext;
    uint32_t vt_list_findcmd;

    uint32_t off_app_conn;
    uint32_t off_conn_adapter;
    uint32_t off_conn_msgr;
    uint32_t off_msgr_pu;
    uint32_t off_msgr_pu_alt;
    uint32_t off_pu_timer;
    uint32_t off_sbctrl_norm;
    uint32_t off_sbctrl_map;
    uint32_t off_sbctrl_active;
    uint32_t off_bar_timedata;
    uint32_t off_bar_norm_ampm;
    uint32_t off_bar_map_ampm;
    uint32_t off_map_ampm_cache;
    uint32_t off_sc_optlist;
    uint32_t off_bc2_list;
    uint32_t split_cmd_id;

    /* 可选 B1203 原生 CPxyVehicle / CPxyKombiInterface 遥测函数与成员偏移（0 表示关闭） */
    uint32_t fn_pxy_veh_get;
    uint32_t fn_pxy_kombi_get;
    uint32_t fn_engtemp_get;
    uint32_t fn_engspeed_get;
    uint32_t fn_fuel_get;
    uint32_t off_pxy_engtemp;
    uint32_t off_pxy_engspeed;
    uint32_t off_pxy_fuel;
    uint32_t off_pxy_carspeed;
    uint32_t fn_fktids_get;
    uint32_t off_pxy_fktids;
    uint32_t off_pxy_dyneng;
} sdata_hmi_profile_t;

void sdata_hmi_profile_init_defaults(sdata_hmi_profile_t *p);
void sdata_hmi_profile_init_b1203_defaults(sdata_hmi_profile_t *p);
void sdata_hmi_profile_load_builtin_b0909(sdata_hmi_profile_t *p);
void sdata_hmi_profile_load_builtin_b1203(sdata_hmi_profile_t *p);
void sdata_hmi_profile_load_builtin_b1203_b105(sdata_hmi_profile_t *p);
void sdata_hmi_profile_load_builtin_b1009(sdata_hmi_profile_t *p);
int  sdata_hmi_profile_validate(const sdata_hmi_profile_t *p);
int  sdata_hmi_profile_matches_syms(const sdata_hmi_profile_t *p, const uint32_t syms11[SDATA_HMI_SYM_COUNT]);
int  sdata_hmi_profile_parse_and_match(const char *text, size_t len,
                                       const uint32_t syms11[SDATA_HMI_SYM_COUNT],
                                       sdata_hmi_profile_t *out);
int  sdata_hmi_profile_load_matching_file(const char *path,
                                          const uint32_t syms11[SDATA_HMI_SYM_COUNT],
                                          sdata_hmi_profile_t *out);

#ifdef __cplusplus
}
#endif

#endif /* SDATA_HMI_PROFILE_H */
