/*
 * 严格只读 MOIP 1.2 (TCP 127.0.0.1:10200) 与 B0909 GMTP v1 (CSA 127.0.0.1:10223) 双协议诊断传输层实现。
 * 协议帧格式与实车固件 (B0909 CicHighAsnSecond / HmiMain) 及后期 MOIP 1.2 一致，但白名单严格只读，
 * 永久拒绝 0x14 (ClearDTC) 及所有写入/安全/复位/刷写服务。
 */
#include "sdata/moip_ro.h"
#include <string.h>

static int32_t time_left_ms(uint32_t deadline_ms)
{
    return (int32_t)(deadline_ms - sdata_clock_ms());
}

/* ---- 严格只读服务白名单 --------------------------------------------------- */

int sdata_diag_allowed(const uint8_t *req, size_t size)
{
    if (!req || size == 0u || size > SDATA_DIAG_MAX_REQ) return 0;
    switch (req[0]) {
    case 0x1au: /* KWP readEcuIdentification */
        return size == 2u;
    case 0x21u: /* KWP readDataByLocalIdentifier */
        return size == 2u;
    case 0x22u: /* UDS/KWP readDataByIdentifier (一个或多个 2 字节 DID) */
        return size >= 3u && ((size & 1u) == 1u);
    case 0x2cu:
        /* KWP DDE/DME 实时值: 2C 10 <id16>... (最多 16 个 16-bit ID，只读) */
        if (size >= 4u && req[1] == 0x10u) {
            return (((size - 2u) & 1u) == 0u) && size <= (2u + 2u * 16u);
        }
        /* UDS 动态 DID，仅允许 F2xx / F3xx RAM 定义或清理 */
        if (size < 4u || (req[2] != 0xf2u && req[2] != 0xf3u)) return 0;
        if (req[1] == 0x03u) return size == 4u;
        if (req[1] == 0x01u) return size >= 8u && (((size - 4u) & 3u) == 0u);
        return 0;
    case 0x3eu: /* TesterPresent */
        return size == 2u &&
               (req[1] == 0x00u || req[1] == 0x80u || req[1] == 0x01u || req[1] == 0x02u);
    default:
        /* 严格拒绝 0x14 (ClearDTC)、0x10/0x11/0x27/0x2E/0x2F/0x30/0x31/0x34-0x37/0x3B/0x85 等 */
        return 0;
    }
}

int sdata_ecu_addr_allowed(uint8_t target)
{
    /* 禁止 BMW 功能广播地址 0xDF 与通用广播地址 0xFF，防全车 ECU 并发回包风暴 */
    if (target == 0xdfu || target == 0xffu) return 0;
    return 1;
}

/* ---- 组帧与解帧（纯函数，无 I/O） ---------------------------------------- */

/* MSS60 uses a volatile KWP measurement block. A file-supplied PID or a
 * generic probe must never be able to configure it. Only the three fixed
 * two-byte sensors and reset of that block on the identified DME qualify. */
static int allowed_in_session(const sdata_moip_t *m, uint8_t target,
                              const uint8_t *req, size_t size)
{
    if (sdata_diag_allowed(req, size)) return 1;
    if (!m || !m->mss60_confirmed || target != 0x12u || !req ||
        (size != 3u && size != 8u) || req[0] != 0x2cu || req[1] != 0xf0u) return 0;
    if (size == 3u) return req[2] == 0x04u;
    return req[2] == 0x02u && req[3] == 1u && req[4] == 2u && req[5] == 0x58u &&
           (req[6] == 0x00u || req[6] == 0x02u || req[6] == 0x1cu) && req[7] == 1u;
}

static int build_request(const sdata_moip_t *m, uint8_t *out, size_t cap,
                             uint8_t tester, uint8_t target,
                             const uint8_t *req, size_t size)
{
    size_t k = 14u + size;
    if (!out || !req || size == 0u || target == tester || k > cap || k > 0xffffu) {
        return -1;
    }
    if (!sdata_ecu_addr_allowed(target)) {
        return -1;
    }
    if (!allowed_in_session(m, target, req, size)) {
        return -1;
    }
    out[0]  = (uint8_t)((k >> 8) & 0xffu);
    out[1]  = (uint8_t)(k & 0xffu);
    out[2]  = 0x02u;
    out[3]  = 0xdbu;
    out[4]  = 0x00u;
    out[5]  = 0x00u;
    out[6]  = 0x06u;
    out[7]  = tester;
    out[8]  = 0x00u;
    out[9]  = 0x50u;
    out[10] = 0x00u;
    out[11] = 0x00u;
    out[12] = tester;
    out[13] = target;
    memcpy(out + 14, req, size);
    return (int)k;
}

int sdata_moip_build_request(uint8_t *out, size_t cap, uint8_t tester, uint8_t target,
                             const uint8_t *req, size_t size)
{
    return build_request(NULL, out, cap, tester, target, req, size);
}

