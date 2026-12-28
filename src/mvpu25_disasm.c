#include "mvpu25_isa.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t ubfx(uint32_t w, int lo, int len)
{
    return (w >> lo) & ((1U << len) - 1U);
}

static int32_t sext(uint32_t v, int bits)
{
    uint32_t m = 1U << (bits - 1);
    return (int32_t)((v ^ m) - m);
}

static uint8_t wcode_to_bytes(uint32_t c)
{
    static const uint8_t map[4] = { 0, 2, 4, 6 };
    return map[c & 3U];
}

static uint32_t bytes_to_wcode(uint8_t b)
{
    if (b == 2) return 1U;
    if (b == 4) return 2U;
    if (b == 6) return 3U;
    return 0U;
}

int mvpu25_decode_pkt(const uint8_t *buf, size_t len, struct mvpu25_pkt_info *out)
{
    memset(out, 0, sizeof(*out));
    if (len < 2)
        return -1;
    uint16_t h = rd16(buf);
    uint32_t tag = h & 0x7fU;
    if (tag != MVPU25_PKT32_TAG && tag != MVPU25_PKT48_TAG &&
        tag != MVPU25_PKT64_TAG && tag != MVPU25_PKT80_TAG) {
        out->is_pkt = 0;
        out->hdr = h;
        if ((h & 3U) != 3U) {
            out->total_bytes = 2;
            out->slot_raw[0] = h;
        } else {
            if (len < 4)
                return -1;
            out->total_bytes = 4;
            out->slot_raw[0] = rd32(buf);
        }
        return 0;
    }

    uint32_t n_ext = (h >> 12) & 7U;
    uint32_t tot = 0;
    if (tag == MVPU25_PKT32_TAG) tot = 4;
    else if (tag == MVPU25_PKT48_TAG) tot = 6;
    else if (tag == MVPU25_PKT64_TAG) tot = 8;
    else tot = 10U + 2U * n_ext;

    if (tot > len)
        return -1;

    uint8_t s0 = wcode_to_bytes((h >> 7) & 3U);
    uint8_t s1 = wcode_to_bytes((h >> 9) & 3U);
    uint8_t s2 = wcode_to_bytes(((h >> 14) & 2U) | ((h >> 11) & 1U));
    if (2U + s0 + s1 + s2 > tot)
        return -1;
    uint8_t s3 = (uint8_t)(tot - 2U - s0 - s1 - s2);
    if (s3 != 0 && s3 != 2 && s3 != 4 && s3 != 6)
        return -1;

    out->is_pkt = 1;
    out->hdr = h;
    out->total_bytes = tot;
    out->slot_w[0] = s0;
    out->slot_w[1] = s1;
    out->slot_w[2] = s2;
    out->slot_w[3] = s3;

    size_t off = 2;
    for (int i = 0; i < 4; i++) {
        if (out->slot_w[i] == 2)
            out->slot_raw[i] = rd16(buf + off);
        else if (out->slot_w[i] == 4)
            out->slot_raw[i] = rd32(buf + off);
        off += out->slot_w[i];
    }
    return 0;
}

uint16_t mvpu25_encode_pkt_hdr(const uint8_t slot_w[4], uint32_t *out_total_bytes)
{
    uint32_t tot = 2U + slot_w[0] + slot_w[1] + slot_w[2] + slot_w[3];
    uint32_t tag = 0;
    uint32_t n_ext = 0;
    if (tot == 4U) tag = MVPU25_PKT32_TAG;
    else if (tot == 6U) tag = MVPU25_PKT48_TAG;
    else if (tot == 8U) tag = MVPU25_PKT64_TAG;
    else {
        tag = MVPU25_PKT80_TAG;
        n_ext = (tot - 10U) / 2U;
    }
    uint32_t c0 = bytes_to_wcode(slot_w[0]);
    uint32_t c1 = bytes_to_wcode(slot_w[1]);
    uint32_t c2 = bytes_to_wcode(slot_w[2]);
    uint16_t h = (uint16_t)(tag |
        (c0 << 7) |
        (c1 << 9) |
        ((c2 & 1U) << 11) |
        ((n_ext & 7U) << 12) |
        (((c2 >> 1) & 1U) << 15));
    if (out_total_bytes)
        *out_total_bytes = tot;
    return h;
}

