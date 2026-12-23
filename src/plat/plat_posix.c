/*
 * macOS / Linux / QNX 6.3.x 平台抽象实现（POSIX socket + clock_gettime + stdio）。
 * 定义 SDATA_NO_THREADS 时不依赖 pthread（供单线程 moip_probe 在 QNX 6.3.0 ntosh-gcc 上直接编译）。
 */
#include "sdata/plat.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#ifndef SDATA_NO_THREADS
#include <pthread.h>
#endif
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static int32_t left_ms(uint32_t deadline_ms)
{
    return (int32_t)(deadline_ms - sdata_clock_ms());
}

uint32_t sdata_clock_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0u;
    }
    return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000L);
}

void sdata_sleep_ms(uint32_t ms)
{
    /* 分段 <= 500ms，避免 POSIX usleep(>= 1000000) 返回 EINVAL */
    while (ms > 0u) {
        uint32_t chunk = (ms > 500u) ? 500u : ms;
        (void)usleep((unsigned int)(chunk * 1000u));
        ms -= chunk;
    }
}

sdata_sock_t sdata_tcp_connect_ipv4(uint32_t ipv4_netorder, uint16_t port, uint32_t timeout_ms)
{
    int s;
    int fl;
    struct sockaddr_in addr;
    struct timeval tv;
    fd_set wfds;
    int err = 0;
    socklen_t elen = sizeof(err);
    int r;

    s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return SDATA_BAD_SOCK;
    if (s >= FD_SETSIZE) {
        close(s);
        return SDATA_BAD_SOCK;
    }
#ifdef SO_NOSIGPIPE
    {
        int one = 1;
        (void)setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    }
#endif

    fl = fcntl(s, F_GETFL, 0);
    if (fl >= 0) (void)fcntl(s, F_SETFL, fl | O_NONBLOCK);

    memset(&addr, 0, sizeof(addr));
#ifdef __QNXNTO__
    addr.sin_len = (unsigned char)sizeof(addr);
#endif
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = ipv4_netorder;

    r = connect(s, (struct sockaddr *)&addr, sizeof(addr));
    if (r == 0) return s;
    if (errno != EINPROGRESS && errno != EAGAIN) {
        close(s);
        return SDATA_BAD_SOCK;
    }

    FD_ZERO(&wfds);
    FD_SET(s, &wfds);
    tv.tv_sec = (time_t)(timeout_ms / 1000u);
    tv.tv_usec = (long)((timeout_ms % 1000u) * 1000u);
    r = select(s + 1, NULL, &wfds, NULL, &tv);
    if (r <= 0) {
        close(s);
        return SDATA_BAD_SOCK;
    }
    if (getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &elen) != 0 || err != 0) {
        close(s);
        return SDATA_BAD_SOCK;
    }
    return s;
}

sdata_sock_t sdata_tcp_connect_loopback(uint16_t port, uint32_t timeout_ms)
{
    return sdata_tcp_connect_ipv4(htonl(INADDR_LOOPBACK), port, timeout_ms);
}

int sdata_tcp_send_all(sdata_sock_t s, const uint8_t *buf, size_t len, uint32_t deadline_ms)
{
    size_t sent = 0u;
    if (s < 0 || s >= FD_SETSIZE || !buf) return -1;
    while (sent < len) {
        int32_t left = left_ms(deadline_ms);
        fd_set wfds;
        struct timeval tv;
        int r;
        ssize_t n;
        int send_flags = 0;
#ifdef MSG_NOSIGNAL
        send_flags = MSG_NOSIGNAL;
#endif
        if (left <= 0) return 0;
        FD_ZERO(&wfds);
        FD_SET(s, &wfds);
        tv.tv_sec = (time_t)(left / 1000);
        tv.tv_usec = (long)((left % 1000) * 1000);
        r = select(s + 1, NULL, &wfds, NULL, &tv);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) return 0;
        n = send(s, buf + sent, len - sent, send_flags);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        sent += (size_t)n;
    }
    return (int)sent;
}