int sdata_moip_parse(const uint8_t *b, size_t len,
                     uint8_t tester, sdata_moip_event_t *ev)
{
    size_t i;
    uint16_t frame_len;
    if (!b || !ev || len < 4u) return -1;
    memset(ev, 0, sizeof(*ev));
    frame_len = (uint16_t)(((uint16_t)b[0] << 8) | (uint16_t)b[1]);
    if (frame_len != len) return -1;

    /* 版本协商帧: 0008 06DB <maj16> <min16> */
    if (b[2] == 0x06u) {
        if (len != 8u || b[3] != 0xdbu) return -1;
        ev->type = SDATA_MOIP_EV_VERSION;
        ev->a = ((int)b[4] << 8) | (int)b[5];
        ev->b = ((int)b[6] << 8) | (int)b[7];
        return 0;
    }

    /* B0909 GMTP v1 逻辑 DeviceID: 0006 04DB <dev16> */
    if (b[2] == 0x04u && b[3] == 0xdbu && len == 6u) {
        ev->type = SDATA_MOIP_EV_DEVICE_ID;
        ev->a = ((int)b[4] << 8) | (int)b[5];
        ev->b = 0;
        return 0;
    }

    /* B0909 GMTP v1 Real DeviceID: 0006 0BDB <real16> */
    if (b[2] == 0x0bu && b[3] == 0xdbu && len == 6u) {
        ev->type = SDATA_MOIP_EV_DEVICE_ID;
        ev->a = ((int)b[4] << 8) | (int)b[5];
        ev->b = 1;
        return 0;
    }

    /* B0909 GMTP v1 心跳: 0004 05xx (00=REQ, 01=RESP) */
    if (b[2] == 0x05u && len == 4u) {
        ev->type = SDATA_MOIP_EV_HEARTBEAT;
        ev->a = (int)b[3];
        return 0;
    }

    /* B0909 GMTP v1 通信状态: 0004 0Axx (01=OK, 00=NOTOK) */
    if (b[2] == 0x0au && len == 4u) {
        ev->type = SDATA_MOIP_EV_STATUS;
        if (b[3] == 0x01u) ev->a = 1;
        else if (b[3] == 0x00u) ev->a = 0;
        else ev->a = -1;
        return 0;
    }

    /* B0909 GMTP v1 扩展注册表: len 0701 <nNew16> <nInv16> [new*4B] [inv*4B] */
    if (b[2] == 0x07u && b[3] == 0x01u && len >= 8u) {
        uint16_t n_new = (uint16_t)(((uint16_t)b[4] << 8) | (uint16_t)b[5]);
        uint16_t n_inv = (uint16_t)(((uint16_t)b[6] << 8) | (uint16_t)b[7]);
        size_t payload = len - 8u;
        int in_new = 0;
        int in_inv = 0;
        uint32_t k;

        if ((payload & 3u) != 0u || ((uint32_t)n_new + (uint32_t)n_inv) != (payload >> 2)) {
            return -1;
        }
        for (k = 0u; k < (uint32_t)n_new; ++k) {
            size_t off = 8u + (size_t)(k << 2);
            if (b[off + 2u] == 0x06u && b[off + 3u] == tester) {
                in_new = 1;
                break;
            }
        }
        for (k = 0u; k < (uint32_t)n_inv; ++k) {
            size_t off = 8u + (size_t)(((uint32_t)n_new + k) << 2);
            if (b[off + 2u] == 0x06u && b[off + 3u] == tester) {
                in_inv = 1;
                break;
            }
        }
        ev->type = SDATA_MOIP_EV_REGISTRY;
        ev->a = 2; /* 2=GMTP 扩展注册表格式 */
        ev->b = in_new ? 1 : (in_inv ? -1 : 0);
        return 0;
    }

    /* MOIP 1.2 网络状态帧: 0004 03xx (04=on, 05/02=off) */
    if (b[2] == 0x03u && len == 4u) {
        ev->type = SDATA_MOIP_EV_STATUS;
        if (b[3] == 0x04u) ev->a = 1;
        else if (b[3] == 0x05u || b[3] == 0x02u) ev->a = 0;
        else ev->a = -1;
        return 0;
    }

    /* FBlock 帧: len 02<DB|00|01> <src_dev16> ... (B0909 实车回包为 02 00) */
    if (b[2] != 0x02u || (b[3] != 0xdbu && b[3] != 0x00u && b[3] != 0x01u) || len < 12u) {
        ev->type = SDATA_MOIP_EV_OTHER;
        return 0;
    }

    /* MOIP 1.2 注册表快照/变更: FBlock=02, Fkt=0A01(snapshot)/0A00(change), OpType=0C, PayloadLen=00,
     * 快照: [DevID_hi, DevID_lo, FBlock, Inst]*N (偏移 12 开始, 4B/条)
     * 变更: <change> [DevID_hi, DevID_lo, FBlock, Inst]*N (偏移 12 为 change, 偏移 13 开始, 4B/条; change=2 为删除) */
    if (b[6] == 0x02u && b[7] == 0x00u && b[8] == 0x0au &&
        (b[9] == 0x01u || b[9] == 0x00u) && b[10] == 0x0cu && b[11] == 0x00u) {
        if (b[9] == 0x01u) {
            int found = 0;
            if (len < 12u || (((len - 12u) & 3u) != 0u)) {
                return -1;
            }
            for (i = 12u; i + 3u < len; i += 4u) {
                if (b[i + 2u] == 0x06u && b[i + 3u] == tester) {
                    found = 1;
                    break;
                }
            }
            ev->type = SDATA_MOIP_EV_REGISTRY;
            ev->a = 0; /* 0=完整快照 */
            ev->b = found;
            return 0;
        } else {
            uint8_t change;
            int found = 0;
            if (len < 13u || (((len - 13u) & 3u) != 0u)) {
                return -1;
            }
            change = b[12];
            for (i = 13u; i + 3u < len; i += 4u) {
                if (b[i + 2u] == 0x06u && b[i + 3u] == tester) {
                    found = 1;
                    break;
                }
            }
            ev->type = SDATA_MOIP_EV_REGISTRY;
            ev->a = 1; /* 1=增量变更 */
            if (found) {
                ev->b = (change == 0x02u) ? -1 : 1;
            } else {
                ev->b = 0;
            }
            return 0;
        }
    }

    /* 诊断应答/状态/错误: FBlock=06, Inst=tester, Fkt=0050 */
    if (b[6] == 0x06u && b[7] == tester && b[8] == 0x00u && b[9] == 0x50u) {
        uint8_t op = b[10];
        /* B0909 Async Close Msg (flags == 0x12) 忽略 */
        if (b[11] == 0x12u) {
            ev->type = SDATA_MOIP_EV_OTHER;
            return 0;
        }
        if (op == 0x0cu || op == 0x0du) {
            size_t payload_len;
            if (len < 15u) return -1;
            payload_len = len - 14u;
            if (payload_len > SDATA_DIAG_MAX_RSP) return -1;
            ev->type = SDATA_MOIP_EV_DIAG;
            ev->frame.source = b[12];
            ev->frame.target = b[13];
            ev->frame.size = (uint16_t)payload_len;
            memcpy(ev->frame.bytes, b + 14, payload_len);
            return 0;
        }
        if (op == 0x0bu || op == 0x0au) {
            ev->type = SDATA_MOIP_EV_PROCESSING;
            return 0;
        }
        if (op == 0x0fu) {
            ev->type = SDATA_MOIP_EV_ERROR;
            ev->a = (len > 12u) ? (int)b[12] : 0xff;
            ev->b = (len > 13u) ? (int)b[13] : 0;
            return 0;
        }
        if (op == 0x09u) {
            ev->type = SDATA_MOIP_EV_ERROR;
            ev->a = 0x09;
            ev->b = (len > 12u) ? (int)b[12] : 0;
            return 0;
        }
    }

    ev->type = SDATA_MOIP_EV_OTHER;
    return 0;
}

