/*
 * 宿主机原生 HmiMain 双层引擎 (sd_core_main.c, v7 / ABI v2) 联合仿真测试器，
 * 以及针对 #8 审计报告 P0/P1 缺陷（P0-1, P0-2, P1-1..P1-7）的完整回归测试套件。
 *
 * 覆盖内容：
 *   1. 原生 B0909 GMTP v1 联调：4-ECU 只读探测、9 行主界面、二级菜单、顶栏/分屏/中英持久化、RHMI 续航
 *   2. P1-4 & P1-5: hmi_profile.c >24KB 流式解析不截断、超长畸形行拒收、4B/2B 对齐与虚表槽/偏移上界校验
 *   3. P0-1, P1-3, P1-6: hmi_native_b0909.c 熔断锁计数(2 次 GUARD_TRIPPED)/写锁失败拒 arm/12h AM/PM 拦截/
 *      navi_lbl 晚就绪补刷/关机等待在途回调与实时全局指针防 UAF 恢复
 *   4. P0-2, P1-1, P1-2, P1-7: 直接编译并运行真实 src/plugin/sd_plugin_shim.c 验证 loader_thread pthread_join
 *      并发同步、安全模式激活与按钮 65 焦点/错误重推、独立 g_log_mtx/g_ui_mtx 双向互斥与同线程重入、
 *      parcel_read_i32 游标复位与防脏游标错位
 */
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "sdata/hmi_native_b0909.h"
#include "sdata/hmi_profile.h"
#include "sdata/math_u32.h"
#include "sdata/sd_core_abi.h"

typedef struct sd_core_test_cfg {
    uint16_t    tcp_port;
    uint16_t    hsfz_port;
    const char *data_dir;
    int         use_qnx_channel;
    uint32_t    poll_interval_ms;
    uint32_t    timeout_ms;
    uint16_t    native_port;
} sd_core_test_cfg_t;

extern void sd_core_set_test_cfg(const sd_core_test_cfg_t *cfg);

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static char g_models[640][128];
static uint32_t g_last_event = 0u;
static uint32_t g_event_count = 0u;
static uint32_t g_model_updates = 0u;
static pthread_t g_interrupt_thread;
static int g_interrupting, g_after_right;
static pthread_cond_t g_range_cond = PTHREAD_COND_INITIALIZER;
static int g_hold_range, g_range_waiting;

static void mock_update_utf8(void *user, uint32_t model_id, const char *utf8)
{
    int right = 0;
    (void)user;
    assert(model_id >= 590u && model_id <= 597u);
    if (model_id >= 640u || !utf8) return;
    pthread_mutex_lock(&g_mtx);
    if (g_hold_range && model_id == SD_MODEL_LINE_FUEL && strstr(utf8, "200 km")) {
        g_range_waiting = 1;
        pthread_cond_signal(&g_range_cond);
        while (g_hold_range) pthread_cond_wait(&g_range_cond, &g_mtx);
    }
    ++g_model_updates;
    if (g_interrupting && pthread_equal(pthread_self(), g_interrupt_thread))
        right = ++g_after_right == 1;
    snprintf(g_models[model_id], sizeof(g_models[model_id]), "%s", utf8);
    pthread_mutex_unlock(&g_mtx);
    if (right) sdata_native_host_set_split_busy(1);
}

static void mock_log_line(void *user, const char *line)
{
    (void)user;
    if (line) {
        printf("  [sd_core] %s\n", line);
    }
}

static void mock_trigger_event(void *user, uint32_t event_id)
{
    (void)user;
    pthread_mutex_lock(&g_mtx);
    g_last_event = event_id;
    ++g_event_count;
    pthread_mutex_unlock(&g_mtx);
}

static void get_model(uint32_t id, char *out, size_t cap)
{
    pthread_mutex_lock(&g_mtx);
    snprintf(out, cap, "%s", g_models[id]);
    pthread_mutex_unlock(&g_mtx);
}

static char read_first_byte(const char *path)
{
    FILE *fp = fopen(path, "rb");
    int ch;
    assert(fp != NULL);
    ch = fgetc(fp);
    fclose(fp);
    return (char)ch;
}

/* ============================================================================
 * 回归测试 A: P1-4 & P1-5 (src/core/hmi_profile.c)
 * ============================================================================ */
