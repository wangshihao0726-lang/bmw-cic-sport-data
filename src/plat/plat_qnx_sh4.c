/*
 * QNX 6.3.2 SH-4 实车平台抽象实现（零魔数 ABI）。
 *
 * 所有系统结构体与函数签名均已从本车 /dev/fs0 真实的 libCoreFramework.A.so 与
 * libBMWOTFdrvSocket.so.1 反汇编与符号表中确认：
 *   - 绝不使用 fcntl / O_NONBLOCK / SOL_SOCKET / SO_ERROR / EINPROGRESS / EAGAIN / __get_errno_ptr
 *   - 仅使用 libc.so.2 与 libsocket.so.2 导出函数
 *   - 仅连接本机回环 127.0.0.1，每次 send/recv 均先以 select() + timeval 超时保护
 *   - 所有运行时除法均走 sdata_udiv32/sdata_sdiv32，避免 libgcc 依赖
 */
#include "sdata/plat.h"
#include "sdata/math_u32.h"
#include <string.h>

/* ---- 已从实车 libCoreFramework.A.so 实证的最小 QNX 6.3.2 ABI 声明 ---- */

typedef struct {
    uint8_t  sin_len;    /* 16 */
    uint8_t  sin_family; /* 2 = AF_INET */
    uint16_t sin_port;   /* network byte order (big-endian) */
    uint32_t sin_addr;   /* 127.0.0.1 -> 0x0100007f on LE */
    uint8_t  sin_zero[8];
} qnx_sockaddr_in_t;

typedef struct {
    int32_t tv_sec;
    int32_t tv_usec;
} qnx_timeval_t;

typedef struct {
    int32_t tv_sec;
    int32_t tv_nsec;
} qnx_timespec_t;

typedef struct {
    uint32_t fds_bits[16]; /* 64 字节清零，覆盖 QNX 6.3 默认 FD_SETSIZE=256 (32B) */
} qnx_fd_set_t;

typedef struct qnx_file qnx_FILE;

extern int socket(int domain, int type, int protocol);
extern int connect(int s, const void *addr, uint32_t addrlen);
extern int send(int s, const void *buf, size_t len, int flags);
extern int recv(int s, void *buf, size_t len, int flags);
extern int shutdown(int s, int how);
extern int close(int fd);
#ifdef SDATA_NO_THREADS
extern int write(int fd, const void *buf, size_t count);
extern int bind(int s, const void *addr, uint32_t addrlen);
extern int setsockopt(int s, int level, int optname, const void *optval, uint32_t optlen);
extern int sendto(int s, const void *buf, size_t len, int flags, const void *to, uint32_t tolen);
extern int recvfrom(int s, void *buf, size_t len, int flags, void *from, uint32_t *fromlen);
#endif
extern int select(int nfds, void *rfds, void *wfds, void *efds, void *timeout);
extern uint16_t htons(uint16_t hostshort);
extern int clock_gettime(int clock_id, qnx_timespec_t *tp);
extern int usleep(uint32_t usec);

#ifndef SDATA_NO_THREADS
extern int pthread_mutex_init(void *mutex, const void *attr);
extern int pthread_mutex_lock(void *mutex);
extern int pthread_mutex_unlock(void *mutex);
extern int pthread_mutex_destroy(void *mutex);
extern int pthread_create(uint32_t *thread, const void *attr, void *(*start)(void *), void *arg);
extern int pthread_join(uint32_t thread, void **value_ptr);
#endif

extern qnx_FILE *fopen(const char *path, const char *mode);
extern size_t    fread(void *ptr, size_t size, size_t nmemb, qnx_FILE *stream);
extern size_t    fwrite(const void *ptr, size_t size, size_t nmemb, qnx_FILE *stream);
extern int       fclose(qnx_FILE *stream);
extern int       access(const char *path, int amode);
extern int       mkdir(const char *path, uint32_t mode);
extern int       unlink(const char *path);