size_t sdata_moip_extract_testers(const uint8_t *b, size_t len,
                                  uint8_t *out, size_t cap)
{
    size_t i, j, count = 0u;
    uint16_t frame_len;
    if (!b || !out || cap == 0u || len < 8u) return 0u;
    frame_len = (uint16_t)(((uint16_t)b[0] << 8) | (uint16_t)b[1]);
    if (frame_len != len) return 0u;

    /* B0909 GMTP v1 扩展注册表: len 0701 <nNew16> <nInv16> [new*4B] [inv*4B] */
    if (b[2] == 0x07u && b[3] == 0x01u) {
        uint16_t n_new = (uint16_t)(((uint16_t)b[4] << 8) | (uint16_t)b[5]);
        uint16_t n_inv = (uint16_t)(((uint16_t)b[6] << 8) | (uint16_t)b[7]);
        size_t payload = len - 8u;
        uint32_t k;
        if ((payload & 3u) != 0u || ((uint32_t)n_new + (uint32_t)n_inv) != (payload >> 2)) {
            return 0u;
        }
        for (k = 0u; k < (uint32_t)n_new && count < cap; ++k) {
            size_t off = 8u + (size_t)(k << 2);
            if (b[off + 2u] == 0x06u) {
                uint8_t inst = b[off + 3u];
                int dup = 0;
                for (j = 0u; j < count; ++j) {
                    if (out[j] == inst) {
                        dup = 1;
                        break;
                    }
                }
                if (!dup) out[count++] = inst;
            }
        }
        return count;
    }

    if (len < 12u) return 0u;
    if (b[2] != 0x02u || (b[3] != 0xdbu && b[3] != 0x00u && b[3] != 0x01u)) return 0u;
    if (b[6] != 0x02u || b[7] != 0x00u || b[8] != 0x0au ||
        (b[9] != 0x01u && b[9] != 0x00u) || b[10] != 0x0cu || b[11] != 0x00u) {
        return 0u;
    }
    if (b[9] == 0x01u) {
        if (len < 12u || (((len - 12u) & 3u) != 0u)) return 0u;
        for (i = 12u; i + 3u < len && count < cap; i += 4u) {
            if (b[i + 2u] == 0x06u) {
                uint8_t inst = b[i + 3u];
                int dup = 0;
                for (j = 0u; j < count; ++j) {
                    if (out[j] == inst) {
                        dup = 1;
                        break;
                    }
                }
                if (!dup) out[count++] = inst;
            }
        }
    } else {
        if (len < 13u || (((len - 13u) & 3u) != 0u)) return 0u;
        if (b[12] == 0x02u) return 0u; /* 删除通知不含新增项 */
        for (i = 13u; i + 3u < len && count < cap; i += 4u) {
            if (b[i + 2u] == 0x06u) {
                uint8_t inst = b[i + 3u];
                int dup = 0;
                for (j = 0u; j < count; ++j) {
                    if (out[j] == inst) {
                        dup = 1;
                        break;
                    }
                }
                if (!dup) out[count++] = inst;
            }
        }
    }
    return count;
}

static void add_reg_tester(sdata_moip_t *m, uint8_t inst)
{
    size_t j;
    for (j = 0u; j < (size_t)m->reg_tester_count; ++j) {
        if (m->reg_testers[j] == inst) return;
    }
    if ((size_t)m->reg_tester_count < sizeof(m->reg_testers)) {
        m->reg_testers[m->reg_tester_count++] = inst;
    }
}

static void remove_reg_tester(sdata_moip_t *m, uint8_t inst)
{
    size_t j, k;
    for (j = 0u; j < (size_t)m->reg_tester_count; ++j) {
        if (m->reg_testers[j] == inst) {
            for (k = j; k + 1u < (size_t)m->reg_tester_count; ++k) {
                m->reg_testers[k] = m->reg_testers[k + 1u];
            }
            --m->reg_tester_count;
            m->reg_testers[m->reg_tester_count] = 0u;
            return;
        }
    }
}

static void upsert_reg_entry(sdata_moip_t *m, uint16_t dev_id, uint8_t fblk, uint8_t inst)
{
    uint16_t idx;
    for (idx = 0u; idx < m->reg_entry_count; ++idx) {
        if (m->reg_entries[idx].device_id == dev_id &&
            m->reg_entries[idx].fblock == fblk &&
            m->reg_entries[idx].inst == inst) {
            return;
        }
    }
    if (m->reg_entry_count < SDATA_MOIP_MAX_REG_ENTRIES) {
        m->reg_entries[m->reg_entry_count].device_id = dev_id;
        m->reg_entries[m->reg_entry_count].fblock    = fblk;
        m->reg_entries[m->reg_entry_count].inst      = inst;
        ++m->reg_entry_count;
    }
}

static void remove_reg_entry(sdata_moip_t *m, uint8_t fblk, uint8_t inst)
{
    uint16_t idx, w;
    for (idx = 0u; idx < m->reg_entry_count; ++idx) {
        if (m->reg_entries[idx].fblock == fblk && m->reg_entries[idx].inst == inst) {
            for (w = idx; (uint32_t)w + 1u < (uint32_t)m->reg_entry_count; ++w) {
                m->reg_entries[w] = m->reg_entries[w + 1u];
            }
            --m->reg_entry_count;
            break;
        }
    }
}