static void fmt_vreg(uint32_t id, int pair, char *buf, size_t sz)
{
    if (id <= 23U) {
        if (pair) snprintf(buf, sz, "v%u:v%u", id, id + 1U);
        else snprintf(buf, sz, "v%u", id);
    } else if (id <= 27U) {
        if (pair) snprintf(buf, sz, "n%u:n%u", id - 24U, id - 23U);
        else snprintf(buf, sz, "n%u", id - 24U);
    } else if (id >= 32U && id <= 63U) {
        snprintf(buf, sz, "u%u", id - 32U);
    } else if (id >= 64U && id <= 79U) {
        snprintf(buf, sz, "e%u", id - 64U);
    } else if (id == 80U) snprintf(buf, sz, "grp_id_x");
    else if (id == 81U) snprintf(buf, sz, "grp_id_y");
    else if (id == 82U) snprintf(buf, sz, "grp_id_z");
    else if (id == 83U) snprintf(buf, sz, "grp_size_x");
    else if (id == 84U) snprintf(buf, sz, "grp_size_y");
    else if (id == 85U) snprintf(buf, sz, "grp_size_z");
    else if (id == 86U) snprintf(buf, sz, "glb_off_x");
    else if (id == 87U) snprintf(buf, sz, "glb_off_y");
    else if (id == 88U) snprintf(buf, sz, "glb_off_z");
    else if (id == 96U) snprintf(buf, sz, "l_id_x");
    else if (id == 97U) snprintf(buf, sz, "l_id_y");
    else if (id == 98U) snprintf(buf, sz, "l_id_z");
    else snprintf(buf, sz, "vr%u", id);
}

static void fmt_ureg(uint32_t id, char *buf, size_t sz)
{
    if (id <= 31U) snprintf(buf, sz, "u%u", id);
    else if (id <= 47U) snprintf(buf, sz, "e%u", id - 32U);
    else if (id == 48U) snprintf(buf, sz, "grp_id_x");
    else if (id == 49U) snprintf(buf, sz, "grp_id_y");
    else if (id == 50U) snprintf(buf, sz, "grp_id_z");
    else if (id == 51U) snprintf(buf, sz, "grp_size_x");
    else if (id == 52U) snprintf(buf, sz, "grp_size_y");
    else if (id == 53U) snprintf(buf, sz, "grp_size_z");
    else if (id == 54U) snprintf(buf, sz, "glb_off_x");
    else if (id == 55U) snprintf(buf, sz, "glb_off_y");
    else if (id == 56U) snprintf(buf, sz, "glb_off_z");
    else if (id == 57U) snprintf(buf, sz, "arg_base");
    else if (id == 58U) snprintf(buf, sz, "cm_base");
    else if (id == 59U) snprintf(buf, sz, "lm_base");
    else if (id == 60U) snprintf(buf, sz, "pm_base");
    else if (id == 61U) snprintf(buf, sz, "rv_stack");
    else if (id == 62U) snprintf(buf, sz, "pkt_pc");
    else if (id == 63U) snprintf(buf, sz, "gcc");
    else snprintf(buf, sz, "ur%u", id);
}

static const char *fmt_pred(uint32_t raw)
{
    uint32_t p = ubfx(raw, 25, 2);
    if (p == 1U) return " @m1";
    if (p == 2U) return " @m2";
    if (p == 3U) return " @m3";
    return "";
}

