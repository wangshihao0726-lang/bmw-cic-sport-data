/* Host only. Evaluate one diagnostic payload against all matching rules.
 * No socket, controller session, installation or vehicle I/O. */
#include <stdio.h>
#include <string.h>
#include "sdata/math_u32.h"
#include "sdata/moip_ro.h"
#include "sdata/telemetry.h"

static const char *const names[SDATA_CH_COUNT] = {
    [SDATA_CH_WT] = "WT", [SDATA_CH_OIL] = "OIL", [SDATA_CH_RPM] = "RPM",
    [SDATA_CH_THR] = "THR", [SDATA_CH_GEAR] = "GEAR", [SDATA_CH_SPD] = "SPD",
    [SDATA_CH_VOLT] = "VOLT", [SDATA_CH_FUEL] = "FUEL"
};

int main(int argc, char **argv)
{
    uint8_t req[SDATA_PID_MAX_REQ], rsp[SDATA_DIAG_MAX_RSP], vendor, ecu;
    size_t req_len, rsp_len;
    sdata_pid_map_t map;
    unsigned i, matched = 0;
    if (argc != 6 || sdata_parse_hex_u8(argv[3], &ecu) ||
        sdata_parse_hex_bytes(argv[4], req, sizeof(req), &req_len) ||
        sdata_parse_hex_bytes(argv[5], rsp, sizeof(rsp), &rsp_len)) {
        fputs("Expected map, vendor, ECU byte and two hex payloads.\n", stderr);
        return 2;
    }
    if (!strcmp(argv[2], "siemens")) vendor = SDATA_DME_VENDOR_SIEMENS;
    else if (!strcmp(argv[2], "bosch")) vendor = SDATA_DME_VENDOR_BOSCH;
    else if (!strcmp(argv[2], "unknown")) vendor = SDATA_DME_VENDOR_ANY;
    else return 2;

    if (!strcmp(argv[1], "-")) sdata_pid_map_load_universal_autoprobe(&map);
    else if (sdata_pid_map_load_file(&map, argv[1])) {
        fputs("Cannot read map or no active valid rules. Omit --map for the universal table.\n", stderr);
        return 2;
    }
    printf("rules=%u vendor=%s response_bytes=%zu\n", (unsigned)map.count, argv[2], rsp_len);
    for (i = 0; i < map.count; ++i) {
        const sdata_pid_rule_t *rule = &map.rules[i];
        sdata_telemetry_t telemetry;
        const sdata_channel_val_t *value;
        if (!rule->enabled || rule->ecu != ecu || rule->req_len != req_len ||
            memcmp(rule->req, req, req_len) != 0) continue;
        if (!sdata_pid_rule_vendor_matches(rule, vendor)) {
            printf("SKIP %s rule=%u vendor mismatch\n", names[rule->channel], i);
            continue;
        }
        sdata_telemetry_init(&telemetry, SDATA_DEFAULT_TIMEOUT_MS);
        if (!sdata_pid_decode_and_apply(rule, rsp, rsp_len, &telemetry, 1u)) {
            printf("REJECT %s rule=%u check header, length, offset, filler and range\n",
                   names[rule->channel], i);
            continue;
        }
        value = &telemetry.ch[rule->channel];
        printf("MATCH %s=", names[rule->channel]);
        if (rule->channel == SDATA_CH_GEAR) printf("%s", value->text);
        else printf("%ld", (long)value->value);
        printf(" rule=%u offset=%u", i, (unsigned)rule->offset);
        if (rule->channel == SDATA_CH_VOLT || rule->channel == SDATA_CH_FUEL)
            printf(" (%.1f %s)", value->value / 10.0, rule->channel == SDATA_CH_VOLT ? "V" : "L");
        putchar('\n');
        ++matched;
    }
    if (!matched) puts("No matching value.");
    return matched ? 0 : 1;
}