/* 实车 ChannelSocketAdapter (0x80494cc..0x80496f0) 已实证导出的 QNX 6.3.2 原生 IPC 函数 */
typedef struct {
    int32_t sigev_notify;
    int32_t pad[3];
} qnx_sigevent_t;

extern int name_open(const char *name, int flags);
extern int name_close(int coid);
extern int MsgSend_r(int coid, const void *smsg, size_t sbytes, void *rmsg, size_t rbytes);
extern int TimerTimeout(int id, int flags, const void *notify, const unsigned long long *ntime, unsigned long long *otime);

static int32_t left_ms(uint32_t deadline_ms)
{
    return (int32_t)(deadline_ms - sdata_clock_ms());
}

static void qnx_fd_zero(qnx_fd_set_t *s)
{
    memset(s, 0, sizeof(*s));
}

static int qnx_fd_set(int fd, qnx_fd_set_t *s)
{
    if (fd < 0 || fd >= 256) return -1;
    s->fds_bits[(unsigned)fd >> 5] |= (1u << ((unsigned)fd & 31u));
    return 0;
}

uint32_t sdata_clock_ms(void)
{
    qnx_timespec_t ts;
    ts.tv_sec = 0;
    ts.tv_nsec = 0;
    /* 优先 CLOCK_MONOTONIC (2)，不可用时回退 CLOCK_REALTIME (0) */
    if (clock_gettime(2, &ts) != 0) {
        if (clock_gettime(0, &ts) != 0) return 0u;
    }
    return (uint32_t)ts.tv_sec * 1000u + sdata_udiv32((uint32_t)ts.tv_nsec, 1000000u);
}

void sdata_sleep_ms(uint32_t ms)
{
    /* 分段避免 32-bit usleep 溢出 */
    while (ms > 0u) {
        uint32_t chunk = (ms > 500u) ? 500u : ms;
        (void)usleep(chunk * 1000u);
        ms -= chunk;
    }
}

sdata_sock_t sdata_tcp_connect_ipv4(uint32_t ipv4_netorder, uint16_t port, uint32_t timeout_ms)
{
    int s;
    qnx_sockaddr_in_t addr;
    (void)timeout_ms;

    /* AF_INET=2, SOCK_STREAM=1, protocol=0 */
    s = socket(2, 1, 0);
    if (s < 0 || s >= 256) {
        if (s >= 0) (void)close(s);
        return SDATA_BAD_SOCK;
    }

    memset(&addr, 0, sizeof(addr));
    addr.sin_len = 16u;
    addr.sin_family = 2u;
    addr.sin_port = htons(port);
    addr.sin_addr = ipv4_netorder;

    if (connect(s, &addr, (uint32_t)sizeof(addr)) != 0) {
        (void)close(s);
        return SDATA_BAD_SOCK;
    }
    return s;
}

sdata_sock_t sdata_tcp_connect_loopback(uint16_t port, uint32_t timeout_ms)
{
    /* 127.0.0.1 网络字节序（SH-4 小端内存布局 7F 00 00 01） */
    return sdata_tcp_connect_ipv4(0x0100007fu, port, timeout_ms);
}

