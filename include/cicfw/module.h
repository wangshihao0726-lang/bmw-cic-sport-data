/*
 * CIC Plugin Framework (CFW) V1 原生模块 ABI 头文件（兼容上游 cicfw/module.h）。
 * 保持 C89/C99 兼容，不依赖 BMW 私有类型、STL 或异常。
 */
#ifndef CICFW_MODULE_H
#define CICFW_MODULE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CICFW_MODULE_ABI_MAJOR    1u
#define CICFW_MODULE_QUERY_SYMBOL "cicfw_module_query"

#define CICFW_ROW_MAX  64
#define CICFW_ROWS_MAX 32

#define CICFW_SEL_STAY 0
#define CICFW_SEL_BACK 1

#define CICFW_MOD_EV_ACTION      1u
#define CICFW_MOD_EV_DATA_UPDATE 2u
#define CICFW_MOD_EV_FOCUS       3u
#define CICFW_MOD_EV_KEY         4u
#define CICFW_MOD_EV_VISIBILITY  5u
#define CICFW_MOD_EV_BACK_POLICY 6u
#define CICFW_BACK_PROVIDED      0x4241434bu

#define CICFW_HOST_CAP_KEY        1u
#define CICFW_HOST_CAP_VISIBILITY 2u
#define CICFW_HOST_CAP_HMI_PAGE   4u

#define CICFW_KEY_BACK  2u
#define CICFW_KEY_PUSH  8u
#define CICFW_KEY_UP    9u
#define CICFW_KEY_DOWN  10u
#define CICFW_KEY_LEFT  11u
#define CICFW_KEY_RIGHT 12u
#define CICFW_KEY_CW    13u
#define CICFW_KEY_CCW   14u

typedef struct CicFwKeyEventV1 {
    uint32_t struct_size;
    uint32_t key;
    uint32_t steps;
    uint32_t pressed;
} CicFwKeyEventV1;

#define CICFW_HMI_BUTTON 113u
#define CICFW_HMI_RADIO  114u
#define CICFW_HMI_TOOL1  115u
#define CICFW_HMI_TOOL2  116u
#define CICFW_HMI_TOOL3  117u

typedef struct CicFwHmiPageV1 {
    const char *title, *label, *button, *radio;
    const char *tooltip[3];
    uint32_t checked;
} CicFwHmiPageV1;

typedef struct CicFwHostV1 {
    uint32_t abi_major;
    uint32_t struct_size;
    void *ctx;
    void (*refresh)(void *ctx);
    void (*enter_fullscreen)(void *ctx);
    void (*leave_fullscreen)(void *ctx);
    void (*set_message)(void *ctx, const char *utf8);
    void (*log)(void *ctx, const char *text);
    int (*parcel_bytes)(void *ctx, const void *parcel, unsigned char *buf, unsigned cap);
    const char *dir;
    void *native_app;
    uint32_t capabilities;
    const char *gfx_library;
    void (*request_leave_fullscreen)(void *ctx);
    const char *data_dir;
    int (*spawn_logged)(void *ctx, const char *path, char *const argv[]);
    int (*hmi_page)(void *ctx, const CicFwHmiPageV1 *page);
} CicFwHostV1;

typedef struct CicFwModuleV1 {
    uint32_t abi_major;
    uint32_t struct_size;
    int (*init)(const CicFwHostV1 *host, void **self);
    void (*shutdown)(void *self);
    int (*rows)(void *self, char rows[][CICFW_ROW_MAX], int max);
    int (*select)(void *self, int row);
    int32_t (*event)(void *self, uint32_t kind, uint32_t id, const void *parcel);
} CicFwModuleV1;

#define CICFW_DATA_LOCATION      (1u << 0)
#define CICFW_DATA_SPEED         (1u << 1)
#define CICFW_DATA_PARKINGBRAKE  (1u << 2)
#define CICFW_DATA_SPEEDLOCK     (1u << 3)
#define CICFW_DATA_ACCELERATION  (1u << 4)
#define CICFW_DATA_MILEAGE_KM    (1u << 5)
#define CICFW_DATA_TANKRANGE     (1u << 6)
#define CICFW_DATA_VIN           (1u << 7)
#define CICFW_DATA_LANGUAGE      (1u << 8)
#define CICFW_DATA_UNITS         (1u << 9)
#define CICFW_DATA_TIMEZONE      (1u << 10)
#define CICFW_DATA_DATETIME      (1u << 11)
#define CICFW_DATA_MESSAGESCOUNT (1u << 12)
#define CICFW_DATA_TTS           (1u << 13)
#define CICFW_DATA_ALL           0x3fffu

typedef struct CicFwDataModuleV1 {
    CicFwModuleV1 base;
    uint32_t data_mask;
} CicFwDataModuleV1;

typedef const CicFwModuleV1 *(*CicFwModuleQueryFn)(void);

#ifdef __cplusplus
}
#endif

#endif /* CICFW_MODULE_H */