static void record_testers(sdata_moip_t *m, const uint8_t *b, size_t len, int is_snapshot)
{
    uint8_t found[32];
    size_t n, i;
    if (b && b[2] == 0x02u && len >= 13u && b[8] == 0x0au && b[9] == 0x00u &&
        (((len - 13u) & 3u) == 0u)) {
        uint8_t change = b[12];
        if (change == 0x02u) {
            for (i = 13u; i + 3u < len; i += 4u) {
                if (b[i + 2u] == 0x06u) {
                    remove_reg_tester(m, b[i + 3u]);
                    remove_reg_entry(m, 0x06u, b[i + 3u]);
                }
            }
            return;
        }
        if (change == 0x00u || change == 0x01u) {
            m->reg_tester_count = 0u;
            memset(m->reg_testers, 0, sizeof(m->reg_testers));
            m->reg_entry_count = 0u;
        }
        for (i = 13u; i + 3u < len; i += 4u) {
            if (b[i + 2u] == 0x06u) {
                uint16_t dev_id = (uint16_t)(((uint16_t)b[i] << 8) | (uint16_t)b[i + 1u]);
                upsert_reg_entry(m, dev_id, 0x06u, b[i + 3u]);
            }
        }
    } else if (b && b[2] == 0x02u && len >= 12u && b[8] == 0x0au && b[9] == 0x01u &&
               (((len - 12u) & 3u) == 0u)) {
        if (is_snapshot) {
            m->reg_entry_count = 0u;
        }
        for (i = 12u; i + 3u < len; i += 4u) {
            if (b[i + 2u] == 0x06u) {
                uint16_t dev_id = (uint16_t)(((uint16_t)b[i] << 8) | (uint16_t)b[i + 1u]);
                upsert_reg_entry(m, dev_id, 0x06u, b[i + 3u]);
            }
        }
    }
    n = sdata_moip_extract_testers(b, len, found, sizeof(found));
    if (is_snapshot) {
        m->reg_tester_count = 0u;
        memset(m->reg_testers, 0, sizeof(m->reg_testers));
    }
    for (i = 0u; i < n; ++i) {
        add_reg_tester(m, found[i]);
    }
}

uint16_t sdata_moip_find_tester_dev_id(const sdata_moip_t *m, uint8_t tester)
{
    uint16_t idx;
    if (!m) return 0u;
    for (idx = 0u; idx < m->reg_entry_count; ++idx) {
        if (m->reg_entries[idx].fblock == 0x06u &&
            m->reg_entries[idx].inst == tester &&
            m->reg_entries[idx].device_id != 0u) {
            return m->reg_entries[idx].device_id;
        }
    }
    return 0u;
}

static uint8_t pick_preferred_tester_from_reg(const uint8_t *reg, uint8_t cnt)
{
    static const uint8_t k_pref[5] = { 0xf7u, 0xfau, 0xf4u, 0xf0u, 0xf2u };
    unsigned k;
    uint8_t j;
    if (!reg || cnt == 0u) return 0u;
    for (k = 0u; k < 5u; ++k) {
        for (j = 0u; j < cnt; ++j) {
            if (reg[j] == k_pref[k]) return reg[j];
        }
    }
    for (j = 0u; j < cnt; ++j) {
        if (reg[j] >= 0xe0u && reg[j] <= 0xfeu) return reg[j];
    }
    return 0u;
}

static void record_gmtp_entries(sdata_moip_t *m, const uint8_t *b, size_t len, int is_snapshot)
{
    uint16_t n_new, n_inv;
    size_t payload;
    uint32_t k;

    if (!m || !b || len < 8u || b[2] != 0x07u || b[3] != 0x01u) return;
    n_new = (uint16_t)(((uint16_t)b[4] << 8) | (uint16_t)b[5]);
    n_inv = (uint16_t)(((uint16_t)b[6] << 8) | (uint16_t)b[7]);
    payload = len - 8u;
    if ((payload & 3u) != 0u || ((uint32_t)n_new + (uint32_t)n_inv) != (payload >> 2)) {
        return;
    }

    if (is_snapshot) {
        m->reg_entry_count = 0u;
        m->reg_tester_count = 0u;
        memset(m->reg_testers, 0, sizeof(m->reg_testers));
    } else {
        /* 增量变更：先处理注销项 */
        for (k = 0u; k < (uint32_t)n_inv; ++k) {
            size_t off = 8u + (size_t)(((uint32_t)n_new + k) << 2);
            uint8_t fblk = b[off + 2u];
            uint8_t inst = b[off + 3u];
            uint16_t idx, w;
            if (fblk == 0x06u) remove_reg_tester(m, inst);
            for (idx = 0u; idx < m->reg_entry_count; ++idx) {
                if (m->reg_entries[idx].fblock == fblk && m->reg_entries[idx].inst == inst) {
                    for (w = idx; (uint32_t)w + 1u < (uint32_t)m->reg_entry_count; ++w) {
                        m->reg_entries[w].device_id = m->reg_entries[w + 1u].device_id;
                        m->reg_entries[w].fblock    = m->reg_entries[w + 1u].fblock;
                        m->reg_entries[w].inst      = m->reg_entries[w + 1u].inst;
                    }
                    --m->reg_entry_count;
                    break;
                }
            }
        }
    }

    for (k = 0u; k < (uint32_t)n_new; ++k) {
        size_t off = 8u + (size_t)(k << 2);
        uint16_t dev_id = (uint16_t)(((uint16_t)b[off] << 8) | (uint16_t)b[off + 1u]);
        uint8_t fblk = b[off + 2u];
        uint8_t inst = b[off + 3u];
        uint16_t idx;
        int exists = 0;

        if (fblk == 0x06u) add_reg_tester(m, inst);
        for (idx = 0u; idx < m->reg_entry_count; ++idx) {
            if (m->reg_entries[idx].device_id == dev_id &&
                m->reg_entries[idx].fblock == fblk &&
                m->reg_entries[idx].inst == inst) {
                exists = 1;
                break;
            }
        }
        if (!exists && m->reg_entry_count < SDATA_MOIP_MAX_REG_ENTRIES) {
            m->reg_entries[m->reg_entry_count].device_id = dev_id;
            m->reg_entries[m->reg_entry_count].fblock    = fblk;
            m->reg_entries[m->reg_entry_count].inst      = inst;
            ++m->reg_entry_count;
        }
    }
}

static void record_raw_trace(sdata_moip_t *m, const uint8_t *b, size_t len)
{
    sdata_moip_raw_trace_t *tr;
    size_t save_n;
    if (!m || !b || len == 0u) return;
    if (m->raw_trace_count >= SDATA_MOIP_MAX_RAW_TRACES) return;
    tr = &m->raw_traces[m->raw_trace_count++];
    tr->total_len = (len > 0xffffu) ? 0xffffu : (uint16_t)len;
    save_n = (len > SDATA_MOIP_RAW_TRACE_BYTES) ? SDATA_MOIP_RAW_TRACE_BYTES : len;
    tr->saved_len = (uint8_t)save_n;
    memcpy(tr->bytes, b, save_n);
}