void mvpu25_disasm_slot(int slot, uint8_t width, uint32_t raw, char *out, size_t out_sz)
{
    char d[24], s0[24], s1[24];
    const char *pr = fmt_pred(raw);

    if (width == 2) {
        snprintf(out, out_sz, ".half 0x%04x", raw & 0xffffU);
        return;
    }

    uint32_t m_top = raw & 0xf9ff0000U;
    uint32_t m_u = raw & 0xf8070000U;
    uint32_t m_ualu = raw & 0xf907e000U;
    uint32_t m_ubit = raw & 0xf907f040U;
    uint32_t m_ulds = raw & 0xf9043000U;

    if ((raw & 0xffffffcfU) == 0xd8c00000U && slot == 0) {
        snprintf(out, out_sz, "u.eop");
        return;
    }
    if ((raw & 0xf9fffc10U) == 0xd8800000U && slot == 0) {
        snprintf(out, out_sz, "u.barrier 0x%x%s", raw & 0x3efU, pr);
        return;
    }
    if (m_u == 0xd0000000U) {
        fmt_ureg(ubfx(raw, 19, 6), d, sizeof(d));
        snprintf(out, out_sz, "u.movi %s, 0x%04x%s", d, raw & 0xffffU, pr);
        return;
    }
    if (m_u == 0xd0020000U) {
        fmt_ureg(ubfx(raw, 19, 6), d, sizeof(d));
        snprintf(out, out_sz, "u.movhi %s, 0x%04x%s", d, raw & 0xffffU, pr);
        return;
    }
    if ((raw & 0xf907ff80U) == 0xe9020000U) {
        uint32_t cd = ubfx(raw, 19, 5) | (ubfx(raw, 6, 1) << 5);
        fmt_ureg(cd, d, sizeof(d));
        fmt_ureg(raw & 0x3fU, s0, sizeof(s0));
        snprintf(out, out_sz, "u.mov %s, %s%s", d, s0, pr);
        return;
    }
    if ((raw & 0xf9000000U) == 0xe8000000U) {
        uint32_t cd = ubfx(raw, 19, 5) | (ubfx(raw, 6, 1) << 5);
        fmt_ureg(cd, d, sizeof(d));
        fmt_ureg(raw & 0x3fU, s0, sizeof(s0));
        snprintf(out, out_sz, "u.addi %s, %s, %d%s", d, s0, sext(ubfx(raw, 7, 12), 12), pr);
        return;
    }
    if ((raw & 0xf907e040U) == 0xe9000000U) {
        fmt_ureg(ubfx(raw, 19, 5), d, sizeof(d));
        fmt_ureg(raw & 0x3fU, s0, sizeof(s0));
        fmt_ureg(ubfx(raw, 7, 6), s1, sizeof(s1));
        snprintf(out, out_sz, "u.mul %s, %s, %s%s", d, s0, s1, pr);
        return;
    }
    if (m_ualu == 0xe9002000U || m_ualu == 0xe9004000U) {
        uint32_t cd = ubfx(raw, 19, 5) | (ubfx(raw, 6, 1) << 5);
        fmt_ureg(cd, d, sizeof(d));
        fmt_ureg(raw & 0x3fU, s0, sizeof(s0));
        fmt_ureg(ubfx(raw, 7, 6), s1, sizeof(s1));
        snprintf(out, out_sz, "%s %s, %s, %s%s", (m_ualu == 0xe9002000U) ? "u.add" : "u.sub", d, s0, s1, pr);
        return;
    }
    if (m_ubit == 0xe9027000U || m_ubit == 0xe9029000U || m_ubit == 0xe902a000U) {
        const char *mn = (m_ubit == 0xe9027000U) ? "u.and" : (m_ubit == 0xe9029000U ? "u.or" : "u.xor");
        fmt_ureg(ubfx(raw, 19, 5), d, sizeof(d));
        fmt_ureg(raw & 0x3fU, s0, sizeof(s0));
        fmt_ureg(ubfx(raw, 7, 5), s1, sizeof(s1));
        snprintf(out, out_sz, "%s %s, %s, %s%s", mn, d, s0, s1, pr);
        return;
    }
    if (m_ubit == 0xe902d000U || m_ubit == 0xe902b000U) {
        fmt_ureg(ubfx(raw, 19, 5), d, sizeof(d));
        fmt_ureg(raw & 0x3fU, s0, sizeof(s0));
        snprintf(out, out_sz, "%s %s, %s, %u%s", (m_ubit == 0xe902d000U) ? "u.shli" : "u.shri", d, s0, ubfx(raw, 7, 5), pr);
        return;
    }
    if (m_ulds == 0xf1000000U || m_ulds == 0xf1001000U || m_ulds == 0xf1040000U) {
        const char *mn = (m_ulds == 0xf1000000U) ? "u.ld1" : (m_ulds == 0xf1001000U ? "u.ld4" : "u.st1");
        fmt_ureg(ubfx(raw, 19, 5), d, sizeof(d));
        fmt_ureg(raw & 0x3fU, s0, sizeof(s0));
        int32_t imm = sext((ubfx(raw, 7, 5) << 2) | ubfx(raw, 14, 2), 7);
        uint32_t memt = ubfx(raw, 6, 1);
        snprintf(out, out_sz, "%s %s, [%s + %d]%s%s", mn, d, s0, imm, memt ? ".arg" : "", pr);
        return;
    }

    // slot2 fp32
    if (slot == 2 && (raw & 0xf9e0e080U) == 0x78e00080U) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 1, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "v.fadd %s, %s, %s%s", d, s0, s1, pr);
        return;
    }
    if (slot == 2 && (raw & 0xf9e0e080U) == 0x78e04080U) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 1, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "v.fsub %s, %s, %s%s", d, s0, s1, pr);
        return;
    }
    if (slot == 2 && (raw & 0xf9e0e080U) == 0x78e08080U) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 1, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "v.fmul %s, %s, %s%s", d, s0, s1, pr);
        return;
    }
    if (slot == 2 && (raw & 0xf9e0e080U) == 0x78e0c080U) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 1, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "v.ffma %s, %s, %s%s", d, s0, s1, pr);
        return;
    }
    if (slot == 2 && ((raw & 0xf9e0e0c0U) == 0x79a00080U || (raw & 0xf9e0e0c0U) == 0x79a000c0U)) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x3fU, 1, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "%s %s, %s, %s%s", ((raw & 0x40U) ? "v.fmax" : "v.fmin"), d, s0, s1, pr);
        return;
    }
    if (slot == 2 && ((raw & 0xf9e0ff80U) == 0x78a00100U || (raw & 0xf9e0ff80U) == 0x78a00500U ||
        (raw & 0xf9e0ff80U) == 0x79a08080U || (raw & 0xf9e0ff80U) == 0x79a04080U)) {
        const char *mn = "v.exp2";
        if ((raw & 0xf9e0ff80U) == 0x78a00500U) mn = "v.rcp";
        else if ((raw & 0xf9e0ff80U) == 0x79a08080U) mn = "v.frexp.man";
        else if ((raw & 0xf9e0ff80U) == 0x79a04080U) mn = "v.frexp.exp";
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 1, s0, sizeof(s0));
        snprintf(out, out_sz, "%s %s, %s%s", mn, d, s0, pr);
        return;
    }
    if (slot == 2 && (raw & 0xf9e0e080U) == 0x79a0c080U) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 1, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "v.ldexp %s, %s, %s%s", d, s0, s1, pr);
        return;
    }
    if (slot == 2 && ((raw & 0xf9e0f360U) == 0x78a03200U || (raw & 0xf9e0f360U) == 0x78a01200U)) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x1fU, 1, s0, sizeof(s0));
        snprintf(out, out_sz, "%s %s, %s%s", ((raw & 0x2000U) ? "v.cvt.i2f" : "v.cvt.f2i"), d, s0, pr);
        return;
    }
    if (slot == 2 && (raw & 0xf9e0f3e0U) == 0x78a0a000U) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x1fU, 0, s0, sizeof(s0));
        snprintf(out, out_sz, "v.cvt.h2f %s, %s%s", d, s0, pr);
        return;
    }
    if (slot == 2 && (raw & 0xf9e0f3e0U) == 0x78a05000U) {
        fmt_vreg(ubfx(raw, 16, 5), 0, d, sizeof(d));
        fmt_vreg(raw & 0x1fU, 1, s0, sizeof(s0));
        snprintf(out, out_sz, "v.cvt.f2h %s, %s%s", d, s0, pr);
        return;
    }
    if (slot == 2 && ((raw & 0xf9f0e080U) == 0x79800080U || (raw & 0xf9f0e080U) == 0x79900080U)) {
        fmt_vreg(raw & 0x7fU, 1, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "%s m%u, %s, %s%s", ((raw & 0x100000U) ? "v.fcmp.gt" : "v.fcmp.lt"),
            ubfx(raw, 16, 4), s0, s1, pr);
        return;
    }

    // slot-2 reductions
    if (slot == 2 && ((raw & 0xf9e07f60U) == 0x71a07000U || (raw & 0xf9e07f60U) == 0x71a06800U ||
        (raw & 0xf9e07f60U) == 0x71a06000U)) {
        uint32_t k = raw & 0xf9e07f60U;
        const char *mn = (k == 0x71a07000U) ? "v.red.sum" : (k == 0x71a06800U ? "v.red.max" : "v.red.min");
        const char *ty = (ubfx(raw, 15, 1) ? (ubfx(raw, 7, 1) ? ".s16" : ".u16") : (ubfx(raw, 7, 1) ? ".s8" : ".u8"));
        fmt_ureg(ubfx(raw, 16, 5), d, sizeof(d));
        fmt_vreg(raw & 0x1fU, 0, s0, sizeof(s0));
        snprintf(out, out_sz, "%s%s %s, %s%s", mn, ty, d, s0, pr);
        return;
    }
    if (slot == 2 && ((raw & 0xf9e07fe0U) == 0x71a07800U || (raw & 0xf9e07fe0U) == 0x71c00000U ||
        (raw & 0xf9e07fe0U) == 0x71c00800U)) {
        uint32_t k = raw & 0xf9e07fe0U;
        const char *mn = (k == 0x71a07800U) ? "v.red.and" : (k == 0x71c00000U ? "v.red.or" : "v.red.xor");
        fmt_ureg(ubfx(raw, 16, 5), d, sizeof(d));
        fmt_vreg(raw & 0x1fU, 0, s0, sizeof(s0));
        snprintf(out, out_sz, "%s%s %s, %s%s", mn, ubfx(raw, 15, 1) ? ".u16" : ".u8", d, s0, pr);
        return;
    }

    // 1D burst ld/st
    if (slot >= 1 && ((raw & 0xf9006040U) == 0x90000000U || (raw & 0xf9000040U) == 0x91000000U)) {
        int is_imm = ((raw & 0x01000000U) != 0);
        uint32_t fmt = ubfx(raw, 22, 2);
        const char *sfx = (fmt == 0) ? ".u32" : (fmt == 1 ? ".u16" : ".u8");
        fmt_vreg(ubfx(raw, 17, 5), fmt == 0, d, sizeof(d));
        fmt_ureg(raw & 0x3fU, s0, sizeof(s0));
        if (is_imm) {
            snprintf(out, out_sz, "v.ld1di%s %s, [%s + %u]%s", sfx, d, s0, ubfx(raw, 7, 8), pr);
        } else {
            fmt_ureg(ubfx(raw, 7, 5), s1, sizeof(s1));
            snprintf(out, out_sz, "v.ld1d%s %s, [%s + %s%s]%s", sfx, d, s0, s1,
                ubfx(raw, 12, 1) ? (fmt == 0 ? "*4" : (fmt == 1 ? "*2" : "*1")) : "", pr);
        }
        return;
    }
    if (slot >= 2 && ((raw & 0xf901e040U) == 0x28000000U || (raw & 0xf9018040U) == 0x29000000U)) {
        int is_imm = ((raw & 0x01000000U) != 0);
        uint32_t fmt = ubfx(raw, 22, 2);
        const char *sfx = (fmt == 0) ? ".u32" : (fmt == 1 ? ".u16" : ".u8");
        fmt_vreg(ubfx(raw, 17, 5), fmt == 0, d, sizeof(d));
        fmt_ureg(raw & 0x3fU, s0, sizeof(s0));
        if (is_imm) {
            snprintf(out, out_sz, "v.st1di%s %s, [%s + %u]%s", sfx, d, s0, ubfx(raw, 7, 8), pr);
        } else {
            fmt_ureg(ubfx(raw, 7, 5), s1, sizeof(s1));
            snprintf(out, out_sz, "v.st1d%s %s, [%s + %s%s]%s", sfx, d, s0, s1,
                ubfx(raw, 12, 1) ? (fmt == 0 ? "*4" : (fmt == 1 ? "*2" : "*1")) : "", pr);
        }
        return;
    }

    // gather/scatter ld/st
    if (slot == 2 && ((raw & 0xf901e000U) == 0x38000000U || (raw & 0xf901e000U) == 0x40000000U)) {
        int is_st = ((raw & 0xf901e000U) == 0x40000000U);
        uint32_t fmt = ubfx(raw, 22, 2);
        const char *mn = is_st ? (fmt == 0 ? "v.st32" : (fmt == 1 ? "v.st16" : "v.st8"))
            : (fmt == 0 ? "v.ld32" : (fmt == 1 ? "v.ld16" : "v.ld8"));
        fmt_vreg(ubfx(raw, 17, 5), fmt == 0, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 0, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 7, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "%s %s, [%s + %s%s]%s",
            mn, d, s0, s1, ubfx(raw, 12, 1) ? (fmt == 0 ? "*4" : (fmt == 1 ? "*2" : "*1")) : "", pr);
        return;
    }
    if (slot == 2 && ((raw & 0xf9018000U) == 0x39000000U || (raw & 0xf9018000U) == 0x41000000U)) {
        int is_st = ((raw & 0xf9018000U) == 0x41000000U);
        uint32_t fmt = ubfx(raw, 22, 2);
        const char *mn = is_st ? (fmt == 0 ? "v.st32i" : (fmt == 1 ? "v.st16i" : "v.st8i"))
            : (fmt == 0 ? "v.ld32i" : (fmt == 1 ? "v.ld16i" : "v.ld8i"));
        fmt_vreg(ubfx(raw, 17, 5), fmt == 0, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 0, s0, sizeof(s0));
        snprintf(out, out_sz, "%s %s, [%s + %d]%s",
            mn, d, s0, sext(ubfx(raw, 7, 8), 8), pr);
        return;
    }
    if (slot == 2 && (raw & 0xf9e00000U) == 0x01a00000U) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        snprintf(out, out_sz, "v.movi32 %s, 0x%04x%s", d, raw & 0xffffU, pr);
        return;
    }

    // slot-2 int32 alu
    if (slot == 2 && (raw & 0xf9800080U) == 0x08000000U) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 1, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "v.add.i %s, %s, %s%s", d, s0, s1, pr);
        return;
    }
    if (slot == 2 && (raw & 0xf9e00080U) == 0x21400000U) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 1, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "v.sub.i %s, %s, %s%s", d, s0, s1, pr);
        return;
    }
    if (slot == 2 && (raw & 0xf9802000U) == 0x09002000U) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(ubfx(raw, 8, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "v.addi.i %s, %s, %d%s", d, s1, sext(raw & 0xffU, 8), pr);
        return;
    }
    if (slot == 2 && (raw & 0xf9e0c080U) == 0xa1808000U) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 1, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "v.mul.i %s, %s, %s%s", d, s0, s1, pr);
        return;
    }
    if (slot == 2 && (raw & 0xf9e0ff80U) == 0x00800000U) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 1, s0, sizeof(s0));
        snprintf(out, out_sz, "v.mov32 %s, %s%s", d, s0, pr);
        return;
    }
    if (slot == 2 && ((raw & 0xf9e0e060U) == 0x89c08040U ||
        (raw & 0xf9e0c0e0U) == 0x89c08020U || (raw & 0xf9e0c0e0U) == 0x89c08000U)) {
        const char *mn = "v.ashri.i";
        if ((raw & 0xf9e0e060U) == 0x89c08040U) mn = "v.shli.i";
        else if ((raw & 0xf9e0c0e0U) == 0x89c08020U) mn = "v.shri.ui";
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(ubfx(raw, 8, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "%s %s, %s, %u%s", mn, d, s1, raw & 0x1fU, pr);
        return;
    }
    if (slot == 2 && ((raw & 0xf9f0e000U) == 0x88a00000U || (raw & 0xf9f0e000U) == 0x88800000U)) {
        fmt_vreg(raw & 0x7fU, 1, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 1, s1, sizeof(s1));
        snprintf(out, out_sz, "%s m%u, %s, %s%s", ((raw & 0x200000U) ? "v.cmp.gt.i" : "v.cmp.lt.i"),
            ubfx(raw, 16, 4), s0, s1, pr);
        return;
    }

    // slots 0/1 fp16/pack
    if (slot <= 1 && ((raw & 0xf9e0e080U) == 0xb8000000U || (raw & 0xf9e0e080U) == 0xb8000080U ||
        (raw & 0xf9e0e080U) == 0x78e08000U)) {
        uint32_t k = raw & 0xf9e0e080U;
        const char *mn = (k == 0xb8000000U) ? "v.fadd.h" : (k == 0xb8000080U ? "v.fsub.h" : "v.fmul.h");
        fmt_vreg(ubfx(raw, 16, 5), 0, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 0, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 0, s1, sizeof(s1));
        snprintf(out, out_sz, "%s %s, %s, %s%s", mn, d, s0, s1, pr);
        return;
    }
    if (slot == 0 && ((raw & 0xf9e0e0c0U) == 0x79a00000U || (raw & 0xf9e0e0c0U) == 0x79a00040U)) {
        fmt_vreg(ubfx(raw, 16, 5), 0, d, sizeof(d));
        fmt_vreg(raw & 0x3fU, 0, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 0, s1, sizeof(s1));
        snprintf(out, out_sz, "%s %s, %s, %s%s", (raw & 0x40U) ? "v.fmax.h" : "v.fmin.h", d, s0, s1, pr);
        return;
    }
    if (slot <= 1 && (raw & 0xf9e0c000U) == 0x7040c000U) {
        fmt_vreg(ubfx(raw, 16, 5), 0, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 0, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 0, s1, sizeof(s1));
        snprintf(out, out_sz, "v.pack.c %s, %s, %s%s", d, s0, s1, pr);
        return;
    }
    if (slot <= 1 && (raw & 0xf9e0ff80U) == 0x70408000U) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 0, s0, sizeof(s0));
        snprintf(out, out_sz, "v.unpack.c %s, %s%s", d, s0, pr);
        return;
    }
    if (slot == 0 && ((raw & 0xf9e0e070U) == 0x88808000U ||
        (raw & 0xf9e0c0f0U) == 0x88408000U || (raw & 0xf9e0c0f0U) == 0x88008000U)) {
        const char *mn = "v.ashri.s16";
        if ((raw & 0xf9e0e070U) == 0x88808000U) mn = "v.shli.u16";
        else if ((raw & 0xf9e0c0f0U) == 0x88408000U) mn = "v.shri.u16";
        fmt_vreg(ubfx(raw, 16, 5), 0, d, sizeof(d));
        fmt_vreg(ubfx(raw, 8, 5), 0, s1, sizeof(s1));
        snprintf(out, out_sz, "%s %s, %s, %u%s", mn, d, s1, raw & 0xfU, pr);
        return;
    }
    if (slot == 0 && ((raw & 0xf9c0c0c0U) == 0x88400000U || (raw & 0xf9c0c0c0U) == 0x88000000U)) {
        const char *mn = ((raw & 0xf9c0c0c0U) == 0x88400000U) ? "v.shri.u8" : "v.ashri.s8";
        fmt_vreg(ubfx(raw, 16, 5), 0, d, sizeof(d));
        fmt_vreg(ubfx(raw, 8, 5), 0, s1, sizeof(s1));
        snprintf(out, out_sz, "%s %s, %s, %u%s", mn, d, s1, raw & 0x3fU, pr);
        return;
    }

    // slots 0/1/2 vec16
    if ((raw & 0xf9a0ff80U) == 0x00000000U) {
        fmt_vreg(ubfx(raw, 16, 5), 0, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 0, s0, sizeof(s0));
        snprintf(out, out_sz, "v.mov %s, %s%s", d, s0, pr);
        return;
    }
    if ((raw & 0xf9a00000U) == 0x01200000U) {
        fmt_vreg(ubfx(raw, 16, 5), 0, d, sizeof(d));
        snprintf(out, out_sz, "v.movi %s, 0x%04x%s", d, raw & 0xffffU, pr);
        return;
    }
    if ((raw & 0xf9e00080U) == 0x18000000U || (raw & 0xf9e00080U) == 0x21000000U) {
        fmt_vreg(ubfx(raw, 16, 5), 0, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 0, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 0, s1, sizeof(s1));
        snprintf(out, out_sz, "%s %s, %s, %s%s", ((raw & 0xf9e00080U) == 0x18000000U) ? "v.add.s" : "v.sub.s", d, s0, s1, pr);
        return;
    }
    if ((raw & 0xf9a00080U) == 0x09000000U && slot <= 1) {
        fmt_vreg(ubfx(raw, 16, 5), 0, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 0, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 0, s1, sizeof(s1));
        snprintf(out, out_sz, "v.mul.s %s, %s, %s%s", d, s0, s1, pr);
        return;
    }
    if ((raw & 0xf9e0e000U) == 0x71208000U || (raw & 0xf9e0e000U) == 0x7120a000U || (raw & 0xf9e0e000U) == 0x7120c000U) {
        uint32_t k = raw & 0xf9e0e000U;
        const char *mn = (k == 0x71208000U) ? "v.and" : (k == 0x7120a000U ? "v.or" : "v.xor");
        fmt_vreg(ubfx(raw, 16, 5), 0, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 0, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 0, s1, sizeof(s1));
        snprintf(out, out_sz, "%s %s, %s, %s%s", mn, d, s0, s1, pr);
        return;
    }
    if ((raw & 0xf9c00080U) == 0x70000080U && slot <= 1) {
        uint32_t sel = ubfx(raw, 13, 3) | (ubfx(raw, 21, 1) << 3);
        fmt_vreg(ubfx(raw, 16, 5), 0, d, sizeof(d));
        fmt_vreg(raw & 0x7fU, 0, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 0, s1, sizeof(s1));
        snprintf(out, out_sz, "v.cmov %s, m%u, %s, %s%s", d, sel, s0, s1, pr);
        return;
    }
    if ((raw & 0xf9f0c080U) == 0x70d00000U) {
        fmt_vreg(raw & 0x7fU, 0, s0, sizeof(s0));
        fmt_vreg(ubfx(raw, 8, 5), 0, s1, sizeof(s1));
        snprintf(out, out_sz, "v.cmp.eq.s m%u, %s, %s%s", ubfx(raw, 16, 4), s0, s1, pr);
        return;
    }
    if ((raw & 0xf9e02fe0U) == 0x80200000U && slot <= 1) {
        fmt_vreg(ubfx(raw, 16, 5), 1, d, sizeof(d));
        fmt_vreg(raw & 0x1fU, 0, s0, sizeof(s0));
        uint32_t mode = ubfx(raw, 14, 2) | (ubfx(raw, 12, 1) << 2);
        snprintf(out, out_sz, "v.prom.s2i%s %s, %s%s", (mode == 1U) ? ".u" : "", d, s0, pr);
        return;
    }

    (void)m_top;
    snprintf(out, out_sz, ".word 0x%08x", raw);
}

