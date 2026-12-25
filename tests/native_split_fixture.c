/* Host fixture for test_native_split.py. Only two lists can receive text:
 * the open picker and the passive trip list. No heading API is provided. */
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "hmi_split.h"
#include "sdata/hmi_profile.h"
#include "sdata/statusbar_b0909.h"

static struct {
    uintptr_t ztv_bc2_ctrl, ztv_splitscreen_ctrl, ztv_split_model, ztv_chmilist;
    void *fn_list_set_text, *fn_list_isvis1, *fn_list_isvis2, *fn_list_find_cmd, *fn_bc2_units;
    int native_op_done, fp_ok, armed, shutting_down, in_cb, in_hook, guard_tripped;
    int lang;
    sdata_hmi_profile_t prof;
#include "split_state.inc"
} g_nat;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER, *g_nat_mtx = &mu;
static int g_nat_mtx_ready = 1;
typedef void (*list_set_text_fn)(void *, const void *, int, int);
typedef int (*obj_is_vis_fn)(void *);
typedef int (*list_find_cmd_fn)(void *, int);
static unsigned char sc[128], ctrl[128], model[280];
static void *factory[129], **methods = factory + 2, **trip, **opt;
static uint32_t *focus;
static int enabled, slot, menu, menu_parent, menu_locked, position, locked, shown;
static int writes, captions, lookups, incoming, restores, row[] = {0, 1, 2, 3, 4};
static char cells[5][2][48], caption[48];
static char value[5][32] = {"66", "58", "1337", "14.3", "14.0"};
static char unit[5][16] = {"C", "C", "rpm", "V", "L"};
static int lang;

static int is_valid_hmi_ptr(void *p) { return p != NULL; }
static void nat_log(const char *s) { assert(s); }
static void *find_controller_ro(const char *name)
{
    if (!strcmp(name, "CSplitscreenController")) return sc;
    assert(!strcmp(name, "CVehBoardComputer2Controller"));
    ++lookups;
    return ctrl;
}
static int visible(void *obj) { return obj == &opt ? menu : shown; }
static int tree(void *obj) { return obj == &opt ? menu && menu_parent : shown; }
static int lock_state(void *obj) { return obj == &opt ? menu_locked : locked; }
static int find(void *obj, int id)
{
    if (obj == &opt) {
        assert(!menu_locked && tree(obj) && id == 12 && !focus[0] && !g_nat.in_hook);
        return position;
    }
    assert(obj == &trip && id > 0 && id <= 5);
    return row[id - 1];
}
static void stock(void *obj, const void *s, int r, int c)
{
    ++incoming;
    if (obj == &trip && r >= 0 && r < 5 && (c == 1 || c == 2))
        strcpy(cells[r][c - 1], s);
}
static void list_set_cell_utf8(void *obj, const char *s, int r, int c)
{
    assert(!g_nat.in_hook && !focus[0] && tree(obj) && !lock_state(obj));
    if (obj == &opt) {
        assert(focus[1] <= 1 && r == position && r >= 0 && c == 1);
        assert(strlen(s) < sizeof caption);
        strcpy(caption, s);
        ++captions;
        return;
    }
    assert(enabled && !focus[1] && !tree(&opt) && obj == &trip);
    assert(r >= 0 && r < 5 && (c == 1 || c == 2));
    strcpy(cells[r][c - 1], s);
    ++writes;
}
static void refresh(void *obj, void *arg)
{
    assert(!enabled && !locked && !focus[0] && !focus[1] && !tree(&opt) && shown);
    assert(obj == ctrl && !arg && trip == methods);
    ++restores;
}
#include "split_bridge.inc"

