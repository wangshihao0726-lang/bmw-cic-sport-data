/*
 * 通用 BMW CIC HmiMain 固件 Profile 流式解析、安全对齐校验与内置 B0909 配置实现。
 */
#include "sdata/hmi_profile.h"
#include "sdata/math_u32.h"
#include "sdata/statusbar_b0909.h"
#include <string.h>

#if defined(__STDC_HOSTED__) && (__STDC_HOSTED__ == 0)
/* QNX 6.3.2 SH-4 freestanding 仅使用 libc.so.2 白名单导出符号 fopen/fread/fclose */
typedef struct sdata_qnx_file sdata_prof_file_t;
extern sdata_prof_file_t *fopen(const char *path, const char *mode);
extern size_t             fread(void *ptr, size_t size, size_t nmemb, sdata_prof_file_t *stream);
extern int                fclose(sdata_prof_file_t *stream);
#else
#include <stdio.h>
typedef FILE sdata_prof_file_t;
#endif

void sdata_hmi_profile_init_defaults(sdata_hmi_profile_t *p)
{
    if (!p) return;
    memset(p, 0, sizeof(*p));
    sdata_str_copy(p->name, sizeof(p->name), "default");
    p->hmi_arch            = SDATA_HMI_ARCH_B0909;

    p->ztv_cgfxlabel_words = 43u;
    p->vt_lbl_settext      = 23u;
    p->vt_lbl_gettext      = 28u;
    p->vt_list_isvis1      = 10u;
    p->vt_list_isvis2      = 24u;
    p->vt_list_lock        = 54u;
    p->vt_list_settext     = 59u;
    p->vt_list_findcmd     = 76u;

    p->off_app_conn        = 68u;
    p->off_conn_msgr       = 136u;
    p->off_msgr_pu         = 24u;
    p->off_pu_timer        = 680u;
    p->off_sc_optlist      = 56u;
    p->off_bc2_list        = 72u;
    p->split_cmd_id        = 12u;
}

void sdata_hmi_profile_init_b1203_defaults(sdata_hmi_profile_t *p)
{
    if (!p) return;
    memset(p, 0, sizeof(*p));
    sdata_str_copy(p->name, sizeof(p->name), "default-b1203");
    p->hmi_arch             = SDATA_HMI_ARCH_B1203;

    p->ztv_cgfxlabel_words  = SDATA_B1203_ZTV_CGFXLABEL_WORDS;
    p->ztv_bar_normal_words = SDATA_B1203_ZTV_BAR_NORMAL_WORDS;
    p->ztv_bar_map_words    = SDATA_B1203_ZTV_BAR_MAP_WORDS;
    p->vt_bar_init          = SDATA_B1203_VT_BAR_INIT;
    p->vt_bar_update        = SDATA_B1203_VT_BAR_UPDATE;
    p->vt_comp_getpeer      = SDATA_B1203_VT_COMP_GETPEER;
    p->vt_list_isvis1       = SDATA_B1203_VT_LIST_ISVIS1;
    p->vt_list_isvis2       = SDATA_B1203_VT_LIST_ISVIS2;
    p->vt_list_lock         = SDATA_B1203_VT_LIST_LOCK;
    p->vt_list_settext      = SDATA_B1203_VT_LIST_SETTEXT;
    p->vt_list_findcmd      = SDATA_B1203_VT_LIST_FINDCMD;

    p->off_app_conn         = SDATA_B1203_OFF_APP_CONN;
    p->off_conn_adapter     = SDATA_B1203_OFF_CONN_ADAPTER;
    p->off_conn_msgr        = SDATA_B1203_OFF_ADAPTER_MSGR;
    p->off_msgr_pu          = SDATA_B1203_OFF_MSGR_PU;
    p->off_msgr_pu_alt      = SDATA_B1203_OFF_MSGR_PU_ALT;
    p->off_pu_timer         = SDATA_B1203_OFF_PU_TIMER;
    p->off_sbctrl_norm      = SDATA_B1203_OFF_SBCTRL_NORM;
    p->off_sbctrl_map       = SDATA_B1203_OFF_SBCTRL_MAP;
    p->off_sbctrl_active    = SDATA_B1203_OFF_SBCTRL_ACTIVE;
    p->off_bar_timedata     = SDATA_B1203_OFF_BAR_TIMEDATA;
    p->off_bar_norm_ampm    = SDATA_B1203_OFF_BAR_NORM_AMPM;
    p->off_bar_map_ampm     = SDATA_B1203_OFF_BAR_MAP_AMPM;
    p->off_map_ampm_cache   = SDATA_B1203_OFF_MAP_AMPM_CACHE;
    p->off_sc_optlist       = SDATA_B1203_OFF_SC_OPTLIST;
    p->off_bc2_list         = SDATA_B1203_OFF_BC2_LIST;
    p->split_cmd_id         = SDATA_B1203_SPLIT_CMD_ID;

    p->off_pxy_engtemp      = SDATA_B1203_OFF_PXY_ENGTEMP;
    p->off_pxy_engspeed     = SDATA_B1203_OFF_PXY_ENGSPEED;
    p->off_pxy_fuel         = SDATA_B1203_OFF_PXY_FUEL;
    p->off_pxy_carspeed     = SDATA_B1203_OFF_PXY_CARSPEED;
    p->off_pxy_fktids       = SDATA_B1203_OFF_PXY_FKTIDS;
    p->off_pxy_dyneng       = SDATA_B1203_OFF_PXY_DYNENG;
}