int sdata_tcp_recv_some(sdata_sock_t s, uint8_t *buf, size_t cap, uint32_t deadline_ms)
{
    if (s < 0 || s >= FD_SETSIZE || !buf || cap == 0u) return -1;
    for (;;) {
        int32_t left = left_ms(deadline_ms);
        fd_set rfds;
        struct timeval tv;
        int r;
        ssize_t n;
        if (left <= 0) return 0;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        tv.tv_sec = (time_t)(left / 1000);
        tv.tv_usec = (long)((left % 1000) * 1000);
        r = select(s + 1, &rfds, NULL, NULL, &tv);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) return 0;
        n = recv(s, buf, cap, 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1; /* 对端关闭 */
        return (int)n;
    }
}

void sdata_tcp_close(sdata_sock_t s)
{
    if (s >= 0) {
        (void)shutdown(s, SHUT_RDWR);
        close(s);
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
    pthread_mutex_t *pm;
    if (!m) return -1;
    if (sizeof(pthread_mutex_t) > sizeof(m->opaque)) return -1;
    pm = (pthread_mutex_t *)m->opaque;
    return pthread_mutex_init(pm, NULL) == 0 ? 0 : -1;
}

void sdata_mutex_lock(sdata_mutex_t *m)
{
    if (m) (void)pthread_mutex_lock((pthread_mutex_t *)m->opaque);
}

void sdata_mutex_unlock(sdata_mutex_t *m)
{
    if (m) (void)pthread_mutex_unlock((pthread_mutex_t *)m->opaque);
}

void sdata_mutex_destroy(sdata_mutex_t *m)
{
    if (m) (void)pthread_mutex_destroy((pthread_mutex_t *)m->opaque);
}

int sdata_thread_start(sdata_thread_t *t, sdata_thread_fn fn, void *arg)
{
    pthread_t pt;
    if (!t || !fn || sizeof(pthread_t) > sizeof(t->opaque)) return -1;
    memset(t, 0, sizeof(*t));
    if (pthread_create(&pt, NULL, fn, arg) != 0) return -1;
    memcpy(t->opaque, &pt, sizeof(pt));
    t->active = 1;
    return 0;
}

void sdata_thread_join(sdata_thread_t *t)
{
    pthread_t pt;
    if (!t || !t->active) return;
    memcpy(&pt, t->opaque, sizeof(pt));
    (void)pthread_join(pt, NULL);
    t->active = 0;
}
#endif

int sdata_file_read_all(const char *path, char *buf, size_t cap, size_t *out_len)
{
    FILE *fp;
    size_t n;
    if (!path || !buf || cap == 0u || !out_len) return -1;
    fp = fopen(path, "rb");
    if (!fp) return -1;
    n = fread(buf, 1u, cap - 1u, fp);
    fclose(fp);
    buf[n] = '\0';
    *out_len = n;
    return 0;
}

int sdata_file_write_all(const char *path, const uint8_t *buf, size_t len)
{
    FILE *fp;
    size_t n;
    if (!path || !buf) return -1;
    fp = fopen(path, "wb");
    if (!fp) return -1;
    n = fwrite(buf, 1u, len, fp);
    fclose(fp);
    return (n == len) ? 0 : -1;
}

int sdata_file_append_all(const char *path, const uint8_t *buf, size_t len)
{
    FILE *fp;
    size_t n;
    if (!path || !buf) return -1;
    fp = fopen(path, "ab");
    if (!fp) return -1;
    n = fwrite(buf, 1u, len, fp);
    fclose(fp);
    return (n == len) ? 0 : -1;
}

int sdata_file_exists(const char *path)
{
    if (!path || path[0] == '\0') return 0;
    return access(path, F_OK) == 0 ? 1 : 0;
}

int sdata_mkdir_p(const char *path)
{
    char tmp[512];
    size_t len, i;
    if (!path || path[0] == '\0') return -1;
    len = strlen(path);
    if (len >= sizeof(tmp)) return -1;
    memcpy(tmp, path, len + 1u);
    while (len > 1u && tmp[len - 1u] == '/') {
        tmp[--len] = '\0';
    }
    for (i = 1u; i < len; ++i) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (access(tmp, F_OK) != 0) {
                if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
            }
            tmp[i] = '/';
        }
    }
    if (access(tmp, F_OK) == 0) return 0;
    return (mkdir(tmp, 0755) == 0 || errno == EEXIST) ? 0 : -1;
}