static void test_hmi_profile_p1_4_p1_5(const char *tmpdir)
{
    sdata_hmi_profile_t b0909, p, out;
    uint32_t syms_ok[SDATA_HMI_SYM_COUNT];
    char ini_path[256];
    FILE *fp;
    int i;

    sdata_hmi_profile_load_builtin_b0909(&b0909);
    assert(sdata_hmi_profile_validate(&b0909) == 1);

    syms_ok[0]  = b0909.sym_active_statusbar;
    syms_ok[1]  = b0909.sym_time_ampm_lbl;
    syms_ok[2]  = b0909.sym_navi_ampm_lbl;
    syms_ok[3]  = b0909.sym_ctrl_dir;
    syms_ok[4]  = b0909.ztv_cgfxlabel;
    syms_ok[5]  = b0909.ztv_chmilist;
    syms_ok[6]  = b0909.ztv_bc2_ctrl;
    syms_ok[7]  = b0909.ztv_splitscreen_ctrl;
    syms_ok[8]  = b0909.ztv_local_conn;
    syms_ok[9]  = b0909.ztv_local_msgr;
    syms_ok[10] = b0909.ztv_chmitimer;

    /* 1. P1-4: 构造 >24KB (远超旧 16384B 上限) 多节合集文件，目标节在末尾并带自定义 off_/vt_ */
    snprintf(ini_path, sizeof(ini_path), "%s/large_profiles.ini", tmpdir);
    fp = fopen(ini_path, "wb");
    assert(fp != NULL);
    for (i = 0; i < 20; ++i) {
        uint32_t base = 0x08010000u + (uint32_t)i * 0x1000u;
        fprintf(fp,
            "# Dummy firmware profile %d padding to exceed 16384 bytes cleanly\n"
            "[profile:dummy_fw_%02d]\n"
            "build=CIC_L6_Dummy_Build_%02d_padding_text_0123456789abcdef0123456789abcdef\n"
            "notes=Long description line for dummy firmware %02d to expand file size safely beyond 16KB\n"
            "sym_active_statusbar=0x%08x\n"
            "sym_time_ampm_lbl=0x%08x\n"
            "sym_navi_ampm_lbl=0x%08x\n"
            "sym_ctrl_dir=0x%08x\n"
            "ztv_cgfxlabel=0x%08x\n"
            "ztv_chmilist=0x%08x\n"
            "ztv_bc2_ctrl=0x%08x\n"
            "ztv_splitscreen_ctrl=0x%08x\n"
            "ztv_local_conn=0x%08x\n"
            "ztv_local_msgr=0x%08x\n"
            "ztv_chmitimer=0x%08x\n"
            "fn_hmistr_ctor=0x08182040\n"
            "fn_hmistr_reserve=0x0842521c\n"
            "fn_hmistr_commit=0x08a04080\n"
            "fn_hmistr_isempty=0x081f14a4\n"
            "fn_hmistr_dtor=0x0818206c\n"
            "fn_bar_repos_time=0x087c52a4\n"
            "fn_bar_trigger_upd=0x087c50d0\n"
            "fn_timer_set=0x081bfc00\n"
            "fn_timer_kill=0x081bfbd0\n"
            "fn_astr_ctor=0x0818e004\n"
            "fn_astr_dtor=0x08181fe8\n"
            "fn_ctrldir_find=0x08716474\n\n",
            i, i, i, i,
            base + 0x00u, base + 0x04u, base + 0x08u, base + 0x0cu,
            base + 0x10u, base + 0x14u, base + 0x18u, base + 0x1cu,
            base + 0x20u, base + 0x24u, base + 0x28u);
    }
    fprintf(fp,
        "[profile:tail_custom_fw]\n"
        "sym_active_statusbar=0x%08x\n"
        "sym_time_ampm_lbl=0x%08x\n"
        "sym_navi_ampm_lbl=0x%08x\n"
        "sym_ctrl_dir=0x%08x\n"
        "ztv_cgfxlabel=0x%08x\n"
        "ztv_chmilist=0x%08x\n"
        "ztv_bc2_ctrl=0x%08x\n"
        "ztv_splitscreen_ctrl=0x%08x\n"
        "ztv_local_conn=0x%08x\n"
        "ztv_local_msgr=0x%08x\n"
        "ztv_chmitimer=0x%08x\n"
        "fn_hmistr_ctor=0x08182040\n"
        "fn_hmistr_reserve=0x0842521c\n"
        "fn_hmistr_commit=0x08a04080\n"
        "fn_hmistr_isempty=0x081f14a4\n"
        "fn_hmistr_dtor=0x0818206c\n"
        "fn_bar_repos_time=0x087c52a4\n"
        "fn_bar_trigger_upd=0x087c50d0\n"
        "fn_timer_set=0x081bfc00\n"
        "fn_timer_kill=0x081bfbd0\n"
        "fn_astr_ctor=0x0818e004\n"
        "fn_astr_dtor=0x08181fe8\n"
        "fn_ctrldir_find=0x08716474\n"
        "vt_lbl_gettext=30 # trailing very long inline comment %0260d\n"
        "off_app_conn=76\n"
        "off_pu_timer=700",
        syms_ok[0], syms_ok[1], syms_ok[2], syms_ok[3], syms_ok[4], syms_ok[5],
        syms_ok[6], syms_ok[7], syms_ok[8], syms_ok[9], syms_ok[10], 0);
    {
        long fsz = ftell(fp);
        assert(fsz > 18000L);
    }
    fclose(fp);

    memset(&out, 0, sizeof(out));
    assert(sdata_hmi_profile_load_matching_file(ini_path, syms_ok, &out) == 0);
    assert(sdata_str_eq(out.name, "tail_custom_fw"));
    assert(out.vt_lbl_gettext == 30u);
    assert(out.off_app_conn == 76u);
    assert(out.off_pu_timer == 700u);

    /* 2. P1-4: 超长非注释配置行 (>256B) 必须拒收当前节，绝不静默截断 */
    {
        char bad_ini[2048];
        char pad[280];
        memset(pad, ' ', sizeof(pad) - 1u);
        pad[sizeof(pad) - 1u] = '\0';
        snprintf(bad_ini, sizeof(bad_ini),
            "[profile:overflow_kv]\n"
            "sym_active_statusbar=0x%08x\n"
            "sym_time_ampm_lbl=0x%08x\n"
            "sym_navi_ampm_lbl=0x%08x\n"
            "sym_ctrl_dir=0x%08x\n"
            "ztv_cgfxlabel=0x%08x\n"
            "ztv_chmilist=0x%08x\n"
            "ztv_bc2_ctrl=0x%08x\n"
            "ztv_splitscreen_ctrl=0x%08x\n"
            "ztv_local_conn=0x%08x\n"
            "ztv_local_msgr=0x%08x\n"
            "ztv_chmitimer=0x%08x\n"
            "fn_hmistr_ctor=0x08182040\n"
            "fn_hmistr_reserve=0x0842521c\n"
            "fn_hmistr_commit=0x08a04080\n"
            "fn_hmistr_isempty=0x081f14a4\n"
            "fn_hmistr_dtor=0x0818206c\n"
            "fn_bar_repos_time=0x087c52a4\n"
            "fn_bar_trigger_upd=0x087c50d0\n"
            "fn_timer_set=0x081bfc00\n"
            "fn_timer_kill=0x081bfbd0\n"
            "fn_astr_ctor=0x0818e004\n"
            "fn_astr_dtor=0x08181fe8\n"
            "fn_ctrldir_find=0x08716474\n"
            "off_app_conn=%s76\n",
            syms_ok[0], syms_ok[1], syms_ok[2], syms_ok[3], syms_ok[4], syms_ok[5],
            syms_ok[6], syms_ok[7], syms_ok[8], syms_ok[9], syms_ok[10], pad);
        assert(sdata_hmi_profile_parse_and_match(bad_ini, strlen(bad_ini), syms_ok, &out) != 0);
    }

    /* 3. P1-5: 4B 偏移对齐与 <=SDATA_HMI_MAX_OFF (8192) 上界、2B 函数对齐、4B 符号对齐、虚表槽非零/范围校验 */
    p = b0909; p.off_app_conn = 69u;            assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.off_conn_msgr = 138u;          assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.off_msgr_pu = 25u;             assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.off_pu_timer = SDATA_HMI_MAX_OFF + 4u; assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.off_sc_optlist = 57u;          assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.off_bc2_list = 75u;            assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.fn_hmistr_ctor |= 1u;          assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.fn_timer_set |= 1u;            assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.fn_listlock_ctor = 0x081a7cbbu; assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.sym_active_statusbar |= 2u;    assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.ztv_cgfxlabel |= 1u;           assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.vt_lbl_gettext = 0u;           assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.vt_lbl_gettext = 41u;          assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.vt_lbl_gettext = p.vt_lbl_settext; assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.vt_list_isvis1 = 0u;           assert(sdata_hmi_profile_validate(&p) == 0);
    p = b0909; p.vt_list_isvis2 = 129u;         assert(sdata_hmi_profile_validate(&p) == 0);

    /* 4. P1-5: 十进制尾字符与 32 位回绕溢出必须拒绝 */
    {
        char junk_ini[1536];
        snprintf(junk_ini, sizeof(junk_ini),
            "[profile:junk]\n"
            "sym_active_statusbar=0x%08x\nsym_time_ampm_lbl=0x%08x\nsym_navi_ampm_lbl=0x%08x\n"
            "sym_ctrl_dir=0x%08x\nztv_cgfxlabel=0x%08x\nztv_chmilist=0x%08x\n"
            "ztv_bc2_ctrl=0x%08x\nztv_splitscreen_ctrl=0x%08x\nztv_local_conn=0x%08x\n"
            "ztv_local_msgr=0x%08x\nztv_chmitimer=0x%08x\n"
            "fn_hmistr_ctor=0x08182040\nfn_hmistr_reserve=0x0842521c\nfn_hmistr_commit=0x08a04080\n"
            "fn_hmistr_isempty=0x081f14a4\nfn_hmistr_dtor=0x0818206c\nfn_bar_repos_time=0x087c52a4\n"
            "fn_bar_trigger_upd=0x087c50d0\nfn_timer_set=0x081bfc00\nfn_timer_kill=0x081bfbd0\n"
            "fn_astr_ctor=0x0818e004\nfn_astr_dtor=0x08181fe8\nfn_ctrldir_find=0x08716474\n"
            "off_app_conn=68abc\n",
            syms_ok[0], syms_ok[1], syms_ok[2], syms_ok[3], syms_ok[4], syms_ok[5],
            syms_ok[6], syms_ok[7], syms_ok[8], syms_ok[9], syms_ok[10]);
        assert(sdata_hmi_profile_parse_and_match(junk_ini, strlen(junk_ini), syms_ok, &out) != 0);

        snprintf(junk_ini, sizeof(junk_ini),
            "[profile:overflow_u32]\n"
            "sym_active_statusbar=0x%08x\nsym_time_ampm_lbl=0x%08x\nsym_navi_ampm_lbl=0x%08x\n"
            "sym_ctrl_dir=0x%08x\nztv_cgfxlabel=0x%08x\nztv_chmilist=0x%08x\n"
            "ztv_bc2_ctrl=0x%08x\nztv_splitscreen_ctrl=0x%08x\nztv_local_conn=0x%08x\n"
            "ztv_local_msgr=0x%08x\nztv_chmitimer=0x%08x\n"
            "fn_hmistr_ctor=0x08182040\nfn_hmistr_reserve=0x0842521c\nfn_hmistr_commit=0x08a04080\n"
            "fn_hmistr_isempty=0x081f14a4\nfn_hmistr_dtor=0x0818206c\nfn_bar_repos_time=0x087c52a4\n"
            "fn_bar_trigger_upd=0x087c50d0\nfn_timer_set=0x081bfc00\nfn_timer_kill=0x081bfbd0\n"
            "fn_astr_ctor=0x0818e004\nfn_astr_dtor=0x08181fe8\nfn_ctrldir_find=0x08716474\n"
            "off_app_conn=4294967296\n",
            syms_ok[0], syms_ok[1], syms_ok[2], syms_ok[3], syms_ok[4], syms_ok[5],
            syms_ok[6], syms_ok[7], syms_ok[8], syms_ok[9], syms_ok[10]);
        assert(sdata_hmi_profile_parse_and_match(junk_ini, strlen(junk_ini), syms_ok, &out) != 0);
    }

    printf("[PASS] test_hmi_profile_p1_4_p1_5\n");
}

/* ============================================================================
 * 回归测试 B: P0-2, P1-1, P1-2, P1-7 (直接编译运行真实 src/plugin/sd_plugin_shim.c)
 * ============================================================================ */
static void test_shim_p0_p1_regressions(const char *tmpdir);

static void test_f18_cds_hsfz_mode(uint16_t hsfz_port, const char *tmpdir)
{
    sd_core_test_cfg_t tcfg;
    sd_host_ops_t host;
    const sd_core_ops_t *ops;
    sdata_native_cds_sample_t cds;
    char buf[128], top_slot[24], col1[5][32], col2[5][16], snap_path[256];
    int split_en = 0;
    int i, ok = 0;

    memset(&tcfg, 0, sizeof(tcfg));
    tcfg.tcp_port = 1u; /* 无 MOIP 服务 */
    tcfg.hsfz_port = hsfz_port;
    tcfg.data_dir = tmpdir;
    tcfg.use_qnx_channel = 0;
    tcfg.poll_interval_ms = 80u;
    tcfg.timeout_ms = 5000u;
    sd_core_set_test_cfg(&tcfg);

    memset(&host, 0, sizeof(host));
    host.abi_version = SD_CORE_ABI_VERSION;
    host.update_text_utf8 = &mock_update_utf8;
    host.log_line = &mock_log_line;
    host.trigger_event = &mock_trigger_event;

    ops = sd_core_bind(&host);
    assert(ops != NULL);
    ops->on_page_focus(1);

    memset(&cds, 0, sizeof(cds));
    cds.wt_valid = 1;    cds.wt_c = 86;
    cds.oil_valid = 1;   cds.oil_c = 93;
    cds.rpm_valid = 1;   cds.rpm = 780;
    cds.fuel_valid = 1;  cds.fuel_01l = 420;
    cds.range_valid = 1; cds.range_km = 456;
    cds.spd_valid = 1;   cds.spd_kmh = 64;
    sdata_native_host_inject_cds(&cds);

    for (i = 0; i < 60; ++i) {
        char vbuf[128], fbuf[128];
        get_model(SD_MODEL_LINE_VOLT, vbuf, sizeof(vbuf));
        get_model(SD_MODEL_LINE_FUEL, fbuf, sizeof(fbuf));
        if (strstr(vbuf, "14.5 V") != NULL && strstr(vbuf, "64 km/h") != NULL &&
            strstr(fbuf, "42.0 L") != NULL && strstr(fbuf, "456 km") != NULL) {
            ok = 1;
            break;
        }
        usleep(100000);
    }
    assert(ok == 1);
    get_model(SD_MODEL_LINE_WT, buf, sizeof(buf));
    assert(strcmp(buf, "冷却水温      86 \xc2\xb0" "C  [就绪]") == 0);
    get_model(SD_MODEL_LINE_OIL, buf, sizeof(buf));
    assert(strcmp(buf, "机油温度      93 \xc2\xb0" "C") == 0);
    get_model(SD_MODEL_LINE_RPM, buf, sizeof(buf));
    assert(strcmp(buf, "引擎转速      780 rpm") == 0);
    get_model(SD_MODEL_LINE_VOLT, buf, sizeof(buf));
    assert(strcmp(buf, "电瓶电压      14.5 V  |  64 km/h") == 0);
    get_model(SD_MODEL_LINE_FUEL, buf, sizeof(buf));
    assert(strcmp(buf, "剩余油量      42.0 L  (456 km)") == 0);

    {
        char split_title[48];
        sdata_native_get_published(top_slot, sizeof(top_slot), &split_en, col1, col2);
        sdata_native_get_published_split_title(split_title, sizeof(split_title));
        assert(strcmp(split_title, "运动数据 \xc2\xb7 就绪") == 0);
    }
    assert(strcmp(top_slot, "86\xc2\xb0" "C") == 0);
    assert(split_en == 1);
    assert(strcmp(col1[3], "14.5") == 0 && strcmp(col1[4], "42.0") == 0);

    /* 确保未向不存在的 snap_path 写入错误 */
    snprintf(snap_path, sizeof(snap_path), "%s/sdata.log", tmpdir);
    assert(access(snap_path, 0) == 0);

    ops->destroy();
    printf("[PASS] test_f18_cds_hsfz_mode\n");
}