void sdata_hmi_profile_load_builtin_b0909(sdata_hmi_profile_t *p)
{
    if (!p) return;
    sdata_hmi_profile_init_defaults(p);
    sdata_str_copy(p->name, sizeof(p->name), "B0909-500-0920E-Build84");

    p->sym_active_statusbar = SDATA_B0909_SYM_ACTIVE_STATUSBAR;
    p->sym_time_ampm_lbl    = SDATA_B0909_SYM_TIME_AMPM_LBL;
    p->sym_navi_ampm_lbl    = SDATA_B0909_SYM_NAVI_AMPM_LBL;
    p->sym_ctrl_dir         = SDATA_B0909_SYM_CTRL_DIR;
    p->ztv_cgfxlabel        = SDATA_B0909_ZTV_CGFXLABEL;
    p->ztv_chmilist         = SDATA_B0909_ZTV_CHMILIST;
    p->ztv_bc2_ctrl         = SDATA_B0909_ZTV_BC2_CTRL;
    p->ztv_splitscreen_ctrl = SDATA_B0909_ZTV_SPLITSCREEN_CTRL;
    p->ztv_local_conn       = SDATA_B0909_ZTV_LOCAL_CONN;
    p->ztv_local_msgr       = SDATA_B0909_ZTV_LOCAL_MSGR;
    p->ztv_chmitimer        = SDATA_B0909_ZTV_CHMITIMER;

    p->fn_hmistr_ctor       = SDATA_B0909_FN_HMISTR_CTOR;
    p->fn_hmistr_reserve    = SDATA_B0909_FN_HMISTR_RESERVE;
    p->fn_hmistr_commit     = SDATA_B0909_FN_HMISTR_COMMIT;
    p->fn_hmistr_isempty    = SDATA_B0909_FN_HMISTR_ISEMPTY;
    p->fn_hmistr_dtor       = SDATA_B0909_FN_HMISTR_DTOR;
    p->fn_bar_repos_time    = SDATA_B0909_FN_BAR_REPOS_TIME;
    p->fn_bar_trigger_upd   = SDATA_B0909_FN_BAR_TRIGGER_UPD;
    p->fn_timer_set         = SDATA_B0909_FN_TIMER_SET;
    p->fn_timer_kill        = SDATA_B0909_FN_TIMER_KILL;
    p->fn_astr_ctor         = SDATA_B0909_FN_ASTR_CTOR;
    p->fn_astr_dtor         = SDATA_B0909_FN_ASTR_DTOR;
    p->fn_ctrldir_find      = SDATA_B0909_FN_CTRLDIR_FIND;

    p->fn_cgfxlabel_settext = SDATA_B0909_FN_CGFXLABEL_SETTEXT;
    p->fn_list_find_cmd     = SDATA_B0909_FN_LIST_FIND_CMD;
    p->fn_list_set_text     = SDATA_B0909_FN_LIST_SET_TEXT;
    p->fn_listlock_ctor     = SDATA_B0909_FN_LISTLOCK_CTOR;
    p->fn_listlock_dtor     = SDATA_B0909_FN_LISTLOCK_DTOR;

    p->ztv_cgfxlabel_words  = SDATA_B0909_ZTV_CGFXLABEL_WORDS;
}

void sdata_hmi_profile_load_builtin_b1203(sdata_hmi_profile_t *p)
{
    if (!p) return;
    sdata_hmi_profile_init_b1203_defaults(p);
    sdata_str_copy(p->name, sizeof(p->name), "B1203-490-1143A-Build72");

    p->sym_active_statusbar = SDATA_B1203_ZTV_STATUSBAR_CTRL;
    p->sym_time_ampm_lbl    = SDATA_B1203_ZTV_STATUSBAR_NORMAL;
    p->sym_navi_ampm_lbl    = SDATA_B1203_ZTV_STATUSBAR_MAP;
    p->sym_ctrl_dir         = SDATA_B1203_SYM_CTRL_DIR;
    p->ztv_cgfxlabel        = SDATA_B1203_ZTV_CGFXLABEL;
    p->ztv_chmilist         = SDATA_B1203_ZTV_CHMILIST;
    p->ztv_bc2_ctrl         = SDATA_B1203_ZTV_BC2_CTRL;
    p->ztv_splitscreen_ctrl = SDATA_B1203_ZTV_SPLITSCREEN_CTRL;
    p->ztv_local_conn       = SDATA_B1203_ZTV_LOCAL_CONN;
    p->ztv_local_msgr       = SDATA_B1203_ZTV_GEN_MSGR;
    p->ztv_chmitimer        = SDATA_B1203_ZTV_CHMITIMER;
    p->ztv_comm_adapter     = SDATA_B1203_ZTV_COMM_ADAPTER;

    p->fn_hmistr_ctor       = SDATA_B1203_FN_HMISTR_CTOR;
    p->fn_hmistr_isempty    = SDATA_B1203_FN_HMISTR_ISEMPTY;
    p->fn_hmistr_dtor       = SDATA_B1203_FN_HMISTR_DTOR;
    p->fn_hmistr_assign_utf16 = SDATA_B1203_FN_HMISTR_ASSIGN_U16;
    p->fn_bar_repos_time    = SDATA_B1203_FN_BAR_NORMAL_UPD;
    p->fn_bar_map_upd_time  = SDATA_B1203_FN_BAR_MAP_UPD;
    p->fn_bar_trigger_upd   = SDATA_B1203_FN_BAR_TRIGGER_UPD;
    p->fn_timer_set         = SDATA_B1203_FN_TIMER_SET;
    p->fn_timer_kill        = SDATA_B1203_FN_TIMER_KILL;
    p->fn_astr_ctor         = SDATA_B1203_FN_ASTR_CTOR;
    p->fn_astr_dtor         = SDATA_B1203_FN_ASTR_DTOR;
    p->fn_ctrldir_find      = SDATA_B1203_FN_CTRLDIR_FIND;
    p->fn_listcell_ctor     = SDATA_B1203_FN_LISTCELL_CTOR;
    p->fn_listcell_dtor     = SDATA_B1203_FN_LISTCELL_DTOR;

    p->fn_list_find_cmd     = SDATA_B1203_FN_LIST_FIND_CMD;
    p->fn_list_set_text     = SDATA_B1203_FN_LIST_SET_TEXT;
    p->fn_listlock_ctor     = SDATA_B1203_FN_LISTLOCK_CTOR;
    p->fn_listlock_dtor     = SDATA_B1203_FN_LISTLOCK_DTOR;

    p->fn_pxy_veh_get       = SDATA_B1203_FN_PXY_VEH_GET;
    p->fn_pxy_kombi_get     = SDATA_B1203_FN_PXY_KOMBI_GET;
    p->fn_engtemp_get       = SDATA_B1203_FN_ENGTEMP_GET;
    p->fn_engspeed_get      = SDATA_B1203_FN_ENGSPEED_GET;
    p->fn_fuel_get          = SDATA_B1203_FN_FUEL_GET;
    p->fn_fktids_get        = SDATA_B1203_FN_FKTIDS_GET;
}

