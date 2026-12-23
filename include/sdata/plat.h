/*
 * 跨平台抽象层接口：TCP socket、单调时钟、线程、互斥锁、文件 I/O。
 * 宿主机使用 POSIX/pthread 实现；QNX 6.3.2 SH-4 使用已从实车镜像验证的零魔数 ABI 实现。
 */
#ifndef SDATA_PLAT_H
#define SDATA_PLAT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int sdata_sock_t;
#define SDATA_BAD_SOCK (-1)

typedef struct sdata_mutex {
    uint32_t opaque[16]; /* 64 字节：足以容纳 macOS pthread_mutex_t 与 QNX 8B sync_t */
} sdata_mutex_t;

typedef struct sdata_thread {
    uint32_t opaque[2]; /* 8 字节：足以容纳 macOS 64-bit pthread_t 与 QNX 32-bit pthread_t */
    int      active;
} sdata_thread_t;

typedef void *(*sdata_thread_fn)(void *arg);

/* 单调时钟（毫秒）与睡眠 */
uint32_t sdata_clock_ms(void);
void     sdata_sleep_ms(uint32_t ms);

/* 连接指定 IPv4 (网络字节序) 与端口，超时单位毫秒；失败返回 SDATA_BAD_SOCK */
sdata_sock_t sdata_tcp_connect_ipv4(uint32_t ipv4_netorder, uint16_t port, uint32_t timeout_ms);
/* 仅连接本地回环 127.0.0.1:<port>，超时单位毫秒；失败返回 SDATA_BAD_SOCK */
sdata_sock_t sdata_tcp_connect_loopback(uint16_t port, uint32_t timeout_ms);
/* 带超时的读写：返回 >0 字节数，0 超时，-1 错误/断开 */
int          sdata_tcp_send_all(sdata_sock_t s, const uint8_t *buf, size_t len, uint32_t deadline_ms);
int          sdata_tcp_recv_some(sdata_sock_t s, uint8_t *buf, size_t cap, uint32_t deadline_ms);
void         sdata_tcp_close(sdata_sock_t s);

/* 只读 UDP 广播发现接口（仅探针可执行文件 -DSDATA_NO_THREADS 使用） */
typedef struct sdata_udp_reply {
    uint32_t src_ipv4_netorder;
    uint16_t src_port;
    uint16_t len;
    uint8_t  data[256];
} sdata_udp_reply_t;

int sdata_udp_broadcast_probe(uint32_t bind_ipv4_netorder, uint32_t dst_ipv4_netorder,
                              uint16_t dst_port, const uint8_t *tx, size_t tx_len,
                              sdata_udp_reply_t *out, size_t max_out, uint32_t wait_ms);

/* 线程与互斥锁 */
int  sdata_mutex_init(sdata_mutex_t *m);
void sdata_mutex_lock(sdata_mutex_t *m);
void sdata_mutex_unlock(sdata_mutex_t *m);
void sdata_mutex_destroy(sdata_mutex_t *m);

int  sdata_thread_start(sdata_thread_t *t, sdata_thread_fn fn, void *arg);
void sdata_thread_join(sdata_thread_t *t);

/* 轻量级文件读写、目录存在性与标准输出（供 pid_map.ini、Debug Snapshot 与安装/日志使用） */
int  sdata_file_read_all(const char *path, char *buf, size_t cap, size_t *out_len);
int  sdata_file_write_all(const char *path, const uint8_t *buf, size_t len);
int  sdata_file_append_all(const char *path, const uint8_t *buf, size_t len);
int  sdata_file_exists(const char *path);
int  sdata_mkdir_p(const char *path);
int  sdata_file_unlink(const char *path);
void sdata_stdout_write(const char *buf, size_t len);

/* 原生 QNX Channel (mtp03-out / mtp03-in) 直连通道抽象，摆脱 ChannelSocketAdapter 桥接 */
typedef struct sdata_qnx_chan {
    int rx_coid;
    int tx_coid;
} sdata_qnx_chan_t;

int  sdata_qnx_chan_supported(void);
int  sdata_qnx_chan_open(sdata_qnx_chan_t *ch, const char *rx_name, const char *tx_name);
/* 返回: >0 已发送字节数, 0 超时, -1 错误 */
int  sdata_qnx_chan_send(sdata_qnx_chan_t *ch, const uint8_t *buf, size_t len, uint32_t timeout_ms);
/* 返回: >0 收到帧长度, 0 超时, -1 错误 */
int  sdata_qnx_chan_recv(sdata_qnx_chan_t *ch, uint8_t *buf, size_t cap, uint32_t timeout_ms);
void sdata_qnx_chan_close(sdata_qnx_chan_t *ch);

#ifdef __cplusplus
}
#endif

#endif /* SDATA_PLAT_H */