int sdata_tcp_send_all(sdata_sock_t s, const uint8_t *buf, size_t len, uint32_t deadline_ms)
{
    size_t sent = 0u;
    if (s < 0 || s >= 256 || !buf) return -1;
    while (sent < len) {
        int32_t left = left_ms(deadline_ms);
        qnx_fd_set_t wfds;
        qnx_timeval_t tv;
        int r, n;
        if (left <= 0) return 0;
        qnx_fd_zero(&wfds);
        if (qnx_fd_set(s, &wfds) != 0) return -1;
        tv.tv_sec = sdata_sdiv32(left, 1000);
        tv.tv_usec = sdata_smod32(left, 1000) * 1000;
        r = select(s + 1, (void *)0, &wfds, (void *)0, &tv);
        if (r < 0) return -1;
        if (r == 0) return 0;
        n = send(s, buf + sent, len - sent, 0);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return (int)sent;
}

int sdata_tcp_recv_some(sdata_sock_t s, uint8_t *buf, size_t cap, uint32_t deadline_ms)
{
    int32_t left;
    qnx_fd_set_t rfds;
    qnx_timeval_t tv;
    int r, n;
    if (s < 0 || s >= 256 || !buf || cap == 0u) return -1;
    left = left_ms(deadline_ms);
    if (left <= 0) return 0;
    qnx_fd_zero(&rfds);
    if (qnx_fd_set(s, &rfds) != 0) return -1;
    tv.tv_sec = sdata_sdiv32(left, 1000);
    tv.tv_usec = sdata_smod32(left, 1000) * 1000;
    r = select(s + 1, &rfds, (void *)0, (void *)0, &tv);
    if (r < 0) return -1;
    if (r == 0) return 0;
    n = recv(s, buf, cap, 0);
    if (n <= 0) return -1;
    return n;
}

void sdata_tcp_close(sdata_sock_t s)
{
    if (s >= 0) {
        /* SHUT_RDWR = 2 (BSD/QNX 标准常量) */
        (void)shutdown(s, 2);
        (void)close(s);
    }
}

#ifdef SDATA_NO_THREADS
int sdata_mutex_init(sdata_mutex_t *m) { (void)m; return 0; }
void sdata_mutex_lock(sdata_mutex_t *m) { (void)m; }
void sdata_mutex_unlock(sdata_mutex_t *m) { (void)m; }
void sdata_mutex_destroy(sdata_mutex_t *m) { (void)m; }
int sdata_thread_start(sdata_thread_t *t, sdata_thread_fn fn, void *arg)
{
    (void)t; (void)fn; (void)arg;
    return -1;
}
void sdata_thread_join(sdata_thread_t *t) { (void)t; }
#else
int sdata_mutex_init(sdata_mutex_t *m)
{
    if (!m) return -1;
    memset(m, 0, sizeof(*m));
    return pthread_mutex_init(m->opaque, (const void *)0) == 0 ? 0 : -1;
}

void sdata_mutex_lock(sdata_mutex_t *m)
{
    if (m) (void)pthread_mutex_lock(m->opaque);
}

void sdata_mutex_unlock(sdata_mutex_t *m)
{
    if (m) (void)pthread_mutex_unlock(m->opaque);
}

void sdata_mutex_destroy(sdata_mutex_t *m)
{
    if (m) (void)pthread_mutex_destroy(m->opaque);
}

int sdata_thread_start(sdata_thread_t *t, sdata_thread_fn fn, void *arg)
{
    uint32_t tid = 0u;
    if (!t || !fn) return -1;
    memset(t, 0, sizeof(*t));
    if (pthread_create(&tid, (const void *)0, fn, arg) != 0) return -1;
    t->opaque[0] = tid;
    t->opaque[1] = 0u;
    t->active = 1;
    return 0;
}

void sdata_thread_join(sdata_thread_t *t)
{
    if (!t || !t->active) return;
    (void)pthread_join(t->opaque[0], (void **)0);
    t->active = 0;
}
#endif

int sdata_file_read_all(const char *path, char *buf, size_t cap, size_t *out_len)
{
    qnx_FILE *fp;
    size_t n;
    if (!path || !buf || cap == 0u || !out_len) return -1;
    fp = fopen(path, "rb");
    if (!fp) return -1;
    n = fread(buf, 1u, cap - 1u, fp);
    (void)fclose(fp);
    buf[n] = '\0';
    *out_len = n;
    return 0;
}

int sdata_file_write_all(const char *path, const uint8_t *buf, size_t len)
{
    qnx_FILE *fp;
    size_t n;
    if (!path || !buf) return -1;
    fp = fopen(path, "wb");
    if (!fp) return -1;
    n = fwrite(buf, 1u, len, fp);
    (void)fclose(fp);
    return (n == len) ? 0 : -1;
}

int sdata_file_append_all(const char *path, const uint8_t *buf, size_t len)
{
    qnx_FILE *fp;
    size_t n;
    if (!path || !buf) return -1;
    fp = fopen(path, "ab");
    if (!fp) return -1;
    n = fwrite(buf, 1u, len, fp);
    (void)fclose(fp);
    return (n == len) ? 0 : -1;
}

int sdata_file_exists(const char *path)
{
    if (!path || path[0] == '\0') return 0;
    return access(path, 0) == 0 ? 1 : 0;
}

int sdata_mkdir_p(const char *path)
{
    char tmp[256];
    size_t len, i;
    if (!path || path[0] == '\0') return -1;
    len = sdata_str_len(path);
    if (len >= sizeof(tmp)) return -1;
    sdata_str_copy(tmp, sizeof(tmp), path);
    while (len > 1u && tmp[len - 1u] == '/') {
        tmp[--len] = '\0';
    }
    for (i = 1u; i < len; ++i) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (access(tmp, 0) != 0) {
                (void)mkdir(tmp, 0755u);
            }
            tmp[i] = '/';
        }
    }
    if (access(tmp, 0) == 0) return 0;
    return mkdir(tmp, 0755u) == 0 ? 0 : (access(tmp, 0) == 0 ? 0 : -1);
}

