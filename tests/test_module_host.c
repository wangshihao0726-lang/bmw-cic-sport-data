/*
 * 宿主机 CFW V1 原生模块动态联调驱动器。
 * 连接指定的模拟 MOIP 1.2 本地端口，真实启动后台轮询线程，验证：
 *   1. init / rows / refresh 后台异步更新
 *   2. 7 行 Sport Data 数值渲染
 *   3. select(0) 切换 Top Temp ON/OFF
 *   4. select(6) 真实写入 Debug Snapshot 文件
 *   5. event(DATA_UPDATE 241) 时钟更新
 *   6. 可见性切换与断线超时回退 --
 *   7. shutdown 干净退出线程无挂起
 *
 * 用法: test_module_host <port> <data_dir>
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cicfw/module.h"
#include "sdata/moip_ro.h"
#include "sdata/plat.h"
#include "sdata/ui_model.h"

extern const CicFwModuleV1 *cicfw_module_query(void);
extern void sdata_module_test_configure(const sdata_moip_cfg_t *cfg,
                                        const char *data_dir,
                                        uint32_t poll_ms,
                                        uint32_t timeout_ms);

static volatile int g_refresh_count = 0;
static int g_log_count = 0;

static void mock_refresh(void *ctx)
{
    (void)ctx;
    __sync_fetch_and_add(&g_refresh_count, 1);
}

static void mock_log(void *ctx, const char *text)
{
    (void)ctx;
    ++g_log_count;
    printf("[HOST-LOG] %s\n", text ? text : "");
}

static int mock_parcel_bytes(void *ctx, const void *parcel, unsigned char *buf, unsigned cap)
{
    const char *s = (const char *)parcel;
    unsigned n;
    (void)ctx;
    if (!s) return -1;
    n = (unsigned)strlen(s);
    if (buf && cap > 0u) {
        unsigned cp = (n < cap) ? n : cap;
        memcpy(buf, s, cp);
    }
    return (int)n;
}

static void print_rows(const char *tag, char rows[][CICFW_ROW_MAX], int n)
{
    int i;
    printf("=== %s (%d rows) ===\n", tag, n);
    for (i = 0; i < n; ++i) {
        printf("  [%d] %s\n", i, rows[i]);
    }
}

int main(int argc, char **argv)
{
    uint16_t port;
    const char *data_dir;
    sdata_moip_cfg_t cfg;
    CicFwHostV1 host;
    const CicFwModuleV1 *mod;
    void *self = NULL;
    char rows[SDATA_UI_ROW_COUNT][CICFW_ROW_MAX];
    int n, waits = 0, got_live = 0;
    char snap_path[256];
    char snap_buf[2048];
    size_t snap_len = 0u;

    if (argc != 3) {
        fprintf(stderr, "usage: %s <port> <data_dir>\n", argv[0]);
        return 2;
    }
    port = (uint16_t)atoi(argv[1]);
    data_dir = argv[2];

    memset(&cfg, 0, sizeof(cfg));
    cfg.port = port;
    cfg.tester = SDATA_MOIP_DEFAULT_TESTER;
    cfg.no_settle = 1;
    sdata_module_test_configure(&cfg, data_dir, 80u, 500u);

    memset(&host, 0, sizeof(host));
    host.abi_major = CICFW_MODULE_ABI_MAJOR;
    host.struct_size = (uint32_t)sizeof(host);
    host.refresh = mock_refresh;
    host.log = mock_log;
    host.parcel_bytes = mock_parcel_bytes;
    host.dir = data_dir;
    host.data_dir = data_dir;

    mod = cicfw_module_query();
    assert(mod != NULL);
    assert(mod->abi_major == CICFW_MODULE_ABI_MAJOR);
    assert(mod->init(&host, &self) == 0);
    assert(self != NULL);

    /* 注入 RHMI 时钟事件 */
    assert(mod->event(self, CICFW_MOD_EV_DATA_UPDATE, 241u, "2026-12-21 16:41") == 1);
    assert(mod->event(self, CICFW_MOD_EV_DATA_UPDATE, 231u, "SPD") == 1);

    /* 等待后台线程从模拟 MOIP 读取到真实数据 */
    while (waits < 40) {
        n = mod->rows(self, rows, SDATA_UI_ROW_COUNT);
        if (n == SDATA_UI_ROW_COUNT &&
            strstr(rows[1], "WT 92C | OIL 88C") != NULL &&
            strstr(rows[2], "RPM 961 | THR 12%") != NULL &&
            strstr(rows[3], "GEAR D3") != NULL &&
            strstr(rows[4], "VOLT 14.2V | FUEL 38.5L") != NULL) {
            got_live = 1;
            break;
        }
        sdata_sleep_ms(100u);
        ++waits;
    }
    print_rows("LIVE", rows, n);
    assert(got_live == 1);
    assert(g_refresh_count > 0);
    assert(strstr(rows[0], "Top Temp ON  [16:41  92C]") != NULL);
    assert(strstr(rows[5], "ON [Bar-Clock] | SYNC FF7") != NULL);

    /* 切换 Top Temp OFF */
    assert(mod->select(self, SDATA_ROW_TOP_TEMP) == CICFW_SEL_STAY);
    n = mod->rows(self, rows, SDATA_UI_ROW_COUNT);
    assert(strstr(rows[0], "Top Temp OFF [16:41]") != NULL);

    /* 保存 Debug Snapshot */
    assert(mod->select(self, SDATA_ROW_SNAPSHOT) == CICFW_SEL_STAY);
    n = mod->rows(self, rows, SDATA_UI_ROW_COUNT);
    assert(strstr(rows[6], "(OK #1)") != NULL);
    snprintf(snap_path, sizeof(snap_path), "%s/sport_data_snapshot.txt", data_dir);
    assert(sdata_file_read_all(snap_path, snap_buf, sizeof(snap_buf), &snap_len) == 0);
    assert(strstr(snap_buf, "WT=92") != NULL && strstr(snap_buf, "VOLT=14.2") != NULL && strstr(snap_buf, "FUEL=38.5") != NULL);

    /* 切到不可见并等待超过超时时间 (500ms)，验证数值撤回为 -- */
    assert(mod->event(self, CICFW_MOD_EV_VISIBILITY, 0u, NULL) == 1);
    sdata_sleep_ms(650u);
    n = mod->rows(self, rows, SDATA_UI_ROW_COUNT);
    print_rows("EXPIRED", rows, n);
    assert(strstr(rows[1], "WT -- | OIL --") != NULL);
    assert(strstr(rows[4], "VOLT -- | FUEL --") != NULL);

    /* 干净退出 */
    mod->shutdown(self);
    assert(g_log_count >= 2);
    printf("MODULE HOST E2E TEST PASSED (refreshes=%d).\n", g_refresh_count);
    return 0;
}
