/* GUI-thread policy shared by the native bridge and host regression tests. */
#ifndef SDATA_HMI_SPLIT_H
#define SDATA_HMI_SPLIT_H
#include <stdint.h>
#include "sdata/math_u32.h"

typedef struct {
    int painted;                /* owned cells, independent of title success */
    int visible_last;
    unsigned ticks;
    char values[5][32];
    char units[5][16];
} split_rows_t;

enum split_action { SPLIT_IDLE, SPLIT_PAINT, SPLIT_RESTORE };

/* The caller already verified the live CHmiList and its local visibility.
 * Only call the parent-aware getter at the exact address for this build.
 * A negative result means the bridge must leave the native pane alone. */
static int split_selector_visible(void *list, unsigned slot, uintptr_t expected)
{
    typedef int (*visible_fn)(void *);
    void **methods = *(void ***)list;
    if (!expected || (slot != 23u && slot != 24u) ||
        (uintptr_t)methods[slot] != expected) return -1;
    return ((visible_fn)methods[slot])(list) != 0;
}

/* Hidden lists must not be locked. Preserve a pending restore across a hide,
 * and let the native focus/selection UI own the panel until focus returns. */
static enum split_action split_plan(split_rows_t *s, int enabled, int visible,
                                    int interacting, char values[5][32], char units[5][16])
{
    int i;
    if (!visible || interacting || !enabled) {
        s->visible_last = 0;
        return visible && s->painted ? SPLIT_RESTORE : SPLIT_IDLE;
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
