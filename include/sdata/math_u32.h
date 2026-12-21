/*
 * SH-4 无 libgcc 整数运算与轻量级字符串/数字格式化辅助接口。
 * 避免 freestanding QNX 交叉编译引入 __udivsi3 / __sdivsi3 / snprintf。
 */
#ifndef SDATA_MATH_U32_H
#define SDATA_MATH_U32_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint32_t sdata_udiv32(uint32_t n, uint32_t d);
uint32_t sdata_umod32(uint32_t n, uint32_t d);
int32_t  sdata_sdiv32(int32_t n, int32_t d);
int32_t  sdata_smod32(int32_t n, int32_t d);

/* 轻量级字符/字符串操作（不依赖 libc stdio/ctype） */
size_t sdata_str_len(const char *s);
int    sdata_str_eq(const char *a, const char *b);
void   sdata_str_copy(char *dst, size_t cap, const char *src);
void   sdata_str_append(char *dst, size_t cap, const char *src);
void   sdata_append_char(char *dst, size_t cap, char c);
void   sdata_append_u32(char *dst, size_t cap, uint32_t v);
void   sdata_append_i32(char *dst, size_t cap, int32_t v);
void   sdata_append_u32_pad(char *dst, size_t cap, uint32_t v, unsigned width, char pad);
void   sdata_append_fixed(char *dst, size_t cap, int32_t scaled, unsigned decimals);
void   sdata_append_hex_u8(char *dst, size_t cap, uint8_t v);
void   sdata_append_hex_bytes(char *dst, size_t cap, const uint8_t *buf, size_t len, char sep);

/* 解析辅助 */
int sdata_parse_hex_u8(const char *s, uint8_t *out);
int sdata_parse_hex_u32(const char *s, uint32_t *out);
int sdata_parse_hex_bytes(const char *s, uint8_t *out, size_t cap, size_t *out_len);
int sdata_parse_i32(const char *s, int32_t *out);
int sdata_parse_u32(const char *s, uint32_t *out);

/* 纯 C UTF-8 转 UTF-16LE（供 HmiMain BasicString<unsigned short> 渲染 °C 与中文），返回写入元素数（不含结尾 NUL） */
size_t sdata_utf8_to_utf16(const char *utf8, uint16_t *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* SDATA_MATH_U32_H */