static void put(unsigned char *addr, void *obj) { memcpy(addr, &obj, sizeof obj); }
static void setup(const split_layout_t *l)
{
    memset(&g_nat, 0, sizeof g_nat);
    memset(&g_trip_text, 0, sizeof g_trip_text);
    memset(factory, 0, sizeof factory);
    memset(model, 0, sizeof model);
    focus = (void *)(model + l->model_focus);
    writes = captions = restores = incoming = lookups = 0;
    menu = menu_parent = menu_locked = locked = 0;
    shown = 1;
    position = 3;
    lang = SDATA_LANG_ZH;
    g_nat.fp_ok = g_nat.armed = 1;
    g_nat.ztv_splitscreen_ctrl = l->sc;
    g_nat.ztv_bc2_ctrl = l->bc2;
    g_nat.ztv_split_model = l->model;
    g_nat.fn_bc2_units = (void *)l->units;
    g_nat.prof.off_bc2_list = l->sc_model + 28;
    g_nat.prof.off_sc_optlist = l->sc_model + 12;
    g_nat.prof.split_cmd_id = 12;
    g_nat.ztv_chmilist = (uintptr_t)factory;
    slot = g_nat.prof.vt_list_settext = l->text_slot;
    g_nat.prof.vt_list_findcmd = l->cmd_slot;
    g_nat.fn_list_set_text = methods[slot] = (void *)stock;
    g_nat.fn_list_find_cmd = methods[l->cmd_slot] = (void *)find;
    g_nat.fn_list_isvis1 = lock_state;
    g_nat.fn_list_isvis2 = visible;
    put(sc, (void *)(l->sc + 8));
    put(sc + l->sc_model, model);
    put(sc + g_nat.prof.off_sc_optlist, &opt);
    put(model, (void *)(l->model + 8));
    put(ctrl, (void *)(l->bc2 + 8));
    put(ctrl + g_nat.prof.off_bc2_list, &trip);
    trip = opt = methods;
    methods[l->tree_slot] = (void *)tree;
    assert(split_layout() == l);
}
static void tick(int on)
{
    uint32_t pane = focus[0], picker = focus[1];
    enabled = on;
    sdata_native_set_lang(lang);
    split_tick(on, g_nat.lang, value, unit);
    assert(pane == focus[0] && picker == focus[1] && opt == methods);
    split_flush_trace();
}
static void native_cell(int r, int c)
{
    locked = 1;
    ((list_set_text_fn)trip[slot])(&trip, "factory", r, c);
    locked = 0;
    assert(!g_nat.in_hook);
}
static void left(int on)
{
    focus[0] = focus[1] = menu = 0;
    tick(on);
    assert(sdata_native_split_busy()); /* wait a second clear sample */
    tick(on);
    assert(!sdata_native_split_busy());
}

static void check_picker(void)
{
    static const char *names[SDATA_LANG_COUNT] = {
        "旅程电脑", "Trip computer", "旅程電腦", "Компьютер поездки"
    };
    sdata_native_set_lang(-1);
    assert(g_nat.lang == SDATA_LANG_ZH);
    sdata_native_set_lang(SDATA_LANG_COUNT);
    assert(g_nat.lang == SDATA_LANG_ZH);
    for (lang = 0; lang < SDATA_LANG_COUNT; ++lang) {
        int start = captions, refreshes = restores;
        tick(1);
        int before = lookups, sent = incoming;
        /* Picker appears before either focus bit. Native callbacks may only
         * inspect it, and must pass through until the user returns left. */
        menu = menu_parent = 1;
        native_cell(2, 1);
        assert(incoming == sent + 1 && captions == start && lookups == before);
        tick(1);
        assert(captions == start + 1 && !strcmp(caption, "Sport Data"));
        focus[1] = 1;
        for (int i = 0; i < 40; ++i) tick(1);
        assert(captions == start + 1 && lookups == before && sdata_native_split_busy());
        left(1);
        assert(!strcmp(cells[2][0], value[2]));
        tick(0);
        assert(restores == refreshes + 1 && captions == start + 1);
        /* Restore only our own caption when the picker next opens. */
        menu = menu_locked = 1;
        focus[1] = lang != SDATA_LANG_ZH;
        tick(0);
        assert(captions == start + 1);
        menu_locked = 0;
        tick(0);
        tick(0);
        assert(captions == start + 2 && !strcmp(caption, names[lang]));
        if (lang == SDATA_LANG_RU) {
            uint16_t text[64]; /* native CHmiString staging buffer */
            assert(strlen(caption) == 33);
            assert(sdata_utf8_to_utf16(caption, text, 64) == 17);
            assert(text[0] == 0x041a && text[16] == 0x0438 && !text[17]);
        }
        menu = focus[1] = 0;
        tick(0);
        tick(0);
        assert(!sdata_native_split_busy() && restores == refreshes + 1);
    }
    /* A Sport Data language change must not relabel a previous picker. */
    lang = SDATA_LANG_EN;
    menu = focus[1] = 1;
    tick(1);
    left(1);
    lang = SDATA_LANG_RU;
    menu = focus[1] = 1;
    tick(1);
    tick(0);
    assert(!strcmp(caption, names[SDATA_LANG_EN]));
    left(0);
    lang = SDATA_LANG_ZH;
    int start = captions;
    menu = focus[1] = 1;
    menu_parent = 0;
    tick(1); /* focus already set, parent hidden */
    menu_parent = menu_locked = 1;
    tick(1);
    menu_locked = 0;
    position = -1;
    tick(1);
    position = 7;
    g_nat.prof.split_cmd_id = 11;
    tick(1);
    g_nat.prof.split_cmd_id = 12;
    focus[0] = 1;
    tick(1);
    assert(captions == start);
    focus[0] = 0;
    tick(1);
    assert(captions == start + 1 && !strcmp(caption, "Sport Data"));
    tick(0); /* OFF inside the picker */
    assert(captions == start + 2 && !strcmp(caption, names[lang]));
    left(0);

    /* If the chooser was recreated, OFF must not write an old caption to
     * an unrelated list, even with a valid vtable and the same command. */
    void **replacement = methods;
    menu = focus[1] = 1;
    tick(1);
    assert(captions == start + 3);
    left(1);
    tick(0);
    put(sc + g_nat.prof.off_sc_optlist, &replacement);
    menu = focus[1] = 1;
    tick(0);
    assert(captions == start + 3 && !g_nat.split_picker_named);
    put(sc + g_nat.prof.off_sc_optlist, &opt);
    left(0);
}