void sdata_hmi_profile_load_builtin_b1203_b105(sdata_hmi_profile_t *p)
{
    if (!p) return;
    sdata_hmi_profile_init_b1203_defaults(p);
    sdata_str_copy(p->name, sizeof(p->name), "B1203-490-1215A-Build105");

    p->sym_active_statusbar   = SDATA_B1203_B105_ZTV_STATUSBAR_CTRL;
    p->sym_time_ampm_lbl      = SDATA_B1203_B105_ZTV_STATUSBAR_NORMAL;
    p->sym_navi_ampm_lbl      = SDATA_B1203_B105_ZTV_STATUSBAR_MAP;
    p->sym_ctrl_dir           = SDATA_B1203_B105_SYM_CTRL_DIR;
    p->ztv_cgfxlabel          = SDATA_B1203_B105_ZTV_CGFXLABEL;
    p->ztv_chmilist           = SDATA_B1203_B105_ZTV_CHMILIST;
    p->ztv_bc2_ctrl           = SDATA_B1203_B105_ZTV_BC2_CTRL;
    p->ztv_splitscreen_ctrl   = SDATA_B1203_B105_ZTV_SPLITSCREEN_CTRL;
    p->ztv_local_conn         = SDATA_B1203_B105_ZTV_LOCAL_CONN;
    p->ztv_local_msgr         = SDATA_B1203_B105_ZTV_GEN_MSGR;
    p->ztv_chmitimer          = SDATA_B1203_B105_ZTV_CHMITIMER;
    p->ztv_comm_adapter       = SDATA_B1203_B105_ZTV_COMM_ADAPTER;

    p->fn_hmistr_ctor         = SDATA_B1203_B105_FN_HMISTR_CTOR;
    p->fn_hmistr_isempty      = SDATA_B1203_B105_FN_HMISTR_ISEMPTY;
    p->fn_hmistr_dtor         = SDATA_B1203_B105_FN_HMISTR_DTOR;
    p->fn_hmistr_assign_utf16 = SDATA_B1203_B105_FN_HMISTR_ASSIGN_U16;
    p->fn_bar_repos_time      = SDATA_B1203_B105_FN_BAR_NORMAL_UPD;
    p->fn_bar_map_upd_time    = SDATA_B1203_B105_FN_BAR_MAP_UPD;
    p->fn_bar_trigger_upd     = SDATA_B1203_B105_FN_BAR_TRIGGER_UPD;
    p->fn_timer_set           = SDATA_B1203_B105_FN_TIMER_SET;
    p->fn_timer_kill          = SDATA_B1203_B105_FN_TIMER_KILL;
    p->fn_astr_ctor           = SDATA_B1203_B105_FN_ASTR_CTOR;
    p->fn_astr_dtor           = SDATA_B1203_B105_FN_ASTR_DTOR;
    p->fn_ctrldir_find        = SDATA_B1203_B105_FN_CTRLDIR_FIND;
    p->fn_listcell_ctor       = SDATA_B1203_B105_FN_LISTCELL_CTOR;
    p->fn_listcell_dtor       = SDATA_B1203_B105_FN_LISTCELL_DTOR;

    p->fn_list_find_cmd       = SDATA_B1203_B105_FN_LIST_FIND_CMD;
    p->fn_list_set_text       = SDATA_B1203_B105_FN_LIST_SET_TEXT;
    p->fn_listlock_ctor       = SDATA_B1203_B105_FN_LISTLOCK_CTOR;
    p->fn_listlock_dtor       = SDATA_B1203_B105_FN_LISTLOCK_DTOR;

    p->fn_pxy_veh_get         = SDATA_B1203_B105_FN_PXY_VEH_GET;
    p->fn_pxy_kombi_get       = SDATA_B1203_B105_FN_PXY_KOMBI_GET;
    p->fn_engtemp_get         = SDATA_B1203_B105_FN_ENGTEMP_GET;
    p->fn_engspeed_get        = SDATA_B1203_B105_FN_ENGSPEED_GET;
    p->fn_fuel_get            = SDATA_B1203_B105_FN_FUEL_GET;
    p->fn_fktids_get          = SDATA_B1203_B105_FN_FKTIDS_GET;
}

