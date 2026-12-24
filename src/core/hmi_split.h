/* GUI-thread policy shared by the native bridge and host regression tests. */
#ifndef SDATA_HMI_SPLIT_H
#define SDATA_HMI_SPLIT_H
#include <stdint.h>
#include "sdata/math_u32.h"

typedef struct {
    const void *controller;     /* identity only, never dereference cached objects */
    const void *list;
    int painted;                /* owned cells, independent of title success */
    int visible_last;
    unsigned ticks;
    char values[5][32];
    char units[5][16];
} split_rows_t;

enum split_action { SPLIT_IDLE, SPLIT_PAINT, SPLIT_RESTORE };

/* A normal pane and its content picker use separate focus callbacks. The
 * first clear sample between callbacks is not proof of a return to the left. */
enum split_phase { SPLIT_LEFT, SPLIT_RIGHT, SPLIT_PICKER, SPLIT_SETTLING, SPLIT_UNKNOWN };

static enum split_phase split_phase_next(enum split_phase last, uint32_t pane,
                                          uint32_t picker, int picker_visible)
{
    if (pane > 1u || picker > 1u || picker_visible < 0) return SPLIT_UNKNOWN;
    if (picker || picker_visible) return SPLIT_PICKER;
    if (pane) return SPLIT_RIGHT;
    if (last == SPLIT_RIGHT || last == SPLIT_PICKER || last == SPLIT_UNKNOWN)
        return SPLIT_SETTLING;
    return SPLIT_LEFT;
}

/* Never ask a newly created trip controller to undo the previous list's
 * overlay. Hiding the same instance, however, keeps the restore pending. */
static int split_bind_trip(split_rows_t *s, const void *ctrl, const void *list)
{
    if (s->controller == ctrl && s->list == list) return 0;
    s->controller = ctrl;
    s->list = list;
    s->painted = 0;
    s->visible_last = 0;
    s->ticks = 0;
    return 1;
}

/* The caller already verified the live CHmiList and its local visibility.
 * Only call the parent-aware getter at the exact address for this build.
 * A negative result means the bridge must leave the native pane alone. */
static int split_list_visible(void *list, unsigned slot, uintptr_t expected)
{
    typedef int (*visible_fn)(void *);
    void **methods = *(void ***)list;
    if (!expected || (slot != 23u && slot != 24u) ||
        (uintptr_t)methods[slot] != expected) return -1;
    return ((visible_fn)methods[slot])(list) != 0;
}

/* Do not dereference the trip controller at all while iDrive owns the
 * pane. Once OFF has restored the rows there is no more work to do. */
static int split_trip_blocked(split_rows_t *s, int interacting, int enabled)
{
    if (!interacting && (enabled || s->painted)) return 0;
    s->visible_last = 0;
    return 1;
}

/* Hidden lists must not be locked. Preserve a pending restore across a hide,
 * and let the native focus/selection UI own the panel until focus returns. */
static enum split_action split_plan(split_rows_t *s, int enabled, int visible,
                                    int interacting, char values[5][32], char units[5][16])
{
    int i;
    if (visible != 1 || interacting) {
        s->visible_last = 0;
        return SPLIT_IDLE;
    }
    if (!enabled) {
        s->visible_last = 0;
        return s->painted ? SPLIT_RESTORE : SPLIT_IDLE;
    }
    if (!s->visible_last || !s->painted || ++s->ticks >= 4u) return SPLIT_PAINT;
    for (i = 0; i < 5; ++i) {
        if (!sdata_str_eq(s->values[i], values[i]) || !sdata_str_eq(s->units[i], units[i]))
            return SPLIT_PAINT;
    }
    return SPLIT_IDLE;
}

static int split_full_refresh(const split_rows_t *s)
{
    return !s->visible_last || !s->painted || s->ticks >= 4u;
}

static void split_painted(split_rows_t *s, char values[5][32], char units[5][16])
{
    int i;
    for (i = 0; i < 5; ++i) {
        sdata_str_copy(s->values[i], sizeof(s->values[i]), values[i]);
        sdata_str_copy(s->units[i], sizeof(s->units[i]), units[i]);
    }
    if (split_full_refresh(s)) s->ticks = 0u;
    s->painted = 1;
    s->visible_last = 1;
}
#endif