static int moip_is_open(const sdata_moip_t *m)
{
    if (!m) return 0;
    if (m->using_qnx_channel) {
        return (m->qnx_ch.rx_coid >= 0 && m->qnx_ch.tx_coid >= 0) ? 1 : 0;
    }
    return (m->sock != SDATA_BAD_SOCK) ? 1 : 0;
}

static int moip_write_frame(sdata_moip_t *m, const uint8_t *buf, size_t len, uint32_t deadline_ms)
{
    int32_t left;
    if (!m || !buf || len == 0u || m->abort_flag) return -1;
    left = time_left_ms(deadline_ms);
    if (left <= 0) return 0;
    if (m->using_qnx_channel) {
        uint32_t to_ms = (left > 500) ? 500u : (uint32_t)left;
        return sdata_qnx_chan_send(&m->qnx_ch, buf, len, to_ms);
    }
    {
        /* 单次写超时上限 500ms，确保异常阻塞时可快速感知 abort_flag */
        uint32_t send_dl = (left > 500) ? (sdata_clock_ms() + 500u) : deadline_ms;
        return sdata_tcp_send_all(m->sock, buf, len, send_dl);
    }
}

static int send_heartbeat_resp(sdata_moip_t *m, uint32_t deadline_ms)
{
    static const uint8_t hb_resp[4] = { 0x00, 0x04, 0x05, 0x01 };
    if (!moip_is_open(m)) return -1;
    if (moip_write_frame(m, hb_resp, sizeof(hb_resp), deadline_ms) <= 0) {
        return -1;
    }
    ++m->hb_replied;
    return 0;
}

/* ---- 内部 I/O 帧接收 ------------------------------------------------------ */

static int read_frame(sdata_moip_t *m, uint8_t *out, size_t cap,
                      size_t *out_len, uint32_t deadline_ms)
{
    if (m->using_qnx_channel) {
        int got;
        if (m->abort_flag) return -1;
        while (!m->abort_flag) {
            int32_t rem = time_left_ms(deadline_ms);
            uint32_t to_ms;
            if (rem <= 0) return 0;
            /* 分段接收（最长 200ms），保证 abort_flag 能及时唤醒退出 */
            to_ms = (rem > 200) ? 200u : (uint32_t)rem;
            got = sdata_qnx_chan_recv(&m->qnx_ch, out, cap, to_ms);
            if (got < 0) return -1;
            if (got > 0) {
                *out_len = (size_t)got;
                return 1;
            }
        }
        return -1;
    }

    for (;;) {
        if (m->abort_flag) return -1;
        if (m->rx_used >= 2u) {
            uint16_t flen = (uint16_t)(((uint16_t)m->rx[0] << 8) | (uint16_t)m->rx[1]);
            if (flen < 4u || flen > cap || flen > SDATA_MOIP_RX_CAP) {
                return -1;
            }
            if (m->rx_used >= flen) {
                memcpy(out, m->rx, flen);
                *out_len = flen;
                if (m->rx_used > flen) {
                    size_t remain = m->rx_used - flen;
                    size_t k;
                    for (k = 0u; k < remain; ++k) {
                        m->rx[k] = m->rx[flen + k];
                    }
                }
                m->rx_used -= flen;
                return 1;
            }
        }
        {
            int32_t rem = time_left_ms(deadline_ms);
            uint32_t slice_dl;
            size_t space = SDATA_MOIP_RX_CAP - m->rx_used;
            int got;
            if (rem <= 0) return 0;
            if (space == 0u) return -1;
            /* TCP select 按 <= 200ms 切片轮询 abort_flag，杜绝关机卡死 */
            slice_dl = (rem > 200) ? (sdata_clock_ms() + 200u) : deadline_ms;
            got = sdata_tcp_recv_some(m->sock, m->rx + m->rx_used, space, slice_dl);
            if (got < 0) return -1;
            if (got == 0) continue;
            m->rx_used += (uint32_t)got;
        }
    }
}

/* ---- 公共会话 API --------------------------------------------------------- */

void sdata_moip_init(sdata_moip_t *m)
{
    if (!m) return;
    memset(m, 0, sizeof(*m));
    m->sock = SDATA_BAD_SOCK;
    m->using_qnx_channel = 0;
    m->qnx_ch.rx_coid = -1;
    m->qnx_ch.tx_coid = -1;
    m->port = (uint16_t)SDATA_MOIP_DEFAULT_PORT;
    m->tester = (uint8_t)SDATA_MOIP_DEFAULT_TESTER;
    m->network = -1;
}

void sdata_moip_request_abort(sdata_moip_t *m)
{
    if (!m) return;
    m->abort_flag = 1;
}

void sdata_moip_clear_abort(sdata_moip_t *m)
{
    if (!m) return;
    m->abort_flag = 0;
}

void sdata_moip_close(sdata_moip_t *m)
{
    if (!m) return;
    m->mss60_confirmed = 0u;
    if (m->using_qnx_channel) {
        sdata_qnx_chan_close(&m->qnx_ch);
        m->using_qnx_channel = 0;
    }
    if (m->sock != SDATA_BAD_SOCK) {
        sdata_tcp_close(m->sock);
        m->sock = SDATA_BAD_SOCK;
    }
    m->registered = 0;
    m->snapshot_seen = 0;
    m->listed = 0;
    m->rx_used = 0u;
    m->network = -1;
}