void mvpu25_disasm_rv(uint8_t width, uint32_t raw, uint32_t pc, char *out, size_t out_sz)
{
    if (width == 2) {
        snprintf(out, out_sz, "rv16 0x%04x", raw & 0xffffU);
        return;
    }
    if (raw == 0x00008067U) {
        snprintf(out, out_sz, "rv.ret");
        return;
    }
    if (raw == 0x00000013U) {
        snprintf(out, out_sz, "rv.nop");
        return;
    }
    uint32_t op = raw & 0x7fU;
    uint32_t rd = ubfx(raw, 7, 5);
    uint32_t f3 = ubfx(raw, 12, 3);
    uint32_t rs1 = ubfx(raw, 15, 5);
    uint32_t rs2 = ubfx(raw, 20, 5);
    uint32_t f7 = ubfx(raw, 25, 7);

    if (op == 0x13U && f3 == 0) {
        snprintf(out, out_sz, "rv.addi x%u, x%u, %d", rd, rs1, sext(ubfx(raw, 20, 12), 12));
        return;
    }
    if (op == 0x33U && f3 == 0 && (f7 == 0x00U || f7 == 0x20U)) {
        snprintf(out, out_sz, "%s x%u, x%u, x%u", f7 ? "rv.sub" : "rv.add", rd, rs1, rs2);
        return;
    }
    if (op == 0x37U) {
        snprintf(out, out_sz, "rv.lui x%u, 0x%x", rd, raw >> 12);
        return;
    }
    if (op == 0x67U && f3 == 0) {
        snprintf(out, out_sz, "rv.jalr x%u, x%u, %d", rd, rs1, sext(ubfx(raw, 20, 12), 12));
        return;
    }
    if (op == 0x6fU) {
        uint32_t imm = (ubfx(raw, 21, 10) << 1) | (ubfx(raw, 20, 1) << 11) |
            (ubfx(raw, 12, 8) << 12) | (ubfx(raw, 31, 1) << 20);
        int32_t off = sext(imm, 21);
        snprintf(out, out_sz, "rv.jal x%u, 0x%x", rd, (uint32_t)((int32_t)pc + off));
        return;
    }
    if (op == 0x13U && f3 == 5 && (raw & 0xf800707fU) == 0x18005013U) {
        char us[24];
        fmt_ureg(ubfx(raw, 20, 6), us, sizeof(us));
        snprintf(out, out_sz, "rv.u2x x%u, %s", rd, us);
        return;
    }
    if (op == 0x63U && f3 == 3) {
        uint32_t imm = (ubfx(raw, 8, 4) << 1) | (ubfx(raw, 25, 6) << 5) |
            (ubfx(raw, 7, 1) << 11) | (ubfx(raw, 31, 1) << 12);
        int32_t off = sext(imm, 13);
        if (rs1 == 0)
            snprintf(out, out_sz, "rv.bnz c%u, 0x%x", rs2, (uint32_t)((int32_t)pc + off));
        else
            snprintf(out, out_sz, "rv.do x%u, 0x%x", rs1, (uint32_t)((int32_t)pc + off));
        return;
    }
    if (op == 0x63U) {
        uint32_t imm = (ubfx(raw, 8, 4) << 1) | (ubfx(raw, 25, 6) << 5) |
            (ubfx(raw, 7, 1) << 11) | (ubfx(raw, 31, 1) << 12);
        int32_t off = sext(imm, 13);
        const char *bn = "rv.b?";
        if (f3 == 0) bn = "rv.beq";
        else if (f3 == 1) bn = "rv.bne";
        else if (f3 == 4) bn = "rv.blt";
        else if (f3 == 5) bn = "rv.bge";
        else if (f3 == 6) bn = "rv.bltu";
        else if (f3 == 7) bn = "rv.bgeu";
        snprintf(out, out_sz, "%s x%u, x%u, 0x%x", bn, rs1, rs2, (uint32_t)((int32_t)pc + off));
        return;
    }
    snprintf(out, out_sz, "rv32 0x%08x", raw);
}

