/* These functions are provided at runtime by the target's libc.so.2. */
#ifndef SDATA_MININC_STRING_H
#define SDATA_MININC_STRING_H
#include <stddef.h>
void *memcpy(void *dest, const void *src, size_t count);
void *memset(void *dest, int value, size_t count);
#endif