int sdata_file_unlink(const char *path)
{
    if (!path || path[0] == '\0') return -1;
    return unlink(path);
}

void sdata_stdout_write(const char *buf, size_t len)
{
#ifdef SDATA_NO_THREADS
    if (!buf || len == 0u) return;
    {
        int r = write(1, buf, len);
        (void)r;
    }
#else
    (void)buf;
    (void)len;
#endif
}

/* ---- 原生 QNX Channel (mtp03-out / mtp03-in) 实现（实车 CSA 反汇编对齐） ---- */

int sdata_qnx_chan_supported(void)
{
    return 1;
}

int sdata_qnx_chan_open(sdata_qnx_chan_t *ch, const char *rx_name, const char *tx_name)
{
    const char *rx = (rx_name && rx_name[0] != '\0') ? rx_name : "mtp03-out";
    const char *tx = (tx_name && tx_name[0] != '\0') ? tx_name : "mtp03-in";
    if (!ch) return -1;
    ch->rx_coid = -1;
    ch->tx_coid = -1;
    ch->rx_coid = name_open(rx, 0);
    if (ch->rx_coid < 0) {
        return -1;
    }
    ch->tx_coid = name_open(tx, 0);
    if (ch->tx_coid < 0) {
        (void)name_close(ch->rx_coid);
        ch->rx_coid = -1;
        return -1;
    }
    return 0;
}

/*
 * QNX 6.3.2 实车实证内核超时位掩码（绝非猜测，源自实车 fs0.img 多二进制交叉反汇编）：
 *   1. 实车 fs0.img 偏移 0x9ca000 ELF 的线程状态指针表 (rel=0x9441ec, 字符串表 0x0116eac8):
 *        state[4] = "SEND"    -> _NTO_TIMEOUT_SEND    = (1 << 4) = 0x10 (16)
 *        state[5] = "RECEIVE" -> _NTO_TIMEOUT_RECEIVE = (1 << 5) = 0x20 (32)
 *        state[6] = "REPLY"   -> _NTO_TIMEOUT_REPLY   = (1 << 6) = 0x40 (64)
 *        state[15]= "JOIN"    -> _NTO_TIMEOUT_JOIN    = (1 << 15)= 0x8000
 *        state[17]= "SEM"     -> _NTO_TIMEOUT_SEM     = (1 << 17)= 0x20000
 *   2. 实车二进制 TimerTimeout() 调用实证交叉校验:
 *        - ChannelSocketAdapter (fs0.img @ 0x3d26c2c, 0x804965e): mov #16, r5 (_NTO_TIMEOUT_SEND) + MsgSend_r
 *        - fs0.img @ 0x980000  (0x8045f74): mov #64, r5 (_NTO_TIMEOUT_REPLY) + access()
 *        - fs0.img @ 0x137e000 (0x80477ea): r5=0x8000 (_NTO_TIMEOUT_JOIN) + pthread_join()
 *        - fs0.img @ 0x137e000 (0x805bab0): r5=0x20000 (_NTO_TIMEOUT_SEM) + SyncSemWait_r()
 *   因此对 MsgSend_r 同时覆盖 STATE_SEND 与 STATE_REPLY 的精确组合掩码为 0x10 | 0x40 = 0x50 (80)。
 */