static void check_trip(void)
{
    static const char *ru[] = {"°C ОЖ", "°C масло", "об/мин", "В АКБ", "л топл."};
    lang = SDATA_LANG_RU;
    for (int k = 0; k < 5; ++k) {
        assert(strlen(ru[k]) < sizeof unit[k]);
        strcpy(unit[k], ru[k]);
    }
    tick(1);
    for (int k = 0; k < 5; ++k) {
        assert(!strcmp(cells[row[k]][1], ru[k]));
        assert(!strcmp(g_nat.split_rows.units[k], ru[k]));
    }
    assert(trip == g_trip_text.table + 2 && opt == methods && methods[slot] == (void *)stock);
    int sent = incoming;
    for (int i = 0; i < 25000; ++i) {
        int k = (i * 13 + 17) % 5;
        if (i % 37 == 0) {
            snprintf(value[2], sizeof value[2], "%d", i % 6000);
            tick(1);
        }
        if (i % 53 == 0) {
            strcpy(unit[3], (i % 106 == 0) ? "V" : "VOLTS");
            tick(1);
        }
        native_cell(row[k], i % 2 + 1);
        assert(incoming == sent && !strcmp(cells[row[k]][0], value[k]));
        assert(!strcmp(cells[row[k]][1], unit[k]));
    }
    native_cell(0, 0); /* icon */
    native_cell(6, 1); /* unrelated row */
    assert(incoming == sent + 2);
    int before = lookups, count = restores;
    focus[0] = 1;
    native_cell(0, 1); /* right push before the next GUI tick */
    assert(incoming == sent + 3 && lookups == before);
    tick(1);
    tick(0);
    assert(lookups == before && restores == count);
    shown = 0;
    left(0);
    shown = locked = 1;
    tick(0);
    assert(restores == count);
    locked = 0;
    tick(0);
    tick(0);
    assert(restores == count + 1 && trip == methods);
    native_cell(0, 1);
    assert(incoming == sent + 4 && !strcmp(cells[0][0], "factory"));
}

int main(void)
{
    static const char *names[] = {"B0909", "B1009", "B1203", "B1203_B105"};
    assert(sizeof layouts / sizeof layouts[0] == 4);
    for (int i = 0; i < 4; ++i) {
        setup(&layouts[i]);
        tick(0);
        focus[0] = 1;
        tick(0);
        left(0);
        assert(!writes && !lookups && !restores && !captions);
        check_picker();
        check_trip();
        int before = restores;
        for (int j = 0; j < 10000; ++j) {
            tick(1);
            focus[0] = 1;
            tick(1);
            assert(sdata_native_split_busy());
            left(1);
            tick(0);
            focus[0] = 1;
            tick(0);
            left(0);
            assert(restores == before + j + 1 && trip == methods);
        }
        int count = writes;
        g_nat.prof.vt_list_settext = 50; /* unsupported layout */
        tick(1);
        assert(writes == count && trip == methods);
        g_nat.prof.vt_list_settext = slot;
        tick(1);
        g_nat.shutting_down = 1;
        g_nat.armed = 0;
        split_restore_live_text();
        assert(trip == methods);
        printf("PASS %s: picker, %d languages, 25000 OEM writes, 10000 ON/OFF cycles\n",
               names[i], SDATA_LANG_COUNT);
    }
    return 0;
}