void sdata_hmi_profile_load_builtin_b1009(sdata_hmi_profile_t *p)
{
    if (!p) return;
    sdata_hmi_profile_init_b1203_defaults(p);
    sdata_str_copy(p->name, sizeof(p->name), "B1009-500-1023AJ-Build100");

    p->sym_active_statusbar   = SDATA_B1009_ZTV_STATUSBAR_CTRL;
    p->sym_time_ampm_lbl      = SDATA_B1009_ZTV_STATUSBAR_NORMAL;
    p->sym_navi_ampm_lbl      = SDATA_B1009_ZTV_STATUSBAR_MAP;
    p->sym_ctrl_dir           = SDATA_B1009_SYM_CTRL_DIR;
    p->ztv_cgfxlabel          = SDATA_B1009_ZTV_CGFXLABEL;
    p->ztv_chmilist           = SDATA_B1009_ZTV_CHMILIST;
    p->ztv_bc2_ctrl           = SDATA_B1009_ZTV_BC2_CTRL;
    p->ztv_splitscreen_ctrl   = SDATA_B1009_ZTV_SPLITSCREEN_CTRL;
    p->ztv_local_conn         = SDATA_B1009_ZTV_LOCAL_CONN;
    p->ztv_local_msgr         = SDATA_B1009_ZTV_GEN_MSGR;
    p->ztv_chmitimer          = SDATA_B1009_ZTV_CHMITIMER;
    p->ztv_comm_adapter       = SDATA_B1009_ZTV_COMM_ADAPTER;

    p->fn_hmistr_ctor         = SDATA_B1009_FN_HMISTR_CTOR;
    p->fn_hmistr_isempty      = SDATA_B1009_FN_HMISTR_ISEMPTY;
    p->fn_hmistr_dtor         = SDATA_B1009_FN_HMISTR_DTOR;
    p->fn_hmistr_assign_utf16 = SDATA_B1009_FN_HMISTR_ASSIGN_U16;
    p->fn_bar_repos_time      = SDATA_B1009_FN_BAR_NORMAL_UPD;
    p->fn_bar_map_upd_time    = SDATA_B1009_FN_BAR_MAP_UPD;
    p->fn_bar_trigger_upd     = SDATA_B1009_FN_BAR_TRIGGER_UPD;
    p->fn_timer_set           = SDATA_B1009_FN_TIMER_SET;
    p->fn_timer_kill          = SDATA_B1009_FN_TIMER_KILL;
    p->fn_astr_ctor           = SDATA_B1009_FN_ASTR_CTOR;
    p->fn_astr_dtor           = SDATA_B1009_FN_ASTR_DTOR;
    p->fn_ctrldir_find        = SDATA_B1009_FN_CTRLDIR_FIND;
    p->fn_listcell_ctor       = SDATA_B1009_FN_LISTCELL_CTOR;
    p->fn_listcell_dtor       = SDATA_B1009_FN_LISTCELL_DTOR;

    p->fn_list_find_cmd       = SDATA_B1009_FN_LIST_FIND_CMD;
    p->fn_list_set_text       = SDATA_B1009_FN_LIST_SET_TEXT;
    p->fn_listlock_ctor       = SDATA_B1009_FN_LISTLOCK_CTOR;
    p->fn_listlock_dtor       = SDATA_B1009_FN_LISTLOCK_DTOR;

    p->off_conn_msgr          = SDATA_B1009_OFF_ADAPTER_MSGR;
    p->off_pu_timer           = SDATA_B1009_OFF_PU_TIMER;
    p->off_sbctrl_norm        = SDATA_B1009_OFF_SBCTRL_NORM;
    p->off_sbctrl_map         = SDATA_B1009_OFF_SBCTRL_MAP;
    p->off_sbctrl_active      = SDATA_B1009_OFF_SBCTRL_ACTIVE;
    p->off_sc_optlist         = SDATA_B1009_OFF_SC_OPTLIST;
    p->off_bc2_list           = SDATA_B1009_OFF_BC2_LIST;

    p->fn_pxy_veh_get         = SDATA_B1009_FN_PXY_VEH_GET;
    p->fn_pxy_kombi_get       = SDATA_B1009_FN_PXY_KOMBI_GET;
    p->fn_engtemp_get         = SDATA_B1009_FN_ENGTEMP_GET;
    p->fn_engspeed_get        = SDATA_B1009_FN_ENGSPEED_GET;
    p->fn_fuel_get            = SDATA_B1009_FN_FUEL_GET;
    p->fn_fktids_get          = SDATA_B1009_FN_FKTIDS_GET;
    p->off_pxy_engtemp        = SDATA_B1009_OFF_PXY_ENGTEMP;
    p->off_pxy_engspeed       = SDATA_B1009_OFF_PXY_ENGSPEED;
    p->off_pxy_carspeed       = SDATA_B1009_OFF_PXY_CARSPEED;
    p->off_pxy_fuel           = SDATA_B1009_OFF_PXY_FUEL;
    p->off_pxy_fktids         = SDATA_B1009_OFF_PXY_FKTIDS;
    p->off_pxy_dyneng         = SDATA_B1009_OFF_PXY_DYNENG;
}

static int valid_sym_addr(uint32_t addr)
{
    /* SH-4 全局符号与虚表对象必须非零且 4 字节对齐 */
    return (addr != 0u && (addr & 3u) == 0u) ? 1 : 0;
}

static int valid_req_fn_addr(uint32_t addr)
{
    /* SH-4 指令定长 16-bit，所有函数入口必须非零且 2 字节对齐 */
    return (addr != 0u && (addr & 1u) == 0u) ? 1 : 0;
}

static int valid_opt_fn_addr(uint32_t addr)
{
    return (addr == 0u || (addr & 1u) == 0u) ? 1 : 0;
}

static int valid_obj_off(uint32_t off)
{
    /* SH-4 指针成员读写 (mov.l) 必须 4 字节对齐且处于合理结构体上界内 */
    return ((off & 3u) == 0u && off <= SDATA_HMI_MAX_OFF) ? 1 : 0;
}

static int valid_opt_pxy_off(uint32_t off)
{
    /* 大型服务代理对象（如 CPxyVehicle 超过 20 KB）子对象偏移允许 0 或 <= 0x10000 且 4B 对齐 */
    return (off == 0u || ((off & 3u) == 0u && off <= 0x10000u)) ? 1 : 0;
}

