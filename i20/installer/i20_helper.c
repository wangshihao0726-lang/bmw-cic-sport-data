/* Add bounded compatibility checks to the project's USB-only helper.
 * CRC32 checks for accidental mismatches. It does not authenticate a file. */
#define main base_main
#include "sdata_helper.c"
#undef main

static uint32_t update_crc(uint32_t crc, unsigned char octet)
{
    unsigned j;
    crc ^= octet;
    for (j = 0; j < 8u; ++j)
        crc = (crc >> 1) ^ ((crc & 1u) ? 0xedb88320u : 0u);
    return crc;
}

static int check(const char *path, const char *token, int manifest)
{
    const char digits[] = "0123456789abcdef";
    char actual[17];
    uint32_t crc = 0xffffffffu, size = 0u;
    unsigned j, found = 0u;
    qnx_FILE *fp = fopen(path, "rb");
    if (!fp) return 1;
    for (;;) {
        size_t i, count = fread(g_buf_a, 1, sizeof(g_buf_a), fp);
        if (!count) break;
        if (size + count > 131072u || (manifest && (size || count >= sizeof(g_buf_a)))) goto bad;
        for (i = 0; i < count; ++i) {
            unsigned char c = g_buf_a[i];
            /* Compare the combined release's exact manifest bytes, allowing
             * only a pre-existing decimal connector ID. Never modify it. */
            if (manifest && i >= 4u && g_buf_a[i-4] == '<' && g_buf_a[i-3] == 'i' &&
                g_buf_a[i-2] == 'd' && g_buf_a[i-1] == '>') {
                size_t start = i;
                if (found || !is_digit(c)) goto bad;
                found = 1u;
                while (i < count && is_digit(g_buf_a[i])) ++i;
                if (i - start > 3u || i == count || g_buf_a[i] != '<') goto bad;
                --i;
                c = '0';
            }
            crc = update_crc(crc, c);
            ++size;
        }
    }
    if (fclose(fp) != 0 || !size || (manifest && !found)) return 1;
    crc ^= 0xffffffffu;
    for (j = 0; j < 8u; ++j) {
        actual[7u-j] = digits[size & 15u];
        actual[15u-j] = digits[crc & 15u];
        size >>= 4;
        crc >>= 4;
    }
    actual[16] = '\0';
    return str_eq(actual, token) ? 0 : 1;
bad:
    (void)fclose(fp);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc == 4 && str_eq(argv[1], "check")) return check(argv[2], argv[3], 0);
    if (argc == 4 && str_eq(argv[1], "manifest")) return check(argv[2], argv[3], 1);
    return base_main(argc, argv);
}
