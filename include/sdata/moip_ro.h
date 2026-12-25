/*
 * 严格只读 MOIP 1.2 (127.0.0.1:10200) 诊断传输层接口。
 *
 * 合规红线：
 *   - 通用查询允许 1A / 21 / 22 / 2C 10 / 2C 01|03 (F2xx/F3xx) / 3E。
 *   - 已确认的 MSS60 连接还允许核心临时配置三项固定的 F0 测量值。
 *   - 严格拒绝 0x14 (ClearDTC) 与所有写入、安全访问、复位、刷写服务。
 */
#ifndef SDATA_MOIP_RO_H
#define SDATA_MOIP_RO_H

#include <stddef.h>
#include <stdint.h>
#include "sdata/plat.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SDATA_MOIP_DEFAULT_PORT      10200u
#define SDATA_MOIP_DEFAULT_TESTER    0xf7u
#define SDATA_MOIP_FALLBACK_TESTER   0xfau
#define SDATA_MOIP_DEFAULT_SETTLE_MS 2000u
#define SDATA_DIAG_MAX_REQ           128u
#define SDATA_DIAG_MAX_RSP           512u
#define SDATA_MOIP_RX_CAP            2048u
#define SDATA_MOIP_MAX_REG_ENTRIES   160u
#define SDATA_MOIP_MAX_RAW_TRACES    8u
#define SDATA_MOIP_RAW_TRACE_BYTES   24u

typedef struct sdata_moip_reg_entry {
    uint16_t device_id;
    uint8_t  fblock;
    uint8_t  inst;
} sdata_moip_reg_entry_t;

typedef struct sdata_moip_raw_trace {
    uint16_t total_len;
    uint8_t  saved_len;
    uint8_t  bytes[SDATA_MOIP_RAW_TRACE_BYTES];
} sdata_moip_raw_trace_t;

typedef struct sdata_diag_frame {
    uint8_t  source;
    uint8_t  target;
    uint16_t size;
    uint8_t  bytes[SDATA_DIAG_MAX_RSP];
} sdata_diag_frame_t;

typedef struct sdata_moip_cfg {
    uint16_t    port;           /* 0 表示默认 10200 */
    uint8_t     tester;         /* 0 表示默认 0xF7 */
    uint32_t    settle_ms;      /* REG_MODEL 后稳定窗口，0 表示默认 2000ms */
    int         allow_unlisted; /* 1 允许测试未出现在快照的 tester（默认 0） */
    int         no_settle;      /* 1 测试用：跳过 settle（settle_ms 强制为 0） */
    int         use_qnx_channel;/* 1 使用原生 QNX Channel 直连 (mtp03-out / mtp03-in) */
    const char *qnx_rx_name;    /* NULL 表示默认 "mtp03-out" */
    const char *qnx_tx_name;    /* NULL 表示默认 "mtp03-in" */
    int         auto_pick_preferred; /* 1: 若快照未含 cfg->tester，同会话内按优先级自动选中首选 06/xx */
} sdata_moip_cfg_t;

enum {
    SDATA_MOIP_EV_OTHER = 0,
    SDATA_MOIP_EV_VERSION,
    SDATA_MOIP_EV_STATUS,
    SDATA_MOIP_EV_REGISTRY,
    SDATA_MOIP_EV_DIAG,
    SDATA_MOIP_EV_PROCESSING,
    SDATA_MOIP_EV_ERROR,
    SDATA_MOIP_EV_HEARTBEAT,
    SDATA_MOIP_EV_DEVICE_ID
};

typedef struct sdata_moip_event {
    int                type;
    int                a;
    int                b;
    sdata_diag_frame_t frame;
} sdata_moip_event_t;