int sdata_moip_open(sdata_moip_t *m, const sdata_moip_cfg_t *cfg, uint32_t deadline_ms)
{
    static const uint8_t ver_offer[8] = { 0x00, 0x08, 0x06, 0xdb, 0x00, 0x01, 0x00, 0x02 };
    static const uint8_t dev_ready[4] = { 0x00, 0x04, 0x01, 0x09 };
    uint8_t reg_model[8];
    size_t flen = 0u;
    uint16_t port = (cfg && cfg->port) ? cfg->port : (uint16_t)SDATA_MOIP_DEFAULT_PORT;
    uint8_t tester = (cfg && cfg->tester) ? cfg->tester : (uint8_t)SDATA_MOIP_DEFAULT_TESTER;
    uint32_t settle_ms = SDATA_MOIP_DEFAULT_SETTLE_MS;
    int allow_unlisted = (cfg && cfg->allow_unlisted) ? 1 : 0;
    int32_t left;

    /* 严禁在 open 内部清零 abort_flag，防止吞掉外部 core_destroy/mod_shutdown 退出信号 */
    if (!m || m->abort_flag) return -1;
    if (cfg) {
        if (cfg->no_settle) settle_ms = 0u;
        else if (cfg->settle_ms > 0u) settle_ms = cfg->settle_ms;
    }

    sdata_moip_close(m);
    if (m->abort_flag) return -1;
    m->port = port;
    m->tester = tester;
    m->ver_major = 0u;
    m->ver_minor = 0u;
    m->proto_gmtp = 0;
    m->device_id = 0u;
    m->real_device_id = 0u;
    m->tx_dev_id = 0u;
    m->hb_replied = 0u;
    m->reg_tester_count = 0u;
    memset(m->reg_testers, 0, sizeof(m->reg_testers));
    m->reg_entry_count = 0u;
    m->raw_trace_count = 0u;
    m->most_error = 0u;
    m->most_info = 0u;

    left = time_left_ms(deadline_ms);
    if (left <= 0 || m->abort_flag) return -1;

    if (cfg && cfg->use_qnx_channel) {
        const char *rx = cfg->qnx_rx_name ? cfg->qnx_rx_name : "mtp03-out";
        const char *tx = cfg->qnx_tx_name ? cfg->qnx_tx_name : "mtp03-in";
        if (sdata_qnx_chan_open(&m->qnx_ch, rx, tx) != 0) {
            return -1;
        }
        m->using_qnx_channel = 1;
    } else {
        uint32_t conn_to = (left > 1500) ? 1500u : (uint32_t)left;
        m->sock = sdata_tcp_connect_loopback(port, conn_to);
        if (m->sock == SDATA_BAD_SOCK) return -1;
    }

    if (m->abort_flag) {
        sdata_moip_close(m);
        return -1;
    }

    /* 1. 发送版本协商 (1.2，B0909 无害忽略) + DevDeviceRegReady (两代通用) */
    if (moip_write_frame(m, ver_offer, sizeof(ver_offer), deadline_ms) <= 0 ||
        moip_write_frame(m, dev_ready, sizeof(dev_ready), deadline_ms) <= 0) {
        sdata_moip_close(m);
        return -1;
    }

    /* 2. 等待版本回应/DeviceID、网络状态 ON 及注册表快照 */
    while (time_left_ms(deadline_ms) > 0 && !m->abort_flag) {
        sdata_moip_event_t *ev = &m->ev_tmp;
        int rr = read_frame(m, m->frame_buf, sizeof(m->frame_buf), &flen, deadline_ms);
        if (rr < 0) {
            sdata_moip_close(m);
            return -1;
        }
        if (rr == 0) break;
        if (sdata_moip_parse(m->frame_buf, flen, m->tester, ev) != 0) {
            record_raw_trace(m, m->frame_buf, flen);
            continue;
        }

        if (ev->type == SDATA_MOIP_EV_VERSION) {
            m->ver_major = (uint8_t)ev->a;
            m->ver_minor = (uint8_t)ev->b;
            if (ev->a != 1) {
                sdata_moip_close(m);
                return -1;
            }
        } else if (ev->type == SDATA_MOIP_EV_DEVICE_ID) {
            m->proto_gmtp = 1;
            if (ev->b == 0) m->device_id = (uint16_t)ev->a;
            else m->real_device_id = (uint16_t)ev->a;
        } else if (ev->type == SDATA_MOIP_EV_HEARTBEAT) {
            m->proto_gmtp = 1;
            if (ev->a == 0 && send_heartbeat_resp(m, deadline_ms) != 0) {
                sdata_moip_close(m);
                return -1;
            }
        } else if (ev->type == SDATA_MOIP_EV_STATUS) {
            if (m->frame_buf[2] == 0x0au) m->proto_gmtp = 1;
            if (ev->a == 0 || ev->a == 1) {
                m->network = ev->a;
            }
        } else if (ev->type == SDATA_MOIP_EV_REGISTRY) {
            if (ev->a == 2) {
                /* B0909 GMTP v1 扩展注册表 (07 01) */
                m->proto_gmtp = 1;
                if (!m->snapshot_seen) {
                    m->snapshot_seen = 1;
                    record_gmtp_entries(m, m->frame_buf, flen, 1);
                    m->listed = (ev->b == 1) ? 1 : 0;
                    if (m->network == -1) m->network = 1;
                } else {
                    record_gmtp_entries(m, m->frame_buf, flen, 0);
                    if (ev->b == 1) m->listed = 1;
                    else if (ev->b == -1) m->listed = 0;
                }
            } else if (ev->a == 0) {
                /* MOIP 1.2 完整注册表快照 (0A 01) */
                m->snapshot_seen = 1;
                record_testers(m, m->frame_buf, flen, 1);
                m->listed = ev->b;
            } else {
                /* MOIP 1.2 增量注册表变更 (0A 00)：仅当显式删除本机 (ev->b == -1) 才清零 listed */
                record_testers(m, m->frame_buf, flen, 0);
                if (ev->b == 1) m->listed = 1;
                else if (ev->b == -1) m->listed = 0;
            }
        } else if (ev->type == SDATA_MOIP_EV_OTHER) {
            record_raw_trace(m, m->frame_buf, flen);
        }

        if (m->snapshot_seen && m->network == 1) {
            break;
        }
    }

    if (m->abort_flag) {
        sdata_moip_close(m);
        return -1;
    }
    if (m->network != 1) {
        sdata_moip_close(m);
        return -2;
    }
    if (!m->snapshot_seen) {
        sdata_moip_close(m);
        return -1;
    }
    if (!m->listed && cfg && cfg->auto_pick_preferred && m->reg_tester_count > 0u) {
        uint8_t picked = pick_preferred_tester_from_reg(m->reg_testers, m->reg_tester_count);
        if (picked != 0u) {
            m->tester = picked;
            m->listed = 1;
        }
    }
    if (!m->listed && !allow_unlisted) {
        sdata_moip_close(m);
        return -3;
    }

    /* 3. 注册诊断模型 06/<tester>: 0008 0100 0506 <tester> <DB|00> */
    reg_model[0] = 0x00;
    reg_model[1] = 0x08;
    reg_model[2] = 0x01;
    reg_model[3] = 0x00;
    reg_model[4] = 0x05;
    reg_model[5] = 0x06;
    reg_model[6] = m->tester;
    reg_model[7] = m->proto_gmtp ? 0xdbu : 0x00u;

    if (moip_write_frame(m, reg_model, sizeof(reg_model), deadline_ms) <= 0) {
        sdata_moip_close(m);
        return -1;
    }
    m->registered = 1;

    /* 4. 稳定窗口：持续消耗事件、自动应答心跳并监测断网/注销 */
    if (settle_ms > 0u) {
        uint32_t settle_end = sdata_clock_ms() + settle_ms;
        if (time_left_ms(deadline_ms) < (int32_t)settle_ms) {
            settle_end = deadline_ms;
        }
        while (time_left_ms(settle_end) > 0 && !m->abort_flag) {
            sdata_moip_event_t *ev = &m->ev_tmp;
            int rr = read_frame(m, m->frame_buf, sizeof(m->frame_buf), &flen, settle_end);
            if (rr < 0) {
                sdata_moip_close(m);
                return -1;
            }
            if (rr == 0) break;
            if (sdata_moip_parse(m->frame_buf, flen, m->tester, ev) != 0) {
                record_raw_trace(m, m->frame_buf, flen);
                continue;
            }
            if (ev->type == SDATA_MOIP_EV_HEARTBEAT) {
                m->proto_gmtp = 1;
                if (ev->a == 0 && send_heartbeat_resp(m, settle_end) != 0) {
                    sdata_moip_close(m);
                    return -1;
                }
                continue;
            }
            if (ev->type == SDATA_MOIP_EV_STATUS && ev->a == 0) {
                m->network = 0;
                sdata_moip_close(m);
                return -2;
            }
            if (ev->type == SDATA_MOIP_EV_REGISTRY) {
                uint16_t keep_dev = m->registered ? sdata_moip_find_tester_dev_id(m, m->tester) : 0u;
                if (ev->a == 2) {
                    record_gmtp_entries(m, m->frame_buf, flen, 0);
                    /* 对齐 cic-plugin-framework 093e7a7：增量注销可能是上一会话关闭的延迟通知，仅更新 listed 不断链 */
                    if (ev->b == -1) {
                        m->listed = 0;
                        if (keep_dev != 0u) upsert_reg_entry(m, keep_dev, 0x06u, m->tester);
                    } else if (ev->b == 1) {
                        m->listed = 1;
                    }
                } else if (ev->a == 0) {
                    record_testers(m, m->frame_buf, flen, 1);
                    if (ev->b == 0 && !allow_unlisted) {
                        m->listed = 0;
                        sdata_moip_close(m);
                        return -1;
                    }
                    if (ev->b) m->listed = 1;
                } else {
                    /* MOIP 1.2 增量注销同样仅更新 listed，避免延迟注销误杀新建会话 */
                    record_testers(m, m->frame_buf, flen, 0);
                    if (ev->b == -1) {
                        m->listed = 0;
                        if (keep_dev != 0u) upsert_reg_entry(m, keep_dev, 0x06u, m->tester);
                    } else if (ev->b == 1) {
                        m->listed = 1;
                    }
                }
                continue;
            }
            if (ev->type == SDATA_MOIP_EV_ERROR) {
                record_raw_trace(m, m->frame_buf, flen);
                m->most_error = (uint8_t)ev->a;
                m->most_info = (uint8_t)ev->b;
                sdata_moip_close(m);
                return -1;
            }
            if (ev->type == SDATA_MOIP_EV_OTHER) {
                record_raw_trace(m, m->frame_buf, flen);
            }
        }
    }

    if (m->abort_flag) {
        sdata_moip_close(m);
        return -1;
    }
    return 0;
}