int sdata_file_unlink(const char *path)
{
    if (!path || path[0] == '\0') return -1;
    return unlink(path);
}

void sdata_stdout_write(const char *buf, size_t len)
{
    if (!buf || len == 0u) return;
    {
        ssize_t r = write(1, buf, len);
        (void)r;
    }
}

/* 宿主机 POSIX 平台不支持 QNX 原生 name_open/MsgSend_r，保留默认桩实现 */
int sdata_qnx_chan_supported(void)
{
    return 0;
}

int sdata_qnx_chan_open(sdata_qnx_chan_t *ch, const char *rx_name, const char *tx_name)
{
    (void)rx_name;
    (void)tx_name;
    if (ch) {
        ch->rx_coid = -1;
        ch->tx_coid = -1;
    }
    return -1;
}

int sdata_qnx_chan_send(sdata_qnx_chan_t *ch, const uint8_t *buf, size_t len, uint32_t timeout_ms)
{
    (void)ch; (void)buf; (void)len; (void)timeout_ms;
    return -1;
}

int sdata_qnx_chan_recv(sdata_qnx_chan_t *ch, uint8_t *buf, size_t cap, uint32_t timeout_ms)
{
    (void)ch; (void)buf; (void)cap; (void)timeout_ms;
    return -1;
}

void sdata_qnx_chan_close(sdata_qnx_chan_t *ch)
{
    if (ch) {
        ch->rx_coid = -1;
        ch->tx_coid = -1;
    }
}

int sdata_udp_broadcast_probe(uint32_t bind_ipv4_netorder, uint32_t dst_ipv4_netorder,
                              uint16_t dst_port, const uint8_t *tx, size_t tx_len,
                              sdata_udp_reply_t *out, size_t max_out, uint32_t wait_ms)
{
    int s;
    int one = 1;
    struct sockaddr_in dst;
    uint32_t deadline_ms;
    size_t count = 0u;

    if (!tx || tx_len == 0u || !out || max_out == 0u) return -1;
    s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0 || s >= FD_SETSIZE) {
        if (s >= 0) close(s);
        return -1;
    }

    (void)setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, (socklen_t)sizeof(one));

    if (bind_ipv4_netorder != 0u) {
        struct sockaddr_in local;
        memset(&local, 0, sizeof(local));
#ifdef __QNXNTO__
        local.sin_len = (unsigned char)sizeof(local);
#endif
        local.sin_family = AF_INET;
        local.sin_port = 0u;
        local.sin_addr.s_addr = bind_ipv4_netorder;
        if (bind(s, (struct sockaddr *)&local, (socklen_t)sizeof(local)) != 0) {
            close(s);
            return -1;
        }
    }

    memset(&dst, 0, sizeof(dst));
#ifdef __QNXNTO__
    dst.sin_len = (unsigned char)sizeof(dst);
#endif
    dst.sin_family = AF_INET;
    dst.sin_port = htons(dst_port);
    dst.sin_addr.s_addr = dst_ipv4_netorder;

    if (sendto(s, tx, tx_len, 0, (struct sockaddr *)&dst, (socklen_t)sizeof(dst)) < 0) {
        close(s);
        return -1;
    }

    deadline_ms = sdata_clock_ms() + wait_ms;
    while (count < max_out) {
        int32_t left = left_ms(deadline_ms);
        fd_set rfds;
        struct timeval tv;
        struct sockaddr_in from;
        socklen_t fromlen = (socklen_t)sizeof(from);
        int r;
        ssize_t n;

        if (left <= 0) break;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        tv.tv_sec = (time_t)(left / 1000);
        tv.tv_usec = (long)((left % 1000) * 1000);

        r = select(s + 1, &rfds, NULL, NULL, &tv);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;

        memset(&from, 0, sizeof(from));
        memset(&out[count], 0, sizeof(out[count]));
        n = recvfrom(s, out[count].data, sizeof(out[count].data), 0,
                     (struct sockaddr *)&from, &fromlen);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        out[count].src_ipv4_netorder = from.sin_addr.s_addr;
        out[count].src_port = ntohs(from.sin_port);
        out[count].len = (uint16_t)n;
        ++count;
    }

    close(s);
    return (int)count;
}
