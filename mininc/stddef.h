/* Project-local freestanding subset for the SH-4 plugin build only. */
#ifndef SDATA_MININC_STDDEF_H
#define SDATA_MININC_STDDEF_H
#if !defined(__SH4__) || __SIZEOF_POINTER__ != 4 || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "Use the little-endian 32-bit SH-4 compiler for this include directory"
#endif
typedef __SIZE_TYPE__ size_t;
#define NULL ((void *)0)
#define offsetof(type, member) __builtin_offsetof(type, member)
#endif