static void test_to_cap_mode(uint16_t moip_port, const char *tmpdir)
{
    sd_core_test_cfg_t tcfg;
    sd_host_ops_t host;
    const sd_core_ops_t *ops;
    char hits_path[256];
    int i, found_suppressed = 0;

    memset(&tcfg, 0, sizeof(tcfg));
    tcfg.tcp_port = moip_port;
    tcfg.hsfz_port = 0u;
    tcfg.data_dir = tmpdir;
    tcfg.use_qnx_channel = 0;
    tcfg.poll_interval_ms = 50u;
    tcfg.timeout_ms = 1000u;
    sd_core_set_test_cfg(&tcfg);

    memset(&host, 0, sizeof(host));
    host.abi_version = SD_CORE_ABI_VERSION;
    host.update_text_utf8 = &mock_update_utf8;
    host.log_line = &mock_log_line;
    host.trigger_event = &mock_trigger_event;

    ops = sd_core_bind(&host);
    assert(ops != NULL);
    ops->on_page_focus(1);

    snprintf(hits_path, sizeof(hits_path), "%s/probe_hits.txt", tmpdir);
    for (i = 0; i < 120; ++i) {
        FILE *fp = fopen(hits_path, "rb");
        if (fp) {
            char line[256];
            while (fgets(line, sizeof(line), fp)) {
                if (strstr(line, "TO_SUPPRESSED") != NULL) {
                    found_suppressed = 1;
                    break;
                }
            }
            fclose(fp);
            if (found_suppressed) break;
        }
        usleep(500000);
    }
    ops->destroy();
    assert(found_suppressed == 1);
    printf("[PASS] test_to_cap_mode\n");
}

static void test_fseries_mode(uint16_t moip_port, const char *tmpdir, int expect_oil)
{
    sd_core_test_cfg_t tcfg;
    sd_host_ops_t host;
    const sd_core_ops_t *ops;
    char buf[128];
    int i, ok = 0;

    memset(&tcfg, 0, sizeof(tcfg));
    tcfg.tcp_port = moip_port;
    tcfg.hsfz_port = 0u;
    tcfg.data_dir = tmpdir;
    tcfg.use_qnx_channel = 0;
    tcfg.poll_interval_ms = 80u;
    tcfg.timeout_ms = 2000u;
    sd_core_set_test_cfg(&tcfg);

    memset(&host, 0, sizeof(host));
    host.abi_version = SD_CORE_ABI_VERSION;
    host.update_text_utf8 = &mock_update_utf8;
    host.log_line = &mock_log_line;
    host.trigger_event = &mock_trigger_event;

    ops = sd_core_bind(&host);
    assert(ops != NULL);
    ops->on_page_focus(1);

    for (i = 0; i < 120; ++i) {
        char wbuf[128], obuf[128], rbuf[128], vbuf[128], fbuf[128];
        get_model(SD_MODEL_LINE_WT, wbuf, sizeof(wbuf));
        get_model(SD_MODEL_LINE_OIL, obuf, sizeof(obuf));
        get_model(SD_MODEL_LINE_RPM, rbuf, sizeof(rbuf));
        get_model(SD_MODEL_LINE_VOLT, vbuf, sizeof(vbuf));
        get_model(SD_MODEL_LINE_FUEL, fbuf, sizeof(fbuf));
        if (strcmp(wbuf, "冷却水温      92 \xc2\xb0" "C  [就绪]") == 0 &&
            strcmp(rbuf, "引擎转速      961 rpm") == 0 &&
            strcmp(vbuf, "电瓶电压      14.2 V") == 0 &&
            strcmp(fbuf, "剩余油量      14.8 L") == 0 &&
            (!expect_oil || strcmp(obuf, "机油温度      88 \xc2\xb0" "C") == 0)) {
            ok = 1;
            break;
        }
        usleep(100000);
    }
    assert(ok == 1);

    if (!expect_oil) {
        /* 保持多轮运行，确保 NRC 0x31 拒绝 2C 01 F3 03 后健康会话绝不被踢断 */
        usleep(500000);
        get_model(SD_MODEL_LINE_WT, buf, sizeof(buf));
        assert(strcmp(buf, "冷却水温      92 \xc2\xb0" "C  [就绪]") == 0);
        get_model(SD_MODEL_LINE_OIL, buf, sizeof(buf));
        assert(strcmp(buf, "机油温度      --") == 0);
        get_model(SD_MODEL_LINE_RPM, buf, sizeof(buf));
        assert(strcmp(buf, "引擎转速      961 rpm") == 0);
        get_model(SD_MODEL_LINE_VOLT, buf, sizeof(buf));
        assert(strcmp(buf, "电瓶电压      14.2 V") == 0);
        get_model(SD_MODEL_LINE_FUEL, buf, sizeof(buf));
        assert(strcmp(buf, "剩余油量      14.8 L") == 0);
    } else {
        get_model(SD_MODEL_LINE_OIL, buf, sizeof(buf));
        assert(strcmp(buf, "机油温度      88 \xc2\xb0" "C") == 0);
    }

    ops->destroy();
    printf("[PASS] test_fseries_mode (expect_oil=%d)\n", expect_oil);
}

static void test_fseries_silent_mode(uint16_t moip_port, const char *tmpdir)
{
    sd_core_test_cfg_t tcfg;
    sd_host_ops_t host;
    const sd_core_ops_t *ops;
    char log_path[256];
    int i, found_conn = 0;

    memset(&tcfg, 0, sizeof(tcfg));
    tcfg.tcp_port = moip_port;
    tcfg.hsfz_port = 0u;
    tcfg.data_dir = tmpdir;
    tcfg.use_qnx_channel = 0;
    tcfg.poll_interval_ms = 80u;
    tcfg.timeout_ms = 2000u;
    sd_core_set_test_cfg(&tcfg);

    memset(&host, 0, sizeof(host));
    host.abi_version = SD_CORE_ABI_VERSION;
    host.update_text_utf8 = &mock_update_utf8;
    host.log_line = &mock_log_line;
    host.trigger_event = &mock_trigger_event;

    ops = sd_core_bind(&host);
    assert(ops != NULL);
    ops->on_page_focus(1);

    snprintf(log_path, sizeof(log_path), "%s/sdata.log", tmpdir);
    for (i = 0; i < 150; ++i) {
        FILE *fp = fopen(log_path, "rb");
        if (fp) {
            char line[320];
            while (fgets(line, sizeof(line), fp)) {
                if (strstr(line, "Connected via") != NULL) {
                    found_conn = 1;
                    break;
                }
            }
            fclose(fp);
            if (found_conn) break;
        }
        usleep(100000);
    }
    ops->destroy();
    assert(found_conn == 1);
    printf("[PASS] test_fseries_silent_mode\n");
}

static void *send_older_range(void *arg)
{
    const sd_core_ops_t *ops = arg;
    ops->on_rhmi_data(SD_DATA_TANKRANGE, "200");
    return NULL;
}

/* Drive the real worker from test_polling.py. Acknowledgements include the
 * model and native display state, not worker internals. */