int sdata_moip_send(sdata_moip_t *m, uint8_t target,
                    const uint8_t *req, size_t size, uint32_t deadline_ms)
{
    uint8_t pkt[16u + SDATA_DIAG_MAX_REQ];
    int n;
    if (!moip_is_open(m) || !m->registered || m->abort_flag) return -1;
    n = build_request(m, pkt, sizeof(pkt), m->tester, target, req, size);
    if (n <= 0) return -1;
    if (m->tx_dev_id != 0u) {
        pkt[4] = (uint8_t)((m->tx_dev_id >> 8) & 0xffu);
        pkt[5] = (uint8_t)(m->tx_dev_id & 0xffu);
    }
    if (m->proto_gmtp) {
        /* GMTP v1 (mtp03 / CSA): b[11]=0x01 -> transType=0x00 (MOST Control Channel);
         * b[11]=0x00 会被 CGEventDeserializer 误映射为 transType=0x10 (MHP/AsyncMost)，
         * 导致远端 ZGW (06/FA 00 50) 弹回 12B 空帧。MOIP 1.2 (TCP 10200) 保持 0x00。 */
        pkt[11] = 0x01u;
    }
    return (moip_write_frame(m, pkt, (size_t)n, deadline_ms) > 0) ? 0 : -1;
}

