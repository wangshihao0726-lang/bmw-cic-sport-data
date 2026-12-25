/*
 * 核心纯 C 模块单元测试：
 *   - 严格只读白名单（含 0x14 与所有写入/安全/复位/刷写服务拒绝）
 *   - MOIP 1.2 组帧与解帧（版本、状态、注册表、诊断应答、processing、MOST 错误）
 *   - 整数无除法辅助、遥测解码、超时撤回、pid_map.ini 安全过滤
 *   - B0909 状态栏指纹与合成、UI 7 行渲染与按键交互、Debug Snapshot 生成
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>
#include "sdata/hmi_native_b0909.h"
#include "sdata/hmi_profile.h"
#include "sdata/math_u32.h"
#include "sdata/moip_ro.h"
#include "sdata/statusbar_b0909.h"
#include "sdata/telemetry.h"
#include "sdata/ui_model.h"

#include "../src/core/hmi_split.h"

/* A menu may be dismissed by hiding its container. The child list keeps
 * its own visible bit even while iDrive focus has returned to the left. */
struct test_chooser {
    void **methods;
    int local, parent;
};

static int test_visible_in_tree(void *obj)
{
    struct test_chooser *chooser = (struct test_chooser *)obj;
    return chooser->local && chooser->parent;
}

static int test_local_only(void *obj)
{
    return ((struct test_chooser *)obj)->local;
}

static void test_split_hidden_chooser(void)
{
    unsigned slot;
    for (slot = 23u; slot <= 24u; ++slot) {
        void *vt[26] = {0};
        struct test_chooser menu = {vt, 1, 1};
        uintptr_t tree = (uintptr_t)test_visible_in_tree;
        split_rows_t rows = {0};
        char v[5][32] = {"12", "15", "0", "12.2", "22.0"};
        char u[5][16] = {"C", "C", "rpm", "V", "L"};
        int open;
        vt[slot] = (void *)test_visible_in_tree;
        vt[slot + 1u] = (void *)test_local_only;
        open = split_list_visible(&menu, slot, tree);
        assert(open == 1 && split_trip_blocked(&rows, open, 1));
        menu.parent = 0;
        open = split_list_visible(&menu, slot, tree);
        assert(open == 0 && !split_trip_blocked(&rows, open, 1));
        assert(split_plan(&rows, 1, 1, 0, v, u) == SPLIT_PAINT);
        split_painted(&rows, v, u);
        menu.parent = 1;
        open = split_list_visible(&menu, slot, tree);
        assert(open == 1 && split_trip_blocked(&rows, open, 0));
        assert(rows.painted && !rows.visible_last);
        assert(split_trip_blocked(&rows, -1, 1));
        assert(!split_trip_blocked(&rows, 0, 0));
        assert(split_plan(&rows, 0, 1, 0, v, u) == SPLIT_RESTORE);
        rows.painted = 0;
        assert(split_trip_blocked(&rows, 0, 0));
        menu.local = 0;
        assert(split_list_visible(&menu, slot, tree) == 0);
        vt[slot] = (void *)test_local_only;
        assert(split_list_visible(&menu, slot, tree) < 0);
        vt[slot] = NULL;
        assert(split_list_visible(&menu, slot, tree) < 0);
    }
    puts("[PASS] test_split_hidden_chooser");
}

static void test_split_off_on_visible_trip(void)
{
    split_rows_t s = {0};
    char v[5][32] = {"26", "26", "0", "12.2", "15.5"};
    char u[5][16] = {"C", "C", "rpm", "V", "L"};
    int i, ctrl = 0, trip = 0, next = 0;
    assert(split_bind_trip(&s, &ctrl, &trip));

    /* A trip list which still reports local visibility can belong to a
     * hidden panel. Don't repaint it or consume the pending OFF there. */
    assert(split_plan(&s, 1, 1, 0, v, u) == SPLIT_PAINT);
    split_painted(&s, v, u);
    assert(split_plan(&s, 0, -1, 0, v, u) == SPLIT_IDLE);
    assert(split_plan(&s, 0, 0, 0, v, u) == SPLIT_IDLE);
    assert(!split_bind_trip(&s, &ctrl, &trip));
    assert(s.painted && !s.visible_last);
    assert(split_plan(&s, 0, 1, 0, v, u) == SPLIT_RESTORE);
    s.painted = 0;
    assert(split_plan(&s, 0, 1, 0, v, u) == SPLIT_IDLE);

    /* The trip pane is still selected when ON is pressed from the left.
     * Resume it immediately, including when all 10 cells are unchanged. */
    for (i = 0; i < 8; ++i) {
        assert(split_plan(&s, 1, 1, 0, v, u) == SPLIT_PAINT);
        split_painted(&s, v, u);
        assert(split_plan(&s, 0, 1, 0, v, u) == SPLIT_RESTORE);
        s.painted = 0;
    }
    split_painted(&s, v, u);
    assert(split_bind_trip(&s, &ctrl, &next));
    assert(split_plan(&s, 0, 1, 0, v, u) == SPLIT_IDLE);
    split_painted(&s, v, u);
    assert(split_bind_trip(&s, &trip, &next));
    assert(split_plan(&s, 0, 1, 0, v, u) == SPLIT_IDLE);
    puts("[PASS] test_split_off_on_visible_trip");
}

static void test_split_focus_transitions(void)
{
    enum split_phase p = SPLIT_LEFT;
    int i;
    assert(split_phase_next(p, 0, 0, 0) == SPLIT_LEFT);
    for (i = 0; i < 250; ++i) {
        p = split_phase_next(p, 1, 0, 0);
        assert(p == SPLIT_RIGHT);
    }
    /* The pane can drop focus a tick before its chooser is visible. */
    p = split_phase_next(p, 0, 0, 0);
    assert(p == SPLIT_SETTLING);
    p = split_phase_next(p, 0, 1, 0);
    assert(p == SPLIT_PICKER);
    p = split_phase_next(p, 0, 0, 1);
    assert(p == SPLIT_PICKER);
    p = split_phase_next(p, 0, 0, 0);
    assert(p == SPLIT_SETTLING);
    p = split_phase_next(p, 1, 0, 0);
    assert(p == SPLIT_RIGHT);
    p = split_phase_next(p, 0, 0, 0);
    assert(p == SPLIT_SETTLING);
    assert(split_phase_next(p, 0, 0, 0) == SPLIT_LEFT);
    assert(split_phase_next(p, 0, 0, -1) == SPLIT_UNKNOWN);
    assert(split_phase_next(p, 2, 0, 0) == SPLIT_UNKNOWN);
    assert(split_phase_next(p, 0, 2, 0) == SPLIT_UNKNOWN);
    assert(split_phase_next(p, 1, 1, 0) != SPLIT_LEFT);
    puts("[PASS] test_split_focus_transitions");
}

static void test_split_handoff(void)
{
    split_rows_t s = {0};
    char v[5][32] = {"96", "99", "0", "12.1", "56.5"};
    char u[5][16] = {"C", "C", "rpm", "V", "L"};
    int i;
    assert(split_plan(&s, 0, 1, 0, v, u) == SPLIT_IDLE);
    assert(split_plan(&s, 1, 0, 0, v, u) == SPLIT_IDLE);
    assert(split_plan(&s, 1, 1, 0, v, u) == SPLIT_PAINT);
    split_painted(&s, v, u);
    assert(split_plan(&s, 1, 1, 0, v, u) == SPLIT_IDLE);
    strcpy(v[2], "709");
    assert(split_plan(&s, 1, 1, 0, v, u) == SPLIT_PAINT);
    split_painted(&s, v, u);
    /* A right push must not call the trip controller, even once, while
     * the focus outline is moving. A deferred OFF must survive that gap. */
    for (i = 0; i < 24; ++i) {
        assert(split_plan(&s, i < 12, 1, 1, v, u) == SPLIT_IDLE);
        assert(s.painted && !s.visible_last);
    }
    assert(split_plan(&s, 0, 1, 0, v, u) == SPLIT_RESTORE);
    s.painted = 0;
    assert(split_plan(&s, 0, 1, 0, v, u) == SPLIT_IDLE);
    assert(split_plan(&s, 1, 1, 0, v, u) == SPLIT_PAINT);
    split_painted(&s, v, u);
    assert(split_plan(&s, 1, 1, 1, v, u) == SPLIT_IDLE);
    assert(s.painted && !s.visible_last);
    assert(split_plan(&s, 1, 1, 0, v, u) == SPLIT_PAINT);
    split_painted(&s, v, u);
    assert(split_plan(&s, 0, 1, 0, v, u) == SPLIT_RESTORE);
    s.painted = 0;
    assert(split_plan(&s, 0, 1, 1, v, u) == SPLIT_IDLE);
    assert(split_plan(&s, 1, 1, 0, v, u) == SPLIT_PAINT);
    split_painted(&s, v, u);
    for (i = 0; i < 3; ++i) assert(split_plan(&s, 1, 1, 0, v, u) == SPLIT_IDLE);
    assert(split_plan(&s, 1, 1, 0, v, u) == SPLIT_PAINT);
    split_painted(&s, v, u);
    assert(split_plan(&s, 0, 0, 0, v, u) == SPLIT_IDLE);
    assert(split_plan(&s, 0, 1, 0, v, u) == SPLIT_RESTORE);
    /* A constantly changing RPM must not prevent periodic repair of cells
     * independently refreshed by the factory trip computer. */
    assert(split_plan(&s, 1, 1, 0, v, u) == SPLIT_PAINT);
    split_painted(&s, v, u);
    for (i = 0; i < 3; ++i) {
        v[2][0] = (char)('1' + i);
        assert(split_plan(&s, 1, 1, 0, v, u) == SPLIT_PAINT);
        split_painted(&s, v, u);
    }
    assert(split_plan(&s, 1, 1, 0, v, u) == SPLIT_PAINT);
    puts("[PASS] test_split_handoff");
}

/* A native trip update can arrive after any paint and before the next
 * 500 ms tick. Letting it through even for one frame is a regression. */
static void test_split_trip_writes(void)
{
    split_rows_t s = {0};
    int ctrl = 0, trip = 0, other = 0, i, col;
    int rows[5] = {6, 2, 1, 8, 5};
    int duplicate[5] = {6, 2, 1, 2, 5};
    int missing[5] = {6, 2, -1, 8, 5};
    char v[5][32] = {"66", "58", "1337", "14.3", "14.0"};
    char u[5][16] = {"C", "C", "rpm", "V", "L"};
    assert(split_bind_trip(&s, &ctrl, &trip));
    assert(split_track_rows(&s, rows));
    assert(!split_cell_command(&s, &trip, 2, 1)); /* not painted yet */
    split_painted(&s, v, u);
    /* The video shows travel time/distance replacing commands 2/3,
     * then consumption/average speed replacing 4/5 on a different tick. */
    for (i = 0; i < 5; ++i) {
        for (col = 1; col <= 2; ++col) {
            assert(split_cell_command(&s, &trip, rows[i], col) == i + 1);
            assert(!split_cell_command(&s, &other, rows[i], col));
        }
        assert(!split_cell_command(&s, &trip, rows[i], 0));
        assert(!split_cell_command(&s, &trip, rows[i], 3));
    }
    assert(!split_cell_command(&s, &trip, -1, 2));
    assert(!split_cell_command(&s, &trip, 4, 1));
    assert(split_trip_blocked(&s, 1, 1));
    assert(!split_cell_command(&s, &trip, 2, 1));
    split_painted(&s, v, u);
    assert(split_plan(&s, 0, 1, 0, v, u) == SPLIT_RESTORE);
    assert(!split_cell_command(&s, &trip, 2, 1));
    split_painted(&s, v, u);
    assert(!split_track_rows(&s, duplicate));
    assert(!split_cell_command(&s, &trip, 2, 1));
    assert(!split_track_rows(&s, missing));
    rows[1] = 3;
    assert(split_track_rows(&s, rows) && split_full_refresh(&s));
    split_painted(&s, v, u);
    assert(!split_cell_command(&s, &trip, 2, 1));
    assert(split_cell_command(&s, &trip, 3, 1) == 2);
    assert(split_bind_trip(&s, &ctrl, &other));
    assert(!split_cell_command(&s, &other, 3, 1));
    puts("[PASS] test_split_trip_writes");
}

static void test_math(void)
{
    char buf[64];
    assert(sdata_udiv32(1000u, 10u) == 100u);
    assert(sdata_umod32(1007u, 10u) == 7u);
    assert(sdata_udiv32(0xffffffffu, 1000000u) == 4294u);
    assert(sdata_sdiv32(-105, 4) == -26);
    assert(sdata_sdiv32(105, -4) == -26);
    assert(sdata_sdiv32(-105, -4) == 26);
    assert(sdata_smod32(-105, 4) == -1);
    assert(sdata_udiv32(10u, 0u) == 0u);
    assert(sdata_sdiv32(10, 0) == 0);

    buf[0] = '\0';
    sdata_append_fixed(buf, sizeof(buf), 142, 1u);
    assert(sdata_str_eq(buf, "14.2"));
    buf[0] = '\0';
    sdata_append_fixed(buf, sizeof(buf), -5, 1u);
    assert(sdata_str_eq(buf, "-0.5"));
    buf[0] = '\0';
    sdata_append_u32_pad(buf, sizeof(buf), 7u, 3u, '0');
    assert(sdata_str_eq(buf, "007"));

    {
        uint8_t out[8];
        size_t n = 0u;
        assert(sdata_parse_hex_bytes("22 F1 50", out, sizeof(out), &n) == 0);
        assert(n == 3u && out[0] == 0x22u && out[1] == 0xf1u && out[2] == 0x50u);
    }
    {
        uint32_t hv = 0u;
        int32_t iv = 0;
        uint32_t uv = 0u;
        assert(sdata_parse_hex_u32("0x08c4e9d4", &hv) == 0 && hv == 0x08c4e9d4u);
        assert(sdata_parse_hex_u32("  0XDEADBEEF  ", &hv) == 0 && hv == 0xdeadbeefu);
        assert(sdata_parse_hex_u32("1a2b", &hv) == 0 && hv == 0x1a2bu);
        assert(sdata_parse_hex_u32("", &hv) != 0);
        assert(sdata_parse_hex_u32("0x", &hv) != 0);
        assert(sdata_parse_hex_u32("0x123456789", &hv) != 0);
        assert(sdata_parse_hex_u32("0x12GG", &hv) != 0);

        /* P1-7 / #8 P1-5: 严格整数解析边界（拒小数/尾垃圾/32位溢出回绕） */
        assert(sdata_parse_i32("2147483647", &iv) == 0 && iv == 2147483647);
        assert(sdata_parse_i32("-2147483648", &iv) == 0 && iv == (-2147483647 - 1));
        assert(sdata_parse_i32("  -42 \r\n", &iv) == 0 && iv == -42);
        assert(sdata_parse_i32("0.75", &iv) != 0);
        assert(sdata_parse_i32("68abc", &iv) != 0);
        assert(sdata_parse_i32("12 34", &iv) != 0);
        assert(sdata_parse_i32("2147483648", &iv) != 0);
        assert(sdata_parse_i32("-2147483649", &iv) != 0);

        assert(sdata_parse_u32("0", &uv) == 0 && uv == 0u);
        assert(sdata_parse_u32("4294967295", &uv) == 0 && uv == 4294967295u);
        assert(sdata_parse_u32("  10200  ", &uv) == 0 && uv == 10200u);
        assert(sdata_parse_u32("4294967296", &uv) != 0);
        assert(sdata_parse_u32("4294967299", &uv) != 0);
        assert(sdata_parse_u32("68abc", &uv) != 0);
        assert(sdata_parse_u32("1.5", &uv) != 0);
        assert(sdata_parse_u32("-1", &uv) != 0);
    }
    printf("[PASS] test_math\n");
}

static void test_allowlist(void)
{
    /* 允许的只读服务 */
    static const uint8_t ok_1a[]   = { 0x1a, 0x80 };
    static const uint8_t ok_21[]   = { 0x21, 0x0b };
    static const uint8_t ok_22[]   = { 0x22, 0xf1, 0x50 };
    static const uint8_t ok_22m[]  = { 0x22, 0xf1, 0x50, 0xf1, 0x90 };
    static const uint8_t ok_2c10[] = { 0x2c, 0x10, 0x01, 0x02, 0x03, 0x04 };
    static const uint8_t ok_2c01[] = { 0x2c, 0x01, 0xf2, 0x00, 0x12, 0x34, 0x01, 0x01 };
    static const uint8_t ok_2c03[] = { 0x2c, 0x03, 0xf3, 0x01 };
    static const uint8_t ok_3e[]   = { 0x3e, 0x80 };

    /* 必须严格拒绝的服务（包含全部 0x14 ClearDTC 形式） */
    static const uint8_t ng_14a[]  = { 0x14, 0xff, 0x00 };
    static const uint8_t ng_14b[]  = { 0x14, 0xff, 0xff };
    static const uint8_t ng_14c[]  = { 0x14, 0xff, 0xff, 0xff };
    static const uint8_t ng_10[]   = { 0x10, 0x03 };
    static const uint8_t ng_11[]   = { 0x11, 0x01 };
    static const uint8_t ng_27[]   = { 0x27, 0x01 };
    static const uint8_t ng_2e[]   = { 0x2e, 0xf1, 0x90, 0x00 };
    static const uint8_t ng_2f[]   = { 0x2f, 0x12, 0x34, 0x03 };
    static const uint8_t ng_30[]   = { 0x30, 0x01 };
    static const uint8_t ng_31[]   = { 0x31, 0x01, 0xff, 0x00 };
    static const uint8_t ng_34[]   = { 0x34, 0x00, 0x44 };
    static const uint8_t ng_36[]   = { 0x36, 0x01, 0xaa };
    static const uint8_t ng_37[]   = { 0x37 };
    static const uint8_t ng_3b[]   = { 0x3b, 0x01 };
    static const uint8_t ng_85[]   = { 0x85, 0x02 };
    static const uint8_t ng_2c_bad[] = { 0x2c, 0x03, 0x10, 0x01 };
    static const uint8_t ng_22_even[] = { 0x22, 0xf1 };
    static const uint8_t ng_2c10_odd[] = { 0x2c, 0x10, 0x01, 0x02, 0x03 };

    assert(sdata_diag_allowed(ok_1a, sizeof(ok_1a)) == 1);
    assert(sdata_diag_allowed(ok_21, sizeof(ok_21)) == 1);
    assert(sdata_diag_allowed(ok_22, sizeof(ok_22)) == 1);
    assert(sdata_diag_allowed(ok_22m, sizeof(ok_22m)) == 1);
    assert(sdata_diag_allowed(ok_2c10, sizeof(ok_2c10)) == 1);
    assert(sdata_diag_allowed(ok_2c01, sizeof(ok_2c01)) == 1);
    assert(sdata_diag_allowed(ok_2c03, sizeof(ok_2c03)) == 1);
    assert(sdata_diag_allowed(ok_3e, sizeof(ok_3e)) == 1);

    assert(sdata_diag_allowed(ng_14a, sizeof(ng_14a)) == 0);
    assert(sdata_diag_allowed(ng_14b, sizeof(ng_14b)) == 0);
    assert(sdata_diag_allowed(ng_14c, sizeof(ng_14c)) == 0);
    assert(sdata_diag_allowed(ng_10, sizeof(ng_10)) == 0);
    assert(sdata_diag_allowed(ng_11, sizeof(ng_11)) == 0);
    assert(sdata_diag_allowed(ng_27, sizeof(ng_27)) == 0);
    assert(sdata_diag_allowed(ng_2e, sizeof(ng_2e)) == 0);
    assert(sdata_diag_allowed(ng_2f, sizeof(ng_2f)) == 0);
    assert(sdata_diag_allowed(ng_30, sizeof(ng_30)) == 0);
    assert(sdata_diag_allowed(ng_31, sizeof(ng_31)) == 0);
    assert(sdata_diag_allowed(ng_34, sizeof(ng_34)) == 0);
    assert(sdata_diag_allowed(ng_36, sizeof(ng_36)) == 0);
    assert(sdata_diag_allowed(ng_37, sizeof(ng_37)) == 0);
    assert(sdata_diag_allowed(ng_3b, sizeof(ng_3b)) == 0);
    assert(sdata_diag_allowed(ng_85, sizeof(ng_85)) == 0);
    assert(sdata_diag_allowed(ng_2c_bad, sizeof(ng_2c_bad)) == 0);
    assert(sdata_diag_allowed(ng_22_even, sizeof(ng_22_even)) == 0);
    assert(sdata_diag_allowed(ng_2c10_odd, sizeof(ng_2c10_odd)) == 0);
    assert(sdata_diag_allowed(NULL, 0u) == 0);

    /* 确保 build_request 同样拒绝 0x14 及广播 ECU 地址 0xDF / 0xFF */
    {
        uint8_t pkt[64];
        assert(sdata_ecu_addr_allowed(0x12u) == 1);
        assert(sdata_ecu_addr_allowed(0xdfu) == 0);
        assert(sdata_ecu_addr_allowed(0xffu) == 0);
        assert(sdata_moip_build_request(pkt, sizeof(pkt), 0xf7u, 0xdfu, ok_1a, sizeof(ok_1a)) < 0);
        assert(sdata_moip_build_request(pkt, sizeof(pkt), 0xf7u, 0xffu, ok_1a, sizeof(ok_1a)) < 0);
        assert(sdata_moip_build_request(pkt, sizeof(pkt), 0xf7u, 0x12u, ng_14c, sizeof(ng_14c)) < 0);
        assert(sdata_moip_build_request(pkt, sizeof(pkt), 0xf7u, 0x12u, ok_1a, sizeof(ok_1a)) == 16);
        assert(pkt[0] == 0x00 && pkt[1] == 0x10 && pkt[6] == 0x06 && pkt[7] == 0xf7);
        assert(pkt[9] == 0x50 && pkt[12] == 0xf7 && pkt[13] == 0x12 && pkt[14] == 0x1a && pkt[15] == 0x80);
    }
    /* P0-2 回归：abort_flag 置位后 sdata_moip_open 必须保留 abort_flag 并立即失败 */
    {
        sdata_moip_t m;
        sdata_moip_cfg_t cfg;
        sdata_moip_init(&m);
        memset(&cfg, 0, sizeof(cfg));
        cfg.port = 10200u;
        cfg.tester = 0xf7u;
        sdata_moip_request_abort(&m);
        assert(m.abort_flag == 1);
        assert(sdata_moip_open(&m, &cfg, 5000u) == -1);
        assert(m.abort_flag == 1);
        sdata_moip_clear_abort(&m);
        assert(m.abort_flag == 0);
    }
    printf("[PASS] test_allowlist\n");
}

