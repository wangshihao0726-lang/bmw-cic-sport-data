/*
 * BMW CIC Sport Data - Lightweight USB helper tool (QNX 6.3.2 SH-4 & host).
 *
 * Deployed ONLY on the glovebox USB drive (copied to /tmp/sdata_helper at
 * install/uninstall time). Zero NOR Flash / internal HDD footprint.
 *
 * Subcommands:
 *   ping                   Print SDATA_HELPER_OK and exit 0 (self-test).
 *   verify <fileA> <fileB> Byte-for-byte compare; exit 0 iff both are
 *                          readable, non-empty, and identical.
 *   sysreboot [delay_sec]  sync -> sleep(delay) -> sync -> sysmgr_reboot().
 *                          Delay defaults to 3s and is clamped to 0..10s.
 *                          On non-QNX hosts, prints HOST_DRY_RUN_SYSREBOOT
 *                          and exits 0 without rebooting.
 */
#include <stddef.h>
#include <stdint.h>

#ifdef __QNXNTO__
typedef struct qnx_file qnx_FILE;

extern qnx_FILE *fopen(const char *path, const char *mode);
extern size_t fread(void *ptr, size_t size, size_t nmemb, qnx_FILE *stream);
extern int fclose(qnx_FILE *stream);
extern int write(int fd, const void *buf, size_t count);
extern unsigned int sleep(unsigned int seconds);
extern void sync(void);
extern int sysmgr_reboot(void);
#else
#include <stdio.h>
#include <unistd.h>
typedef FILE qnx_FILE;
#endif

static unsigned char g_buf_a[4096];
static unsigned char g_buf_b[4096];

static int str_eq(const char *a, const char *b)
{
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return 0;
        }
        i++;
    }
    return a[i] == b[i];
}

static void write_str(const char *s)
{
    size_t len = 0;
    while (s[len] != '\0') {
        len++;
    }
    if (len > 0) {
        int ignored = write(1, s, len);
        (void)ignored;
    }
}

static unsigned int parse_delay_sec(const char *s)
{
    unsigned int val = 0;
    size_t i = 0;
    if (s == NULL || s[0] == '\0') {
        return 3U;
    }
    while (s[i] != '\0') {
        char ch = s[i];
        if (ch < '0' || ch > '9') {
            return 3U;
        }
        if (val <= 10U) {
            val = val * 10U + (unsigned int)(ch - '0');
        }
        i++;
    }
    if (val > 10U) {
        val = 10U;
    }
    return val;
}

static int cmd_verify(const char *path_a, const char *path_b)
{
    qnx_FILE *fa = NULL;
    qnx_FILE *fb = NULL;
    int saw_bytes = 0;

    fa = fopen(path_a, "rb");
    if (fa == NULL) {
        return 1;
    }
    fb = fopen(path_b, "rb");
    if (fb == NULL) {
        (void)fclose(fa);
        return 1;
    }

    for (;;) {
        size_t na = fread(g_buf_a, 1, sizeof(g_buf_a), fa);
        size_t nb = fread(g_buf_b, 1, sizeof(g_buf_b), fb);
        size_t i;

        if (na != nb) {
            (void)fclose(fa);
            (void)fclose(fb);
            return 1;
        }
        if (na == 0) {
            break;
        }
        saw_bytes = 1;
        for (i = 0; i < na; i++) {
            if (g_buf_a[i] != g_buf_b[i]) {
                (void)fclose(fa);
                (void)fclose(fb);
                return 1;
            }
        }
    }

    (void)fclose(fa);
    (void)fclose(fb);
    return saw_bytes ? 0 : 1;
}

static int cmd_sysreboot(unsigned int delay_sec)
{
#ifdef __QNXNTO__
    write_str("SDATA_HELPER: sysreboot\n");
    sync();
    if (delay_sec > 0U) {
        (void)sleep(delay_sec);
    }
    sync();
    (void)sysmgr_reboot();
    (void)sleep(1U);
    return 1;
#else
    (void)delay_sec;
    write_str("SDATA_HELPER: HOST_DRY_RUN_SYSREBOOT\n");
    return 0;
#endif
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        write_str("usage: sdata_helper <ping|verify <a> <b>|sysreboot [0..10]>\n");
        return 2;
    }
    if (str_eq(argv[1], "ping")) {
        write_str("SDATA_HELPER_OK\n");
        return 0;
    }
    if (str_eq(argv[1], "verify")) {
        if (argc != 4) {
            write_str("usage: sdata_helper verify <fileA> <fileB>\n");
            return 2;
        }
        return cmd_verify(argv[2], argv[3]);
    }
    if (str_eq(argv[1], "sysreboot")) {
        unsigned int delay = 3U;
        if (argc >= 3) {
            delay = parse_delay_sec(argv[2]);
        }
        return cmd_sysreboot(delay);
    }
    write_str("usage: sdata_helper <ping|verify <a> <b>|sysreboot [0..10]>\n");
    return 2;
}