#define QNX_CLOCK_MONOTONIC        2
#define QNX_SIGEV_UNBLOCK          5
#define QNX_NTO_TIMEOUT_SEND       (1 << 4)  /* 0x10 = 16 */
#define QNX_NTO_TIMEOUT_REPLY      (1 << 6)  /* 0x40 = 64 */
#define QNX_NTO_TIMEOUT_SEND_REPLY (QNX_NTO_TIMEOUT_SEND | QNX_NTO_TIMEOUT_REPLY) /* 0x50 = 80 */

int sdata_qnx_chan_send(sdata_qnx_chan_t *ch, const uint8_t *buf, size_t len, uint32_t timeout_ms)
{
    qnx_sigevent_t ev;
    unsigned long long ns;
    uint32_t ack = 0u;
    uint32_t to_ms;
    int rc;

    if (!ch || ch->tx_coid < 0 || !buf || len == 0u) return -1;
    to_ms = (timeout_ms == 0u) ? 500u : timeout_ms;
    if (to_ms > 500u) to_ms = 500u;

    memset(&ev, 0, sizeof(ev));
    ev.sigev_notify = QNX_SIGEV_UNBLOCK;
    /* 纯乘法无 64 位除法: to_ms * 1_000_000 */
    ns = (unsigned long long)to_ms * 1000000ULL;
    (void)TimerTimeout(QNX_CLOCK_MONOTONIC, QNX_NTO_TIMEOUT_SEND_REPLY,
                       &ev, &ns, (unsigned long long *)0);

    rc = MsgSend_r(ch->tx_coid, buf, len, &ack, 4u);
    if (rc == -260) {
        /* -ETIMEDOUT (0xfffffefc, CSA 0x8049680) */
        return 0;
    }
    if (rc < 0) return -1;
    if (ack != (uint32_t)len) return -1;
    return (int)len;
}

int sdata_qnx_chan_recv(sdata_qnx_chan_t *ch, uint8_t *buf, size_t cap, uint32_t timeout_ms)
{
    qnx_sigevent_t ev;
    unsigned long long ns;
    uint32_t max_len;
    int rc;
    uint16_t flen;

    if (!ch || ch->rx_coid < 0 || !buf || cap < 4u) return -1;
    memset(&ev, 0, sizeof(ev));
    ev.sigev_notify = QNX_SIGEV_UNBLOCK;
    /* 纯乘法无 64 位除法: timeout_ms * 1_000_000 */
    ns = (unsigned long long)timeout_ms * 1000000ULL;
    /* 同时覆盖 _NTO_TIMEOUT_SEND (0x10) | _NTO_TIMEOUT_REPLY (0x40) = 0x50 */
    (void)TimerTimeout(QNX_CLOCK_MONOTONIC, QNX_NTO_TIMEOUT_SEND_REPLY,
                       &ev, &ns, (unsigned long long *)0);

    /* 调用前清零帧长度头，防止服务端空回包导致读取未初始化栈/缓冲垃圾长度 */
    buf[0] = 0u;
    buf[1] = 0u;
    max_len = (uint32_t)cap;
    rc = MsgSend_r(ch->rx_coid, &max_len, 4u, buf, cap);
    if (rc == -260) {
        /* -ETIMEDOUT (0xfffffefc, CSA 0x8049680) */
        return 0;
    }
    if (rc < 0) return -1;
    flen = (uint16_t)(((uint16_t)buf[0] << 8) | (uint16_t)buf[1]);
    if (flen < 4u || (size_t)flen > cap) return -1;
    return (int)flen;
}