int sdata_hmi_profile_validate(const sdata_hmi_profile_t *p)
{
    if (!p) return 0;
    if (!valid_sym_addr(p->sym_active_statusbar) ||
        !valid_sym_addr(p->sym_time_ampm_lbl) ||
        !valid_sym_addr(p->sym_navi_ampm_lbl) ||
        !valid_sym_addr(p->sym_ctrl_dir) ||
        !valid_sym_addr(p->ztv_cgfxlabel) ||
        !valid_sym_addr(p->ztv_chmilist) ||
        !valid_sym_addr(p->ztv_bc2_ctrl) ||
        !valid_sym_addr(p->ztv_splitscreen_ctrl) ||
        !valid_sym_addr(p->ztv_local_conn) ||
        !valid_sym_addr(p->ztv_local_msgr) ||
        !valid_sym_addr(p->ztv_chmitimer)) {
        return 0;
    }
    if (!valid_req_fn_addr(p->fn_hmistr_ctor) ||
        !valid_req_fn_addr(p->fn_hmistr_isempty) ||
        !valid_req_fn_addr(p->fn_hmistr_dtor) ||
        !valid_req_fn_addr(p->fn_bar_repos_time) ||
        !valid_req_fn_addr(p->fn_bar_trigger_upd) ||
        !valid_req_fn_addr(p->fn_timer_set) ||
        !valid_req_fn_addr(p->fn_timer_kill) ||
        !valid_req_fn_addr(p->fn_astr_ctor) ||
        !valid_req_fn_addr(p->fn_astr_dtor) ||
        !valid_req_fn_addr(p->fn_ctrldir_find)) {
        return 0;
    }
    if (!valid_opt_fn_addr(p->fn_cgfxlabel_settext) ||
        !valid_opt_fn_addr(p->fn_list_find_cmd) ||
        !valid_opt_fn_addr(p->fn_list_set_text) ||
        !valid_opt_fn_addr(p->fn_listlock_ctor) ||
        !valid_opt_fn_addr(p->fn_listlock_dtor) ||
        !valid_opt_fn_addr(p->fn_pxy_veh_get) ||
        !valid_opt_fn_addr(p->fn_pxy_kombi_get) ||
        !valid_opt_fn_addr(p->fn_engtemp_get) ||
        !valid_opt_fn_addr(p->fn_engspeed_get) ||
        !valid_opt_fn_addr(p->fn_fuel_get) ||
        !valid_opt_fn_addr(p->fn_fktids_get)) {
        return 0;
    }
    if (!valid_opt_pxy_off(p->off_pxy_engtemp) ||
        !valid_opt_pxy_off(p->off_pxy_engspeed) ||
        !valid_opt_pxy_off(p->off_pxy_fuel) ||
        !valid_opt_pxy_off(p->off_pxy_carspeed) ||
        !valid_opt_pxy_off(p->off_pxy_fktids) ||
        !valid_opt_pxy_off(p->off_pxy_dyneng)) {
        return 0;
    }
    if (p->vt_list_isvis1 == 0u || p->vt_list_isvis1 > 128u ||
        p->vt_list_isvis2 == 0u || p->vt_list_isvis2 > 128u ||
        p->vt_list_lock   == 0u || p->vt_list_lock   > 128u ||
        p->vt_list_settext == 0u || p->vt_list_settext > 128u ||
        p->vt_list_findcmd == 0u || p->vt_list_findcmd > 128u) {
        return 0;
    }
    if (!valid_obj_off(p->off_app_conn) ||
        !valid_obj_off(p->off_conn_msgr) ||
        !valid_obj_off(p->off_msgr_pu) ||
        !valid_obj_off(p->off_pu_timer) ||
        !valid_obj_off(p->off_sc_optlist) ||
        !valid_obj_off(p->off_bc2_list)) {
        return 0;
    }
    if (p->split_cmd_id == 0u || p->split_cmd_id > 255u) {
        return 0;
    }

    if (p->hmi_arch == SDATA_HMI_ARCH_B0909) {
        if (!valid_req_fn_addr(p->fn_hmistr_reserve) ||
            !valid_req_fn_addr(p->fn_hmistr_commit)) {
            return 0;
        }
        if (p->ztv_cgfxlabel_words < 32u || p->ztv_cgfxlabel_words > SDATA_ZTV_LBL_MAX_WORDS) {
            return 0;
        }
        if (p->vt_lbl_settext == 0u || p->vt_lbl_gettext == 0u ||
            p->vt_lbl_settext == p->vt_lbl_gettext ||
            p->vt_lbl_settext + 2u >= p->ztv_cgfxlabel_words ||
            p->vt_lbl_gettext + 2u >= p->ztv_cgfxlabel_words) {
            return 0;
        }
        return 1;
    }

    if (p->hmi_arch == SDATA_HMI_ARCH_B1203) {
        if (!valid_sym_addr(p->ztv_comm_adapter)) {
            return 0;
        }
        if (!valid_req_fn_addr(p->fn_hmistr_assign_utf16) ||
            !valid_req_fn_addr(p->fn_bar_map_upd_time) ||
            !valid_req_fn_addr(p->fn_listcell_ctor) ||
            !valid_req_fn_addr(p->fn_listcell_dtor)) {
            return 0;
        }
        if (p->ztv_cgfxlabel_words < 16u || p->ztv_cgfxlabel_words > SDATA_ZTV_LBL_MAX_WORDS) {
            return 0;
        }
        if (p->ztv_bar_normal_words < 30u || p->ztv_bar_normal_words > SDATA_ZTV_LBL_MAX_WORDS ||
            p->ztv_bar_map_words    < 30u || p->ztv_bar_map_words    > SDATA_ZTV_LBL_MAX_WORDS) {
            return 0;
        }
        if (p->vt_bar_init == 0u || p->vt_bar_update == 0u ||
            p->vt_bar_init == p->vt_bar_update ||
            p->vt_bar_init   + 2u >= p->ztv_bar_normal_words ||
            p->vt_bar_update + 2u >= p->ztv_bar_normal_words ||
            p->vt_bar_init   + 2u >= p->ztv_bar_map_words ||
            p->vt_bar_update + 2u >= p->ztv_bar_map_words) {
            return 0;
        }
        if (p->vt_comp_getpeer == 0u || p->vt_comp_getpeer > 128u) {
            return 0;
        }
        if (!valid_obj_off(p->off_conn_adapter) ||
            !valid_obj_off(p->off_msgr_pu_alt) ||
            !valid_obj_off(p->off_sbctrl_norm) ||
            !valid_obj_off(p->off_sbctrl_map) ||
            !valid_obj_off(p->off_sbctrl_active) ||
            !valid_obj_off(p->off_bar_timedata) ||
            !valid_obj_off(p->off_bar_norm_ampm) ||
            !valid_obj_off(p->off_bar_map_ampm) ||
            !valid_obj_off(p->off_map_ampm_cache)) {
            return 0;
        }
        return 1;
    }

    return 0;
}