static int polling_driver(uint16_t port, const char *dir, uint16_t hsfz_port,
                          uint16_t native_port)
{
    sd_core_test_cfg_t cfg = { port, hsfz_port, dir, native_port != 0, 100u, 15000u, native_port };
    sd_host_ops_t host = { SD_CORE_ABI_VERSION, NULL, mock_update_utf8, NULL, mock_trigger_event };
    const sd_core_ops_t *ops;
    int ch;
    sd_core_set_test_cfg(&cfg);
    ops = sd_core_bind(&host);
    assert(ops);
    while ((ch = getchar()) != EOF && ch != 'Q') {
        char text[128], wt[128], top[24], col1[5][32], col2[5][16];
        int split;
        switch (ch) {
        case 'F': ops->on_page_focus(1); break;
        case 'B': ops->on_page_focus(0); break;
        case 'P': ops->on_action(574u); break;
        case 'T': ops->on_action(SD_ACT_TOP_OPT_OFF); break;
        case 'W': ops->on_action(SD_ACT_TOP_OPT_WT); break;
        case 'X': ops->on_action(SD_ACT_TOGGLE_SPLIT); break;
        case 'L': ops->on_action(SD_ACT_TOGGLE_LANG); break;
        case 'R': ops->on_rhmi_data(SD_DATA_TANKRANGE, "210"); break;
        case '>': sdata_native_host_set_split_busy(1); break;
        case '<': sdata_native_host_set_split_busy(0); break;
        case 'S':
            sdata_native_get_published(top, sizeof(top), &split, col1, col2);
            printf("%s|%s|%s|%s\n", col1[0], col1[1], col1[2], col1[4]);
            fflush(stdout);
            continue;
        case 'D': {
            char oil[128], rpm[128], volt[128], fuel[128], *p;
            get_model(SD_MODEL_LINE_OIL, oil, sizeof(oil));
            get_model(SD_MODEL_LINE_RPM, rpm, sizeof(rpm));
            get_model(SD_MODEL_LINE_VOLT, volt, sizeof(volt));
            get_model(SD_MODEL_LINE_FUEL, fuel, sizeof(fuel));
            for (p = volt; *p; ++p) if (*p == '|') *p = '/';
            printf("%s|%s|%s|%s\n", oil, rpm, volt, fuel);
            fflush(stdout);
            continue;
        }
        case 'A': { /* The older host callback returns after a newer update. */
            pthread_t older;
            char first[128], last[128];
            pthread_mutex_lock(&g_mtx);
            g_hold_range = 1;
            g_range_waiting = 0;
            assert(pthread_create(&older, NULL, send_older_range, (void *)ops) == 0);
            while (!g_range_waiting) pthread_cond_wait(&g_range_cond, &g_mtx);
            pthread_mutex_unlock(&g_mtx);
            ops->on_rhmi_data(SD_DATA_TANKRANGE, "210");
            get_model(SD_MODEL_LINE_FUEL, first, sizeof(first));
            pthread_mutex_lock(&g_mtx);
            g_hold_range = 0;
            pthread_cond_signal(&g_range_cond);
            pthread_mutex_unlock(&g_mtx);
            assert(pthread_join(older, NULL) == 0);
            get_model(SD_MODEL_LINE_FUEL, last, sizeof(last));
            printf("%s|%s||\n", first, last);
            fflush(stdout);
            continue;
        }
        case '!': /* The user pushes right during the first updateModel. */
            pthread_mutex_lock(&g_mtx);
            g_interrupt_thread = pthread_self();
            g_interrupting = 1;
            g_after_right = 0;
            pthread_mutex_unlock(&g_mtx);
            ops->on_rhmi_data(SD_DATA_TANKRANGE, "200");
            pthread_mutex_lock(&g_mtx);
            g_interrupting = 0;
            printf("%d|%u||\n", g_after_right, g_event_count);
            pthread_mutex_unlock(&g_mtx);
            fflush(stdout);
            continue;
        case '#':
            pthread_mutex_lock(&g_mtx);
            printf("%u|%u||\n", g_model_updates, g_event_count);
            pthread_mutex_unlock(&g_mtx);
            fflush(stdout);
            continue;
        default: assert(ch == '?'); break;
        }
        get_model(595u, text, sizeof(text));
        get_model(SD_MODEL_LINE_WT, wt, sizeof(wt));
        sdata_native_get_published(top, sizeof(top), &split, col1, col2);
        printf("%s|%s|%d|%s\n", text, top, split, wt);
        fflush(stdout);
    }
    ops->destroy();
    return 0;
}