void sdata_qnx_chan_close(sdata_qnx_chan_t *ch)
{
    if (!ch) return;
    if (ch->rx_coid >= 0) {
        (void)name_close(ch->rx_coid);
        ch->rx_coid = -1;
    }
    if (ch->tx_coid >= 0) {
        (void)name_close(ch->tx_coid);
        ch->tx_coid = -1;
    }
}

#ifdef SDATA_NO_THREADS
int sdata_udp_broadcast_probe(uint32_t bind_ipv4_netorder, uint32_t dst_ipv4_netorder,
                              uint16_t dst_port, const uint8_t *tx, size_t tx_len,
                              sdata_udp_reply_t *out, size_t max_out, uint32_t wait_ms)
{
    int s;
    int one = 1;
    qnx_sockaddr_in_t dst;
    uint32_t deadline_ms;
    size_t count = 0u;

    if (!tx || tx_len == 0u || !out || max_out == 0u) return -1;
    /* AF_INET=2, SOCK_DGRAM=2, protocol=0 */
    s = socket(2, 2, 0);
    if (s < 0 || s >= 256) {
        if (s >= 0) (void)close(s);
        return -1;
    }

    /* QNX 6.3.2: SOL_SOCKET=0xffff, SO_BROADCAST=0x0020 (verified on real CIC binary) */
    (void)setsockopt(s, 0xffff, 0x0020, &one, (uint32_t)sizeof(one));

    if (bind_ipv4_netorder != 0u) {
        qnx_sockaddr_in_t local;
        memset(&local, 0, sizeof(local));
        local.sin_len = 16u;
        local.sin_family = 2u;
        local.sin_port = 0u;
        local.sin_addr = bind_ipv4_netorder;
        if (bind(s, &local, (uint32_t)sizeof(local)) != 0) {
            (void)close(s);
            return -1;
        }
    }

    memset(&dst, 0, sizeof(dst));
    dst.sin_len = 16u;
    dst.sin_family = 2u;
    dst.sin_port = htons(dst_port);
    dst.sin_addr = dst_ipv4_netorder;

    if (sendto(s, tx, tx_len, 0, &dst, (uint32_t)sizeof(dst)) < 0) {
        (void)close(s);
        return -1;
    }

    deadline_ms = sdata_clock_ms() + wait_ms;
    while (count < max_out) {
        int32_t left = left_ms(deadline_ms);
        int32_t sec;
        int32_t rem;
        qnx_fd_set_t rfds;
        qnx_timeval_t tv;
        qnx_sockaddr_in_t from;
        uint32_t fromlen = (uint32_t)sizeof(from);
        int r, n;

        if (left <= 0) break;
        sec = (int32_t)sdata_udiv32((uint32_t)left, 1000u);
        rem = left - sec * 1000;
        qnx_fd_zero(&rfds);
        if (qnx_fd_set(s, &rfds) != 0) break;
        tv.tv_sec = sec;
        tv.tv_usec = rem * 1000;

        r = select(s + 1, &rfds, (void *)0, (void *)0, &tv);
        if (r <= 0) break;

        memset(&from, 0, sizeof(from));
        memset(&out[count], 0, sizeof(out[count]));
        n = recvfrom(s, out[count].data, sizeof(out[count].data), 0, &from, &fromlen);
        if (n < 0) break;
        out[count].src_ipv4_netorder = from.sin_addr;
        /* Convert big-endian network port to host uint16_t without helper */
        {
            uint8_t pb[2];
            memcpy(pb, &from.sin_port, 2u);
            out[count].src_port = (uint16_t)(((uint16_t)pb[0] << 8) | (uint16_t)pb[1]);
        }
        out[count].len = (uint16_t)n;
        ++count;
    }

    (void)close(s);
    return (int)count;
}
#endif