int sdata_hmi_profile_matches_syms(const sdata_hmi_profile_t *p, const uint32_t syms11[SDATA_HMI_SYM_COUNT])
{
    if (!p || !syms11) return 0;
    return (p->sym_active_statusbar == syms11[0] &&
            p->sym_time_ampm_lbl    == syms11[1] &&
            p->sym_navi_ampm_lbl    == syms11[2] &&
            p->sym_ctrl_dir         == syms11[3] &&
            p->ztv_cgfxlabel        == syms11[4] &&
            p->ztv_chmilist         == syms11[5] &&
            p->ztv_bc2_ctrl         == syms11[6] &&
            p->ztv_splitscreen_ctrl == syms11[7] &&
            p->ztv_local_conn       == syms11[8] &&
            p->ztv_local_msgr       == syms11[9] &&
            p->ztv_chmitimer        == syms11[10]) ? 1 : 0;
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

static char *find_eq(char *s)
{
    while (s && *s != '\0') {
        if (*s == '=') return s;
        ++s;
    }
    return (char *)0;
}

static void strip_inline_comment(char *s)
{
    if (!s) return;
    while (*s != '\0') {
        if (*s == '#' || *s == ';') {
            *s = '\0';
            return;
        }
        ++s;
    }
}

static int parse_dec_u32_strict(const char *s, uint32_t *out)
{
    uint32_t acc = 0u;
    size_t digits = 0u;
    if (!s || !out) return -1;
    while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
    while (*s >= '0' && *s <= '9') {
        uint32_t d = (uint32_t)(*s - '0');
        if (acc > 429496729u || (acc == 429496729u && d > 5u)) return -1;
        acc = acc * 10u + d;
        ++digits;
        ++s;
    }
    while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
    if (digits == 0u || *s != '\0') return -1;
    *out = acc;
    return 0;
}

static int parse_u32_auto(const char *val, uint32_t *out)
{
    if (!val || !out || val[0] == '\0') return -1;
    if (val[0] == '0' && (val[1] == 'x' || val[1] == 'X')) {
        return sdata_parse_hex_u32(val, out);
    }
    return parse_dec_u32_strict(val, out);
}

static int is_metadata_key(const char *key)
{
    return (sdata_str_eq(key, "build") || sdata_str_eq(key, "sha256") ||
            sdata_str_eq(key, "notes") || sdata_str_eq(key, "author")) ? 1 : 0;
}

static int apply_kv(sdata_hmi_profile_t *p, const char *key, const char *val, int is_first_kv)
{
    uint32_t u = 0u;
    if (sdata_str_eq(key, "name")) {
        sdata_str_copy(p->name, sizeof(p->name), val);
        return 0;
    }
    if (sdata_str_eq(key, "arch")) {
        char saved_name[sizeof(p->name)];
        sdata_str_copy(saved_name, sizeof(saved_name), p->name);
        if (sdata_str_eq(val, "b1203") || sdata_str_eq(val, "B1203")) {
            if (is_first_kv) {
                sdata_hmi_profile_init_b1203_defaults(p);
                sdata_str_copy(p->name, sizeof(p->name), saved_name);
            } else {
                p->hmi_arch = SDATA_HMI_ARCH_B1203;
            }
            return 0;
        }
        if (sdata_str_eq(val, "b0909") || sdata_str_eq(val, "B0909")) {
            if (is_first_kv) {
                sdata_hmi_profile_init_defaults(p);
                sdata_str_copy(p->name, sizeof(p->name), saved_name);
            } else {
                p->hmi_arch = SDATA_HMI_ARCH_B0909;
            }
            return 0;
        }
        return -1;
    }
    if (is_metadata_key(key)) {
        return 0;
    }

    if (sdata_str_eq(key, "sym_active_statusbar") || sdata_str_eq(key, "ztv_statusbar_ctrl"))   { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->sym_active_statusbar = u; return 0; }
    if (sdata_str_eq(key, "sym_time_ampm_lbl")    || sdata_str_eq(key, "ztv_statusbar_normal")) { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->sym_time_ampm_lbl = u; return 0; }
    if (sdata_str_eq(key, "sym_navi_ampm_lbl")    || sdata_str_eq(key, "ztv_statusbar_map"))    { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->sym_navi_ampm_lbl = u; return 0; }
    if (sdata_str_eq(key, "sym_ctrl_dir"))         { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->sym_ctrl_dir = u; return 0; }
    if (sdata_str_eq(key, "ztv_cgfxlabel"))        { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->ztv_cgfxlabel = u; return 0; }
    if (sdata_str_eq(key, "ztv_chmilist"))         { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->ztv_chmilist = u; return 0; }
    if (sdata_str_eq(key, "ztv_bc2_ctrl"))         { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->ztv_bc2_ctrl = u; return 0; }
    if (sdata_str_eq(key, "ztv_splitscreen_ctrl")) { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->ztv_splitscreen_ctrl = u; return 0; }
    if (sdata_str_eq(key, "ztv_local_conn"))       { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->ztv_local_conn = u; return 0; }
    if (sdata_str_eq(key, "ztv_local_msgr")       || sdata_str_eq(key, "ztv_gen_msgr"))         { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->ztv_local_msgr = u; return 0; }
    if (sdata_str_eq(key, "ztv_chmitimer"))        { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->ztv_chmitimer = u; return 0; }
    if (sdata_str_eq(key, "ztv_comm_adapter"))     { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->ztv_comm_adapter = u; return 0; }

    if (sdata_str_eq(key, "fn_hmistr_ctor"))       { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_hmistr_ctor = u; return 0; }
    if (sdata_str_eq(key, "fn_hmistr_reserve"))    { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_hmistr_reserve = u; return 0; }
    if (sdata_str_eq(key, "fn_hmistr_commit"))     { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_hmistr_commit = u; return 0; }
    if (sdata_str_eq(key, "fn_hmistr_isempty"))    { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_hmistr_isempty = u; return 0; }
    if (sdata_str_eq(key, "fn_hmistr_dtor"))       { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_hmistr_dtor = u; return 0; }
    if (sdata_str_eq(key, "fn_hmistr_assign_utf16")) { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_hmistr_assign_utf16 = u; return 0; }
    if (sdata_str_eq(key, "fn_bar_repos_time")    || sdata_str_eq(key, "fn_bar_normal_upd_time")) { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_bar_repos_time = u; return 0; }
    if (sdata_str_eq(key, "fn_bar_map_upd_time"))  { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_bar_map_upd_time = u; return 0; }
    if (sdata_str_eq(key, "fn_bar_trigger_upd"))   { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_bar_trigger_upd = u; return 0; }
    if (sdata_str_eq(key, "fn_timer_set"))         { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_timer_set = u; return 0; }
    if (sdata_str_eq(key, "fn_timer_kill"))        { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_timer_kill = u; return 0; }
    if (sdata_str_eq(key, "fn_astr_ctor"))         { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_astr_ctor = u; return 0; }
    if (sdata_str_eq(key, "fn_astr_dtor"))         { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_astr_dtor = u; return 0; }
    if (sdata_str_eq(key, "fn_ctrldir_find"))      { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_ctrldir_find = u; return 0; }
    if (sdata_str_eq(key, "fn_listcell_ctor"))     { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_listcell_ctor = u; return 0; }
    if (sdata_str_eq(key, "fn_listcell_dtor"))     { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_listcell_dtor = u; return 0; }

    if (sdata_str_eq(key, "fn_cgfxlabel_settext")) { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_cgfxlabel_settext = u; return 0; }
    if (sdata_str_eq(key, "fn_list_find_cmd"))     { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_list_find_cmd = u; return 0; }
    if (sdata_str_eq(key, "fn_list_set_text"))     { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_list_set_text = u; return 0; }
    if (sdata_str_eq(key, "fn_listlock_ctor"))     { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_listlock_ctor = u; return 0; }
    if (sdata_str_eq(key, "fn_listlock_dtor"))     { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_listlock_dtor = u; return 0; }

    if (sdata_str_eq(key, "ztv_cgfxlabel_words"))  { if (parse_u32_auto(val, &u) != 0) return -1; p->ztv_cgfxlabel_words = u; return 0; }
    if (sdata_str_eq(key, "ztv_bar_normal_words")) { if (parse_u32_auto(val, &u) != 0) return -1; p->ztv_bar_normal_words = u; return 0; }
    if (sdata_str_eq(key, "ztv_bar_map_words"))    { if (parse_u32_auto(val, &u) != 0) return -1; p->ztv_bar_map_words = u; return 0; }
    if (sdata_str_eq(key, "vt_lbl_settext"))       { if (parse_u32_auto(val, &u) != 0) return -1; p->vt_lbl_settext = u; return 0; }
    if (sdata_str_eq(key, "vt_lbl_gettext"))       { if (parse_u32_auto(val, &u) != 0) return -1; p->vt_lbl_gettext = u; return 0; }
    if (sdata_str_eq(key, "vt_bar_init"))          { if (parse_u32_auto(val, &u) != 0) return -1; p->vt_bar_init = u; return 0; }
    if (sdata_str_eq(key, "vt_bar_update"))        { if (parse_u32_auto(val, &u) != 0) return -1; p->vt_bar_update = u; return 0; }
    if (sdata_str_eq(key, "vt_comp_getpeer"))      { if (parse_u32_auto(val, &u) != 0) return -1; p->vt_comp_getpeer = u; return 0; }
    if (sdata_str_eq(key, "vt_list_isvis1"))       { if (parse_u32_auto(val, &u) != 0) return -1; p->vt_list_isvis1 = u; return 0; }
    if (sdata_str_eq(key, "vt_list_isvis2"))       { if (parse_u32_auto(val, &u) != 0) return -1; p->vt_list_isvis2 = u; return 0; }
    if (sdata_str_eq(key, "vt_list_lock"))         { if (parse_u32_auto(val, &u) != 0) return -1; p->vt_list_lock = u; return 0; }
    if (sdata_str_eq(key, "vt_list_settext"))      { if (parse_u32_auto(val, &u) != 0) return -1; p->vt_list_settext = u; return 0; }
    if (sdata_str_eq(key, "vt_list_findcmd"))      { if (parse_u32_auto(val, &u) != 0) return -1; p->vt_list_findcmd = u; return 0; }

    if (sdata_str_eq(key, "off_app_conn"))         { if (parse_u32_auto(val, &u) != 0) return -1; p->off_app_conn = u; return 0; }
    if (sdata_str_eq(key, "off_conn_adapter"))     { if (parse_u32_auto(val, &u) != 0) return -1; p->off_conn_adapter = u; return 0; }
    if (sdata_str_eq(key, "off_conn_msgr") || sdata_str_eq(key, "off_adapter_msgr")) { if (parse_u32_auto(val, &u) != 0) return -1; p->off_conn_msgr = u; return 0; }
    if (sdata_str_eq(key, "off_msgr_pu"))          { if (parse_u32_auto(val, &u) != 0) return -1; p->off_msgr_pu = u; return 0; }
    if (sdata_str_eq(key, "off_msgr_pu_alt"))      { if (parse_u32_auto(val, &u) != 0) return -1; p->off_msgr_pu_alt = u; return 0; }
    if (sdata_str_eq(key, "off_pu_timer"))         { if (parse_u32_auto(val, &u) != 0) return -1; p->off_pu_timer = u; return 0; }
    if (sdata_str_eq(key, "off_sbctrl_norm"))      { if (parse_u32_auto(val, &u) != 0) return -1; p->off_sbctrl_norm = u; return 0; }
    if (sdata_str_eq(key, "off_sbctrl_map"))       { if (parse_u32_auto(val, &u) != 0) return -1; p->off_sbctrl_map = u; return 0; }
    if (sdata_str_eq(key, "off_sbctrl_active"))    { if (parse_u32_auto(val, &u) != 0) return -1; p->off_sbctrl_active = u; return 0; }
    if (sdata_str_eq(key, "off_bar_timedata"))     { if (parse_u32_auto(val, &u) != 0) return -1; p->off_bar_timedata = u; return 0; }
    if (sdata_str_eq(key, "off_bar_norm_ampm"))    { if (parse_u32_auto(val, &u) != 0) return -1; p->off_bar_norm_ampm = u; return 0; }
    if (sdata_str_eq(key, "off_bar_map_ampm"))     { if (parse_u32_auto(val, &u) != 0) return -1; p->off_bar_map_ampm = u; return 0; }
    if (sdata_str_eq(key, "off_map_ampm_cache"))   { if (parse_u32_auto(val, &u) != 0) return -1; p->off_map_ampm_cache = u; return 0; }
    if (sdata_str_eq(key, "off_sc_optlist"))       { if (parse_u32_auto(val, &u) != 0) return -1; p->off_sc_optlist = u; return 0; }
    if (sdata_str_eq(key, "off_bc2_list"))         { if (parse_u32_auto(val, &u) != 0) return -1; p->off_bc2_list = u; return 0; }
    if (sdata_str_eq(key, "split_cmd_id"))         { if (parse_u32_auto(val, &u) != 0) return -1; p->split_cmd_id = u; return 0; }

    if (sdata_str_eq(key, "fn_pxy_veh_get"))       { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_pxy_veh_get = u; return 0; }
    if (sdata_str_eq(key, "fn_pxy_kombi_get"))     { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_pxy_kombi_get = u; return 0; }
    if (sdata_str_eq(key, "fn_engtemp_get"))       { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_engtemp_get = u; return 0; }
    if (sdata_str_eq(key, "fn_engspeed_get"))      { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_engspeed_get = u; return 0; }
    if (sdata_str_eq(key, "fn_fuel_get"))          { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_fuel_get = u; return 0; }
    if (sdata_str_eq(key, "off_pxy_engtemp"))      { if (parse_u32_auto(val, &u) != 0) return -1; p->off_pxy_engtemp = u; return 0; }
    if (sdata_str_eq(key, "off_pxy_engspeed"))     { if (parse_u32_auto(val, &u) != 0) return -1; p->off_pxy_engspeed = u; return 0; }
    if (sdata_str_eq(key, "off_pxy_fuel"))         { if (parse_u32_auto(val, &u) != 0) return -1; p->off_pxy_fuel = u; return 0; }
    if (sdata_str_eq(key, "off_pxy_carspeed"))     { if (parse_u32_auto(val, &u) != 0) return -1; p->off_pxy_carspeed = u; return 0; }
    if (sdata_str_eq(key, "fn_fktids_get"))        { if (sdata_parse_hex_u32(val, &u) != 0) return -1; p->fn_fktids_get = u; return 0; }
    if (sdata_str_eq(key, "off_pxy_fktids"))       { if (parse_u32_auto(val, &u) != 0) return -1; p->off_pxy_fktids = u; return 0; }
    if (sdata_str_eq(key, "off_pxy_dyneng"))       { if (parse_u32_auto(val, &u) != 0) return -1; p->off_pxy_dyneng = u; return 0; }

    /* 未知键忽略以保持前向兼容 */
    return 0;
}

static int section_matches(const sdata_hmi_profile_t *cur, int sec_bad,
                           const uint32_t syms11[SDATA_HMI_SYM_COUNT])
{
    if (sec_bad) return 0;
    if (!sdata_hmi_profile_validate(cur)) return 0;
    if (syms11 && !sdata_hmi_profile_matches_syms(cur, syms11)) return 0;
    return 1;
}

static int starts_with(const char *s, const char *prefix)
{
    size_t i = 0u;
    while (prefix[i] != '\0') {
        if (s[i] != prefix[i]) return 0;
        ++i;
    }
    return 1;
}

typedef struct profile_stream_state {
    sdata_hmi_profile_t cur;
    int                 has_any_kv;
    int                 has_param_kv;
    int                 sec_bad;
} profile_stream_state_t;

static void stream_init(profile_stream_state_t *st)
{
    sdata_hmi_profile_init_defaults(&st->cur);
    st->has_any_kv = 0;
    st->has_param_kv = 0;
    st->sec_bad = 0;
}

/* 处理一行文本；若触发节切换且前一节匹配成功，填充 out 并返回 1 */
static int stream_process_line(profile_stream_state_t *st, char *line, int line_overflow,
                               const uint32_t syms11[SDATA_HMI_SYM_COUNT],
                               sdata_hmi_profile_t *out)
{
    char *eq;
    size_t llen;

    trim_ws(line);
    if (line[0] == '\0' || line[0] == '#' || line[0] == ';') return 0;

    if (line[0] == '[') {
        if (st->has_any_kv && section_matches(&st->cur, st->sec_bad, syms11)) {
            memcpy(out, &st->cur, sizeof(*out));
            return 1;
        }
        stream_init(st);
        llen = sdata_str_len(line);
        if (line_overflow || llen < 2u || line[llen - 1u] != ']') {
            st->sec_bad = 1;
            return 0;
        }
        line[llen - 1u] = '\0';
        if (starts_with(line + 1, "profile:")) {
            sdata_str_copy(st->cur.name, sizeof(st->cur.name), line + 9);
        } else {
            sdata_str_copy(st->cur.name, sizeof(st->cur.name), line + 1);
        }
        trim_ws(st->cur.name);
        return 0;
    }

    strip_inline_comment(line);
    trim_ws(line);
    if (line[0] == '\0') return 0;

    eq = find_eq(line);
    if (!eq) {
        if (line_overflow) {
            st->sec_bad = 1;
        }
        return 0;
    }
    *eq = '\0';
    trim_ws(line);
    trim_ws(eq + 1);
    {
        int is_first_param_kv = !st->has_param_kv;
        st->has_any_kv = 1;
        if (!is_metadata_key(line) && !sdata_str_eq(line, "name")) {
            st->has_param_kv = 1;
        }

        if (line_overflow) {
            /* 仅允许描述性元数据行超长；任何配置键值行截断均判当前节无效，绝不静默使用错值 */
            if (!is_metadata_key(line)) {
                st->sec_bad = 1;
            }
            return 0;
        }

        if (apply_kv(&st->cur, line, eq + 1, is_first_param_kv) != 0) {
            st->sec_bad = 1;
        }
    }
    return 0;
}

static int stream_finish(const profile_stream_state_t *st,
                         const uint32_t syms11[SDATA_HMI_SYM_COUNT],
                         sdata_hmi_profile_t *out)
{
    if (st->has_any_kv && section_matches(&st->cur, st->sec_bad, syms11)) {
        memcpy(out, &st->cur, sizeof(*out));
        return 1;
    }
    return 0;
}

int sdata_hmi_profile_parse_and_match(const char *text, size_t len,
                                      const uint32_t syms11[SDATA_HMI_SYM_COUNT],
                                      sdata_hmi_profile_t *out)
{
    profile_stream_state_t st;
    char line[256];
    size_t pos = 0u;

    if (!text || !out || len == 0u) return -1;
    stream_init(&st);

    while (pos < len) {
        size_t li = 0u;
        int overflow = 0;
        int in_comment = 0;

        while (pos < len && text[pos] != '\n') {
            char ch = text[pos++];
            if (ch == '#' || ch == ';') in_comment = 1;
            if (li + 1u < sizeof(line)) {
                line[li++] = ch;
            } else if (!in_comment) {
                overflow = 1;
            }
        }
        if (pos < len && text[pos] == '\n') ++pos;
        line[li] = '\0';
        if (stream_process_line(&st, line, overflow, syms11, out)) {
            return 0;
        }
    }

    return stream_finish(&st, syms11, out) ? 0 : -1;
}

int sdata_hmi_profile_load_matching_file(const char *path,
                                         const uint32_t syms11[SDATA_HMI_SYM_COUNT],
                                         sdata_hmi_profile_t *out)
{
    sdata_prof_file_t *fp;
    profile_stream_state_t st;
    char chunk[512];
    char line[256];
    size_t li = 0u;
    int overflow = 0;
    int in_comment = 0;
    size_t nread;

    if (!path || !out) return -1;
    fp = fopen(path, "rb");
    if (!fp) return -1;

    stream_init(&st);

    while ((nread = fread(chunk, 1u, sizeof(chunk), fp)) > 0u) {
        size_t i;
        for (i = 0u; i < nread; ++i) {
            char ch = chunk[i];
            if (ch == '\n') {
                line[li] = '\0';
                if (stream_process_line(&st, line, overflow, syms11, out)) {
                    (void)fclose(fp);
                    return 0;
                }
                li = 0u;
                overflow = 0;
                in_comment = 0;
            } else {
                if (ch == '#' || ch == ';') in_comment = 1;
                if (li + 1u < sizeof(line)) {
                    line[li++] = ch;
                } else if (!in_comment) {
                    overflow = 1;
                }
            }
        }
    }

    (void)fclose(fp);

    if (li > 0u || overflow) {
        line[li] = '\0';
        if (stream_process_line(&st, line, overflow, syms11, out)) {
            return 0;
        }
    }

    return stream_finish(&st, syms11, out) ? 0 : -1;
}