int main(int argc, char **argv)
{
    sd_core_test_cfg_t tcfg;
    sd_host_ops_t host;
    const sd_core_ops_t *ops;
    char buf[128], top_path[256], split_path[256], hits_path[256];
    char top_slot[24], col1[5][32], col2[5][16];
    int split_en = 0;
    int i, got_live = 0;

    if (argc >= 4 && strcmp(argv[1], "--polling") == 0) {
        return polling_driver((uint16_t)atoi(argv[2]), argv[3],
                              argc >= 5 ? (uint16_t)atoi(argv[4]) : 0u,
                              argc >= 6 ? (uint16_t)atoi(argv[5]) : 0u);
    }
    if (argc >= 4 && strcmp(argv[1], "--f18") == 0) {
        test_f18_cds_hsfz_mode((uint16_t)atoi(argv[2]), argv[3]);
        return 0;
    }
    if (argc >= 4 && strcmp(argv[1], "--to-cap") == 0) {
        test_to_cap_mode((uint16_t)atoi(argv[2]), argv[3]);
        return 0;
    }
    if (argc >= 5 && strcmp(argv[1], "--fseries") == 0) {
        test_fseries_mode((uint16_t)atoi(argv[2]), argv[3], atoi(argv[4]));
        return 0;
    }
    if (argc >= 4 && strcmp(argv[1], "--fseries-silent") == 0) {
        test_fseries_silent_mode((uint16_t)atoi(argv[2]), argv[3]);
        return 0;
    }

    if (argc < 3) {
        fprintf(stderr, "usage: %s <port> <tmpdir>\n", argv[0]);
        return 2;
    }

    /* 先运行 #8 P0/P1 专项回归测试 */
    test_hmi_profile_p1_4_p1_5(argv[2]);
    assert(sdata_native_host_run_selftests(argv[2]) == 0);
    printf("[PASS] test_hmi_native_p0_1_p1_3_p1_6\n");
    test_shim_p0_p1_regressions(argv[2]);

    /* 继续运行原 B0909 GMTP v1 完整联合仿真测试 */
    memset(&tcfg, 0, sizeof(tcfg));
    tcfg.tcp_port = (uint16_t)atoi(argv[1]);
    tcfg.data_dir = argv[2];
    tcfg.use_qnx_channel = 0;
    tcfg.poll_interval_ms = 100u;
    tcfg.timeout_ms = 1500u;
    sd_core_set_test_cfg(&tcfg);

    memset(&host, 0, sizeof(host));
    host.abi_version = SD_CORE_ABI_VERSION;
    host.update_text_utf8 = &mock_update_utf8;
    host.log_line = &mock_log_line;
    host.trigger_event = &mock_trigger_event;

    ops = sd_core_bind(&host);
    assert(ops != NULL && ops->abi_version == SD_CORE_ABI_VERSION);
    ops->on_page_focus(1);

    /* 等待 B0909 仿真完成握手 + 4 ECU 探测 + 多轮自动锁存 */
    for (i = 0; i < 80; ++i) {
        get_model(SD_MODEL_LINE_WT, buf, sizeof(buf));
        if (strcmp(buf, "冷却水温      92 \xc2\xb0" "C  [就绪]") == 0) {
            got_live = 1;
            break;
        }
        usleep(100000);
    }
    assert(got_live == 1);

    get_model(SD_MODEL_LINE_WT, buf, sizeof(buf));
    printf("  LINE_0 (WT):    %s\n", buf);
    assert(strcmp(buf, "冷却水温      92 \xc2\xb0" "C  [就绪]") == 0);

    get_model(SD_MODEL_LINE_OIL, buf, sizeof(buf));
    printf("  LINE_1 (OIL):   %s\n", buf);
    assert(strcmp(buf, "机油温度      88 \xc2\xb0" "C") == 0);

    get_model(SD_MODEL_LINE_RPM, buf, sizeof(buf));
    printf("  LINE_2 (RPM):   %s\n", buf);
    assert(strcmp(buf, "引擎转速      961 rpm") == 0);

    get_model(SD_MODEL_LINE_VOLT, buf, sizeof(buf));
    printf("  LINE_3 (VOLT):  %s\n", buf);
    assert(strcmp(buf, "电瓶电压      14.2 V") == 0);

    get_model(SD_MODEL_LINE_FUEL, buf, sizeof(buf));
    printf("  LINE_4 (FUEL):  %s\n", buf);
    assert(strcmp(buf, "剩余油量      14.8 L") == 0);

    get_model(SD_MODEL_BTN_TOP, buf, sizeof(buf));
    printf("  LINE_5 (TOP):   %s\n", buf);
    assert(strcmp(buf, "顶栏显示      冷却水温 >") == 0);

    get_model(SD_MODEL_BTN_SPLIT, buf, sizeof(buf));
    printf("  LINE_6 (SPLIT): %s\n", buf);
    assert(strcmp(buf, "右侧分屏      已开启") == 0);

    /* 校验首次正响应已写入 probe_hits.txt */
    snprintf(hits_path, sizeof(hits_path), "%s/probe_hits.txt", argv[2]);
    {
        FILE *fp = fopen(hits_path, "rb");
        assert(fp != NULL);
        fclose(fp);
    }

    /* 校验默认顶栏（冷却水温）、分屏标题与分屏 5 行数据已发布 */
    {
        char split_title[48];
        sdata_native_get_published(top_slot, sizeof(top_slot), &split_en, col1, col2);
        sdata_native_get_published_split_title(split_title, sizeof(split_title));
        assert(strcmp(split_title, "运动数据 \xc2\xb7 就绪") == 0);
    }
    assert(strcmp(top_slot, "92\xc2\xb0" "C") == 0);
    assert(split_en == 1);
    assert(strcmp(col1[0], "92") == 0 && strcmp(col2[0], "\xc2\xb0" "C 水温") == 0);
    assert(strcmp(col1[4], "14.8") == 0 && strcmp(col2[4], "L 油量") == 0);

    /* 模拟点击「顶栏显示 >」打开二级菜单 */
    ops->on_action(SD_ACT_OPEN_TOP_MENU);
    assert(g_event_count == 1u && g_last_event == SD_EVT_OPEN_TOP_MENU);
    get_model(SD_MODEL_OPT_WT, buf, sizeof(buf));
    assert(strcmp(buf, "\xe2\x9c\x93 冷却水温") == 0);

    /* 依次切换 机油/电压/转速/油量/关闭，验证持久化与顶栏发布文本 */
    snprintf(top_path, sizeof(top_path), "%s/top_bar.cfg", argv[2]);

    ops->on_action(SD_ACT_TOP_OPT_OIL);
    assert(read_first_byte(top_path) == '2');
    sdata_native_get_published(top_slot, sizeof(top_slot), &split_en, col1, col2);
    assert(strcmp(top_slot, "88\xc2\xb0" "C") == 0);
    get_model(SD_MODEL_OPT_OIL, buf, sizeof(buf));
    assert(strcmp(buf, "\xe2\x9c\x93 机油温度") == 0);

    ops->on_action(SD_ACT_TOP_OPT_RPM);
    assert(read_first_byte(top_path) == '3');
    sdata_native_get_published(top_slot, sizeof(top_slot), &split_en, col1, col2);
    assert(strcmp(top_slot, "961") == 0);

    ops->on_action(SD_ACT_TOP_OPT_VOLT);
    assert(read_first_byte(top_path) == '4');
    sdata_native_get_published(top_slot, sizeof(top_slot), &split_en, col1, col2);
    assert(strcmp(top_slot, "14.2V") == 0);

    ops->on_action(SD_ACT_TOP_OPT_FUEL);
    assert(read_first_byte(top_path) == '5');
    sdata_native_get_published(top_slot, sizeof(top_slot), &split_en, col1, col2);
    assert(strcmp(top_slot, "14.8L") == 0);

    ops->on_action(SD_ACT_TOP_OPT_OFF);
    assert(read_first_byte(top_path) == '0');
    sdata_native_get_published(top_slot, sizeof(top_slot), &split_en, col1, col2);
    assert(strcmp(top_slot, "") == 0);
    get_model(SD_MODEL_BTN_TOP, buf, sizeof(buf));
    assert(strcmp(buf, "顶栏显示      关闭 >") == 0);

    /* 切换右侧分屏开关并验证 split_bar.cfg 持久化 */
    snprintf(split_path, sizeof(split_path), "%s/split_bar.cfg", argv[2]);
    ops->on_action(SD_ACT_TOGGLE_SPLIT);
    assert(read_first_byte(split_path) == '0');
    sdata_native_get_published(top_slot, sizeof(top_slot), &split_en, col1, col2);
    assert(split_en == 0);
    get_model(SD_MODEL_BTN_SPLIT, buf, sizeof(buf));
    assert(strcmp(buf, "右侧分屏      已关闭") == 0);

    ops->on_action(SD_ACT_TOGGLE_SPLIT);
    assert(read_first_byte(split_path) == '1');
    sdata_native_get_published(top_slot, sizeof(top_slot), &split_en, col1, col2);
    assert(split_en == 1);
    get_model(SD_MODEL_BTN_SPLIT, buf, sizeof(buf));
    assert(strcmp(buf, "右侧分屏      已开启") == 0);

    /* 模拟原厂 raDataRequestModel 续航注入并立即刷新 UI */
    ops->on_rhmi_data(SD_DATA_TANKRANGE, "185");
    get_model(SD_MODEL_LINE_FUEL, buf, sizeof(buf));
    printf("  LINE_4 (RHMI):  %s\n", buf);
    assert(strcmp(buf, "剩余油量      14.8 L  (185 km)") == 0);

    /* 简/英/繁/俄四语循环切换闭环测试与 lang.cfg 持久化 */
    {
        char lang_path[256];
        snprintf(lang_path, sizeof(lang_path), "%s/lang.cfg", argv[2]);
        get_model(SD_MODEL_BTN_LANG, buf, sizeof(buf));
        assert(strcmp(buf, "界面语言      简体中文 >") == 0);

        ops->on_action(SD_ACT_TOGGLE_LANG);
        assert(read_first_byte(lang_path) == 'e');
        get_model(SD_MODEL_LINE_WT, buf, sizeof(buf));
        assert(strcmp(buf, "Coolant Temp  92 \xc2\xb0" "C  [Ready]") == 0);
        get_model(SD_MODEL_BTN_LANG, buf, sizeof(buf));
        assert(strcmp(buf, "Language      English >") == 0);
        get_model(SD_MODEL_OPT_HINT, buf, sizeof(buf));
        assert(strstr(buf, "clock") != NULL);
        {
            char split_title[48];
            sdata_native_get_published(top_slot, sizeof(top_slot), &split_en, col1, col2);
            sdata_native_get_published_split_title(split_title, sizeof(split_title));
            assert(strcmp(split_title, "Sport Data \xc2\xb7 Ready") == 0);
        }
        assert(strcmp(col2[0], "\xc2\xb0" "C WT") == 0);

        /* 第 2 次切换 -> 繁體中文 */
        ops->on_action(SD_ACT_TOGGLE_LANG);
        assert(read_first_byte(lang_path) == 't');
        get_model(SD_MODEL_LINE_WT, buf, sizeof(buf));
        assert(strcmp(buf, "冷卻水溫      92 \xc2\xb0" "C  [就緒]") == 0);
        get_model(SD_MODEL_BTN_LANG, buf, sizeof(buf));
        assert(strcmp(buf, "介面語言      繁體中文 >") == 0);
        get_model(SD_MODEL_OPT_HINT, buf, sizeof(buf));
        assert(strstr(buf, "頂部時間旁") != NULL);
        {
            char split_title[48];
            sdata_native_get_published(top_slot, sizeof(top_slot), &split_en, col1, col2);
            sdata_native_get_published_split_title(split_title, sizeof(split_title));
            assert(strcmp(split_title, "運動數據 \xc2\xb7 就緒") == 0);
        }
        assert(strcmp(col2[0], "\xc2\xb0" "C 水溫") == 0);

        /* 第 3 次切换 -> Русский. Exercise the real UTF-16 converter as well. */
        ops->on_action(SD_ACT_TOGGLE_LANG);
        assert(read_first_byte(lang_path) == 'r');
        get_model(SD_MODEL_LINE_WT, buf, sizeof(buf));
        assert(strstr(buf, "Темп. ОЖ") && strstr(buf, "92 °C") && strstr(buf, "Готов"));
        get_model(SD_MODEL_LINE_OIL, buf, sizeof(buf));
        assert(strstr(buf, "Темп. масла"));
        get_model(SD_MODEL_BTN_LANG, buf, sizeof(buf));
        assert(strstr(buf, "Язык") && strstr(buf, "Русский >"));
        {
            uint16_t label[128];
            size_t count = sdata_utf8_to_utf16(buf, label, 128u);
            assert(count >= 13u && label[0] == 0x042fu && label[1] == 0x0437u);
            assert(label[count-1] == '>' && label[count] == 0u);
        }
        get_model(SD_MODEL_OPT_HINT, buf, sizeof(buf));
        assert(strstr(buf, "час") && strstr(buf, "BACK"));
        get_model(SD_MODEL_BTN_BG, buf, sizeof(buf));
        assert(strstr(buf, "Фоновый опрос"));
        sdata_native_get_published(top_slot, sizeof(top_slot), &split_en, col1, col2);
        assert(strstr(col2[0], "ОЖ") && strstr(col2[2], "об/мин"));

        /* 第 4 次切换 -> 回到简体中文 */
        ops->on_action(SD_ACT_TOGGLE_LANG);
        assert(read_first_byte(lang_path) == 'z');
        get_model(SD_MODEL_BTN_LANG, buf, sizeof(buf));
        assert(strcmp(buf, "界面语言      简体中文 >") == 0);
    }

    /* MOIP 优先保护 + CDS 车速回落后仅显示当前速度 */
    {
        sdata_native_cds_sample_t cds;
        memset(&cds, 0, sizeof(cds));
        cds.wt_valid = 1;    cds.wt_c = 70;
        cds.fuel_valid = 1;  cds.fuel_01l = 380;
        cds.range_valid = 1; cds.range_km = 500;
        cds.spd_valid = 1;   cds.spd_kmh = 88;
        sdata_native_host_inject_cds(&cds);
        usleep(450000);
        get_model(SD_MODEL_LINE_WT, buf, sizeof(buf));
        assert(strcmp(buf, "冷却水温      92 \xc2\xb0" "C  [就绪]") == 0);
        get_model(SD_MODEL_LINE_FUEL, buf, sizeof(buf));
        assert(strstr(buf, "14.8 L") != NULL);
        get_model(SD_MODEL_LINE_VOLT, buf, sizeof(buf));
        assert(strstr(buf, "|  88 km/h") != NULL);

        cds.spd_kmh = 30;
        sdata_native_host_inject_cds(&cds);
        usleep(450000);
        get_model(SD_MODEL_LINE_VOLT, buf, sizeof(buf));
        assert(strcmp(buf, "电瓶电压      14.2 V  |  30 km/h") == 0);
    }

    ops->destroy();

    /* 预置 lang.cfg="zh-TW\n" 时重启应直接识别为繁體中文（且不影响后续普通 "zh\n"） */
    {
        char lang_path[256];
        FILE *fp;
        /* 隔离语言持久化测试，避免无谓连接上前面用例的 mock server 产生竞态 */
        tcfg.tcp_port = 1u;
        sd_core_set_test_cfg(&tcfg);
        snprintf(lang_path, sizeof(lang_path), "%s/lang.cfg", argv[2]);
        fp = fopen(lang_path, "wb");
        assert(fp != NULL);
        fputs("zh-TW\n", fp);
        fclose(fp);

        ops = sd_core_bind(&host);
        assert(ops != NULL);
        ops->on_action(SD_ACT_OPEN_TOP_MENU);
        get_model(SD_MODEL_OPT_HINT, buf, sizeof(buf));
        assert(strstr(buf, "頂部時間旁") != NULL);
        ops->destroy();

        fp = fopen(lang_path, "wb");
        assert(fp != NULL);
        fputs("zh\n", fp);
        fclose(fp);
        ops = sd_core_bind(&host);
        assert(ops != NULL);
        ops->on_action(SD_ACT_OPEN_TOP_MENU);
        get_model(SD_MODEL_OPT_HINT, buf, sizeof(buf));
        assert(strstr(buf, "顶部时间旁") != NULL);
        ops->destroy();
    }

    printf("[PASS] test_sd_plugin_host\n");
    return 0;
}

