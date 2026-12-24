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

/* During a chooser transition the trip list can still look visible. Leave
 * it entirely to iDrive until the chooser is known to have closed. */
static int split_trip_blocked(split_rows_t *s, int chooser, int enabled, int title_owned)
{
    if (chooser == 0 && (enabled || s->painted || title_owned)) return 0;
    s->visible_last = 0;
    return 1;
}

/* Hidden lists must not be locked. Preserve a pending restore across a hide,
 * and let the native focus/selection UI own the panel until focus returns. */
static enum split_action split_plan(split_rows_t *s, int enabled, int visible,
                                    int interacting, char values[5][32], char units[5][16])
{
    int i;
    if (visible != 1 || interacting || !enabled) {
        s->visible_last = 0;
        return visible == 1 && s->painted ? SPLIT_RESTORE : SPLIT_IDLE;
    }
    if (!s->visible_last || !s->painted || ++s->ticks >= 4u) return SPLIT_PAINT;
    for (i = 0; i < 5; ++i) {
        if (!sdata_str_eq(s->values[i], values[i]) || !sdata_str_eq(s->units[i], units[i]))
            return SPLIT_PAINT;
    }
    return SPLIT_IDLE;
}

static void split_painted(split_rows_t *s, char values[5][32], char units[5][16])
{
    int i;
    for (i = 0; i < 5; ++i) {
        sdata_str_copy(s->values[i], sizeof(s->values[i]), values[i]);
        sdata_str_copy(s->units[i], sizeof(s->units[i]), units[i]);
    }
    s->painted = 1;
    s->visible_last = 1;
    s->ticks = 0u;
}
#endif