static void test_moip_parse(void)
{
    sdata_moip_event_t ev;
    static const uint8_t ver[] = { 0x00, 0x08, 0x06, 0xdb, 0x00, 0x01, 0x00, 0x02 };
    static const uint8_t on[]  = { 0x00, 0x04, 0x03, 0x04 };
    static const uint8_t off[] = { 0x00, 0x04, 0x03, 0x05 };
    static const uint8_t reg[] = {
        0x00, 0x18, 0x02, 0xdb, 0x00, 0x00, 0x02, 0x00, 0x0a, 0x01, 0x0c, 0x00,
        0x01, 0x00, 0x06, 0xf4,
        0x01, 0x00, 0x06, 0xf7,
        0x01, 0x00, 0x06, 0xfa
    };
    static const uint8_t rsp[] = { 0x00, 0x11, 0x02, 0xdb, 0x00, 0x00, 0x06, 0xf7, 0x00, 0x50, 0x0c, 0x00,
                                   0x12, 0xf7, 0x5a, 0x80, 0x01 };
    static const uint8_t prc[] = { 0x00, 0x0c, 0x02, 0xdb, 0x00, 0x00, 0x06, 0xf7, 0x00, 0x50, 0x0b, 0x00 };
    static const uint8_t err[] = { 0x00, 0x0e, 0x02, 0xdb, 0x00, 0x00, 0x06, 0xf7, 0x00, 0x50, 0x0f, 0x00, 0x07, 0x02 };

    assert(sdata_moip_parse(ver, sizeof(ver), 0xf7u, &ev) == 0);
    assert(ev.type == SDATA_MOIP_EV_VERSION && ev.a == 1 && ev.b == 2);

    assert(sdata_moip_parse(on, sizeof(on), 0xf7u, &ev) == 0);
    assert(ev.type == SDATA_MOIP_EV_STATUS && ev.a == 1);

    assert(sdata_moip_parse(off, sizeof(off), 0xf7u, &ev) == 0);
    assert(ev.type == SDATA_MOIP_EV_STATUS && ev.a == 0);

    assert(sdata_moip_parse(reg, sizeof(reg), 0xf7u, &ev) == 0);
    assert(ev.type == SDATA_MOIP_EV_REGISTRY && ev.a == 0 && ev.b == 1);

    assert(sdata_moip_parse(reg, sizeof(reg), 0xeeu, &ev) == 0);
    assert(ev.type == SDATA_MOIP_EV_REGISTRY && ev.b == 0);

    assert(sdata_moip_parse(rsp, sizeof(rsp), 0xf7u, &ev) == 0);
    assert(ev.type == SDATA_MOIP_EV_DIAG && ev.frame.source == 0x12 && ev.frame.target == 0xf7);
    assert(ev.frame.size == 3 && ev.frame.bytes[0] == 0x5a && ev.frame.bytes[2] == 0x01);

    assert(sdata_moip_parse(prc, sizeof(prc), 0xf7u, &ev) == 0);
    assert(ev.type == SDATA_MOIP_EV_PROCESSING);

    assert(sdata_moip_parse(err, sizeof(err), 0xf7u, &ev) == 0);
    assert(ev.type == SDATA_MOIP_EV_ERROR && ev.a == 0x07 && ev.b == 0x02);

    {
        uint8_t testers[16];
        static const uint8_t reg_dup[] = {
            0x00, 0x20, 0x02, 0xdb, 0x00, 0x00, 0x02, 0x00, 0x0a, 0x01, 0x0c, 0x00,
            0x01, 0x00, 0x06, 0xf4,
            0x01, 0x00, 0x06, 0xf7,
            0x01, 0x00, 0x06, 0xf7,
            0x01, 0x00, 0x05, 0x12,
            0x01, 0x00, 0x06, 0xfa
        };
        /* DevID 恰为 0x06F7 但 FBlock 为 0x32，绝不能误认作 06/F7 */
        static const uint8_t reg_devid_trap[] = {
            0x00, 0x10, 0x02, 0xdb, 0x00, 0x00, 0x02, 0x00, 0x0a, 0x01, 0x0c, 0x00,
            0x06, 0xf7, 0x32, 0x01
        };
        /* MOIP 1.2 0A 00 增量变更帧（偏移 12 为 change 字节，偏移 13 起 4B/条） */
        static const uint8_t reg_chg_add[] = {
            0x00, 0x11, 0x02, 0xdb, 0x00, 0x00, 0x02, 0x00, 0x0a, 0x00, 0x0c, 0x00,
            0x03, 0x01, 0x00, 0x06, 0xfa
        };
        static const uint8_t reg_chg_del[] = {
            0x00, 0x11, 0x02, 0xdb, 0x00, 0x00, 0x02, 0x00, 0x0a, 0x00, 0x0c, 0x00,
            0x02, 0x01, 0x00, 0x06, 0xf7
        };
        static const uint8_t reg_chg_other[] = {
            0x00, 0x11, 0x02, 0xdb, 0x00, 0x00, 0x02, 0x00, 0x0a, 0x00, 0x0c, 0x00,
            0x03, 0x01, 0x00, 0x32, 0x01
        };
        static const uint8_t reg_chg_badlen[] = {
            0x00, 0x0f, 0x02, 0xdb, 0x00, 0x00, 0x02, 0x00, 0x0a, 0x00, 0x0c, 0x00,
            0x03, 0x06, 0xfa
        };
        /* F10/F18 风格完整注册表: 10 36 60 63 F0 F2 FA */
        static const uint8_t reg_f10[] = {
            0x00, 0x28, 0x02, 0xdb, 0x00, 0x00, 0x02, 0x00, 0x0a, 0x01, 0x0c, 0x00,
            0x01, 0x00, 0x06, 0x10,
            0x01, 0x00, 0x06, 0x36,
            0x01, 0x00, 0x06, 0x60,
            0x01, 0x00, 0x06, 0x63,
            0x01, 0x00, 0x06, 0xf0,
            0x01, 0x00, 0x06, 0xf2,
            0x01, 0x00, 0x06, 0xfa
        };
        size_t nt = sdata_moip_extract_testers(reg_dup, sizeof(reg_dup), testers, sizeof(testers));
        assert(nt == 3u);
        assert(testers[0] == 0xf4u && testers[1] == 0xf7u && testers[2] == 0xfau);

        assert(sdata_moip_parse(reg_devid_trap, sizeof(reg_devid_trap), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_REGISTRY && ev.a == 0 && ev.b == 0);
        assert(sdata_moip_extract_testers(reg_devid_trap, sizeof(reg_devid_trap), testers, sizeof(testers)) == 0u);

        assert(sdata_moip_parse(reg_chg_add, sizeof(reg_chg_add), 0xfau, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_REGISTRY && ev.a == 1 && ev.b == 1);
        assert(sdata_moip_extract_testers(reg_chg_add, sizeof(reg_chg_add), testers, sizeof(testers)) == 1u && testers[0] == 0xfau);

        assert(sdata_moip_parse(reg_chg_del, sizeof(reg_chg_del), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_REGISTRY && ev.a == 1 && ev.b == -1);
        assert(sdata_moip_extract_testers(reg_chg_del, sizeof(reg_chg_del), testers, sizeof(testers)) == 0u);

        assert(sdata_moip_parse(reg_chg_other, sizeof(reg_chg_other), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_REGISTRY && ev.a == 1 && ev.b == 0);

        assert(sdata_moip_parse(reg_chg_badlen, sizeof(reg_chg_badlen), 0xfau, &ev) != 0);

        nt = sdata_moip_extract_testers(reg_f10, sizeof(reg_f10), testers, sizeof(testers));
        assert(nt == 7u);
        assert(testers[0] == 0x10u && testers[1] == 0x36u && testers[2] == 0x60u &&
               testers[3] == 0x63u && testers[4] == 0xf0u && testers[5] == 0xf2u && testers[6] == 0xfau);
    }

    /* B0909 GMTP v1 帧型解析测试 */
    {
        uint8_t testers[8];
        static const uint8_t g_dev[]   = { 0x00, 0x06, 0x04, 0xdb, 0x00, 0x00 };
        static const uint8_t g_real[]  = { 0x00, 0x06, 0x0b, 0xdb, 0x01, 0x00 };
        static const uint8_t g_hb[]    = { 0x00, 0x04, 0x05, 0x00 };
        static const uint8_t g_c_on[]  = { 0x00, 0x04, 0x0a, 0x01 };
        static const uint8_t g_c_off[] = { 0x00, 0x04, 0x0a, 0x00 };
        static const uint8_t g_reg[]   = {
            0x00, 0x18, 0x07, 0x01, 0x00, 0x04, 0x00, 0x00,
            0x01, 0x00, 0x06, 0xf4,
            0x01, 0x00, 0x06, 0xf7,
            0x01, 0x00, 0x32, 0x01,
            0x01, 0x00, 0x06, 0xfa
        };
        static const uint8_t g_inv[]   = {
            0x00, 0x0c, 0x07, 0x01, 0x00, 0x00, 0x00, 0x01,
            0x01, 0x00, 0x06, 0xf7
        };
        static const uint8_t g_other[] = {
            0x00, 0x0c, 0x07, 0x01, 0x00, 0x01, 0x00, 0x00,
            0x01, 0x00, 0x32, 0x02
        };
        static const uint8_t g_bad[]   = {
            0x00, 0x0c, 0x07, 0x01, 0x00, 0x02, 0x00, 0x00,
            0x01, 0x00, 0x32, 0x02
        };
        static const uint8_t g_aclose[] = {
            0x00, 0x10, 0x02, 0xdb, 0x01, 0x00, 0x06, 0xf7, 0x00, 0x50, 0x0c, 0x12,
            0x12, 0xf7, 0x5a, 0x80
        };
        static const uint8_t g_rsp_dev[] = {
            0x00, 0x11, 0x02, 0xdb, 0x01, 0x00, 0x06, 0xf7, 0x00, 0x50, 0x0c, 0x00,
            0x12, 0xf7, 0x5a, 0x80, 0x01
        };
        /* 第 3 轮实车真实抓取字节 (B0909 02 00 + flags=0x01) */
        static const uint8_t g_car_nrc[] = {
            0x00, 0x11, 0x02, 0x00, 0x00, 0x00, 0x06, 0xf7, 0x00, 0x50, 0x0c, 0x01,
            0x18, 0xf7, 0x7f, 0x22, 0x12
        };
        static const uint8_t g_car_ok[] = {
            0x00, 0x11, 0x02, 0x00, 0x00, 0x00, 0x06, 0xf7, 0x00, 0x50, 0x0c, 0x01,
            0x12, 0xf7, 0x5a, 0x80, 0x01
        };

        assert(sdata_moip_parse(g_dev, sizeof(g_dev), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_DEVICE_ID && ev.a == 0x0000 && ev.b == 0);

        assert(sdata_moip_parse(g_real, sizeof(g_real), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_DEVICE_ID && ev.a == 0x0100 && ev.b == 1);

        assert(sdata_moip_parse(g_hb, sizeof(g_hb), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_HEARTBEAT && ev.a == 0);

        assert(sdata_moip_parse(g_c_on, sizeof(g_c_on), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_STATUS && ev.a == 1);

        assert(sdata_moip_parse(g_c_off, sizeof(g_c_off), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_STATUS && ev.a == 0);

        assert(sdata_moip_parse(g_reg, sizeof(g_reg), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_REGISTRY && ev.a == 2 && ev.b == 1);
        assert(sdata_moip_extract_testers(g_reg, sizeof(g_reg), testers, sizeof(testers)) == 3u);
        assert(testers[0] == 0xf4u && testers[1] == 0xf7u && testers[2] == 0xfau);

        assert(sdata_moip_parse(g_inv, sizeof(g_inv), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_REGISTRY && ev.a == 2 && ev.b == -1);

        assert(sdata_moip_parse(g_other, sizeof(g_other), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_REGISTRY && ev.a == 2 && ev.b == 0);

        assert(sdata_moip_parse(g_bad, sizeof(g_bad), 0xf7u, &ev) != 0);

        assert(sdata_moip_parse(g_aclose, sizeof(g_aclose), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_OTHER);

        assert(sdata_moip_parse(g_rsp_dev, sizeof(g_rsp_dev), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_DIAG && ev.frame.source == 0x12 && ev.frame.target == 0xf7);
        assert(ev.frame.size == 3 && ev.frame.bytes[0] == 0x5a && ev.frame.bytes[2] == 0x01);

        assert(sdata_moip_parse(g_car_nrc, sizeof(g_car_nrc), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_DIAG && ev.frame.source == 0x18 && ev.frame.target == 0xf7);
        assert(ev.frame.size == 3 && ev.frame.bytes[0] == 0x7f && ev.frame.bytes[1] == 0x22 && ev.frame.bytes[2] == 0x12);

        assert(sdata_moip_parse(g_car_ok, sizeof(g_car_ok), 0xf7u, &ev) == 0);
        assert(ev.type == SDATA_MOIP_EV_DIAG && ev.frame.source == 0x12 && ev.frame.target == 0xf7);
        assert(ev.frame.size == 3 && ev.frame.bytes[0] == 0x5a && ev.frame.bytes[2] == 0x01);
    }
    printf("[PASS] test_moip_parse\n");
}

static void test_telemetry_ui_and_bar(void)
{
    sdata_telemetry_t tel;
    sdata_pid_map_t map;
    sdata_ui_state_t ui;
    char rows[SDATA_UI_ROW_COUNT][CICFW_ROW_MAX];
    char snap[1024];
    int n;

    const char *ini =
        "# comment\n"
        "WT=12,210B,2,u8,1,1,-40,-40,150,verified\n"
        "OIL=12,14FFFFFF,2,u8,1,1,-40,-40,180,verified\n" /* 必须被只读白名单丢弃！ */
        "RPM=12,210D,2,u16be,1,4,0,0,9000\n"
        "GEAR=18,2101,2,gear_bmw,1,1,0,0,0\n";

    assert(sdata_pid_map_parse_text(&map, ini, strlen(ini)) == 0);
    assert(map.count == 3u); /* 0x14FFFFFF 行必须被拒绝 */
    assert(map.rules[0].unverified_candidate == 0);
    assert(map.rules[1].unverified_candidate == 1);

    sdata_telemetry_init(&tel, 1000u);
    sdata_ui_init(&ui);
    assert(ui.bar.live_write_arm == 0);
    assert(sdata_bar_verify_fingerprint(SDATA_B0909_BUILD_STR, SDATA_B0909_SHA256) == 1);
    assert(sdata_bar_verify_fingerprint("OTHER", SDATA_B0909_SHA256) == 0);

    {
        static const uint8_t wt_rsp[]   = { 0x61, 0x0b, 132 };      /* 132 - 40 = 92C */
        static const uint8_t rpm_rsp[]  = { 0x61, 0x0d, 0x0e, 0x10 };/* 3600 / 4 = 900 */
        static const uint8_t gear_rsp[] = { 0x61, 0x01, 0x13 };      /* D3 */
        assert(sdata_pid_decode_and_apply(&map.rules[0], wt_rsp, sizeof(wt_rsp), &tel, 100u) == 1);
        assert(sdata_pid_decode_and_apply(&map.rules[1], rpm_rsp, sizeof(rpm_rsp), &tel, 100u) == 1);
        assert(sdata_pid_decode_and_apply(&map.rules[2], gear_rsp, sizeof(gear_rsp), &tel, 100u) == 1);
    }
    sdata_telemetry_set_num(&tel, SDATA_CH_OIL, 88, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_THR, 15, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_SPD, 42, SDATA_SRC_RHMI, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_VOLT, 141, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_FUEL, 375, SDATA_SRC_MOIP, 100u);
    sdata_str_copy(tel.last_clock, sizeof(tel.last_clock), "16:41");
    tel.moip_state = 2;

    n = sdata_ui_render(&ui, &tel, rows, SDATA_UI_ROW_COUNT);
    assert(n == SDATA_UI_ROW_COUNT);
    assert(strstr(rows[0], "16:41  92C") != NULL);
    assert(strstr(rows[1], "WT 92C | OIL 88C") != NULL);
    assert(strstr(rows[2], "RPM 900 | THR 15%") != NULL);
    assert(strstr(rows[3], "GEAR D3 | SPD 42 km/h") != NULL);
    assert(strstr(rows[4], "VOLT 14.1V | FUEL 37.5L") != NULL);
    assert(strstr(rows[5], "ON [Bar-Clock] | SYNC FF7") != NULL);

    /* 点击第 0 行关闭 Top Temp */
    assert(sdata_ui_select(&ui, SDATA_ROW_TOP_TEMP) == SDATA_UI_ACT_NONE);
    assert(ui.bar.enabled == 0);
    sdata_ui_render(&ui, &tel, rows, SDATA_UI_ROW_COUNT);
    assert(strstr(rows[0], "Top Temp OFF [16:41]") != NULL);

    /* 点击第 6 行触发快照 */
    assert(sdata_ui_select(&ui, SDATA_ROW_SNAPSHOT) == SDATA_UI_ACT_SAVE_SNAPSHOT);

    assert(sdata_telemetry_format_snapshot(&tel, &map, ui.bar.enabled, 150u, snap, sizeof(snap)) > 0u);
    assert(strstr(snap, "WT=92") != NULL && strstr(snap, "GEAR=D3") != NULL);

    /* 超时后 MOIP 通道撤回为 --，RHMI 原厂事件车速保持不变 */
    sdata_telemetry_expire(&tel, 1200u);
    sdata_ui_render(&ui, &tel, rows, SDATA_UI_ROW_COUNT);
    assert(strstr(rows[1], "WT -- | OIL --") != NULL);
    assert(strstr(rows[3], "GEAR -- | SPD 42 km/h") != NULL);

    printf("[PASS] test_telemetry_ui_and_bar\n");
}

static void test_autoprobe_and_utf16(void)
{
    sdata_pid_map_t map;
    sdata_autoprobe_t ap;
    sdata_telemetry_t tel;
    char lines[6][96];
    uint16_t u16[64];
    size_t n16;

    /* 1. UTF-8 -> UTF-16LE 转换 (含 ° U+00B0 和中文) */
    n16 = sdata_utf8_to_utf16("WT 49\xc2\xb0" "C | \xe6\xb0\xb4", u16, 64u);
    assert(n16 == 11u);
    assert(u16[0] == 'W' && u16[5] == 0x00b0u && u16[6] == 'C' && u16[10] == 0x6c34u && u16[11] == 0u);

    /* 2. 全系通用自动探测表全部必须通过只读白名单、非广播地址、无 21 0B/0C/0D/0F/10 占位规则及无误写 22 58 1D */
    sdata_pid_map_load_e92_autoprobe(&map);
    assert(map.count >= 15u);
    {
        uint32_t i;
        for (i = 0u; i < map.count; ++i) {
            assert(sdata_ecu_addr_allowed(map.rules[i].ecu) == 1);
            assert(sdata_diag_allowed(map.rules[i].req, map.rules[i].req_len) == 1);
            if (map.rules[i].req[0] == 0x21u) {
                uint8_t lid = map.rules[i].req[1];
                assert(lid != 0x0bu && lid != 0x0cu && lid != 0x0du && lid != 0x0fu && lid != 0x10u);
            }
            /* 22 58 1D 实为排气凸轮轴目标角，永久禁止出现在探测表中 */
            if (map.rules[i].req_len == 3u && map.rules[i].req[0] == 0x22u) {
                assert(!(map.rules[i].req[1] == 0x58u && map.rules[i].req[2] == 0x1du));
            }
        }
    }

    /* 3. 自动探测锁存器: DID/长度校验、防 95.7% 误锁、MSV80 47B 精准锁定与连续失败自动解锁自愈 */
    sdata_autoprobe_init(&ap);
    sdata_telemetry_init(&tel, 1000u);
    {
        static const uint8_t wrong_did[] = { 0x62u, 0xf4u, 0x99u, 132u };
        static const uint8_t bad_len_wt[]= { 0x62u, 0xf4u, 0x05u, 89u, 0x00u }; /* 5B != 精确 4B，必须拒 */
        static const uint8_t ok_wt[]     = { 0x62u, 0xf4u, 0x05u, 89u };        /* 89 - 40 = 49C */
        static const uint8_t ok_fuel[]   = { 0x61u, 0x0au, 0x08u, 0xc0u, 0x00u, 0x00u, 0x08u, 0xc0u, 0x07u, 0x6eu, 0x01u };
        uint8_t short_4000[32];
        uint8_t ok_4000[47];
        memset(short_4000, 0, sizeof(short_4000));
        short_4000[0] = 0x62u; short_4000[1] = 0x40u; short_4000[2] = 0x00u;
        short_4000[19] = 190u;
        memset(ok_4000, 0, sizeof(ok_4000));
        ok_4000[0] = 0x62u; ok_4000[1] = 0x40u; ok_4000[2] = 0x00u;
        ok_4000[19] = 190u; /* 190 * 3 / 4 - 48 = 94C (实车 0xBE) */

        /* 规则 0: 标准 UDS 22 F4 05 (len=4)；规则 1: MSV80 22 40 00 (minlen=40) */
        assert(sdata_autoprobe_try_lock(&ap, &map, 0u, wrong_did, sizeof(wrong_did), &tel, 100u) == 0);
        assert(sdata_autoprobe_try_lock(&ap, &map, 0u, bad_len_wt, sizeof(bad_len_wt), &tel, 100u) == 0);
        assert(ap.locked[SDATA_CH_WT] == 0u);
        /* 非 MSV80 32B 短 22 40 00 响应必须被 min_rsp_len=40 拒绝，杜绝误锁 */
        assert(sdata_autoprobe_try_lock(&ap, &map, 1u, short_4000, sizeof(short_4000), &tel, 100u) == 0);
        assert(ap.locked[SDATA_CH_WT] == 0u);
        /* 实车 MSV80 47B 22 40 00 精确锁定 */
        assert(sdata_autoprobe_try_lock(&ap, &map, 1u, ok_4000, sizeof(ok_4000), &tel, 100u) == 1);
        assert(ap.locked[SDATA_CH_WT] == 1u && ap.locked_rule[SDATA_CH_WT] == 1u && tel.ch[SDATA_CH_WT].value == 94);
        /* 模拟已锁规则 1 连续 5 次失败 -> 自动解锁并复活同通道规则 0 实现自愈 */
        sdata_autoprobe_mark_miss(&ap, 0u);
        sdata_autoprobe_mark_miss(&ap, 0u);
        assert(ap.rule_dead[0u] == 1u);
        {
            unsigned k;
            for (k = 0u; k < SDATA_AUTOPROBE_UNLOCK_FAILS; ++k) {
                sdata_autoprobe_note_locked_fail(&ap, &map, SDATA_CH_WT, 1u);
            }
        }
        assert(ap.locked[SDATA_CH_WT] == 0u);
        assert(ap.rule_dead[0u] == 0u && ap.rule_dead[1u] == 1u);
        /* 自愈后标准 UDS 22 F4 05 (4B) 重新锁定 */
        assert(sdata_autoprobe_try_lock(&ap, &map, 0u, ok_wt, sizeof(ok_wt), &tel, 100u) == 1);
        assert(ap.locked[SDATA_CH_WT] == 1u && tel.ch[SDATA_CH_WT].value == 49);
        /* 校验实车 KOMBI 21 0A 阻尼油量规则: 0x076E = 1902 -> 1902*10/128 = 148 (14.8L) */
        {
            uint32_t fi, fuel_idx = 0xffffffffu;
            for (fi = 0u; fi < map.count; ++fi) {
                if (map.rules[fi].channel == SDATA_CH_FUEL &&
                    map.rules[fi].ecu == SDATA_ECU_KOMBI &&
                    map.rules[fi].req[0] == 0x21u &&
                    map.rules[fi].req[1] == 0x0au) {
                    fuel_idx = fi;
                    break;
                }
            }
            assert(fuel_idx < map.count);
            assert(sdata_autoprobe_try_lock(&ap, &map, fuel_idx, ok_fuel, sizeof(ok_fuel), &tel, 100u) == 1);
            assert(ap.locked[SDATA_CH_FUEL] == 1u && tel.ch[SDATA_CH_FUEL].value == 148);

            /* 回归测试：FUEL (60,210A) 连续失败触发解锁 + 其余候选全部 miss 死亡后，
             * 冷却满 15 秒必须自动复活重探并重新锁定恢复 14.8L，杜绝永久 "--" 死锁 */
            {
                unsigned k;
                uint32_t ri;
                for (k = 0u; k < SDATA_AUTOPROBE_UNLOCK_FAILS; ++k) {
                    sdata_autoprobe_note_locked_fail(&ap, &map, SDATA_CH_FUEL, fuel_idx);
                }
                assert(ap.locked[SDATA_CH_FUEL] == 0u);
                assert(ap.rule_dead[fuel_idx] == 1u);
                for (ri = 0u; ri < map.count; ++ri) {
                    if (map.rules[ri].enabled && map.rules[ri].channel == SDATA_CH_FUEL && ri != fuel_idx) {
                        sdata_autoprobe_mark_miss(&ap, ri);
                        sdata_autoprobe_mark_miss(&ap, ri);
                    }
                }
                for (ri = 0u; ri < map.count; ++ri) {
                    if (map.rules[ri].enabled && map.rules[ri].channel == SDATA_CH_FUEL) {
                        assert(ap.rule_dead[ri] == 1u);
                    }
                }
                /* 首次检测登记死亡起始时间 t=1000，不立即复活 */
                assert(sdata_autoprobe_maybe_revive(&ap, &map, 1000u, 15000u) == 0);
                /* 未满 15 秒不复活 */
                assert(sdata_autoprobe_maybe_revive(&ap, &map, 15999u, 15000u) == 0);
                assert(ap.rule_dead[fuel_idx] == 1u);
                /* 满 15 秒复活成功 */
                assert(sdata_autoprobe_maybe_revive(&ap, &map, 16000u, 15000u) == 1);
                assert(ap.revive_count == 1u);
                for (ri = 0u; ri < map.count; ++ri) {
                    if (map.rules[ri].enabled && map.rules[ri].channel == SDATA_CH_FUEL) {
                        assert(ap.rule_dead[ri] == 0u);
                    }
                }
                /* 再次喂入实车 61 0A 响应，立刻重新锁定并恢复 14.8L */
                assert(sdata_autoprobe_try_lock(&ap, &map, fuel_idx, ok_fuel, sizeof(ok_fuel), &tel, 16050u) == 1);
                assert(ap.locked[SDATA_CH_FUEL] == 1u && tel.ch[SDATA_CH_FUEL].value == 148);
            }
        }
        /* 校验 VOLT 绝不含已证实为 ATF 油温的 0x18 21 02，
         * 包含实车双工况实证 KOMBI 0x60 21 21 (4B mV) 与 CIC 0x63 22 17 0C (5B mV) */
        {
            uint32_t vi, kombi_volt_idx = 0xffffffffu, cic_volt_idx = 0xffffffffu;
            static const uint8_t ok_kombi_idle[4]  = { 0x61u, 0x21u, 0x38u, 0xbau }; /* 14522 mV => 14.5V (怠速实车) */
            static const uint8_t ok_kombi_off[4]   = { 0x61u, 0x21u, 0x2eu, 0x5fu }; /* 11871 mV => 11.8V (熄火实车) */
            static const uint8_t short_kombi_v[3]  = { 0x61u, 0x21u, 0x8eu };
            static const uint8_t long_kombi_v[5]   = { 0x61u, 0x21u, 0x38u, 0xbau, 0x00u };
            static const uint8_t low_kombi_v[4]    = { 0x61u, 0x21u, 0x1fu, 0x40u }; /* 8000 mV < 9.0V */
            static const uint8_t high_kombi_v[4]   = { 0x61u, 0x21u, 0x42u, 0x68u }; /* 17000 mV > 16.5V */
            static const uint8_t ok_cic_v[5]       = { 0x62u, 0x17u, 0x0cu, 0x37u, 0x78u }; /* 14200 mV => 14.2V */
            static const uint8_t short_cic_v[4]    = { 0x62u, 0x17u, 0x0cu, 0x8eu };
            static const uint8_t long_cic_v[6]     = { 0x62u, 0x17u, 0x0cu, 0x37u, 0x78u, 0x00u };
            static const uint8_t low_cic_v[5]      = { 0x62u, 0x17u, 0x0cu, 0x21u, 0x34u }; /* 8500 mV < 9.0V */
            static const uint8_t high_cic_v[5]     = { 0x62u, 0x17u, 0x0cu, 0x42u, 0x68u }; /* 17000 mV > 16.5V */
            for (vi = 0u; vi < map.count; ++vi) {
                assert(!(map.rules[vi].ecu == SDATA_ECU_EGS &&
                         map.rules[vi].req_len == 2u &&
                         map.rules[vi].req[0] == 0x21u &&
                         map.rules[vi].req[1] == 0x02u));
                if (map.rules[vi].channel == SDATA_CH_VOLT &&
                    map.rules[vi].ecu == SDATA_ECU_KOMBI &&
                    map.rules[vi].req_len == 2u &&
                    map.rules[vi].req[0] == 0x21u &&
                    map.rules[vi].req[1] == 0x21u) {
                    kombi_volt_idx = vi;
                }
                if (map.rules[vi].channel == SDATA_CH_VOLT &&
                    map.rules[vi].ecu == SDATA_ECU_CIC &&
                    map.rules[vi].req_len == 3u &&
                    map.rules[vi].req[0] == 0x22u &&
                    map.rules[vi].req[1] == 0x17u &&
                    map.rules[vi].req[2] == 0x0cu) {
                    cic_volt_idx = vi;
                }
            }
            assert(kombi_volt_idx < map.count);
            assert(cic_volt_idx < map.count);
            assert(kombi_volt_idx < cic_volt_idx);
            assert(sdata_autoprobe_try_lock(&ap, &map, kombi_volt_idx, short_kombi_v, sizeof(short_kombi_v), &tel, 100u) == 0);
            assert(sdata_autoprobe_try_lock(&ap, &map, kombi_volt_idx, long_kombi_v, sizeof(long_kombi_v), &tel, 100u) == 0);
            assert(sdata_autoprobe_try_lock(&ap, &map, kombi_volt_idx, low_kombi_v, sizeof(low_kombi_v), &tel, 100u) == 0);
            assert(sdata_autoprobe_try_lock(&ap, &map, kombi_volt_idx, high_kombi_v, sizeof(high_kombi_v), &tel, 100u) == 0);
            assert(ap.locked[SDATA_CH_VOLT] == 0u);
            assert(sdata_autoprobe_try_lock(&ap, &map, kombi_volt_idx, ok_kombi_idle, sizeof(ok_kombi_idle), &tel, 100u) == 1);
            assert(ap.locked[SDATA_CH_VOLT] == 1u && tel.ch[SDATA_CH_VOLT].value == 145);
            assert(sdata_autoprobe_try_lock(&ap, &map, kombi_volt_idx, ok_kombi_off, sizeof(ok_kombi_off), &tel, 120u) == 1);
            assert(ap.locked[SDATA_CH_VOLT] == 1u && tel.ch[SDATA_CH_VOLT].value == 118);

            assert(sdata_autoprobe_try_lock(&ap, &map, cic_volt_idx, short_cic_v, sizeof(short_cic_v), &tel, 100u) == 0);
            assert(sdata_autoprobe_try_lock(&ap, &map, cic_volt_idx, long_cic_v, sizeof(long_cic_v), &tel, 100u) == 0);
            assert(sdata_autoprobe_try_lock(&ap, &map, cic_volt_idx, low_cic_v, sizeof(low_cic_v), &tel, 100u) == 0);
            assert(sdata_autoprobe_try_lock(&ap, &map, cic_volt_idx, high_cic_v, sizeof(high_cic_v), &tel, 100u) == 0);
            assert(sdata_autoprobe_try_lock(&ap, &map, cic_volt_idx, ok_cic_v, sizeof(ok_cic_v), &tel, 100u) == 1);
            assert(ap.locked[SDATA_CH_VOLT] == 1u && tel.ch[SDATA_CH_VOLT].value == 142);
        }
    }

    /* 3b. pid_map.ini 新长度字段、供应商字段、s16be、广播地址拒绝、scale_num 溢出防护与小数拦截 */
    {
        sdata_pid_map_t pm_check;
        const char *bad_and_good =
            "WT=DF,22F405,3,u8,1,1,-40,-40,150,len=4\n"          /* 广播 0xDF 拒 */
            "WT=FF,22F405,3,u8,1,1,-40,-40,150,len=4\n"          /* 广播 0xFF 拒 */
            "WT=12,22F405,3,u8,0.75,1,-40,-40,150,len=4\n"       /* 小数 scale_num 拒 */
            "WT=12,22F405,3,u8,40000,1,-40,-40,150,len=4\n"      /* 超 32767 溢出拒 */
            "WT=12,22F405,3,u8,1,1,-40,150,-40,len=4\n"          /* min > max 拒 */
            "WT=12,22F405,3,u8,1,1,-40,-40,150,vendor=unknown\n" /* 非法 vendor 拒 */
            "WT=12,224000,19,u8,3,4,-48,-40,150,verified,len=47,vendor=siemens\n"
            "WT=12,224000,22,u8,3,4,-48,-40,150,verified,len=43..47,vendor=bosch\n"
            "OIL=12,224408,3,s16be,1,10,0,-40,180,len=5\n"
            "FUEL=60,22D10D,3,u16be,1,10,0,0,1000,len=5..6\n";
        assert(sdata_pid_map_parse_text(&pm_check, bad_and_good, strlen(bad_and_good)) == 0);
        assert(pm_check.count == 4u);
        assert(pm_check.rules[0].unverified_candidate == 0 && pm_check.rules[0].min_rsp_len == 47u &&
               pm_check.rules[0].max_rsp_len == 47u && pm_check.rules[0].dme_vendor == SDATA_DME_VENDOR_SIEMENS);
        assert(pm_check.rules[1].min_rsp_len == 43u && pm_check.rules[1].max_rsp_len == 47u &&
               pm_check.rules[1].dme_vendor == SDATA_DME_VENDOR_BOSCH);
        assert(pm_check.rules[2].enc == SDATA_ENC_S16_BE && pm_check.rules[2].min_rsp_len == 5u &&
               pm_check.rules[2].max_rsp_len == 5u && pm_check.rules[2].dme_vendor == SDATA_DME_VENDOR_ANY);
        assert(pm_check.rules[3].min_rsp_len == 5u && pm_check.rules[3].max_rsp_len == 6u);
    }

    /* 4. 连续两次失败自动标记规则为 dead */
    sdata_autoprobe_mark_miss(&ap, 2u);
    assert(ap.rule_dead[2u] == 0u);
    sdata_autoprobe_mark_miss(&ap, 2u);
    assert(ap.rule_dead[2u] == 1u);

    /* 5. 原生 6 行独立中文排版 + RHMI 车速不因超时清零 */
    sdata_telemetry_set_num(&tel, SDATA_CH_OIL, 40, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_RPM, 961, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_SPD, 0, SDATA_SRC_RHMI, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_VOLT, 142, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_FUEL, 385, SDATA_SRC_MOIP, 100u);
    tel.tank_range_km = 420;
    tel.tank_range_valid = 1;
    tel.moip_connected = 1;
    tel.moip_state = 2;
    tel.moip_tester = 0xf7u;
    sdata_format_native_lines(&tel, 1, 0, 4, 6, NULL, lines);
    assert(sdata_str_eq(lines[0], "冷却水温      49 \xc2\xb0" "C"));
    assert(sdata_str_eq(lines[1], "机油温度      40 \xc2\xb0" "C"));
    assert(sdata_str_eq(lines[2], "引擎转速      961 rpm"));
    assert(sdata_str_eq(lines[3], "实时车速      0 km/h"));
    assert(sdata_str_eq(lines[4], "电瓶电压      14.2 V"));
    assert(sdata_str_eq(lines[5], "剩余油量      38.5 L  (420 km)"));

    /* 超时后 MOIP 通道撤回为 --，而 RHMI 事件车速保持有效 */
    sdata_telemetry_expire(&tel, 2000u);
    assert(tel.ch[SDATA_CH_WT].valid == 0);
    assert(tel.ch[SDATA_CH_SPD].valid == 1 && tel.ch[SDATA_CH_SPD].value == 0);

    printf("[PASS] test_autoprobe_and_utf16\n");
}

static void test_v7_topbar_menu_and_split(void)
{
    sdata_telemetry_t tel;
    char slot[24];
    char main_lines[7][96];
    char opts[6][64];
    char hint[96];
    char col1[5][32];
    char col2[5][16];

    sdata_telemetry_init(&tel, 1000u);
    sdata_telemetry_set_num(&tel, SDATA_CH_WT,   93,  SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_OIL,  85,  SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_RPM,  733, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_VOLT, 133, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_FUEL, 148, SDATA_SRC_MOIP, 100u);
    tel.tank_range_km = 185;
    tel.tank_range_valid = 1;

    /* 1. 顶栏 6 选 1 紧凑格式化 */
    assert(sdata_bar_format_slot(SDATA_BAR_OFF,  &tel, slot, sizeof(slot)) == 0u);
    assert(sdata_str_eq(slot, ""));
    assert(sdata_bar_format_slot(SDATA_BAR_WT,   &tel, slot, sizeof(slot)) > 0u);
    assert(sdata_str_eq(slot, "93\xc2\xb0" "C"));
    assert(sdata_bar_format_slot(SDATA_BAR_OIL,  &tel, slot, sizeof(slot)) > 0u);
    assert(sdata_str_eq(slot, "85\xc2\xb0" "C"));
    assert(sdata_bar_format_slot(SDATA_BAR_RPM,  &tel, slot, sizeof(slot)) > 0u);
    assert(sdata_str_eq(slot, "733"));
    assert(sdata_bar_format_slot(SDATA_BAR_VOLT, &tel, slot, sizeof(slot)) > 0u);
    assert(sdata_str_eq(slot, "13.3V"));
    assert(sdata_bar_format_slot(SDATA_BAR_FUEL, &tel, slot, sizeof(slot)) > 0u);
    assert(sdata_str_eq(slot, "14.8L"));

    /* 2. 主界面 7 行排版（含热车状态徽标、顶栏菜单入口与右侧分屏状态） */
    sdata_format_v7_main_lines(&tel, SDATA_BAR_OIL, 1, main_lines);
    assert(sdata_str_eq(main_lines[0], "冷却水温      93 \xc2\xb0" "C  [就绪]"));
    assert(sdata_str_eq(main_lines[1], "机油温度      85 \xc2\xb0" "C"));
    assert(sdata_str_eq(main_lines[2], "引擎转速      733 rpm"));
    assert(sdata_str_eq(main_lines[3], "电瓶电压      13.3 V"));
    assert(sdata_str_eq(main_lines[4], "剩余油量      14.8 L  (185 km)"));
    assert(sdata_str_eq(main_lines[5], "顶栏显示      机油温度 >"));
    assert(sdata_str_eq(main_lines[6], "右侧分屏      已开启"));

    sdata_format_v7_main_lines(&tel, SDATA_BAR_OFF, 0, main_lines);
    assert(sdata_str_eq(main_lines[5], "顶栏显示      关闭 >"));
    assert(sdata_str_eq(main_lines[6], "右侧分屏      已关闭"));

    /* 3. 二级单选菜单互斥 ✓ 标记 */
    sdata_format_v7_top_menu(SDATA_BAR_VOLT, opts, hint);
    assert(sdata_str_eq(opts[0], "   关闭"));
    assert(sdata_str_eq(opts[4], "\xe2\x9c\x93 电瓶电压"));
    assert(sdata_str_eq(opts[5], "   剩余油量"));
    assert(strstr(hint, "1") != NULL);

    /* 4. 右侧分屏 5 行数据（左列大号纯数字，右列单位+简短中文名） */
    sdata_format_v7_split_rows(&tel, col1, col2);
    assert(sdata_str_eq(col1[0], "93")   && sdata_str_eq(col2[0], "\xc2\xb0" "C 水温"));
    assert(sdata_str_eq(col1[1], "85")   && sdata_str_eq(col2[1], "\xc2\xb0" "C 机油"));
    assert(sdata_str_eq(col1[2], "733")  && sdata_str_eq(col2[2], "rpm 转速"));
    assert(sdata_str_eq(col1[3], "13.3") && sdata_str_eq(col2[3], "V 电压"));
    assert(sdata_str_eq(col1[4], "14.8") && sdata_str_eq(col2[4], "L 油量"));

    /* 5. 超时自动清空顶栏与分屏数值（保留单位+中文标签） */
    sdata_telemetry_expire(&tel, 2000u);
    assert(sdata_bar_format_slot(SDATA_BAR_WT, &tel, slot, sizeof(slot)) == 0u);
    sdata_format_v7_split_rows(&tel, col1, col2);
    assert(sdata_str_eq(col1[0], "--") && sdata_str_eq(col2[0], "\xc2\xb0" "C 水温"));

    printf("[PASS] test_v7_topbar_menu_and_split\n");
}

static void test_hmi_profile_i18n_and_pid_templates(void)
{
    sdata_hmi_profile_t b0909, parsed;
    uint32_t syms_ok[SDATA_HMI_SYM_COUNT];
    uint32_t syms_bad[SDATA_HMI_SYM_COUNT];
    sdata_telemetry_t tel;
    char lines[8][96];
    char opts[6][64];
    char hint[96];
    char col1[5][32];
    char col2[5][16];
    static const char *multi_ini =
        "# multi-section test\n"
        "[profile:other_fw]\n"
        "sym_active_statusbar=0x08000001\n"
        "sym_time_ampm_lbl=0x08000002\n"
        "sym_navi_ampm_lbl=0x08000003\n"
        "sym_ctrl_dir=0x08000004\n"
        "ztv_cgfxlabel=0x08000005\n"
        "ztv_chmilist=0x08000006\n"
        "ztv_bc2_ctrl=0x08000007\n"
        "ztv_splitscreen_ctrl=0x08000008\n"
        "ztv_local_conn=0x08000009\n"
        "ztv_local_msgr=0x0800000a\n"
        "ztv_chmitimer=0x0800000b\n"
        "fn_hmistr_ctor=0x08100001\n"
        "fn_hmistr_reserve=0x08100002\n"
        "fn_hmistr_commit=0x08100003\n"
        "fn_hmistr_isempty=0x08100004\n"
        "fn_hmistr_dtor=0x08100005\n"
        "fn_bar_repos_time=0x08100006\n"
        "fn_bar_trigger_upd=0x08100007\n"
        "fn_timer_set=0x08100008\n"
        "fn_timer_kill=0x08100009\n"
        "fn_astr_ctor=0x0810000a\n"
        "fn_astr_dtor=0x0810000b\n"
        "fn_ctrldir_find=0x0810000c\n"
        "\n"
        "[profile:bad_incomplete]\n"
        "sym_active_statusbar=0x08c4e9d4\n"
        "fn_hmistr_ctor=0x08182040\n"
        "\n"
        "[profile:b0909_real]\n"
        "sym_active_statusbar=0x08c4e9d4\n"
        "sym_time_ampm_lbl=0x08d03600\n"
        "sym_navi_ampm_lbl=0x08d03620\n"
        "sym_ctrl_dir=0x08d013d0\n"
        "ztv_cgfxlabel=0x08c586ec\n"
        "ztv_chmilist=0x08c23a6c\n"
        "ztv_bc2_ctrl=0x08c00544\n"
        "ztv_splitscreen_ctrl=0x08c42c18\n"
        "ztv_local_conn=0x08bea754\n"
        "ztv_local_msgr=0x08bea7e0\n"
        "ztv_chmitimer=0x08c7b76c\n"
        "fn_hmistr_ctor=0x08182040\n"
        "fn_hmistr_reserve=0x0842521c\n"
        "fn_hmistr_commit=0x08a04080\n"
        "fn_hmistr_isempty=0x081f14a4\n"
        "fn_hmistr_dtor=0x0818206c\n"
        "fn_bar_repos_time=0x087c52a4\n"
        "fn_bar_trigger_upd=0x087c50d0\n"
        "fn_timer_set=0x0874ddbc\n"
        "fn_timer_kill=0x0874dd8c\n"
        "fn_astr_ctor=0x0818e004\n"
        "fn_astr_dtor=0x08181fe8\n"
        "fn_ctrldir_find=0x08716474\n";

    /* 1. 内置 B0909 Profile 合法性与指纹匹配 */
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
    memcpy(syms_bad, syms_ok, sizeof(syms_ok));
    syms_bad[5] ^= 0x10u;

    assert(sdata_hmi_profile_matches_syms(&b0909, syms_ok) == 1);
    assert(sdata_hmi_profile_matches_syms(&b0909, syms_bad) == 0);

    /* 2. 多节 INI 解析与精准匹配（跳过不匹配及残缺节） */
    assert(sdata_hmi_profile_parse_and_match(multi_ini, strlen(multi_ini), syms_ok, &parsed) == 0);
    assert(sdata_str_eq(parsed.name, "b0909_real"));
    assert(parsed.fn_timer_set == 0x0874ddbcu);
    assert(sdata_hmi_profile_parse_and_match(multi_ini, strlen(multi_ini), syms_bad, &parsed) != 0);

    /* 3. 中英双语 + 未知固件安全降级提示 */
    sdata_telemetry_init(&tel, 1000u);
    sdata_telemetry_set_num(&tel, SDATA_CH_WT,   91,  SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_OIL,  87,  SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_RPM,  750, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_VOLT, 141, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_FUEL, 255, SDATA_SRC_MOIP, 100u);

    sdata_format_main_lines_lang(&tel, SDATA_BAR_WT, 1, SDATA_LANG_EN, SDATA_NATIVE_ACTIVE, lines);
    assert(sdata_str_eq(lines[0], "Coolant Temp  91 \xc2\xb0" "C  [Ready]"));
    assert(sdata_str_eq(lines[5], "Top Bar       Coolant >"));
    assert(sdata_str_eq(lines[6], "Splitscreen   ON"));
    assert(sdata_str_eq(lines[7], "Language      English >"));

    sdata_format_main_lines_lang(&tel, SDATA_BAR_WT, 1, SDATA_LANG_EN, SDATA_NATIVE_NO_PROFILE, lines);
    assert(sdata_str_eq(lines[5], "Top Bar       Needs Profile >"));
    assert(sdata_str_eq(lines[6], "Splitscreen   Needs Profile"));

    sdata_format_top_menu_lang(SDATA_BAR_RPM, SDATA_LANG_EN, opts, hint);
    assert(sdata_str_eq(opts[3], "\xe2\x9c\x93 RPM"));
    assert(strstr(hint, "clock") != NULL);

    sdata_format_split_rows_lang(&tel, SDATA_LANG_EN, col1, col2);
    assert(sdata_str_eq(col1[0], "91")   && sdata_str_eq(col2[0], "\xc2\xb0" "C WT"));
    assert(sdata_str_eq(col1[4], "25.5") && sdata_str_eq(col2[4], "L FUEL"));

    /* 繁體中文 (SDATA_LANG_ZH_TW) 主界面、降级提示、顶栏子菜单与分屏验证 */
    sdata_format_main_lines_lang(&tel, SDATA_BAR_WT, 1, SDATA_LANG_ZH_TW, SDATA_NATIVE_ACTIVE, lines);
    assert(sdata_str_eq(lines[0], "冷卻水溫      91 \xc2\xb0" "C  [就緒]"));
    assert(sdata_str_eq(lines[1], "機油溫度      87 \xc2\xb0" "C"));
    assert(sdata_str_eq(lines[2], "引擎轉速      750 rpm"));
    assert(sdata_str_eq(lines[3], "電瓶電壓      14.1 V"));
    assert(sdata_str_eq(lines[4], "剩餘油量      25.5 L"));
    assert(sdata_str_eq(lines[5], "頂欄顯示      冷卻水溫 >"));
    assert(sdata_str_eq(lines[6], "右側分屏      已開啟"));
    assert(sdata_str_eq(lines[7], "介面語言      繁體中文 >"));

    sdata_format_main_lines_lang(&tel, SDATA_BAR_WT, 0, SDATA_LANG_ZH_TW, SDATA_NATIVE_ACTIVE, lines);
    assert(sdata_str_eq(lines[6], "右側分屏      已關閉"));

    sdata_format_main_lines_lang(&tel, SDATA_BAR_WT, 1, SDATA_LANG_ZH_TW, SDATA_NATIVE_NO_PROFILE, lines);
    assert(sdata_str_eq(lines[5], "頂欄顯示      需匹配Profile >"));
    assert(sdata_str_eq(lines[6], "右側分屏      需匹配Profile"));

    sdata_format_top_menu_lang(SDATA_BAR_RPM, SDATA_LANG_ZH_TW, opts, hint);
    assert(sdata_str_eq(opts[3], "\xe2\x9c\x93 引擎轉速"));
    assert(strstr(hint, "頂部時間旁") != NULL);

    sdata_format_split_rows_lang(&tel, SDATA_LANG_ZH_TW, col1, col2);
    assert(sdata_str_eq(col1[0], "91")   && sdata_str_eq(col2[0], "\xc2\xb0" "C 水溫"));
    assert(sdata_str_eq(col1[1], "87")   && sdata_str_eq(col2[1], "\xc2\xb0" "C 機油"));
    assert(sdata_str_eq(col1[2], "750")  && sdata_str_eq(col2[2], "rpm 轉速"));
    assert(sdata_str_eq(col1[3], "14.1") && sdata_str_eq(col2[3], "V 電壓"));
    assert(sdata_str_eq(col1[4], "25.5") && sdata_str_eq(col2[4], "L 油量"));

    /* 4. 全部生成的 profiles/pid_maps 模板与 B0909 hmi_profile.ini 文件校验 */
    {
        static const char *pid_files[] = {
            "profiles/pid_maps/e9x_e60_e70_n52_n53_n54_msv80_msd80.ini",
            "profiles/pid_maps/e8x_e9x_f10_n55_n20_mevd172.ini",
            "profiles/pid_maps/e9x_m3_e60_m5_s65_s85.ini",
            "profiles/pid_maps/e70_f01_f10_n63_s63_v8.ini",
            "profiles/pid_maps/diesel_m57_n47_n57_dde.ini",
            "profiles/pid_maps/obd_uds_generic_fallback.ini",
        };
        unsigned fi;
        for (fi = 0u; fi < (sizeof(pid_files) / sizeof(pid_files[0])); ++fi) {
            sdata_pid_map_t pm;
            uint32_t ri;
            assert(sdata_pid_map_load_file(&pm, pid_files[fi]) == 0);
            assert(pm.count >= 5u);
            for (ri = 0u; ri < pm.count; ++ri) {
                assert(sdata_diag_allowed(pm.rules[ri].req, pm.rules[ri].req_len) == 1);
            }
        }
        assert(sdata_hmi_profile_load_matching_file(
            "profiles/hmi_profiles/B0909-500-0920E-Build84.ini", syms_ok, &parsed) == 0);
        assert(sdata_str_eq(parsed.name, "B0909-500-0920E-Build84"));
        assert(parsed.hmi_arch == SDATA_HMI_ARCH_B0909);

        /* 5. B1203 (CIC.C1A) 内置 Profile、跨代互斥匹配、外部档案加载与坏节拒绝 */
        {
            sdata_hmi_profile_t b1203;
            uint32_t b1203_syms[SDATA_HMI_SYM_COUNT];
            uint32_t b1203_bad[SDATA_HMI_SYM_COUNT];
            const char *bad_b1203_ini =
                "[profile:bad_b1203]\n"
                "arch=b1203\n"
                "ztv_statusbar_ctrl=0x091f5844\n"
                "ztv_statusbar_normal=0x09203894\n"
                "ztv_statusbar_map=0x09203a90\n"
                "sym_ctrl_dir=0x092f43c8\n"
                "ztv_cgfxlabel=0x0921004c\n"
                "ztv_chmilist=0x091ccfa4\n"
                "ztv_bc2_ctrl=0x091a99fc\n"
                "ztv_splitscreen_ctrl=0x091f52a8\n"
                "ztv_local_conn=0x09248c44\n"
                "ztv_gen_msgr=0x0925b1fc\n"
                "ztv_chmitimer=0x0923f888\n"
                "ztv_comm_adapter=0x00000000\n"; /* 缺失第 12 符号必须拒收 */

            sdata_hmi_profile_load_builtin_b1203(&b1203);
            assert(b1203.hmi_arch == SDATA_HMI_ARCH_B1203);
            assert(sdata_hmi_profile_validate(&b1203) == 1);

            b1203_syms[0]  = b1203.sym_active_statusbar;
            b1203_syms[1]  = b1203.sym_time_ampm_lbl;
            b1203_syms[2]  = b1203.sym_navi_ampm_lbl;
            b1203_syms[3]  = b1203.sym_ctrl_dir;
            b1203_syms[4]  = b1203.ztv_cgfxlabel;
            b1203_syms[5]  = b1203.ztv_chmilist;
            b1203_syms[6]  = b1203.ztv_bc2_ctrl;
            b1203_syms[7]  = b1203.ztv_splitscreen_ctrl;
            b1203_syms[8]  = b1203.ztv_local_conn;
            b1203_syms[9]  = b1203.ztv_local_msgr;
            b1203_syms[10] = b1203.ztv_chmitimer;
            memcpy(b1203_bad, b1203_syms, sizeof(b1203_bad));
            b1203_bad[2] ^= 0x10u;

            /* 跨代互斥 */
            assert(sdata_hmi_profile_matches_syms(&b1203, b1203_syms) == 1);
            assert(sdata_hmi_profile_matches_syms(&b1203, b1203_bad) == 0);
            assert(sdata_hmi_profile_matches_syms(&b1203, syms_ok) == 0);
            assert(sdata_hmi_profile_matches_syms(&b0909, b1203_syms) == 0);

            /* 外部生成的 B1203-490-1143A-Build72.ini 必须完整通过解析与校验 */
            assert(sdata_hmi_profile_load_matching_file(
                "profiles/hmi_profiles/B1203-490-1143A-Build72.ini", b1203_syms, &parsed) == 0);
            assert(parsed.hmi_arch == SDATA_HMI_ARCH_B1203);
            assert(sdata_str_eq(parsed.name, "B1203-490-1143A-Build72"));
            assert(parsed.ztv_comm_adapter == SDATA_B1203_ZTV_COMM_ADAPTER);
            assert(parsed.off_bar_timedata == 0x278u);
            assert(parsed.off_map_ampm_cache == 0x14f0u);
            assert(parsed.fn_listcell_ctor == SDATA_B1203_FN_LISTCELL_CTOR);
            assert(sdata_hmi_profile_load_matching_file(
                "profiles/hmi_profiles/B1203-490-1143A-Build72.ini", syms_ok, &parsed) != 0);

            /* 坏节 / 未知 arch 必须拒收 */
            assert(sdata_hmi_profile_parse_and_match(bad_b1203_ini, strlen(bad_b1203_ini), b1203_syms, &parsed) != 0);
            {
                const char *bad_arch_ini =
                    "[profile:bad_arch]\narch=b9999\n";
                assert(sdata_hmi_profile_parse_and_match(bad_arch_ini, strlen(bad_arch_ini), b1203_syms, &parsed) != 0);
            }
        }
    }

    printf("[PASS] test_hmi_profile_i18n_and_pid_templates\n");
}

static void test_ru_ui(void)
{
    sdata_telemetry_t tel;
    char lines[8][96], opts[6][64], hint[96], title[48];
    char col1[5][32], col2[5][16];
    uint16_t utf16[64];
    static const char *const units[5] = { "°C ОЖ", "°C масло", "об/мин", "В АКБ", "л топл." };
    static const char *const values[5] = { "91", "87", "750", "14.1", "25.5" };
    unsigned i;

    assert(SDATA_LANG_ZH == 0 && SDATA_LANG_EN == 1 && SDATA_LANG_ZH_TW == 2 && SDATA_LANG_RU == 3);
    sdata_telemetry_init(&tel, 1000u);
    sdata_format_split_title_lang(&tel, SDATA_LANG_RU, title, sizeof(title));
    assert(sdata_str_eq(title, "Sport Data"));
    sdata_format_main_lines_lang(&tel, SDATA_BAR_OFF, 0, SDATA_LANG_RU, SDATA_NATIVE_ACTIVE, lines);
    assert(sdata_str_eq(lines[0], "Темп. ОЖ  --"));
    assert(sdata_str_eq(lines[5], "Верх. строка  Выкл. >"));
    assert(sdata_str_eq(lines[6], "Раздел. экран  Выкл."));

    /* #11, E70 B1107 Build 11 with the factory trip computer on the right. */
    sdata_telemetry_set_num(&tel, SDATA_CH_WT, 53, SDATA_SRC_MOIP, 50u);
    sdata_telemetry_set_num(&tel, SDATA_CH_FUEL, 485, SDATA_SRC_MOIP, 50u);
    tel.tank_range_valid = 1;
    tel.tank_range_km = 429;
    sdata_format_main_lines_lang(&tel, SDATA_BAR_WT, 1, SDATA_LANG_RU, SDATA_NATIVE_NO_PROFILE, lines);
    assert(sdata_str_eq(lines[0], "Темп. ОЖ  53 °C Прогрев"));
    assert(sdata_str_eq(lines[4], "Топливо   48.5 л (429 км)"));
    assert(sdata_str_eq(lines[5], "Верх. строка  Нет проф. >"));
    assert(sdata_str_eq(lines[6], "Раздел. экран  Нет проф."));

    sdata_telemetry_set_num(&tel, SDATA_CH_WT, 120, SDATA_SRC_MOIP, 60u);
    tel.tank_range_km = 1234;
    sdata_format_main_lines_lang(&tel, SDATA_BAR_FUEL, 0, SDATA_LANG_RU, SDATA_NATIVE_ACTIVE, lines);
    assert(sdata_str_eq(lines[0], "Темп. ОЖ  120 °C Перегрев!"));
    assert(sdata_str_eq(lines[4], "Топливо   48.5 л (1234 км)"));
    assert(sdata_str_eq(lines[5], "Верх. строка  Топливо >"));
    tel.tank_range_valid = 0;
    sdata_format_main_lines_lang(&tel, SDATA_BAR_FUEL, 0, SDATA_LANG_RU, SDATA_NATIVE_ACTIVE, lines);
    assert(sdata_str_eq(lines[4], "Топливо   48.5 л"));

    sdata_telemetry_set_num(&tel, SDATA_CH_WT,   91, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_OIL,  87, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_RPM, 750, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_VOLT,141, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_SPD,  42, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_FUEL,255, SDATA_SRC_MOIP, 100u);
    tel.tank_range_valid = 1;
    tel.tank_range_km = 305;
    sdata_format_main_lines_lang(&tel, SDATA_BAR_OIL, 1, SDATA_LANG_RU, SDATA_NATIVE_ACTIVE, lines);
    assert(sdata_str_eq(lines[0], "Темп. ОЖ  91 °C Готов"));
    assert(sdata_str_eq(lines[1], "Темп. масла      87 °C"));
    assert(sdata_str_eq(lines[2], "Обороты          750 об/мин"));
    assert(sdata_str_eq(lines[3], "Напряжение       14.1 В  |  42 км/ч"));
    assert(sdata_str_eq(lines[4], "Топливо   25.5 л (305 км)"));
    assert(sdata_str_eq(lines[5], "Верх. строка  Темп. масла >"));
    assert(sdata_str_eq(lines[6], "Раздел. экран  Вкл."));
    assert(sdata_str_eq(lines[7], "Язык             Русский >"));
    assert(sdata_utf8_to_utf16(lines[7], utf16, 64u) == 26u);
    assert(utf16[0] == 0x042fu && utf16[17] == 0x0420u);

    sdata_format_top_menu_lang(SDATA_BAR_RPM, SDATA_LANG_RU, opts, hint);
    assert(sdata_str_eq(opts[0], "   Выкл."));
    assert(sdata_str_eq(opts[1], "   Темп. ОЖ"));
    assert(sdata_str_eq(opts[2], "   Темп. масла"));
    assert(sdata_str_eq(opts[3], "✓ Обороты"));
    assert(sdata_str_eq(opts[4], "   Напряжение"));
    assert(sdata_str_eq(opts[5], "   Остаток топлива"));
    assert(sdata_str_eq(hint, "Выберите параметр рядом с часами и нажмите BACK"));
    sdata_format_split_title_lang(&tel, SDATA_LANG_RU, title, sizeof(title));
    assert(sdata_str_eq(title, "Sport Data · Готов"));
    assert(sdata_str_eq(sdata_thermal_label(SDATA_THERM_COLD, SDATA_LANG_RU), "Холодный"));
    assert(sdata_str_eq(sdata_thermal_label(SDATA_THERM_WARM, SDATA_LANG_RU), "Прогрев"));
    assert(sdata_str_eq(sdata_thermal_label(SDATA_THERM_HOT, SDATA_LANG_RU), "Перегрев!"));
    sdata_format_split_rows_lang(&tel, SDATA_LANG_RU, col1, col2);
    for (i = 0u; i < 5u; ++i) {
        assert(sdata_str_eq(col1[i], values[i]));
        assert(strlen(units[i]) < sizeof(col2[i]) && sdata_str_eq(col2[i], units[i]));
    }
    printf("[PASS] test_ru_ui\n");
}

static void test_bosch_mevd17_and_vendor_isolation(void)
{
    sdata_pid_map_t map;
    sdata_telemetry_t tel;
    sdata_pid_rule_t s16_rule;
    uint32_t i;

    /* 1. 1A 80 供应商提取 (实车 E92 MSV80=0x04, E89 N20 MEVD17.2.4=0x08) */
    static const uint8_t msv80_1a80[31] = {
        0x5au, 0x80u, 0x00u, 0x00u, 0x07u, 0x62u, 0x90u, 0x52u,
        0x00u, 0x0du, 0x00u, 0x00u, 0x4du, 0x57u, 0x20u, 0x10u,
        0x01u, 0x20u, 0x04u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0xffu, 0xffu, 0xffu
    };
    static const uint8_t n20_1a80[31] = {
        0x5au, 0x80u, 0x00u, 0x00u, 0x08u, 0x66u, 0x44u, 0x10u,
        0x00u, 0x04u, 0x00u, 0x01u, 0x32u, 0x33u, 0x20u, 0x12u,
        0x05u, 0x06u, 0x08u, 0x00u, 0x00u, 0x00u, 0x0au, 0x13u,
        0x01u, 0x00u, 0x00u, 0x00u, 0xffu, 0xffu, 0xffu
    };
    static const uint8_t short_1a80[18] = { 0x5au, 0x80u };
    static const uint8_t ff_1a80[20] = {
        0x5au, 0x80u, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0xffu, 0
    };
    assert(sdata_extract_1a80_vendor(msv80_1a80, sizeof(msv80_1a80)) == SDATA_DME_VENDOR_SIEMENS);
    assert(sdata_extract_1a80_vendor(n20_1a80, sizeof(n20_1a80)) == SDATA_DME_VENDOR_BOSCH);
    assert(sdata_extract_1a80_vendor(short_1a80, sizeof(short_1a80)) == SDATA_DME_VENDOR_ANY);
    assert(sdata_extract_1a80_vendor(ff_1a80, sizeof(ff_1a80)) == SDATA_DME_VENDOR_ANY);

    /* 2. SDATA_ENC_S16_BE 正负温度与越界校验 */
    memset(&s16_rule, 0, sizeof(s16_rule));
    s16_rule.enabled = 1;
    s16_rule.channel = SDATA_CH_OIL;
    s16_rule.ecu = SDATA_ECU_DME;
    s16_rule.req_len = 3u;
    s16_rule.req[0] = 0x22u; s16_rule.req[1] = 0x44u; s16_rule.req[2] = 0x08u;
    s16_rule.offset = 3u; s16_rule.enc = SDATA_ENC_S16_BE;
    s16_rule.min_rsp_len = 5u; s16_rule.max_rsp_len = 5u;
    s16_rule.scale_num = 1; s16_rule.scale_den = 10; s16_rule.offset_val = 0;
    s16_rule.min_valid = -40; s16_rule.max_valid = 180;

    sdata_telemetry_init(&tel, 1000u);
    {
        static const uint8_t pos_rsp[5] = { 0x62u, 0x44u, 0x08u, 0x03u, 0x52u }; /* 850 / 10 = 85C */
        static const uint8_t neg_rsp[5] = { 0x62u, 0x44u, 0x08u, 0xffu, 0x83u }; /* -125 / 10 = -12C */
        static const uint8_t oor_rsp[5] = { 0x62u, 0x44u, 0x08u, 0xfdu, 0x00u }; /* -768 / 10 = -76C < -40 */
        assert(sdata_pid_decode_and_apply(&s16_rule, pos_rsp, sizeof(pos_rsp), &tel, 10u) == 1);
        assert(tel.ch[SDATA_CH_OIL].value == 85);
        assert(sdata_pid_decode_and_apply(&s16_rule, neg_rsp, sizeof(neg_rsp), &tel, 20u) == 1);
        assert(tel.ch[SDATA_CH_OIL].value == -12);
        assert(sdata_pid_decode_and_apply(&s16_rule, oor_rsp, sizeof(oor_rsp), &tel, 30u) == 0);
    }

    /* 3. 回归验证 E89 N20 真实 43 字节 22 40 00 帧 + 全部 Bosch MEVD17/MEV17 官方 DID */
    sdata_pid_map_load_universal_autoprobe(&map);
    {
        uint8_t n20_4000[43];
        static const uint8_t rsp_5805[4] = { 0x62u, 0x58u, 0x05u, 0x8fu };        /* 143*3/4-48 = 59C */
        static const uint8_t rsp_5822[4] = { 0x62u, 0x58u, 0x22u, 0x96u };        /* 150-60 = 90C */
        static const uint8_t rsp_4408[5] = { 0x62u, 0x44u, 0x08u, 0x03u, 0x7au }; /* 890/10 = 89C */
        static const uint8_t rsp_4402[5] = { 0x62u, 0x44u, 0x02u, 0x00u, 0xb8u }; /* 184*3/4-48 = 90C */
        static const uint8_t rsp_4807[5] = { 0x62u, 0x48u, 0x07u, 0x0bu, 0xb8u }; /* 3000/4 = 750 rpm */
        static const uint8_t rsp_5819[5] = { 0x62u, 0x58u, 0x19u, 0x05u, 0xdcu }; /* 1500/2 = 750 rpm */
        static const uint8_t rsp_580c[4] = { 0x62u, 0x58u, 0x0cu, 0x13u };        /* 19*40 = 760 rpm */
        int hit_bosch_wt = 0, hit_bosch_rpm = 0, hit_5805 = 0;
        int hit_5822 = 0, hit_4408 = 0, hit_4402 = 0;
        int hit_4807 = 0, hit_5819 = 0, hit_580c = 0;

        memset(n20_4000, 0, sizeof(n20_4000));
        n20_4000[0] = 0x62u; n20_4000[1] = 0x40u; n20_4000[2] = 0x00u;
        n20_4000[10] = 0xffu; n20_4000[11] = 0x00u;
        n20_4000[13] = 0x0au; n20_4000[14] = 0xc4u; /* 2756 / 4 = 689 rpm */
        n20_4000[22] = 0x8fu;                       /* 143 * 3 / 4 - 48 = 59C */
        n20_4000[30] = 0x13u;                       /* 过去误锁 MSV80 会算出 -34C */

        for (i = 0u; i < map.count; ++i) {
            const sdata_pid_rule_t *r = &map.rules[i];
            if (r->ecu == SDATA_ECU_DME && r->req_len == 3u &&
                r->req[0] == 0x22u && r->req[1] == 0x40u && r->req[2] == 0x00u) {
                if (r->dme_vendor == SDATA_DME_VENDOR_SIEMENS) {
                    /* Siemens MSV80 规则绝不可误锁 N20 43B 帧，且不可匹配 Bosch 供应商 */
                    assert(sdata_pid_rule_vendor_matches(r, SDATA_DME_VENDOR_BOSCH) == 0);
                    assert(sdata_pid_rule_vendor_matches(r, SDATA_DME_VENDOR_SIEMENS) == 1);
                    assert(sdata_pid_decode_and_apply(r, n20_4000, sizeof(n20_4000), &tel, 50u) == 0);
                } else if (r->dme_vendor == SDATA_DME_VENDOR_BOSCH) {
                    assert(sdata_pid_rule_vendor_matches(r, SDATA_DME_VENDOR_BOSCH) == 1);
                    assert(sdata_pid_rule_vendor_matches(r, SDATA_DME_VENDOR_SIEMENS) == 0);
                    assert(sdata_pid_decode_and_apply(r, n20_4000, sizeof(n20_4000), &tel, 50u) == 1);
                    if (r->channel == SDATA_CH_WT) {
                        assert(tel.ch[SDATA_CH_WT].value == 59);
                        hit_bosch_wt = 1;
                    } else if (r->channel == SDATA_CH_RPM) {
                        assert(tel.ch[SDATA_CH_RPM].value == 689);
                        hit_bosch_rpm = 1;
                    }
                }
            }
            if (r->req_len == 3u && r->req[0] == 0x22u && r->req[1] == 0x58u && r->req[2] == 0x05u) {
                assert(sdata_pid_decode_and_apply(r, rsp_5805, sizeof(rsp_5805), &tel, 60u) == 1);
                assert(tel.ch[SDATA_CH_WT].value == 59);
                hit_5805 = 1;
            }
            if (r->req_len == 3u && r->req[0] == 0x22u && r->req[1] == 0x58u && r->req[2] == 0x22u) {
                assert(sdata_pid_decode_and_apply(r, rsp_5822, sizeof(rsp_5822), &tel, 60u) == 1);
                assert(tel.ch[SDATA_CH_OIL].value == 90);
                hit_5822 = 1;
            }
            if (r->req_len == 3u && r->req[0] == 0x22u && r->req[1] == 0x44u && r->req[2] == 0x08u) {
                assert(sdata_pid_decode_and_apply(r, rsp_4408, sizeof(rsp_4408), &tel, 60u) == 1);
                assert(tel.ch[SDATA_CH_OIL].value == 89);
                hit_4408 = 1;
            }
            if (r->req_len == 3u && r->req[0] == 0x22u && r->req[1] == 0x44u && r->req[2] == 0x02u) {
                assert(sdata_pid_decode_and_apply(r, rsp_4402, sizeof(rsp_4402), &tel, 60u) == 1);
                assert(tel.ch[SDATA_CH_OIL].value == 90);
                hit_4402 = 1;
            }
            if (r->req_len == 3u && r->req[0] == 0x22u && r->req[1] == 0x48u && r->req[2] == 0x07u) {
                assert(sdata_pid_decode_and_apply(r, rsp_4807, sizeof(rsp_4807), &tel, 60u) == 1);
                assert(tel.ch[SDATA_CH_RPM].value == 750);
                hit_4807 = 1;
            }
            if (r->req_len == 3u && r->req[0] == 0x22u && r->req[1] == 0x58u && r->req[2] == 0x19u) {
                assert(sdata_pid_decode_and_apply(r, rsp_5819, sizeof(rsp_5819), &tel, 60u) == 1);
                assert(tel.ch[SDATA_CH_RPM].value == 750);
                hit_5819 = 1;
            }
            if (r->req_len == 3u && r->req[0] == 0x22u && r->req[1] == 0x58u && r->req[2] == 0x0cu) {
                assert(sdata_pid_decode_and_apply(r, rsp_580c, sizeof(rsp_580c), &tel, 60u) == 1);
                assert(tel.ch[SDATA_CH_RPM].value == 760);
                hit_580c = 1;
            }
        }
        assert(hit_bosch_wt && hit_bosch_rpm && hit_5805 && hit_5822 && hit_4408 &&
               hit_4402 && hit_4807 && hit_5819 && hit_580c);
    }

    printf("[PASS] test_bosch_mevd17_and_vendor_isolation\n");
}

static void test_retry_interrupted_readings(void)
{
    uint8_t frame[47] = { 0x62u, 0x40u, 0x00u };
    sdata_autoprobe_t ap;
    sdata_pid_map_t map;
    sdata_telemetry_t tel;
    const uint32_t start = 0xffffffc0u;
    uint32_t i;
    frame[19] = 187u;
    sdata_pid_map_load_universal_autoprobe(&map);
    sdata_autoprobe_init(&ap);
    sdata_telemetry_init(&tel, 15000u);
    /* Cold start with all Siemens rules exhausted. Ineligible Bosch
     * entries must not keep the Siemens channel from entering cooldown. */
    for (i = 0; i < map.count; ++i) {
        if (map.rules[i].channel == SDATA_CH_WT &&
            sdata_pid_rule_vendor_matches(&map.rules[i], SDATA_DME_VENDOR_SIEMENS)) {
            sdata_autoprobe_mark_miss(&ap, i);
            sdata_autoprobe_mark_miss(&ap, i);
        }
    }
    sdata_autoprobe_prepare_round(&ap, &map, 0u, SDATA_DME_VENDOR_SIEMENS);
    assert(ap.ch_all_dead[SDATA_CH_WT]);
    sdata_autoprobe_prepare_round(&ap, &map, 14999u, SDATA_DME_VENDOR_SIEMENS);
    assert(ap.rule_dead[1]);
    sdata_autoprobe_prepare_round(&ap, &map, 15000u, SDATA_DME_VENDOR_SIEMENS);
    assert(!ap.rule_dead[1] && !ap.locked[SDATA_CH_WT]);
    assert(!tel.ch[SDATA_CH_WT].valid);

    /* A formerly good block gets a single bounded retry even while a
     * different rule remains eligible. Check wraparound of the ms clock. */
    assert(sdata_autoprobe_try_lock(&ap, &map, 1u, frame, sizeof(frame), &tel, start));
    for (i = 0; i < SDATA_AUTOPROBE_UNLOCK_FAILS; ++i)
        sdata_autoprobe_note_locked_fail(&ap, &map, SDATA_CH_WT, 1u);
    sdata_autoprobe_prepare_round(&ap, &map, start + 1999u, SDATA_DME_VENDOR_SIEMENS);
    assert(ap.rule_dead[1]);
    sdata_autoprobe_prepare_round(&ap, &map, start + 2000u, SDATA_DME_VENDOR_BOSCH);
    assert(ap.rule_dead[1]);
    sdata_autoprobe_prepare_round(&ap, &map, start + 2000u, SDATA_DME_VENDOR_SIEMENS);
    assert(!ap.rule_dead[1] && !ap.locked[SDATA_CH_WT]);
    sdata_autoprobe_mark_miss(&ap, 1u);
    assert(ap.rule_dead[1]);
    sdata_autoprobe_prepare_round(&ap, &map, start + 3999u, SDATA_DME_VENDOR_SIEMENS);
    assert(ap.rule_dead[1] && tel.ch[SDATA_CH_WT].updated_ms == start);
    sdata_telemetry_expire(&tel, start + 15000u);
    sdata_autoprobe_prepare_round(&ap, &map, start + 15000u, SDATA_DME_VENDOR_SIEMENS);
    assert(!ap.rule_dead[1] && !tel.ch[SDATA_CH_WT].valid);
    frame[19] = 191u;
    assert(sdata_autoprobe_try_lock(&ap, &map, 1u, frame, sizeof(frame), &tel, start + 15001u));
    assert(tel.ch[SDATA_CH_WT].value == 95 && ap.locked[SDATA_CH_WT]);
    sdata_autoprobe_reset(&ap);
    assert(ap.last_good[SDATA_CH_WT] == 0u);
    puts("[PASS] test_retry_interrupted_readings");
}

static void test_n62_tue2(void)
{
    uint8_t id[32] = {0x5a, 0x80, 0, 0, 7, 0x60, 9, 0x23, 0, 0x22, 0, 0x20, '7', 'Q'};
    uint8_t data[56] = {0x62, 0x40, 0};
    sdata_pid_map_t map;
    sdata_telemetry_t tel;
    unsigned i, n;
    id[18] = SDATA_DME_VENDOR_BOSCH;
    assert(!sdata_is_n62_tue2(NULL, 31u));
    for (i = 0; i <= sizeof(id); ++i)
        assert(sdata_is_n62_tue2(id, i) == (i == 31u));
    for (i = 0; i < 31u; ++i) {
        int relevant = i < 2u || (i >= 4u && i <= 7u) || (i >= 10u && i <= 13u) || i == 18u;
        id[i] ^= 1u;
        assert(sdata_is_n62_tue2(id, 31u) == !relevant);
        id[i] ^= 1u;
    }
    sdata_pid_map_load_n62_tue2(&map);
    sdata_telemetry_init(&tel, 0u);
    data[10] = 8u; data[11] = 0xf4u;
    data[17] = 0x58u; data[18] = 0x8au;
    assert(map.count >= 4u);
    for (i = 0; i < map.count; ++i) {
        sdata_pid_rule_t *rule = &map.rules[i];
        assert(sdata_diag_allowed(rule->req, rule->req_len));
        if (i >= 2u) {
            assert(rule->ecu != SDATA_ECU_DME);
            assert(rule->channel == SDATA_CH_VOLT || rule->channel == SDATA_CH_FUEL);
            continue;
        }
        assert(rule->ecu == SDATA_ECU_DME && rule->dme_vendor == SDATA_DME_VENDOR_BOSCH);
        assert(rule->req_len == 3u && rule->req[0] == 0x22u && rule->req[1] == 0x40u && !rule->req[2]);
        for (n = 0u; n <= sizeof(data); ++n)
            assert(sdata_pid_decode_and_apply(rule, data, n, &tel, 1u) == (n == 55u));
        for (n = 0u; n < 3u; ++n) {
            data[n] ^= 1u;
            assert(!sdata_pid_decode_and_apply(rule, data, 55u, &tel, 2u));
            data[n] ^= 1u;
        }
    }
    assert(tel.ch[SDATA_CH_WT].value == 55 && tel.ch[SDATA_CH_RPM].value == 573);
    assert(!tel.ch[SDATA_CH_OIL].valid);
    data[10] = data[11] = data[18] = 0xffu;
    for (i = 0u; i < 2u; ++i)
        assert(!sdata_pid_decode_and_apply(&map.rules[i], data, 55u, &tel, 3u));
    data[10] = data[11] = 0u; data[18] = 192u;
    for (i = 0u; i < 2u; ++i)
        assert(sdata_pid_decode_and_apply(&map.rules[i], data, 55u, &tel, 4u));
    assert(tel.ch[SDATA_CH_RPM].value == 0 && tel.ch[SDATA_CH_WT].value == 96);
    assert(!tel.ch[SDATA_CH_OIL].valid);
    printf("[PASS] test_n62_tue2\n");
}

static void test_dde7_kwp(void)
{
    /* DIAG high/low, VAR ASCII. Nearby unsupported variants must stay generic. */
    static const uint8_t ids[][3] = {
        {0x10, 'W', 'A'}, {0x11, 'W', 'A'}, {0x20, 'W', 'A'},
        {0x10, 'W', 'B'}, {0x11, 'W', 'B'}, {0x30, 'W', 'B'},
        {0x40, 'W', 'B'}, {0x60, 'W', 'B'}, {0x10, 'W', 'D'},
        {0x30, 'W', 'D'}, {0x10, 'W', 'E'}, {0x10, 'X', 'Y'},
        {0x20, 'X', 'Y'}, {0x20, 'Z', 'Z'}
    };
    uint8_t ident[61] = {0x5a, 0x80};
    uint8_t pair[7] = {0x6c, 0x10, 0x06, 0x8b, 0x45, 0x16};
    sdata_pid_map_t map, sample;
    sdata_telemetry_t t;
    unsigned i;
    ident[18] = SDATA_DME_VENDOR_BOSCH;
    assert(!sdata_is_dde7_kwp(NULL, 60u));
    for (i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
        memcpy(ident + 11, ids[i], 3);
        assert(sdata_is_dde7_kwp(ident, 31u));
        assert(sdata_is_dde7_kwp(ident, 60u));
        ident[10] = 1;
        assert(!sdata_is_dde7_kwp(ident, 60u));
        ident[10] = 0;
    }
    for (i = 0; i <= sizeof(ident); ++i)
        assert(sdata_is_dde7_kwp(ident, i) == (i == 31u || i == 60u));
    ident[12] = 'W'; ident[13] = 'B';
    assert(!sdata_is_dde7_kwp(ident, 60u));  /* D71N47B0 */
    ident[11] = 0x50;
    assert(!sdata_is_dde7_kwp(ident, 60u));  /* D71N47D0 */
    ident[11] = 0x10; ident[18] = SDATA_DME_VENDOR_SIEMENS;
    assert(!sdata_is_dde7_kwp(ident, 60u));
    ident[18] = SDATA_DME_VENDOR_BOSCH; ident[0] = 0x62;
    assert(!sdata_is_dde7_kwp(ident, 60u));

    sdata_pid_map_load_dde7_kwp(&map);
    assert(!map.loaded_from_file && map.count == 16u);
    assert(sdata_pid_map_load_file(&sample, "profiles/pid_maps/e84_20d_n47.ini") == 0);
    assert(sample.loaded_from_file && sample.count == map.count);
    assert(memcmp(sample.rules, map.rules, sizeof(map.rules)) == 0);
    for (i = 0; i < map.count; ++i)
        assert(sdata_diag_allowed(map.rules[i].req, map.rules[i].req_len));
    sdata_telemetry_init(&t, 0u);
    assert(!sdata_pid_decode_and_apply(&map.rules[0], pair, 5u, &t, 1u));
    assert(!sdata_pid_decode_and_apply(&map.rules[0], pair, 7u, &t, 1u));
    pair[1] = 0x11;
    assert(!sdata_pid_decode_and_apply(&map.rules[1], pair, 6u, &t, 1u));
    pair[1] = 0x10;
    assert(sdata_pid_decode_and_apply(&map.rules[0], pair, 6u, &t, 1u));
    assert(sdata_pid_decode_and_apply(&map.rules[1], pair, 6u, &t, 1u));
    assert(t.ch[SDATA_CH_RPM].value == 837 && t.ch[SDATA_CH_WT].value == 76);
    memset(pair + 2, 0xff, 4);
    for (i = 0; i < 6u; ++i)
        assert(!sdata_pid_decode_and_apply(&map.rules[i], pair, map.rules[i].min_rsp_len, &t, 2u));
    puts("[PASS] test_dde7_kwp");
}

static void test_dde606_measurements(void)
{
    uint8_t id[60] = { 0x5au, 0x80u, 0, 0, 0x07u, 0x81u, 0x11u, 0x51u };
    uint8_t pair[7] = { 0x6cu, 0x10u, 0, 0, 0x09u, 0x57u, 0 }; /* 0 rpm, -10 C */
    uint8_t single[4] = { 0x6cu, 0x10u, 0x40u, 0 };           /* 63 km/h */
    sdata_pid_map_t map;
    sdata_telemetry_t tel;
    unsigned i;
    id[18] = SDATA_DME_VENDOR_BOSCH;
    id[33] = 0x04u; id[34] = 0x71u; id[35] = 0x84u; id[36] = 0x90u;
    assert(sdata_is_dde606_m57(id, sizeof(id)));
    assert(!sdata_is_dde606_m57(NULL, sizeof(id)));
    assert(!sdata_is_dde606_m57(id, sizeof(id) - 1u));
    for (i = 0; i < sizeof(id); ++i) {
        int relevant = i < 2u || (i >= 4u && i <= 7u) || i == 18u ||
                       (i >= 33u && i <= 36u);
        id[i] ^= 1u;
        assert(sdata_is_dde606_m57(id, sizeof(id)) == !relevant);
        id[i] ^= 1u;
    }
    sdata_pid_map_load_dde606(&map);
    sdata_telemetry_init(&tel, 0u);
    for (i = 0; i < map.count; ++i) {
        assert(sdata_diag_allowed(map.rules[i].req, map.rules[i].req_len));
    }
    assert(sdata_pid_decode_and_apply(&map.rules[0], pair, 6u, &tel, 1u));
    assert(tel.ch[SDATA_CH_WT].value == -10);
    assert(sdata_pid_decode_and_apply(&map.rules[1], pair, 6u, &tel, 1u));
    assert(tel.ch[SDATA_CH_RPM].value == 0);
    assert(!sdata_pid_decode_and_apply(&map.rules[0], pair, 5u, &tel, 2u));
    assert(!sdata_pid_decode_and_apply(&map.rules[0], pair, 7u, &tel, 2u));
    assert(!sdata_pid_decode_and_apply(&map.rules[2], pair, 6u, &tel, 2u));
    pair[1] = 0x11u;
    assert(!sdata_pid_decode_and_apply(&map.rules[0], pair, 6u, &tel, 2u));
    pair[1] = 0x10u;
    pair[4] = pair[5] = 0xffu;
    assert(!sdata_pid_decode_and_apply(&map.rules[0], pair, 6u, &tel, 3u));
    assert(sdata_pid_decode_and_apply(&map.rules[1], pair, 6u, &tel, 3u));
    assert(tel.ch[SDATA_CH_WT].value == -10);
    pair[4] = 0x2cu; pair[5] = 0xf1u; /* Real numeric 143 C must still be displayed. */
    assert(sdata_pid_decode_and_apply(&map.rules[0], pair, 6u, &tel, 4u));
    assert(tel.ch[SDATA_CH_WT].value == 143);
    pair[4] = 0x40u;
    assert(!sdata_pid_decode_and_apply(&map.rules[0], pair, 6u, &tel, 5u));
    assert(sdata_pid_decode_and_apply(&map.rules[6], single, 4u, &tel, 6u));
    assert(tel.ch[SDATA_CH_SPD].value == 63);
    single[2] = single[3] = 0xffu;
    assert(!sdata_pid_decode_and_apply(&map.rules[6], single, 4u, &tel, 7u));
    printf("[PASS] test_dde606_measurements\n");
}

static void test_b1203_b105_and_cds_decode(void)
{
    sdata_hmi_profile_t b72, b105, parsed;
    uint32_t syms_b72[SDATA_HMI_SYM_COUNT];
    uint32_t syms_b105[SDATA_HMI_SYM_COUNT];
    sdata_native_cds_sample_t dec;

    /* 1. Build 72 & Build 105 内置 Profile 均有效且指纹严格互斥 */
    sdata_hmi_profile_load_builtin_b1203(&b72);
    sdata_hmi_profile_load_builtin_b1203_b105(&b105);
    assert(sdata_hmi_profile_validate(&b72) == 1);
    assert(sdata_hmi_profile_validate(&b105) == 1);
    assert(b105.hmi_arch == SDATA_HMI_ARCH_B1203);
    assert(b105.fn_pxy_veh_get == 0x08cd30c4u);
    assert(b105.fn_pxy_kombi_get == 0x08beca78u);
    assert(b105.fn_engtemp_get == 0x08ce092cu);
    assert(b105.fn_engspeed_get == 0x08ce1344u);
    assert(b105.fn_fuel_get == 0x08bf0038u);
    assert(b105.off_pxy_engtemp == 0x487cu);
    assert(b105.off_pxy_engspeed == 0x4b88u);
    assert(b105.off_pxy_fuel == 0x10e0u);

    syms_b72[0]  = b72.sym_active_statusbar;
    syms_b72[1]  = b72.sym_time_ampm_lbl;
    syms_b72[2]  = b72.sym_navi_ampm_lbl;
    syms_b72[3]  = b72.sym_ctrl_dir;
    syms_b72[4]  = b72.ztv_cgfxlabel;
    syms_b72[5]  = b72.ztv_chmilist;
    syms_b72[6]  = b72.ztv_bc2_ctrl;
    syms_b72[7]  = b72.ztv_splitscreen_ctrl;
    syms_b72[8]  = b72.ztv_local_conn;
    syms_b72[9]  = b72.ztv_local_msgr;
    syms_b72[10] = b72.ztv_chmitimer;

    syms_b105[0]  = b105.sym_active_statusbar;
    syms_b105[1]  = b105.sym_time_ampm_lbl;
    syms_b105[2]  = b105.sym_navi_ampm_lbl;
    syms_b105[3]  = b105.sym_ctrl_dir;
    syms_b105[4]  = b105.ztv_cgfxlabel;
    syms_b105[5]  = b105.ztv_chmilist;
    syms_b105[6]  = b105.ztv_bc2_ctrl;
    syms_b105[7]  = b105.ztv_splitscreen_ctrl;
    syms_b105[8]  = b105.ztv_local_conn;
    syms_b105[9]  = b105.ztv_local_msgr;
    syms_b105[10] = b105.ztv_chmitimer;

    assert(sdata_hmi_profile_matches_syms(&b105, syms_b105) == 1);
    assert(sdata_hmi_profile_matches_syms(&b105, syms_b72) == 0);
    assert(sdata_hmi_profile_matches_syms(&b72, syms_b105) == 0);

    /* 2. 外部 B1203-490-1215A-Build105.ini 与 B1203-490-1143A-Build72.ini 含 8 个 CDS 字段完整校验 */
    assert(sdata_hmi_profile_load_matching_file(
        "profiles/hmi_profiles/B1203-490-1215A-Build105.ini", syms_b105, &parsed) == 0);
    assert(sdata_str_eq(parsed.name, "B1203-490-1215A-Build105"));
    assert(parsed.fn_pxy_veh_get == 0x08cd30c4u);
    assert(parsed.fn_pxy_kombi_get == 0x08beca78u);
    assert(parsed.fn_engtemp_get == 0x08ce092cu);
    assert(parsed.fn_engspeed_get == 0x08ce1344u);
    assert(parsed.fn_fuel_get == 0x08bf0038u);
    assert(parsed.off_pxy_engtemp == 0x487cu);
    assert(parsed.off_pxy_engspeed == 0x4b88u);
    assert(parsed.off_pxy_fuel == 0x10e0u);
    assert(parsed.off_pxy_carspeed == 0x1c70u);

    assert(sdata_hmi_profile_load_matching_file(
        "profiles/hmi_profiles/B1203-490-1143A-Build72.ini", syms_b72, &parsed) == 0);
    assert(parsed.fn_pxy_veh_get == 0x08cd2a4cu);
    assert(parsed.off_pxy_fuel == 0x10e0u);
    assert(parsed.off_pxy_carspeed == 0x1c70u);

    /* 3. 越界或未对齐的 CDS 偏移/函数地址必须被拒收 */
    {
        sdata_hmi_profile_t bad = b105;
        bad.off_pxy_engtemp = 0x10004u;
        assert(sdata_hmi_profile_validate(&bad) == 0);
        bad = b105;
        bad.off_pxy_fuel = 0x10e2u;
        assert(sdata_hmi_profile_validate(&bad) == 0);
        bad = b105;
        bad.fn_engspeed_get |= 1u;
        assert(sdata_hmi_profile_validate(&bad) == 0);
    }

    /* 4. sdata_native_decode_cds_raw() 正常值、哨兵无效值与越界过滤 */
    assert(sdata_native_decode_cds_raw(1, 138u, 148u, 1, 3200u, 1, 42u, 512u, &dec) == 1);
    assert(dec.wt_valid && dec.wt_c == 90);
    assert(dec.oil_valid && dec.oil_c == 100);
    assert(dec.rpm_valid && dec.rpm == 800);
    assert(dec.fuel_valid && dec.fuel_01l == 420);
    assert(dec.range_valid && dec.range_km == 512);

    /* 哨兵值 0xFE/0xFF 和 0xFFFE/0xFFFF 必须判无效 */
    assert(sdata_native_decode_cds_raw(1, 0xfeu, 0xffu, 1, 0xfffeu, 1, 0xfeu, 0xffffu, &dec) == 0);
    assert(!dec.wt_valid && !dec.oil_valid && !dec.rpm_valid && !dec.fuel_valid && !dec.range_valid);

    /* isValid == 0 时即便数值看起来正常也必须判无效 */
    assert(sdata_native_decode_cds_raw(0, 138u, 148u, 0, 3200u, 0, 42u, 512u, &dec) == 0);

    /* 物理越界过滤：WT 240-48=192>150，RPM 40000>>2=10000>9000，FUEL 120*10=1200>1000，RANGE 2500>2000 */
    assert(sdata_native_decode_cds_raw(1, 240u, 250u, 1, 40000u, 1, 120u, 2500u, &dec) == 0);

    /* 混合有效：仅 OIL 与 RANGE 有效时应返回 1 且精准标记 */
    assert(sdata_native_decode_cds_raw(1, 0xffu, 140u, 0, 3200u, 1, 0xffu, 333u, &dec) == 1);
    assert(!dec.wt_valid && dec.oil_valid && dec.oil_c == 92 && !dec.rpm_valid && !dec.fuel_valid && dec.range_valid && dec.range_km == 333);

    /* 5. 新增 CFktIDs / CVehicleDynamicEngine 内置值校验与旧版 ini 向后兼容 */
    assert(b72.fn_fktids_get == 0x08d17f88u);
    assert(b72.off_pxy_fktids == 0x0068u);
    assert(b72.off_pxy_dyneng == 0x3bf8u);
    assert(b105.fn_fktids_get == 0x08d18600u);
    assert(b105.off_pxy_fktids == 0x0068u);
    assert(b105.off_pxy_dyneng == 0x3bf8u);
    {
        sdata_hmi_profile_t compat = b105;
        compat.fn_fktids_get = 0u;
        compat.off_pxy_fktids = 0u;
        compat.off_pxy_dyneng = 0u;
        assert(sdata_hmi_profile_validate(&compat) == 1);
        compat = b105;
        compat.fn_fktids_get |= 1u;
        assert(sdata_hmi_profile_validate(&compat) == 0);
        compat = b105;
        compat.off_pxy_dyneng = 0x3bf9u;
        assert(sdata_hmi_profile_validate(&compat) == 0);
    }

    /* 6. K10234C (B1009-500-1023AJ Build 100) 内置 Profile、7 个差异偏移与外部 INI 一致性校验 */
    {
        sdata_hmi_profile_t b1009;
        uint32_t syms_b1009[SDATA_HMI_SYM_COUNT];

        sdata_hmi_profile_load_builtin_b1009(&b1009);
        assert(sdata_hmi_profile_validate(&b1009) == 1);
        assert(b1009.hmi_arch == SDATA_HMI_ARCH_B1203);
        assert(sdata_str_eq(b1009.name, "B1009-500-1023AJ-Build100"));
        assert(b1009.off_conn_msgr == 156u);
        assert(b1009.off_pu_timer == 548u);
        assert(b1009.off_sbctrl_norm == 52u);
        assert(b1009.off_sbctrl_map == 56u);
        assert(b1009.off_sbctrl_active == 68u);
        assert(b1009.off_sc_optlist == 56u);
        assert(b1009.off_bc2_list == 72u);
        assert(b1009.fn_pxy_veh_get == 0x08bd38e8u);
        assert(b1009.fn_pxy_kombi_get == 0x08af3cacu);
        assert(b1009.fn_engtemp_get == 0x08c0e4f8u);
        assert(b1009.fn_engspeed_get == 0x08c0e4f8u);
        assert(b1009.fn_fuel_get == 0u);
        assert(b1009.fn_fktids_get == 0x08c0e4f8u);
        assert(b1009.off_pxy_engtemp == 0x4374u);
        assert(b1009.off_pxy_engspeed == 0x4680u);
        assert(b1009.off_pxy_carspeed == 0x1c70u);
        assert(b1009.off_pxy_fuel == 0x10e0u);
        assert(b1009.off_pxy_fktids == 0x0068u);
        assert(b1009.off_pxy_dyneng == 0x3890u);

        syms_b1009[0]  = b1009.sym_active_statusbar;
        syms_b1009[1]  = b1009.sym_time_ampm_lbl;
        syms_b1009[2]  = b1009.sym_navi_ampm_lbl;
        syms_b1009[3]  = b1009.sym_ctrl_dir;
        syms_b1009[4]  = b1009.ztv_cgfxlabel;
        syms_b1009[5]  = b1009.ztv_chmilist;
        syms_b1009[6]  = b1009.ztv_bc2_ctrl;
        syms_b1009[7]  = b1009.ztv_splitscreen_ctrl;
        syms_b1009[8]  = b1009.ztv_local_conn;
        syms_b1009[9]  = b1009.ztv_local_msgr;
        syms_b1009[10] = b1009.ztv_chmitimer;

        /* 指纹严格互斥 */
        assert(sdata_hmi_profile_matches_syms(&b1009, syms_b1009) == 1);
        assert(sdata_hmi_profile_matches_syms(&b1009, syms_b72) == 0);
        assert(sdata_hmi_profile_matches_syms(&b1009, syms_b105) == 0);
        assert(sdata_hmi_profile_matches_syms(&b72, syms_b1009) == 0);
        assert(sdata_hmi_profile_matches_syms(&b105, syms_b1009) == 0);

        /* 外部 B1009-500-1023AJ-Build100.ini 解析与内置完全一致 */
        assert(sdata_hmi_profile_load_matching_file(
            "profiles/hmi_profiles/B1009-500-1023AJ-Build100.ini", syms_b1009, &parsed) == 0);
        assert(sdata_str_eq(parsed.name, "B1009-500-1023AJ-Build100"));
        assert(parsed.ztv_comm_adapter == b1009.ztv_comm_adapter);
        assert(parsed.off_conn_msgr == 156u);
        assert(parsed.off_pu_timer == 548u);
        assert(parsed.off_sbctrl_norm == 52u);
        assert(parsed.off_sbctrl_map == 56u);
        assert(parsed.off_sbctrl_active == 68u);
        assert(parsed.off_sc_optlist == 56u);
        assert(parsed.off_bc2_list == 72u);
        assert(parsed.fn_pxy_veh_get == 0x08bd38e8u);
        assert(parsed.fn_pxy_kombi_get == 0x08af3cacu);
        assert(parsed.fn_engtemp_get == 0x08c0e4f8u);
        assert(parsed.fn_engspeed_get == 0x08c0e4f8u);
        assert(parsed.fn_fuel_get == 0u);
        assert(parsed.fn_fktids_get == 0x08c0e4f8u);
        assert(parsed.off_pxy_engtemp == 0x4374u);
        assert(parsed.off_pxy_engspeed == 0x4680u);
        assert(parsed.off_pxy_carspeed == 0x1c70u);
        assert(parsed.off_pxy_fuel == 0x10e0u);
        assert(parsed.off_pxy_fktids == 0x0068u);
        assert(parsed.off_pxy_dyneng == 0x3890u);
        assert(sdata_hmi_profile_load_matching_file(
            "profiles/hmi_profiles/B1009-500-1023AJ-Build100.ini", syms_b105, &parsed) != 0);
    }

    /* 6. 旧版不含 fn_fktids_get/off_pxy_fktids/off_pxy_dyneng 的 .ini 应正常加载 */
    assert(sdata_hmi_profile_load_matching_file(
        "profiles/hmi_profiles/B1203-490-1215A-Build105.ini", syms_b105, &parsed) == 0);
    assert(parsed.off_pxy_fktids == 0x0068u);
    assert(parsed.off_pxy_dyneng == 0x3bf8u);
    {
        static const char k_new_keys[] =
            "[profile:test-fkt]\n"
            "name=test-fkt\n"
            "arch=b1203\n"
            "ztv_statusbar_ctrl=0x091f70f0\n"
            "ztv_statusbar_normal=0x09205140\n"
            "ztv_statusbar_map=0x0920533c\n"
            "sym_ctrl_dir=0x092f5f78\n"
            "ztv_cgfxlabel=0x092118f8\n"
            "ztv_chmilist=0x091ce538\n"
            "ztv_bc2_ctrl=0x091aaf90\n"
            "ztv_splitscreen_ctrl=0x091f6b54\n"
            "ztv_local_conn=0x0924a4f0\n"
            "ztv_gen_msgr=0x0925caa8\n"
            "ztv_chmitimer=0x09241134\n"
            "ztv_comm_adapter=0x0924a660\n"
            "fn_hmistr_ctor=0x081fbb38\n"
            "fn_hmistr_dtor=0x081fb670\n"
            "fn_hmistr_isempty=0x0828664c\n"
            "fn_hmistr_assign_utf16=0x08200d74\n"
            "fn_astr_ctor=0x081f60c8\n"
            "fn_astr_dtor=0x081fb618\n"
            "fn_ctrldir_find=0x08968bc0\n"
            "fn_timer_set=0x08249384\n"
            "fn_timer_kill=0x08249354\n"
            "fn_bar_normal_upd_time=0x08a64f48\n"
            "fn_bar_map_upd_time=0x08a68ce0\n"
            "fn_bar_trigger_upd=0x08ad0d84\n"
            "fn_listlock_ctor=0x0822a600\n"
            "fn_listlock_dtor=0x081f6664\n"
            "fn_listcell_ctor=0x08905c34\n"
            "fn_listcell_dtor=0x08905f48\n"
            "fn_fktids_get=0x08d18600\n"
            "off_pxy_fktids=0x68\n"
            "off_pxy_dyneng=0x3bf8\n";
        assert(sdata_hmi_profile_parse_and_match(k_new_keys, sizeof(k_new_keys) - 1u, syms_b105, &parsed) == 0);
        assert(parsed.fn_fktids_get == 0x08d18600u);
        assert(parsed.off_pxy_fktids == 0x68u);
        assert(parsed.off_pxy_dyneng == 0x3bf8u);
    }

    /* 7. sdata_native_decode_most_fktids() MOST 12-bit 压缩解码测试 */
    {
        uint16_t ids[8];
        /* 空指针 / 1 字节不足 */
        static const uint8_t b1[1] = { 0x62u };
        assert(sdata_native_decode_most_fktids((const uint8_t *)0, 3u, ids, 8u) == 0u);
        assert(sdata_native_decode_most_fktids(b1, sizeof(b1), ids, 8u) == 0u);
        assert(sdata_native_decode_most_fktids(b1, 0u, ids, 8u) == 0u);
        /* 2 字节单个 FuncID: 0x0621 -> 62 10 */
        {
            static const uint8_t b2[2] = { 0x62u, 0x10u };
            assert(sdata_native_decode_most_fktids(b2, sizeof(b2), ids, 8u) == 1u);
            assert(ids[0] == 0x0621u);
        }
        /* 3 字节两个 FuncID: 0x0621, 0x0c7b -> 62 1c 7b */
        {
            static const uint8_t b3[3] = { 0x62u, 0x1cu, 0x7bu };
            assert(sdata_native_decode_most_fktids(b3, sizeof(b3), ids, 8u) == 2u);
            assert(ids[0] == 0x0621u && ids[1] == 0x0c7bu);
        }
        /* 混合 0x000 / 0xfff 填充 + 0x0cb8 / 0x0cbe + 末尾 2 字节 0x0621 */
        {
            static const uint8_t bmix[8] = {
                0x00u, 0x0cu, 0xb8u, /* 0x000 (skip), 0x0cb8 */
                0xffu, 0xfcu, 0xbeu, /* 0xfff (skip), 0x0cbe */
                0x62u, 0x10u         /* 0x0621 */
            };
            assert(sdata_native_decode_most_fktids(bmix, sizeof(bmix), ids, 8u) == 3u);
            assert(ids[0] == 0x0cb8u && ids[1] == 0x0cbeu && ids[2] == 0x0621u);
            /* max_ids 截断保护 */
            assert(sdata_native_decode_most_fktids(bmix, sizeof(bmix), ids, 2u) == 2u);
            assert(ids[0] == 0x0cb8u && ids[1] == 0x0cbeu);
        }
    }

    printf("[PASS] test_b1203_b105_and_cds_decode\n");
}

static void test_thermal_live_values_and_split_title(void)
{
    sdata_telemetry_t tel;
    sdata_pid_map_t umap;
    char lines[8][96];
    char title[48];
    uint32_t i;
    int found_spd_rule = 0;
    int32_t spd_kmh = -1;

    /* 1. 热车四态状态机（含仅水温无油温与高温优先边界） */
    sdata_telemetry_init(&tel, 1000u);
    assert(sdata_thermal_state(&tel) == SDATA_THERM_NONE);
    sdata_format_split_title_lang(&tel, SDATA_LANG_ZH, title, sizeof(title));
    assert(sdata_str_eq(title, "\xe8\xbf\x90\xe5\x8a\xa8\xe6\x95\xb0\xe6\x8d\xae"));
    sdata_format_split_title_lang(&tel, SDATA_LANG_EN, title, sizeof(title));
    assert(sdata_str_eq(title, "Sport Data"));
    sdata_format_split_title_lang(&tel, SDATA_LANG_ZH_TW, title, sizeof(title));
    assert(sdata_str_eq(title, "運動數據"));

    /* 仅水温有效：冷车 -> 暖机 -> 就绪 -> 高温! */
    sdata_telemetry_set_num(&tel, SDATA_CH_WT, 35, SDATA_SRC_MOIP, 100u);
    assert(sdata_thermal_state(&tel) == SDATA_THERM_COLD);
    sdata_telemetry_set_num(&tel, SDATA_CH_WT, 62, SDATA_SRC_MOIP, 110u);
    assert(sdata_thermal_state(&tel) == SDATA_THERM_WARM);
    sdata_format_split_title_lang(&tel, SDATA_LANG_ZH, title, sizeof(title));
    assert(sdata_str_eq(title, "\xe8\xbf\x90\xe5\x8a\xa8\xe6\x95\xb0\xe6\x8d\xae \xc2\xb7 \xe6\x9a\x96\xe6\x9c\xba"));
    sdata_format_split_title_lang(&tel, SDATA_LANG_ZH_TW, title, sizeof(title));
    assert(sdata_str_eq(title, "運動數據 \xc2\xb7 暖機"));
    sdata_telemetry_set_num(&tel, SDATA_CH_WT, 88, SDATA_SRC_MOIP, 120u);
    assert(sdata_thermal_state(&tel) == SDATA_THERM_READY);

    /* 有油温时以较慢一方为准，油温高优先报警 */
    sdata_telemetry_set_num(&tel, SDATA_CH_OIL, 45, SDATA_SRC_MOIP, 130u);
    assert(sdata_thermal_state(&tel) == SDATA_THERM_COLD);
    sdata_telemetry_set_num(&tel, SDATA_CH_OIL, 68, SDATA_SRC_MOIP, 140u);
    assert(sdata_thermal_state(&tel) == SDATA_THERM_WARM);
    sdata_telemetry_set_num(&tel, SDATA_CH_OIL, 96, SDATA_SRC_MOIP, 150u);
    assert(sdata_thermal_state(&tel) == SDATA_THERM_READY);
    sdata_format_split_title_lang(&tel, SDATA_LANG_EN, title, sizeof(title));
    assert(sdata_str_eq(title, "Sport Data \xc2\xb7 Ready"));
    sdata_format_split_title_lang(&tel, SDATA_LANG_ZH_TW, title, sizeof(title));
    assert(sdata_str_eq(title, "運動數據 \xc2\xb7 就緒"));
    sdata_telemetry_set_num(&tel, SDATA_CH_OIL, 128, SDATA_SRC_MOIP, 160u);
    assert(sdata_thermal_state(&tel) == SDATA_THERM_HOT);
    sdata_format_split_title_lang(&tel, SDATA_LANG_ZH_TW, title, sizeof(title));
    assert(sdata_str_eq(title, "運動數據 \xc2\xb7 高溫!"));
    sdata_telemetry_set_num(&tel, SDATA_CH_OIL, 92, SDATA_SRC_MOIP, 170u);
    sdata_telemetry_set_num(&tel, SDATA_CH_WT, 114, SDATA_SRC_MOIP, 170u);
    assert(sdata_thermal_state(&tel) == SDATA_THERM_HOT);

    /* 2. 读数回落时仅保留实时数值和水温状态，检查简中、英文、繁中。 */
    sdata_telemetry_init(&tel, 1000u);
    sdata_telemetry_set_num(&tel, SDATA_CH_WT, 90, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_OIL, 105, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_RPM, 4800, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_VOLT, 141, SDATA_SRC_MOIP, 100u);
    sdata_telemetry_set_num(&tel, SDATA_CH_SPD, 118, SDATA_SRC_MOIP, 100u);

    sdata_format_main_lines_lang(&tel, SDATA_BAR_WT, 1, SDATA_LANG_ZH, SDATA_NATIVE_ACTIVE, lines);
    assert(sdata_str_eq(lines[1], "机油温度      105 \xc2\xb0" "C"));
    assert(sdata_str_eq(lines[2], "引擎转速      4800 rpm"));
    assert(sdata_str_eq(lines[3], "电瓶电压      14.1 V  |  118 km/h"));

    sdata_telemetry_set_num(&tel, SDATA_CH_WT, 88, SDATA_SRC_MOIP, 200u);
    sdata_telemetry_set_num(&tel, SDATA_CH_OIL, 95, SDATA_SRC_MOIP, 200u);
    sdata_telemetry_set_num(&tel, SDATA_CH_RPM, 750, SDATA_SRC_MOIP, 200u);
    sdata_telemetry_set_num(&tel, SDATA_CH_SPD, 42, SDATA_SRC_MOIP, 200u);
    sdata_format_main_lines_lang(&tel, SDATA_BAR_WT, 1, SDATA_LANG_ZH, SDATA_NATIVE_ACTIVE, lines);
    assert(sdata_str_eq(lines[0], "冷却水温      88 °C  [就绪]"));
    assert(sdata_str_eq(lines[1], "机油温度      95 \xc2\xb0" "C"));
    assert(sdata_str_eq(lines[2], "引擎转速      750 rpm"));
    assert(sdata_str_eq(lines[3], "电瓶电压      14.1 V  |  42 km/h"));

    sdata_format_main_lines_lang(&tel, SDATA_BAR_WT, 1, SDATA_LANG_EN, SDATA_NATIVE_ACTIVE, lines);
    assert(sdata_str_eq(lines[0], "Coolant Temp  88 °C  [Ready]"));
    assert(sdata_str_eq(lines[1], "Oil Temp      95 \xc2\xb0" "C"));
    assert(sdata_str_eq(lines[2], "Engine RPM    750 rpm"));
    assert(sdata_str_eq(lines[3], "Battery Volt  14.1 V  |  42 km/h"));

    sdata_format_main_lines_lang(&tel, SDATA_BAR_WT, 1, SDATA_LANG_ZH_TW, SDATA_NATIVE_ACTIVE, lines);
    assert(sdata_str_eq(lines[0], "冷卻水溫      88 °C  [就緒]"));
    assert(sdata_str_eq(lines[1], "機油溫度      95 \xc2\xb0" "C"));
    assert(sdata_str_eq(lines[2], "引擎轉速      750 rpm"));
    assert(sdata_str_eq(lines[3], "電瓶電壓      14.1 V  |  42 km/h"));

    {
        char snap[2048];
        assert(sdata_telemetry_format_snapshot(&tel, NULL, 1, 200u, snap, sizeof(snap)) > 0u);
        assert(strstr(snap, "thermal=") != NULL);
        assert(strstr(snap, "peak") == NULL);
    }

    /* 超时后撤回当前值和就绪标记，恢复后只显示新样本。 */
    sdata_telemetry_expire(&tel, 2000u);
    assert(!tel.ch[SDATA_CH_RPM].valid && !tel.ch[SDATA_CH_SPD].valid);
    assert(!tel.ch[SDATA_CH_OIL].valid && !tel.ch[SDATA_CH_WT].valid);
    sdata_format_main_lines_lang(&tel, SDATA_BAR_WT, 1, SDATA_LANG_EN, SDATA_NATIVE_ACTIVE, lines);
    assert(sdata_str_eq(lines[0], "Coolant Temp  --"));
    assert(sdata_str_eq(lines[2], "Engine RPM    --"));
    sdata_telemetry_set_num(&tel, SDATA_CH_RPM, 680, SDATA_SRC_MOIP, 2010u);
    sdata_format_main_lines_lang(&tel, SDATA_BAR_WT, 1, SDATA_LANG_EN, SDATA_NATIVE_ACTIVE, lines);
    assert(sdata_str_eq(lines[2], "Engine RPM    680 rpm"));

    /* 3. 标准只读 0x12 22 F4 0D 规则与 B1203 CCarSpeed2 解码 */
    sdata_pid_map_load_universal_autoprobe(&umap);
    assert(umap.rules[0].channel == SDATA_CH_WT && umap.rules[0].req[1] == 0xf4u && umap.rules[0].req[2] == 0x05u);
    for (i = 0u; i < umap.count; ++i) {
        const sdata_pid_rule_t *r = &umap.rules[i];
        if (r->channel == SDATA_CH_SPD && r->ecu == SDATA_ECU_DME &&
            r->req_len == 3u && r->req[0] == 0x22u && r->req[1] == 0xf4u && r->req[2] == 0x0du) {
            static const uint8_t ok_rsp[4]  = { 0x62u, 0xf4u, 0x0du, 0x5au }; /* 90 km/h */
            static const uint8_t bad_rsp[5] = { 0x62u, 0xf4u, 0x0du, 0x5au, 0x00u };
            sdata_telemetry_init(&tel, 1000u);
            assert(sdata_pid_decode_and_apply(r, ok_rsp, sizeof(ok_rsp), &tel, 500u) == 1);
            assert(tel.ch[SDATA_CH_SPD].valid && tel.ch[SDATA_CH_SPD].value == 90);
            assert(sdata_pid_decode_and_apply(r, bad_rsp, sizeof(bad_rsp), &tel, 500u) == 0);
            found_spd_rule = 1;
        }
    }
    assert(found_spd_rule == 1);

    assert(sdata_native_decode_cds_speed(1, (uint16_t)(80u << 6), &spd_kmh) == 1 && spd_kmh == 80);
    assert(sdata_native_decode_cds_speed(1, 0xffffu, &spd_kmh) == 0);
    assert(sdata_native_decode_cds_speed(0, (uint16_t)(80u << 6), &spd_kmh) == 0);

    printf("[PASS] test_thermal_live_values_and_split_title\n");
}

static void test_b1003_main_only(void)
{
    uint32_t syms[SDATA_HMI_SYM_COUNT] = {
        0x08d02178u, 0x08d0e1b4u, 0x08d0e3acu, 0x08dc72f4u, 0x08d19278u,
        0x08ce069cu, 0x08cbbf44u, 0x08d01bdcu, 0x08d3fdd0u, 0x08d47f3cu, 0x08d3e900u
    };
    unsigned i;
    assert(sdata_native_b1003_main_only(syms, 0x08d3ff20u));
    assert(!sdata_native_b1003_main_only(syms, 0x08d3ff24u));
    for (i = 0u; i < SDATA_HMI_SYM_COUNT; ++i) {
        syms[i] ^= 4u;
        assert(!sdata_native_b1003_main_only(syms, 0x08d3ff20u));
        syms[i] ^= 4u;
    }
    puts("[PASS] test_b1003_main_only");
}

static void test_f_series_uds_and_f303(void)
{
    uint32_t idx = 0u;
    uint8_t prof = 0u;
    int wt_ok = 0, rpm_ok = 0;
    int32_t wt_c = 0, rpm_v = 0, oil_c = 0;

    /* 1. 22 F1 50 24-bit 诊断索引精确识别 */
    static const uint8_t r_msv90[]    = { 0x62u, 0xf1u, 0x50u, 0x0fu, 0x13u, 0xe0u };
    static const uint8_t r_msd87[]    = { 0x62u, 0xf1u, 0x50u, 0x0fu, 0x13u, 0x70u };
    static const uint8_t r_msd87_r0[] = { 0x62u, 0xf1u, 0x50u, 0x0fu, 0x13u, 0x80u };
    static const uint8_t r_mevd172[]  = { 0x62u, 0xf1u, 0x50u, 0x0fu, 0x13u, 0xf0u };
    static const uint8_t r_mevd1724[] = { 0x62u, 0xf1u, 0x50u, 0x0fu, 0x18u, 0x10u };
    static const uint8_t r_dde7[]     = { 0x62u, 0xf1u, 0x50u, 0x0fu, 0x10u, 0xa0u };
    static const uint8_t r_unk[]      = { 0x62u, 0xf1u, 0x50u, 0x12u, 0x34u, 0x56u };
    static const uint8_t r_short[]    = { 0x62u, 0xf1u, 0x50u, 0x0fu, 0x13u };
    static const uint8_t r_baddid[]   = { 0x62u, 0xf1u, 0x90u, 0x0fu, 0x13u, 0xe0u };

    assert(sdata_extract_f150_dme_info(r_msv90, sizeof(r_msv90), &idx, &prof) == SDATA_DME_VENDOR_SIEMENS);
    assert(idx == 0x0f13e0u && prof == SDATA_F150_PROF_SIEMENS_GAS);

    assert(sdata_extract_f150_dme_info(r_msd87, sizeof(r_msd87), &idx, &prof) == SDATA_DME_VENDOR_SIEMENS);
    assert(idx == 0x0f1370u && prof == SDATA_F150_PROF_SIEMENS_GAS);

    assert(sdata_extract_f150_dme_info(r_msd87_r0, sizeof(r_msd87_r0), &idx, &prof) == SDATA_DME_VENDOR_SIEMENS);
    assert(idx == 0x0f1380u && prof == SDATA_F150_PROF_SIEMENS_GAS);

    assert(sdata_extract_f150_dme_info(r_mevd172, sizeof(r_mevd172), &idx, &prof) == SDATA_DME_VENDOR_BOSCH);
    assert(idx == 0x0f13f0u && prof == SDATA_F150_PROF_BOSCH_GAS);

    assert(sdata_extract_f150_dme_info(r_mevd1724, sizeof(r_mevd1724), &idx, &prof) == SDATA_DME_VENDOR_BOSCH);
    assert(idx == 0x0f1810u && prof == SDATA_F150_PROF_BOSCH_GAS);

    assert(sdata_extract_f150_dme_info(r_dde7, sizeof(r_dde7), &idx, &prof) == SDATA_DME_VENDOR_BOSCH);
    assert(idx == 0x0f10a0u && prof == SDATA_F150_PROF_BOSCH_DIESEL);
    {
        static const uint32_t diesel[] = {0x0f10a0u, 0x0f17b0u, 0x0f17b4u, 0x0f17b8u,
            0x0f17bcu, 0x0f1ef0u, 0x0f1740u, 0x0f18a0u, 0x0f1920u, 0x0f1f70u,
            0x0f1f80u, 0x0f1f90u, 0x0f1fa0u};
        uint8_t id[6] = {0x62, 0xf1, 0x50, 0x0f};
        sdata_pid_map_t map;
        unsigned i;
        for (i = 0; i < sizeof(diesel) / sizeof(diesel[0]); ++i) {
            id[4] = (uint8_t)(diesel[i] >> 8);
            id[5] = (uint8_t)diesel[i];
            assert(sdata_extract_f150_dme_info(id, 6u, &idx, &prof) == SDATA_DME_VENDOR_BOSCH);
            assert(idx == diesel[i] && prof == SDATA_F150_PROF_BOSCH_DIESEL);
            id[5] ^= 1u;
            assert(sdata_extract_f150_dme_info(id, 6u, &idx, &prof) == SDATA_DME_VENDOR_ANY);
        }
        sdata_pid_map_load_dde7_uds(&map);
        assert(!map.loaded_from_file && map.count == 10u);
        for (i = 0; i < map.count; ++i) {
            const sdata_pid_rule_t *r = &map.rules[i];
            assert(sdata_diag_allowed(r->req, r->req_len));
            if (r->ecu == SDATA_ECU_DME)
                assert(r->req_len == 3u && r->req[0] == 0x22u && r->req[1] == 0xf4u);
        }
    }

    assert(sdata_extract_f150_dme_info(r_unk, sizeof(r_unk), &idx, &prof) == SDATA_DME_VENDOR_ANY);
    assert(idx == 0x123456u && prof == SDATA_F150_PROF_NONE);

    assert(sdata_extract_f150_dme_info(r_short, sizeof(r_short), &idx, &prof) == SDATA_DME_VENDOR_ANY);
    assert(idx == 0u && prof == SDATA_F150_PROF_NONE);

    assert(sdata_extract_f150_dme_info(r_baddid, sizeof(r_baddid), &idx, &prof) == SDATA_DME_VENDOR_ANY);
    assert(idx == 0u && prof == SDATA_F150_PROF_NONE);

    /* 2. F 系 22 40 00 通用帧长解码（MSV90 35B / MEVD1724 49B / 短帧拒收） */
    {
        uint8_t msv90_35[35];
        uint8_t mevd_49[49];
        uint8_t short_26[26];
        uint8_t short_30[30];

        memset(msv90_35, 0, sizeof(msv90_35));
        msv90_35[0] = 0x62u; msv90_35[1] = 0x40u; msv90_35[2] = 0x00u;
        msv90_35[10] = 0x03u; msv90_35[11] = 0xc1u; /* 961 rpm */
        msv90_35[19] = 187u;                        /* 187*3/4 - 48 = 92C */
        assert(sdata_decode_f_series_4000(msv90_35, sizeof(msv90_35), SDATA_F150_PROF_SIEMENS_GAS,
                                          &wt_ok, &wt_c, &rpm_ok, &rpm_v) == 1);
        assert(wt_ok && wt_c == 92 && rpm_ok && rpm_v == 961);

        memset(mevd_49, 0, sizeof(mevd_49));
        mevd_49[0] = 0x62u; mevd_49[1] = 0x40u; mevd_49[2] = 0x00u;
        mevd_49[13] = 0x0fu; mevd_49[14] = 0x04u; /* 3844 / 4 = 961 rpm */
        mevd_49[22] = 187u;                       /* 92C */
        assert(sdata_decode_f_series_4000(mevd_49, sizeof(mevd_49), SDATA_F150_PROF_BOSCH_GAS,
                                          &wt_ok, &wt_c, &rpm_ok, &rpm_v) == 1);
        assert(wt_ok && wt_c == 92 && rpm_ok && rpm_v == 961);

        msv90_35[19] = mevd_49[22] = 0xffu;
        assert(sdata_decode_f_series_4000(msv90_35, sizeof(msv90_35), SDATA_F150_PROF_SIEMENS_GAS,
                                          &wt_ok, &wt_c, &rpm_ok, &rpm_v) == 1);
        assert(!wt_ok && rpm_ok && rpm_v == 961);
        assert(sdata_decode_f_series_4000(mevd_49, sizeof(mevd_49), SDATA_F150_PROF_BOSCH_GAS,
                                          &wt_ok, &wt_c, &rpm_ok, &rpm_v) == 1);
        assert(!wt_ok && rpm_ok && rpm_v == 961);

        memset(short_26, 0, sizeof(short_26));
        short_26[0] = 0x62u; short_26[1] = 0x40u; short_26[2] = 0x00u;
        assert(sdata_decode_f_series_4000(short_26, sizeof(short_26), SDATA_F150_PROF_SIEMENS_GAS,
                                          &wt_ok, &wt_c, &rpm_ok, &rpm_v) == 0);

        memset(short_30, 0, sizeof(short_30));
        short_30[0] = 0x62u; short_30[1] = 0x40u; short_30[2] = 0x00u;
        assert(sdata_decode_f_series_4000(short_30, sizeof(short_30), SDATA_F150_PROF_BOSCH_GAS,
                                          &wt_ok, &wt_c, &rpm_ok, &rpm_v) == 0);
    }

    /* 3. F 系 22 F3 03 动态块机油温度双编码解码 */
    {
        static const uint8_t sie_pos[5] = { 0x62u, 0xf3u, 0x03u, 0x03u, 0x70u }; /* 880 / 10 = 88C */
        static const uint8_t sie_neg[5] = { 0x62u, 0xf3u, 0x03u, 0xffu, 0x9cu }; /* -100 / 10 = -10C */
        static const uint8_t sie_oor[5] = { 0x62u, 0xf3u, 0x03u, 0xf8u, 0x30u }; /* -2000 / 10 = -200C */
        static const uint8_t bos_pos[5] = { 0x62u, 0xf3u, 0x03u, 0x00u, 0xb6u }; /* 182*3/4 - 48 = 88C */
        static const uint8_t bad_len[4] = { 0x62u, 0xf3u, 0x03u, 0xb6u };

        assert(sdata_decode_f303_oil_temp(sie_pos, sizeof(sie_pos), SDATA_F150_PROF_SIEMENS_GAS, &oil_c) == 1 && oil_c == 88);
        assert(sdata_decode_f303_oil_temp(sie_neg, sizeof(sie_neg), SDATA_F150_PROF_SIEMENS_GAS, &oil_c) == 1 && oil_c == -10);
        assert(sdata_decode_f303_oil_temp(sie_oor, sizeof(sie_oor), SDATA_F150_PROF_SIEMENS_GAS, &oil_c) == 0);
        assert(sdata_decode_f303_oil_temp(bos_pos, sizeof(bos_pos), SDATA_F150_PROF_BOSCH_GAS, &oil_c) == 1 && oil_c == 88);
        assert(sdata_decode_f303_oil_temp(bad_len, sizeof(bad_len), SDATA_F150_PROF_BOSCH_GAS, &oil_c) == 0);
        assert(sdata_decode_f303_oil_temp(bos_pos, sizeof(bos_pos), SDATA_F150_PROF_BOSCH_DIESEL, &oil_c) == 0);
    }

    printf("[PASS] test_f_series_uds_and_f303\n");
}

static int mock_read_exact(int fd, uint8_t *buf, size_t n)
{
    size_t got = 0u;
    while (got < n) {
        ssize_t r = recv(fd, buf + got, n - got, 0);
        if (r <= 0) return -1;
        got += (size_t)r;
    }
    return 0;
}

static int mock_read_frame(int fd, uint8_t *buf, size_t cap, size_t *out_len)
{
    uint16_t flen;
    if (mock_read_exact(fd, buf, 2u) != 0) return -1;
    flen = (uint16_t)(((uint16_t)buf[0] << 8) | (uint16_t)buf[1]);
    if (flen < 4u || flen > cap) return -1;
    if (mock_read_exact(fd, buf + 2u, (size_t)(flen - 2u)) != 0) return -1;
    *out_len = flen;
    return 0;
}

typedef struct mock_fseries_ctx {
    int      listen_fd;
    int      is_gmtp;
    int      seen_reg_model;
    uint8_t  reg_tester;
    uint16_t seen_dev_ids[4];
    int      seen_dev_count;
} mock_fseries_ctx_t;

static void *mock_fseries_srv(void *arg)
{
    mock_fseries_ctx_t *ctx = (mock_fseries_ctx_t *)arg;
    int cfd = accept(ctx->listen_fd, NULL, NULL);
    uint8_t buf[256];
    size_t flen = 0u;
    if (cfd < 0) return NULL;
    while (mock_read_frame(cfd, buf, sizeof(buf), &flen) == 0) {
        if (buf[2] == 0x06u) {
            if (!ctx->is_gmtp) {
                static const uint8_t ver_ok[] = { 0x00, 0x08, 0x06, 0xdb, 0x00, 0x01, 0x00, 0x02 };
                (void)send(cfd, ver_ok, sizeof(ver_ok), 0);
            }
        } else if (buf[2] == 0x01u && buf[3] == 0x09u) {
            if (ctx->is_gmtp) {
                static const uint8_t g_dev[]  = { 0x00, 0x06, 0x04, 0xdb, 0x00, 0x00 };
                static const uint8_t g_real[] = { 0x00, 0x06, 0x0b, 0xdb, 0x01, 0x00 };
                static const uint8_t g_reg[]  = {
                    0x00, 0x14, 0x07, 0x01, 0x00, 0x03, 0x00, 0x00,
                    0x01, 0x10, 0x06, 0xf0,
                    0x01, 0x10, 0x06, 0xf2,
                    0x01, 0x10, 0x06, 0xfa
                };
                static const uint8_t g_on[]   = { 0x00, 0x04, 0x0a, 0x01 };
                (void)send(cfd, g_dev, sizeof(g_dev), 0);
                (void)send(cfd, g_real, sizeof(g_real), 0);
                (void)send(cfd, g_reg, sizeof(g_reg), 0);
                (void)send(cfd, g_on, sizeof(g_on), 0);
            } else {
                static const uint8_t m_on[]  = { 0x00, 0x04, 0x03, 0x04 };
                static const uint8_t m_reg[] = {
                    0x00, 0x18, 0x02, 0xdb, 0x00, 0x00, 0x02, 0x00, 0x0a, 0x01, 0x0c, 0x00,
                    0x01, 0x10, 0x06, 0xf0,
                    0x01, 0x10, 0x06, 0xf2,
                    0x01, 0x10, 0x06, 0xfa
                };
                (void)send(cfd, m_on, sizeof(m_on), 0);
                (void)send(cfd, m_reg, sizeof(m_reg), 0);
            }
        } else if (buf[2] == 0x01u && buf[3] == 0x00u && flen == 8u) {
            ctx->seen_reg_model = 1;
            ctx->reg_tester = buf[6];
            /* 在 settle 窗口故意发送一条本 tester 的延迟注销通知，验证会话不被误杀 */
            if (ctx->is_gmtp) {
                static const uint8_t g_del[] = {
                    0x00, 0x0c, 0x07, 0x01, 0x00, 0x00, 0x00, 0x01,
                    0x01, 0x10, 0x06, 0xfa
                };
                (void)send(cfd, g_del, sizeof(g_del), 0);
            } else {
                static const uint8_t m_del[] = {
                    0x00, 0x11, 0x02, 0xdb, 0x00, 0x00, 0x02, 0x00, 0x0a, 0x00, 0x0c, 0x00,
                    0x02, 0x01, 0x10, 0x06, 0xfa
                };
                (void)send(cfd, m_del, sizeof(m_del), 0);
            }
        } else if (buf[2] == 0x02u && buf[3] == 0xdbu && flen >= 15u) {
            uint16_t did = (uint16_t)(((uint16_t)buf[4] << 8) | (uint16_t)buf[5]);
            if (ctx->seen_dev_count < 4) {
                ctx->seen_dev_ids[ctx->seen_dev_count++] = did;
            }
            /* 在 recv 期间再发一条延迟注销通知，紧接着发送合法诊断回包 */
            if (ctx->is_gmtp) {
                static const uint8_t g_del[] = {
                    0x00, 0x0c, 0x07, 0x01, 0x00, 0x00, 0x00, 0x01,
                    0x01, 0x10, 0x06, 0xfa
                };
                static const uint8_t g_rsp[] = {
                    0x00, 0x14, 0x02, 0x00, 0x01, 0x10, 0x06, 0xfa, 0x00, 0x50, 0x0c, 0x01,
                    0x12, 0xfa, 0x62, 0xf1, 0x50, 0x0f, 0x13, 0xe0
                };
                (void)send(cfd, g_del, sizeof(g_del), 0);
                (void)send(cfd, g_rsp, sizeof(g_rsp), 0);
            } else {
                static const uint8_t m_del[] = {
                    0x00, 0x11, 0x02, 0xdb, 0x00, 0x00, 0x02, 0x00, 0x0a, 0x00, 0x0c, 0x00,
                    0x02, 0x01, 0x10, 0x06, 0xfa
                };
                static const uint8_t m_rsp[] = {
                    0x00, 0x14, 0x02, 0xdb, 0x00, 0x00, 0x06, 0xfa, 0x00, 0x50, 0x0c, 0x00,
                    0x12, 0xfa, 0x62, 0xf1, 0x50, 0x0f, 0x18, 0x10
                };
                (void)send(cfd, m_del, sizeof(m_del), 0);
                (void)send(cfd, m_rsp, sizeof(m_rsp), 0);
            }
        }
    }
    close(cfd);
    return NULL;
}

static void test_moip_fseries_enhancements(void)
{
    int mode;
    for (mode = 0; mode < 2; ++mode) {
        struct sockaddr_in addr;
        socklen_t alen = sizeof(addr);
        mock_fseries_ctx_t ctx;
        pthread_t th;
        sdata_moip_t m;
        sdata_moip_cfg_t cfg;
        sdata_diag_frame_t rsp;
        uint8_t nrc = 0u;
        static const uint8_t req_f150[3] = { 0x22u, 0xf1u, 0x50u };

        memset(&ctx, 0, sizeof(ctx));
        ctx.is_gmtp = (mode == 0) ? 1 : 0;
        ctx.listen_fd = socket(AF_INET, SOCK_STREAM, 0);
        assert(ctx.listen_fd >= 0);
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        assert(bind(ctx.listen_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
        assert(listen(ctx.listen_fd, 1) == 0);
        assert(getsockname(ctx.listen_fd, (struct sockaddr *)&addr, &alen) == 0);
        assert(pthread_create(&th, NULL, mock_fseries_srv, &ctx) == 0);

        sdata_moip_init(&m);
        memset(&cfg, 0, sizeof(cfg));
        cfg.port = ntohs(addr.sin_port);
        cfg.tester = 0xf7u;
        cfg.settle_ms = 120u;
        cfg.auto_pick_preferred = 1;

        /* 1. 快照无 0xF7 但含 F0/F2/FA，auto_pick_preferred 应在单次连接内选中 0xFA 且不因 settle 注销断链 */
        assert(sdata_moip_open(&m, &cfg, sdata_clock_ms() + 3000u) == 0);
        assert(m.tester == 0xfau);
        assert(m.listed == 0);
        assert(sdata_moip_find_tester_dev_id(&m, 0xfau) == 0x0110u);

        /* 2. 默认 tx_dev_id == 0 时帧头 b[4..5] 必须为 00 00；recv 延迟注销不踢断会话 */
        assert(sdata_diag_query(&m, NULL, 0x12u, req_f150, sizeof(req_f150), &rsp, &nrc, 1000u, 2000u) == 0);
        assert(rsp.size == 6u && rsp.bytes[0] == 0x62u);

        /* 3. 设置 tx_dev_id = 0x0110 后帧头 b[4..5] 必须覆写为 01 10 */
        m.tx_dev_id = 0x0110u;
        assert(sdata_diag_query(&m, NULL, 0x12u, req_f150, sizeof(req_f150), &rsp, &nrc, 1000u, 2000u) == 0);
        assert(rsp.size == 6u && rsp.bytes[0] == 0x62u);

        sdata_moip_close(&m);
        pthread_join(th, NULL);
        close(ctx.listen_fd);

        assert(ctx.seen_reg_model == 1 && ctx.reg_tester == 0xfau);
        assert(ctx.seen_dev_count == 2);
        assert(ctx.seen_dev_ids[0] == 0x0000u);
        assert(ctx.seen_dev_ids[1] == 0x0110u);
    }
    printf("[PASS] test_moip_fseries_enhancements\n");
}

static void test_mss60_s65(void)
{
    static const uint8_t id[31] = {0x5a,0x80,0,0,7,0x85,0x43,0x17,0,2,0,0,0x4a,0x5a,0x20,0x10,3,9,0x56};
    static const uint8_t clear[] = {0x2c,0xf0,4};
    static const uint8_t def[] = {0x2c,0xf0,2,1,2,0x58,0x02,1};
    static const char custom[] = "WT=12,2CF004,2,u8,1,1,0,0,100\nOIL=12,2CF0020102581C01,2,u16be,1,1,0,0,100\n";
    static const struct { uint8_t idx; int raw, ok, val; } cases[] = {
        {0,0,1,0}, {0,802,1,802}, {0,9000,1,9000}, {0,9001,0,0}, {0,65535,0,0},
        {1,2331,0,0}, {1,2332,1,-40}, {1,2727,1,-1}, {1,2732,1,0}, {1,2737,1,1},
        {1,3632,1,90}, {1,4232,1,150}, {1,4233,0,0}, {1,65535,0,0},
        {2,0,0,0}, {2,2331,0,0}, {2,3732,1,100}, {2,4532,1,180}, {2,4533,0,0}, {2,32768,0,0}
    };
    sdata_moip_t m;
    sdata_pid_map_t map;
    sdata_telemetry_t t;
    unsigned i;
    uint8_t buf[40], invalid[sizeof(def)];
    int fd[2];
    assert(sdata_is_mss60_s65(id,31) && !sdata_is_mss60_s65(NULL,31));
    assert(!sdata_is_mss60_s65(id,30) && !sdata_is_n62_tue2(id,31));
    assert(!sdata_diag_allowed(clear,sizeof(clear)) && !sdata_diag_allowed(def,sizeof(def)));
    assert(sdata_pid_map_parse_text(&map,custom,sizeof(custom)-1u)!=0);
    assert(sdata_moip_build_request(buf,sizeof(buf),0xf7,0x12,def,sizeof(def))<0);
    sdata_moip_init(&m);
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,fd)==0);
    m.sock=fd[0]; m.registered=1;
    assert(sdata_moip_send(&m,0x12,def,sizeof(def),sdata_clock_ms()+500u)<0);
    m.mss60_confirmed=1;
    assert(sdata_moip_send(&m,0x60,def,sizeof(def),sdata_clock_ms()+500u)<0);
    assert(sdata_moip_send(&m,0x18,clear,sizeof(clear),sdata_clock_ms()+500u)<0);
    assert(sdata_moip_send(&m,0x12,def,sizeof(def)-1u,sdata_clock_ms()+500u)<0);
    for (i=2u;i<sizeof(def);++i) {
        memcpy(invalid,def,sizeof(def)); invalid[i]=0x7fu;
        assert(sdata_moip_send(&m,0x12,invalid,sizeof(def),sdata_clock_ms()+500u)<0);
    }
    assert(sdata_moip_send(&m,0x12,def,sizeof(def),sdata_clock_ms()+500u)==0);
    assert(read(fd[1],buf,sizeof(buf))==22 && memcmp(buf+14,def,sizeof(def))==0);
    sdata_moip_close(&m); close(fd[1]);
    assert(!m.mss60_confirmed);
    sdata_pid_map_load_mss60_s65(&map);
    assert(!map.loaded_from_file && map.count==8u && map.rules[0].max_valid==9000);
    for (i=0u;i<sizeof(cases)/sizeof(cases[0]);++i) {
        const sdata_pid_rule_t *r=&map.rules[cases[i].idx];
        uint8_t rsp[5]={0x61,0xf0,(uint8_t)(cases[i].raw>>8),(uint8_t)cases[i].raw,0};
        sdata_telemetry_init(&t,5000u);
        assert(r->unverified_candidate && !sdata_pid_decode_and_apply(r,rsp,3,&t,10));
        assert(!sdata_pid_decode_and_apply(r,rsp,5,&t,10));
        rsp[1]=0xf1;
        assert(!sdata_pid_decode_and_apply(r,rsp,4,&t,10));
        rsp[1]=0xf0;
        assert(sdata_pid_decode_and_apply(r,rsp,4,&t,10)==cases[i].ok);
        assert(t.ch[r->channel].valid==cases[i].ok);
        if (cases[i].ok) assert(t.ch[r->channel].value==cases[i].val);
    }
    printf("[PASS] test_mss60_s65\n");
}

int main(void)
{
    test_math();
    test_allowlist();
    test_mss60_s65();
    test_moip_parse();
    test_telemetry_ui_and_bar();
    test_autoprobe_and_utf16();
    test_v7_topbar_menu_and_split();
    test_split_handoff();
    test_split_trip_writes();
    test_split_focus_transitions();
    test_split_off_on_visible_trip();
    test_split_hidden_chooser();
    test_hmi_profile_i18n_and_pid_templates();
    test_ru_ui();
    test_bosch_mevd17_and_vendor_isolation();
    test_retry_interrupted_readings();
    test_n62_tue2();
    test_dde7_kwp();
    test_dde606_measurements();
    test_b1203_b105_and_cds_decode();
    test_thermal_live_values_and_split_title();
    test_b1003_main_only();
    test_f_series_uds_and_f303();
    test_moip_fseries_enhancements();
    printf("ALL CORE UNIT TESTS PASSED.\n");
    return 0;
}