/* ============================================================================
 * 真实 src/plugin/sd_plugin_shim.c 宿主机桩与回归测试实现
 * ============================================================================ */
#define SDATA_SHIM_HOST_TEST 1
#include "../src/plugin/sd_plugin_shim.c"
#undef dlopen
#undef dlsym
#undef access
#undef fopen
#undef fwrite
#undef fclose
#undef sleep

typedef struct mock_parcel {
    uint8_t  data[64];
    uint32_t size;
    uint32_t pos;
    int      u32_calls;
    int      i32_calls;
    int      u16_calls;
    int      wstr_calls;
    int      reset_calls;
} mock_parcel_t;

typedef struct mock_shim_env {
    char            dir[256];
    char            log_path[300];
    char            core_path[300];
    uint32_t        wait_ms;
    uint32_t        poll_ms;
    int             retries;
    int             core_exists;
    int             core_load_fail;
    int             bind_delay_ms;
    volatile int    bind_entered;
    volatile int    core_destroyed;
    volatile int    app_freed;
    volatile int    post_free_touch;
    int             vt_match;
    int             sync_reenter_on_trigger;
    int             expose_setpos;
    int             bool_only;
    int             hide_global_op_new;
    int             ecpp_dlopen_hits;

    int             sub_65_registered;
    bmw_delegate_t  main_cb, top_cb, poll_cb;
    volatile int    focused, focus_calls;
    uint32_t        last_action;
    bmw_delegate_t  focus_65_cb;
    bmw_delegate_t  act_open_top_cb;
    bmw_delegate_t  data_range_cb;

    char            last_model_txt[640][128];
    uint32_t        last_triggered_evt;

    volatile int    ui_crit_in;
    volatile int    ui_crit_max;
    int             ui_sleep_us;
} mock_shim_env_t;

static mock_shim_env_t g_env;
static void *g_mock_vt_storage[28];

static void mock_app_d0(void *app)
{
    g_env.app_freed = 1;
    free(app);
}

static int  mock_vt_start(void *self) { (void)self; return 1; }
static int  mock_vt_act(void *self)   { (void)self; return 1; }
static void mock_vt_init(void *self)  { (void)self; }
static void mock_vt_err(void *self, uint32_t c, const bmw_bstr_c_t *m) { (void)self; (void)c; (void)m; }
static void mock_vt_oinit(void *self) { (void)self; }
static void mock_vt_hmsg(void *self)  { (void)self; }

static void *mock_op_new(uint32_t sz) { return malloc((size_t)sz); }

static void mock_wctor_empty(bmw_bstr_w_t *self) { self->data = NULL; }
static void mock_wdtor(bmw_bstr_w_t *self) { free(self->data); self->data = NULL; }
static const uint16_t *mock_wcstr(const bmw_bstr_w_t *self) { return (const uint16_t *)self->data; }

static void mock_act_data_upd(void *app, uint32_t id, int en) { (void)app; (void)id; (void)en; }
static void mock_req_data_val(void *app, uint32_t id) { (void)app; (void)id; }
static void mock_add_data_upd(void *app, uint32_t id, const bmw_delegate_t *cb)
{
    (void)app;
    if (id == SD_DATA_TANKRANGE && cb) g_env.data_range_cb = *cb;
}

static int mock_parcel_u8(const void *p, uint8_t *out)
{
    mock_parcel_t *mp = (mock_parcel_t *)(uintptr_t)p;
    if (mp->pos >= mp->size) return 0;
    *out = mp->data[mp->pos++];
    return 1;
}

static int mock_parcel_u32(const void *p, uint32_t *out)
{
    mock_parcel_t *mp = (mock_parcel_t *)(uintptr_t)p;
    uint32_t v;
    ++mp->u32_calls;
    if (mp->pos + 4u > mp->size) return 0;
    memcpy(&v, mp->data + mp->pos, 4u);
    mp->pos += 4u;
    *out = v;
    return 1;
}

static int mock_parcel_i32(const void *p, int32_t *out)
{
    mock_parcel_t *mp = (mock_parcel_t *)(uintptr_t)p;
    int32_t v;
    ++mp->i32_calls;
    if (mp->pos + 4u > mp->size) return 0;
    memcpy(&v, mp->data + mp->pos, 4u);
    mp->pos += 4u;
    *out = v;
    return 1;
}

static int mock_parcel_u16(const void *p, uint16_t *out)
{
    mock_parcel_t *mp = (mock_parcel_t *)(uintptr_t)p;
    uint16_t v;
    ++mp->u16_calls;
    if (mp->pos + 2u > mp->size) return 0;
    memcpy(&v, mp->data + mp->pos, 2u);
    mp->pos += 2u;
    *out = v;
    return 1;
}

static int mock_parcel_wstr(const void *p, bmw_bstr_w_t *out)
{
    mock_parcel_t *mp = (mock_parcel_t *)(uintptr_t)p;
    uint32_t wlen = 0u;
    uint16_t *buf;
    ++mp->wstr_calls;
    if (mp->pos + 4u > mp->size) return 0;
    memcpy(&wlen, mp->data + mp->pos, 4u);
    if (wlen == 0u || wlen > 20u || mp->pos + 4u + wlen * 2u > mp->size) return 0;
    mp->pos += 4u;
    buf = (uint16_t *)malloc((size_t)(wlen + 1u) * sizeof(uint16_t));
    if (!buf) return 0;
    memcpy(buf, mp->data + mp->pos, (size_t)wlen * 2u);
    buf[wlen] = 0u;
    mp->pos += wlen * 2u;
    out->data = buf;
    return 1;
}

static void mock_parcel_setpos(void *p, uint32_t pos)
{
    mock_parcel_t *mp = (mock_parcel_t *)p;
    ++mp->reset_calls;
    mp->pos = (pos <= mp->size) ? pos : mp->size;
}

static uint32_t mock_parcel_size(const void *p)
{
    const mock_parcel_t *mp = (const mock_parcel_t *)p;
    return mp->size;
}

static uint32_t mock_parcel_avail(const void *p)
{
    const mock_parcel_t *mp = (const mock_parcel_t *)p;
    return (mp->size >= mp->pos) ? (mp->size - mp->pos) : 0u;
}

static int mock_usleep_fn(uint32_t usec)
{
    return usleep(usec);
}

static void mock_core_on_action(uint32_t act_id) { g_env.last_action = act_id; }
static void mock_core_on_focus(int f) { g_env.focused = f; ++g_env.focus_calls; }
static void mock_core_on_rhmi(uint32_t m, const char *v) { (void)m; (void)v; }
static void mock_core_destroy(void)
{
    if (g_env.app_freed) {
        g_env.post_free_touch = 1;
    }
    g_env.core_destroyed = 1;
}

static const sd_core_ops_t g_mock_core_ops = {
    SD_CORE_ABI_VERSION,
    &mock_core_on_action,
    &mock_core_on_focus,
    &mock_core_on_rhmi,
    &mock_core_destroy
};

static const sd_core_ops_t *mock_sd_core_bind(const sd_host_ops_t *host)
{
    (void)host;
    g_env.bind_entered = 1;
    if (g_env.bind_delay_ms > 0) {
        usleep((useconds_t)g_env.bind_delay_ms * 1000u);
    }
    if (g_env.app_freed) {
        g_env.post_free_touch = 1;
    }
    if (g_env.core_load_fail) return NULL;
    return &g_mock_core_ops;
}

void *shim_mock_dlopen(const char *path, int mode)
{
    (void)mode;
    if (!path) return (void *)0x1;
    if (strcmp(path, "libecpp-ne.so.4") == 0) {
        ++g_env.ecpp_dlopen_hits;
        return (void *)0x3;
    }
    if (g_env.core_load_fail) return NULL;
    return (void *)0x2;
}