int sdata_moip_recv(sdata_moip_t *m, sdata_diag_frame_t *frame, uint32_t deadline_ms)
{
    size_t flen = 0u;
    if (!moip_is_open(m) || !frame || m->abort_flag) return -1;
    while (time_left_ms(deadline_ms) > 0 && !m->abort_flag) {
        sdata_moip_event_t *ev = &m->ev_tmp;
        int rr = read_frame(m, m->frame_buf, sizeof(m->frame_buf), &flen, deadline_ms);
        if (rr <= 0) return rr;
        if (sdata_moip_parse(m->frame_buf, flen, m->tester, ev) != 0) {
            record_raw_trace(m, m->frame_buf, flen);
            continue;
        }
        if (ev->type == SDATA_MOIP_EV_DIAG) {
            memcpy(frame, &ev->frame, sizeof(*frame));
            return 1;
        }
        if (ev->type == SDATA_MOIP_EV_HEARTBEAT) {
            m->proto_gmtp = 1;
            if (ev->a == 0 && send_heartbeat_resp(m, deadline_ms) != 0) {
                return -1;
            }
            continue;
        }
        if (ev->type == SDATA_MOIP_EV_PROCESSING) {
            continue;
        }
        if (ev->type == SDATA_MOIP_EV_STATUS && ev->a == 0) {
            m->network = 0;
            return -1;
        }
        if (ev->type == SDATA_MOIP_EV_REGISTRY) {
            uint16_t keep_dev = m->registered ? sdata_moip_find_tester_dev_id(m, m->tester) : 0u;
            if (ev->a == 2) {
                record_gmtp_entries(m, m->frame_buf, flen, 0);
                /* 忽略延迟增量注销通知，防止重连期间误杀健康会话 */
                if (ev->b == -1) {
                    m->listed = 0;
                    if (keep_dev != 0u) upsert_reg_entry(m, keep_dev, 0x06u, m->tester);
                } else if (ev->b == 1) {
                    m->listed = 1;
                }
                continue;
            }
            if (ev->a == 0) {
                /* MOIP 1.2 完整注册表快照缺失本机 06/<tester> 才视为下线 */
                record_testers(m, m->frame_buf, flen, 1);
                if (ev->b == 0) {
                    m->listed = 0;
                    return -1;
                }
                m->listed = 1;
            } else {
                /* MOIP 1.2 增量注销仅更新 listed，不断开健康会话 */
                record_testers(m, m->frame_buf, flen, 0);
                if (ev->b == -1) {
                    m->listed = 0;
                    if (keep_dev != 0u) upsert_reg_entry(m, keep_dev, 0x06u, m->tester);
                } else if (ev->b == 1) {
                    m->listed = 1;
                }
            }
            continue;
        }
        if (ev->type == SDATA_MOIP_EV_ERROR) {
            record_raw_trace(m, m->frame_buf, flen);
            m->most_error = (uint8_t)ev->a;
            m->most_info = (uint8_t)ev->b;
            /* 单次 MOST FBlock Error (OpType=0x0F/0x09) 未必代表传输断链，返回 -2 由上层决定 */
            return -2;
        }
        if (ev->type == SDATA_MOIP_EV_OTHER) {
            record_raw_trace(m, m->frame_buf, flen);
        }
    }
    return m->abort_flag ? -1 : 0;
}

static int diag_pos_rsp_matches(const uint8_t *req, size_t req_size,
                                const sdata_diag_frame_t *reply)
{
    if (!req || req_size == 0u || !reply || reply->size == 0u) return 0;
    if (reply->bytes[0] != (uint8_t)(req[0] + 0x40u)) return 0;
    /* 严格校验回显 DID/LID，丢弃同 ECU 同 SID 的迟到/错位响应包 */
    if (req[0] == 0x22u && req_size >= 3u) {
        if (reply->size < 3u || reply->bytes[1] != req[1] || reply->bytes[2] != req[2]) {
            return 0;
        }
    } else if ((req[0] == 0x21u || req[0] == 0x1au) && req_size >= 2u) {
        if (reply->size < 2u || reply->bytes[1] != req[1]) {
            return 0;
        }
    } else if (req[0] == 0x2cu && req_size >= 2u) {
        if (req[1] == 0xf0u && req_size >= 3u) {
            /* KWP may omit the mode or position in a positive reply. If
             * present, both must match. Never accept a different block. */
            return reply->size >= 2u && reply->bytes[1] == 0xf0u &&
                   (reply->size == 2u || (reply->bytes[2] == req[2] &&
                    (reply->size == 3u || (reply->size == 4u && req[2] == 2u &&
                                           reply->bytes[3] == 1u))));
        } else if (req[1] == 0x10u) {
            if (reply->size < 2u || reply->bytes[1] != 0x10u) return 0;
        } else if ((req[1] == 0x01u || req[1] == 0x03u) && req_size >= 4u) {
            if (reply->size < 4u ||
                reply->bytes[1] != req[1] ||
                reply->bytes[2] != req[2] ||
                reply->bytes[3] != req[3]) {
                return 0;
            }
        }
    }
    return 1;
}

int sdata_diag_query(sdata_moip_t *m, const sdata_moip_cfg_t *cfg,
                     uint8_t target, const uint8_t *req, size_t size,
                     sdata_diag_frame_t *reply, uint8_t *nrc,
                     uint32_t response_ms, uint32_t pending_ms)
{
    uint32_t now, dl, pend_dl;
    if (!m || !req || !reply || m->abort_flag) return -1;
    if (!sdata_ecu_addr_allowed(target)) return -1;
    if (!allowed_in_session(m, target, req, size)) return -1;
    if (nrc) *nrc = 0u;

    if (!moip_is_open(m)) {
        int rc;
        /* 若调用方传 cfg == NULL（如 sd_core_main），交由外层状态机统一控制重连与退避 */
        if (!cfg) return -1;
        rc = sdata_moip_open(m, cfg, sdata_clock_ms() + 4000u);
        if (rc != 0) return -1;
    }

    now = sdata_clock_ms();
    dl = now + response_ms;
    pend_dl = now + pending_ms;

    if (sdata_moip_send(m, target, req, size, dl) != 0) {
        sdata_moip_close(m);
        return -1;
    }

    for (;;) {
        int r = sdata_moip_recv(m, reply, dl);
        if (r == -2) {
            /* 单次 MOST FBlock Error (如某网关不支持 0x63 路由)：不关闭健康会话，返回 3 */
            return 3;
        }
        if (r < 0) {
            /* 仅传输级 I/O 错误、MOST 断连、注销或 abort 时关闭会话 */
            sdata_moip_close(m);
            return -1;
        }
        if (r == 0) {
            /* 单条 ECU 查询超时（如手动挡无 0x18 EGS）绝不摧毁健康 MOIP 会话 */
            return 2;
        }
        /* 过滤非目标 ECU 或非发给当前 tester 的帧 */
        if (reply->source != target || reply->target != m->tester) {
            continue;
        }
        if (reply->size == 0u) continue;

        /* 负响应 7F <sid> <nrc> */
        if (reply->size >= 3u && reply->bytes[0] == 0x7fu && reply->bytes[1] == req[0]) {
            if (reply->bytes[2] == 0x78u) {
                /* Response Pending：延长等待直到 pend_dl */
                if (time_left_ms(pend_dl) <= 0) {
                    return 2;
                }
                dl = pend_dl;
                continue;
            }
            if (nrc) *nrc = reply->bytes[2];
            return 1;
        }

        /* 正响应 (<sid> + 0x40) 且严格匹配回显 DID/LID */
        if (diag_pos_rsp_matches(req, size, reply)) {
            return 0;
        }
    }
}