void mvpu25_disasm_buf(const uint8_t *buf, size_t len, FILE *fp)
{
    size_t pc = 0;
    while (pc + 2 <= len) {
        if (buf[pc] == 0 && buf[pc + 1] == 0) {
            int all_zero = 1;
            for (size_t j = pc; j < len; j++) {
                if (buf[j] != 0) { all_zero = 0; break; }
            }
            if (all_zero) {
                fprintf(fp, "  0x%04zx: <zero pad %zu B>\n", pc, len - pc);
                break;
            }
        }
        struct mvpu25_pkt_info pi;
        if (mvpu25_decode_pkt(buf + pc, len - pc, &pi) < 0) {
            fprintf(fp, "  0x%04zx: .half 0x%04x\n", pc, rd16(buf + pc));
            pc += 2;
            continue;
        }
        if (pi.is_pkt) {
            fprintf(fp, "  0x%04zx: [%2uB %04x] { ", pc, pi.total_bytes, pi.hdr);
            int first = 1;
            for (int s = 0; s < 4; s++) {
                if (!pi.slot_w[s])
                    continue;
                char tmp[128];
                mvpu25_disasm_slot(s, pi.slot_w[s], pi.slot_raw[s], tmp, sizeof(tmp));
                fprintf(fp, "%sS%d: %s", first ? "" : " ; ", s, tmp);
                first = 0;
            }
            fprintf(fp, " }\n");
        } else {
            char tmp[128];
            mvpu25_disasm_rv((uint8_t)pi.total_bytes, pi.slot_raw[0], (uint32_t)pc, tmp, sizeof(tmp));
            if (pi.total_bytes == 4)
                fprintf(fp, "  0x%04zx: [ 4B %08x] %s\n", pc, pi.slot_raw[0], tmp);
            else
                fprintf(fp, "  0x%04zx: [ 2B     %04x] %s\n", pc, pi.slot_raw[0] & 0xffffU, tmp);
        }
        pc += pi.total_bytes;
    }
}