void *shim_mock_dlsym(void *handle, const char *sym)
{
    if (handle == (void *)0x2) {
        if (strcmp(sym, "sd_core_bind") == 0) return (void *)(uintptr_t)&mock_sd_core_bind;
        return NULL;
    }
    if (handle == (void *)0x3) {
        if (strcmp(sym, "_Znwj") == 0) return (void *)(uintptr_t)&mock_op_new;
        return NULL;
    }
    if (strcmp(sym, "_Znwj") == 0) {
        return g_env.hide_global_op_new ? NULL : (void *)(uintptr_t)&mock_op_new;
    }
    if (strcmp(sym, "_ZN3bmw9PluginApp5startEv") == 0) return (void *)(uintptr_t)&mock_vt_start;
    if (strcmp(sym, "_ZN3bmw9PluginApp8activateEv") == 0) return (void *)(uintptr_t)&mock_vt_act;
    if (strcmp(sym, "_ZN3bmw9PluginApp4initEv") == 0) return (void *)(uintptr_t)&mock_vt_init;
    if (strcmp(sym, "_ZN3bmw9PluginApp7onErrorEjRKNS_11BasicStringIcEE") == 0) return (void *)(uintptr_t)&mock_vt_err;
    if (strcmp(sym, "_ZN3bmw9PluginApp6onInitEv") == 0) return (void *)(uintptr_t)&mock_vt_oinit;
    if (strcmp(sym, "_ZN3bmw9PluginApp13handleMessageERKNS_7MessageE") == 0) return (void *)(uintptr_t)&mock_vt_hmsg;
    if (strcmp(sym, "_ZN3bmw11BasicStringItEC1Ev") == 0) return (void *)(uintptr_t)&mock_wctor_empty;
    if (strcmp(sym, "_ZN3bmw11BasicStringItED1Ev") == 0) return (void *)(uintptr_t)&mock_wdtor;
    if (strcmp(sym, "_ZNK3bmw11BasicStringItE5c_strEv") == 0) return (void *)(uintptr_t)&mock_wcstr;
    if (strcmp(sym, "_ZN3bmw9PluginApp20addDataUpdateHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE") == 0) return (void *)(uintptr_t)&mock_add_data_upd;
    if (strcmp(sym, "_ZN3bmw9PluginApp18activateDataUpdateEjb") == 0) return (void *)(uintptr_t)&mock_act_data_upd;
    if (strcmp(sym, "_ZN3bmw9PluginApp16requestDataValueEj") == 0) return (void *)(uintptr_t)&mock_req_data_val;
    if (strcmp(sym, "_ZNK3bmw6Parcel9readUInt8ERh") == 0)
        return g_env.bool_only ? NULL : (void *)(uintptr_t)&mock_parcel_u8;
    if (strcmp(sym, "_ZNK3bmw6Parcel8readBoolERb") == 0) return (void *)(uintptr_t)&mock_parcel_u8;
    if (strcmp(sym, "_ZNK3bmw6Parcel10readUInt32ERj") == 0) return (void *)(uintptr_t)&mock_parcel_u32;
    if (strcmp(sym, "_ZNK3bmw6Parcel9readInt32ERi") == 0) return (void *)(uintptr_t)&mock_parcel_i32;
    if (strcmp(sym, "_ZNK3bmw6Parcel10readUInt16ERt") == 0) return (void *)(uintptr_t)&mock_parcel_u16;
    if (strcmp(sym, "_ZNK3bmw6Parcel11readWStringERNS_11BasicStringItEE") == 0) return (void *)(uintptr_t)&mock_parcel_wstr;
    if (strcmp(sym, "_ZN3bmw6Parcel10setDataPosEj") == 0) return g_env.expose_setpos ? (void *)(uintptr_t)&mock_parcel_setpos : NULL;
    if (strcmp(sym, "_ZNK3bmw6Parcel4sizeEv") == 0) return (void *)(uintptr_t)&mock_parcel_size;
    if (strcmp(sym, "_ZNK3bmw6Parcel9dataAvailEv") == 0)
        return g_env.bool_only ? NULL : (void *)(uintptr_t)&mock_parcel_avail;
    if (strcmp(sym, "usleep") == 0) return (void *)(uintptr_t)&mock_usleep_fn;
    return NULL;
}

int shim_mock_access(const char *path, int amode)
{
    (void)amode;
    if (strcmp(path, g_env.core_path) == 0) return g_env.core_exists ? 0 : -1;
    return access(path, F_OK);
}

void *shim_mock_fopen(const char *path, const char *mode) { return fopen(path, mode); }
size_t shim_mock_fwrite(const void *ptr, size_t size, size_t nmemb, void *stream) { return fwrite(ptr, size, nmemb, (FILE *)stream); }
int shim_mock_fclose(void *stream) { return fclose((FILE *)stream); }
unsigned int shim_mock_sleep(unsigned int s) { return sleep(s); }

void shim_mock_bstr_c_ctor(bmw_bstr_c_t *self, const char *s) { self->data = (void *)(uintptr_t)s; }
void shim_mock_bstr_c_dtor(bmw_bstr_c_t *self) { self->data = NULL; }

void shim_mock_app_ctor(void *self, void *dispatcher, const bmw_bstr_c_t *name, const void *deps, const void *params)
{
    (void)dispatcher; (void)name; (void)deps; (void)params;
    memset(g_mock_vt_storage, 0, sizeof(g_mock_vt_storage));
    g_mock_vt_storage[2 + 1]  = (void *)(uintptr_t)&mock_app_d0;
    g_mock_vt_storage[2 + 2]  = (void *)(uintptr_t)&mock_vt_start;
    g_mock_vt_storage[2 + 4]  = (void *)(uintptr_t)&mock_vt_act;
    g_mock_vt_storage[2 + 6]  = (void *)(uintptr_t)&mock_vt_init;
    g_mock_vt_storage[2 + 19] = (void *)(uintptr_t)&mock_vt_err;
    g_mock_vt_storage[2 + 20] = (void *)(uintptr_t)&mock_vt_oinit;
    g_mock_vt_storage[2 + 22] = (void *)(uintptr_t)&mock_vt_hmsg;
    g_mock_vt_storage[2 + 23] = g_env.vt_match ? (void *)(uintptr_t)0xfffffffcu : (void *)(uintptr_t)0xdeadbeefu;
    *(void ***)self = &g_mock_vt_storage[2];
}

void shim_mock_add_handler(void *self, uint32_t id, const bmw_delegate_t *cb)
{
    (void)self;
    if (id == SD_ACT_OPEN_TOP_MENU && cb) g_env.act_open_top_cb = *cb;
    if (id == SD_ACT_TOGGLE_BG && cb) g_env.poll_cb = *cb;
}

void shim_mock_add_sub_handler(void *self, uint32_t id, uint32_t sub_id, const bmw_delegate_t *cb)
{
    (void)self;
    if (id == SD_PAGE_MAIN && sub_id == 1u && cb) g_env.main_cb = *cb;
    if (id == SD_PAGE_TOP_MENU && sub_id == 1u && cb) g_env.top_cb = *cb;
    if (id == 65u && sub_id == 1u && cb) {
        g_env.sub_65_registered = 1;
        g_env.focus_65_cb = *cb;
    }
}

void shim_mock_update_model(void *self, uint32_t model_id, const char *text)
{
    int cur;
    (void)self;
    cur = __sync_add_and_fetch(&g_env.ui_crit_in, 1);
    if (cur > g_env.ui_crit_max) g_env.ui_crit_max = cur;
    if (g_env.ui_sleep_us > 0) usleep((useconds_t)g_env.ui_sleep_us);
    if (model_id < 640u && text) {
        snprintf(g_env.last_model_txt[model_id], sizeof(g_env.last_model_txt[model_id]), "%s", text);
    }
    __sync_sub_and_fetch(&g_env.ui_crit_in, 1);
}

void shim_mock_trigger_event(void *self, uint32_t event_id)
{
    g_env.last_triggered_evt = event_id;
    if (g_env.sync_reenter_on_trigger) {
        /* P1-2: 模拟 HMI 主线程在 triggerEvent 内部同步重入 on_page_focus + shim_update_text_utf8 + shim_trace */
        g_env.sync_reenter_on_trigger = 0;
        shim_trace("sync reenter trace inside ui_lock");
        shim_update_text_utf8(self, SD_MODEL_LINE_WT, "reentered_ok");
    }
}

const char *shim_mock_log_path(void)      { return g_env.log_path; }
const char *shim_mock_data_dir(void)      { return g_env.dir; }
const char *shim_mock_core_lib_path(void) { return g_env.core_path; }
uint32_t    shim_mock_wait_ms(void)       { return g_env.wait_ms; }
uint32_t    shim_mock_poll_ms(void)       { return g_env.poll_ms; }
int         shim_mock_retries(void)       { return g_env.retries; }

static void *ui_contender_thread(void *arg)
{
    int k;
    for (k = 0; k < 40; ++k) {
        shim_update_text_utf8(arg, SD_MODEL_LINE_OIL, "bg_thread");
    }
    return NULL;
}

static void reset_shim_env(const char *tmpdir)
{
    memset(&g_env, 0, sizeof(g_env));
    snprintf(g_env.dir, sizeof(g_env.dir), "%s", tmpdir);
    snprintf(g_env.log_path, sizeof(g_env.log_path), "%s/shim_test.log", tmpdir);
    snprintf(g_env.core_path, sizeof(g_env.core_path), "%s/fake_core.so", tmpdir);
    g_env.wait_ms = 50u;
    g_env.poll_ms = 50u;
    g_env.retries = 20;
    g_env.expose_setpos = 1;
}