typedef struct sdata_moip {
    sdata_sock_t           sock;
    int                    using_qnx_channel; /* 1 表示当前走原生 QNX Channel */
    sdata_qnx_chan_t       qnx_ch;
    uint16_t               port;
    uint8_t                tester;
    uint8_t                ver_major;
    uint8_t                ver_minor;
    int                    proto_gmtp;      /* 1 表示检测到 B0909 GMTP v1 协议 */
    uint16_t               device_id;       /* MT_DEVICE_ID (04 DB) */
    uint16_t               real_device_id;  /* MT_REAL_DEVICE_ID (0B DB) */
    uint16_t               tx_dev_id;       /* 非 0 时覆写请求帧头 b[4..5] 目标 DeviceID */
    uint32_t               hb_replied;      /* 已自动应答的 GMTP 心跳计数 */
    int                    network;         /* -1 未知, 0 关闭, 1 开启 */
    int                    snapshot_seen;   /* 是否收到完整注册表快照 */
    int                    listed;          /* 06/<tester> 是否在注册表中 */
    int                    registered;      /* 是否已发送 REG_MODEL */
    /* Only the Sport Data worker may arm this on a positively identified
     * MSS60 session. Never inherited by probes or a new connection. */
    uint8_t                mss60_confirmed;
    uint8_t                most_error;
    uint8_t                most_info;
    uint8_t                reg_testers[32];
    uint8_t                reg_tester_count;
    sdata_moip_reg_entry_t reg_entries[SDATA_MOIP_MAX_REG_ENTRIES];
    uint16_t               reg_entry_count;
    sdata_moip_raw_trace_t raw_traces[SDATA_MOIP_MAX_RAW_TRACES];
    uint8_t                raw_trace_count;
    uint32_t               rx_used;
    uint8_t                rx[SDATA_MOIP_RX_CAP];
    /* 持久帧/事件工作缓冲，避免 sdata_moip_open/recv 在 SH-4 线程栈分配 2.5KB+ 局部数组 */
    uint8_t                frame_buf[SDATA_MOIP_RX_CAP];
    sdata_moip_event_t     ev_tmp;
    /* 供多线程关闭唤醒：外部置 1 通知本会话立即中止，open 绝不隐式清零 */
    volatile int           abort_flag;
} sdata_moip_t;

/* 通用诊断白名单。MSS60 临时测量块由发送路径另行核对当前连接和目标。 */
int sdata_diag_allowed(const uint8_t *req, size_t size);
/* 目标 ECU 地址合法性检查：拒绝 BMW 功能广播地址 0xDF / 0xFF */
int sdata_ecu_addr_allowed(uint8_t target);

/* 纯组帧/解帧辅助（无 I/O，便于单元测试） */
int sdata_moip_build_request(uint8_t *out, size_t cap,
                             uint8_t tester, uint8_t target,
                             const uint8_t *req, size_t size);
int sdata_moip_parse(const uint8_t *buf, size_t len,
                     uint8_t tester, sdata_moip_event_t *ev);
/* 从 MOIP 注册表快照/变更帧提取所有 06/XX 诊断实例（去重），返回数量 */
size_t sdata_moip_extract_testers(const uint8_t *buf, size_t len,
                                  uint8_t *out, size_t cap);
/* 在已记录的注册表条目中查找 06/<tester> 对应的 DeviceID（优先返回非 0，未找到返回 0） */
uint16_t sdata_moip_find_tester_dev_id(const sdata_moip_t *m, uint8_t tester);

/* 会话管理：0 成功, -1 I/O/协议错误, -2 网络未就绪/关闭, -3 未找到 06/<tester> */
void sdata_moip_init(sdata_moip_t *m);
int  sdata_moip_open(sdata_moip_t *m, const sdata_moip_cfg_t *cfg, uint32_t deadline_ms);
int  sdata_moip_send(sdata_moip_t *m, uint8_t target,
                     const uint8_t *req, size_t size, uint32_t deadline_ms);
/* 返回: 1 收到帧, 0 超时, -2 单次 MOST 错误 (会话未必断开), -1 I/O 错误/网络关闭/注册丢失/abort */
int  sdata_moip_recv(sdata_moip_t *m, sdata_diag_frame_t *frame, uint32_t deadline_ms);
void sdata_moip_close(sdata_moip_t *m);
void sdata_moip_request_abort(sdata_moip_t *m);
void sdata_moip_clear_abort(sdata_moip_t *m);

/* 便捷查询（自动处理 7F xx 78 Response Pending）。
 * 返回值: 0 正响应, 1 负响应 (*nrc), 2 超时 (不断链),
 *         3 单次 MOST FBlock Error (不断链, 可查 m->most_error / m->most_info),
 *        -1 传输级错误/断链/参数非法 */
int sdata_diag_query(sdata_moip_t *m, const sdata_moip_cfg_t *cfg,
                     uint8_t target, const uint8_t *req, size_t size,
                     sdata_diag_frame_t *reply, uint8_t *nrc,
                     uint32_t response_ms, uint32_t pending_ms);

#ifdef __cplusplus
}
#endif

#endif /* SDATA_MOIP_RO_H */