static void test_page_visibility(const char *tmpdir)
{
    void *app;
    int i;
    mock_parcel_t gain = { .data = {1}, .size = 1 };
    mock_parcel_t loss = { .data = {0}, .size = 1 };
    mock_parcel_t bad = { .data = {2}, .size = 1 };
    reset_shim_env(tmpdir);
    g_env.vt_match = g_env.core_exists = 1;
    g_env.bind_delay_ms = 100;
    app = pluginAppInfo.create(NULL, "SportData", NULL, NULL);
    assert(app && g_env.main_cb.stub && g_env.top_cb.stub);
    vt_activate(app);
    g_env.data_range_cb.stub(app, NULL);
    for (i = 0; i < 200 && !g_env.focus_calls; ++i) usleep(5000);
    assert(g_env.focus_calls > 0 && !g_env.focused);
    g_env.main_cb.stub(app, &gain);
    assert(g_env.focused && gain.pos == 0);
    g_env.focus_65_cb.stub(app, &loss);
    assert(g_env.focused);
    assert(g_env.poll_cb.stub);
    g_env.poll_cb.stub(app, NULL);
    assert(g_env.last_action == SD_ACT_TOGGLE_BG);
    g_env.top_cb.stub(app, &gain);
    g_env.main_cb.stub(app, &loss); /* delayed loss for previous page */
    assert(g_env.focused);
    g_env.top_cb.stub(app, &loss);
    assert(!g_env.focused && loss.pos == 0);
    g_env.data_range_cb.stub(app, NULL);
    vt_activate(app);
    assert(!g_env.focused);
    g_env.main_cb.stub(app, &gain);
    g_env.main_cb.stub(app, &bad);
    assert(!g_env.focused);
    g_env.main_cb.stub(app, NULL);
    assert(!g_env.focused);
    pluginAppInfo.destroy(app);

    reset_shim_env(tmpdir);
    g_env.core_exists = 1;
    g_env.bool_only = 1;
    g_env.expose_setpos = 0;
    g_env.bind_delay_ms = 100;
    app = pluginAppInfo.create(NULL, "SportData", NULL, NULL);
    g_env.main_cb.stub(app, &gain);
    for (i = 0; i < 200 && !g_env.focus_calls; ++i) usleep(5000);
    assert(g_env.focused); /* loader replays a real focus gain */
    g_env.main_cb.stub(app, &loss);
    assert(!g_env.focused);
    pluginAppInfo.destroy(app);
    printf("[PASS] test_page_visibility\n");
}

static void test_shim_p0_p1_regressions(const char *tmpdir)
{
    void *app;
    test_page_visibility(tmpdir);

    /* 1. P0-2: loader_thread 正在执行耗时 bind_fn 期间并发 sd_destroy -> 无 UAF，局部 ops->destroy 被调用 */
    reset_shim_env(tmpdir);
    g_env.vt_match = 1;
    g_env.core_exists = 1;
    g_env.wait_ms = 0u;
    g_env.bind_delay_ms = 120;
    app = pluginAppInfo.create(NULL, "SportData", NULL, NULL);
    assert(app != NULL);
    assert(g_vt_hooked == 1);
    assert(g_loader_started == 1);
    while (!g_env.bind_entered) usleep(2000);
    /* 立刻在 bind_fn 尚未返回时并发销毁：sd_destroy 必须 pthread_join 等待 loader 清理完 ops 后再释放 app */
    pluginAppInfo.destroy(app);
    assert(g_loader_started == 0);
    assert(g_env.core_destroyed == 1);
    assert(g_env.app_freed == 1);
    assert(g_env.post_free_touch == 0);
    assert(g_core == NULL);
    assert(g_app == NULL);

    /* 2. P1-1: g_vt_hooked == 0 安全模式激活、按钮 65 焦点注册、加载错误重推 */
    reset_shim_env(tmpdir);
    g_env.vt_match = 0; /* 触发安全模式 g_vt_hooked == 0 */
    g_env.core_exists = 1;
    g_env.core_load_fail = 1;
    g_env.wait_ms = 150u;
    app = pluginAppInfo.create(NULL, "SportData", NULL, NULL);
    assert(app != NULL);
    assert(g_vt_hooked == 0);
    assert(g_env.sub_65_registered == 1);
    /* 即使 loader 还在等待，用户点按钮(dispatch_action)或收到 tankrange 都必须立刻激活 */
    assert(g_ui_activated == 0);
    g_env.act_open_top_cb.stub(app, NULL);
    assert(g_ui_activated == 1);
    /* 等待 loader 走完失败路径并推送错误提示 */
    usleep(220000);
    assert(strcmp(g_env.last_model_txt[SD_MODEL_LINE_FUEL], "Core library load error") == 0);
    /* 清空展示后模拟按钮 65 聚焦重推错误文案 */
    g_env.last_model_txt[SD_MODEL_LINE_FUEL][0] = '\0';
    g_env.focus_65_cb.stub(app, NULL);
    assert(strcmp(g_env.last_model_txt[SD_MODEL_LINE_FUEL], "Core library load error") == 0);
    pluginAppInfo.destroy(app);

    /* 安全模式下无需任何手动点击，等待期结束后 loader 自动放开 g_ui_activated = 1 */
    reset_shim_env(tmpdir);
    g_env.vt_match = 0;
    g_env.core_exists = 0;
    g_env.wait_ms = 60u;
    g_env.poll_ms = 40u;
    g_env.retries = 20;
    app = pluginAppInfo.create(NULL, "SportData", NULL, NULL);
    assert(app != NULL && g_vt_hooked == 0);
    usleep(120000);
    assert(g_ui_activated == 1);
    pluginAppInfo.destroy(app);

    /* 3. P1-2: 独立 g_log_mtx / g_ui_mtx 双向互斥 + 同线程安全重入零死锁 */
    reset_shim_env(tmpdir);
    g_env.vt_match = 1;
    g_env.core_exists = 0;
    g_env.wait_ms = 1000u;
    app = pluginAppInfo.create(NULL, "SportData", NULL, NULL);
    assert(app != NULL);
    g_ui_activated = 1;
    g_env.sync_reenter_on_trigger = 1;
    shim_trigger_event(app, SD_EVT_OPEN_TOP_MENU);
    assert(g_env.last_triggered_evt == SD_EVT_OPEN_TOP_MENU);
    assert(strcmp(g_env.last_model_txt[SD_MODEL_LINE_WT], "reentered_ok") == 0);

    /* 多线程并发调 shim_update_text_utf8（主线程 + 后台线程）：验证严格互斥 ui_crit_max == 1 */
    {
        pthread_t bg;
        int k;
        g_env.ui_crit_in = 0;
        g_env.ui_crit_max = 0;
        g_env.ui_sleep_us = 1000;
        assert(pthread_create(&bg, NULL, &ui_contender_thread, app) == 0);
        for (k = 0; k < 40; ++k) {
            shim_update_text_utf8(app, SD_MODEL_LINE_WT, "hmi_main");
        }
        pthread_join(bg, NULL);
        assert(g_env.ui_crit_max == 1);
    }
    pluginAppInfo.destroy(app);

    /* 4. P1-7: parcel_read_i32 防游标错位回归测试 */
    reset_shim_env(tmpdir);
    g_env.vt_match = 1;
    g_env.core_exists = 0;
    g_env.wait_ms = 1000u;
    g_env.expose_setpos = 1;
    app = pluginAppInfo.create(NULL, "SportData", NULL, NULL);
    assert(app != NULL);
    {
        mock_parcel_t mp;
        int32_t out_v = -1;
        uint16_t u16v = 345u;
        uint32_t big = 0x00010004u;
        uint16_t wstr_chars[6] = { ' ', '4', '2', '0', 'k', 'm' };
        uint32_t wlen = 6u;

        /* 4a: 精确 2 字节 uint16 -> 直接命中 readUInt16，不调用 readUInt32 */
        memset(&mp, 0, sizeof(mp));
        memcpy(mp.data, &u16v, 2u);
        mp.size = 2u;
        assert(parcel_read_i32(&mp, &out_v) == 1 && out_v == 345);
        assert(mp.u16_calls == 1 && mp.u32_calls == 0);

        /* 4b: 带 4 字节前导已读游标 (init_pos=4) 的宽字符串 " 420km" -> 读出 420 */
        memset(&mp, 0, sizeof(mp));
        mp.pos = 4u;
        memcpy(mp.data + 4u, &wlen, 4u);
        memcpy(mp.data + 8u, wstr_chars, sizeof(wstr_chars));
        mp.size = 8u + (uint32_t)sizeof(wstr_chars);
        out_v = -1;
        assert(parcel_read_i32(&mp, &out_v) == 1 && out_v == 420);

        /* 4c: 4 字节无符号超限值 (>10000) -> 拒绝，不误读错位数据，且复位游标 */
        memset(&mp, 0, sizeof(mp));
        memcpy(mp.data, &big, 4u);
        mp.size = 4u;
        out_v = -1;
        assert(parcel_read_i32(&mp, &out_v) == 0);
        assert(mp.pos == 0u && mp.reset_calls >= 1);
    }
    pluginAppInfo.destroy(app);

    /* 4d: 缺失 setDataPos 时，若 u32 读出超限值推进了游标，绝不继续读后面故意放置的假 u16(123) */
    reset_shim_env(tmpdir);
    g_env.vt_match = 1;
    g_env.core_exists = 0;
    g_env.wait_ms = 1000u;
    g_env.expose_setpos = 0;
    app = pluginAppInfo.create(NULL, "SportData", NULL, NULL);
    assert(app != NULL);
    {
        mock_parcel_t mp;
        int32_t out_v = -1;
        uint32_t big = 0x12345678u;
        uint16_t decoy = 123u;
        memset(&mp, 0, sizeof(mp));
        memcpy(mp.data, &big, 4u);
        memcpy(mp.data + 4u, &decoy, 2u);
        mp.size = 6u; /* >4 字节先试 wstr (失败且不推游标)，再试 u32 (推游标4B但>10000) -> 必须中止 */
        assert(parcel_read_i32(&mp, &out_v) == 0);
        assert(mp.u16_calls == 0);
    }
    pluginAppInfo.destroy(app);

    /* 5. C1A 兼容：全局作用域缺失 _Znwj 时自动回退 dlopen("libecpp-ne.so.4") */
    reset_shim_env(tmpdir);
    g_env.vt_match = 1;
    g_env.core_exists = 0;
    g_env.wait_ms = 1000u;
    g_env.hide_global_op_new = 1;
    app = pluginAppInfo.create(NULL, "SportData", NULL, NULL);
    assert(app != NULL);
    assert(g_env.ecpp_dlopen_hits == 1);
    pluginAppInfo.destroy(app);

    printf("[PASS] test_shim_p0_p1_regressions\n");
}
