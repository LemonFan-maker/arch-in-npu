#include "mvpu_rv64_internal.h"
#ifndef HOST_SIM
#define SOFTFP_INT_ONLY
#endif
#include "softfp.h"

uint32_t expand_rvc(uint16_t c)
{
    uint32_t q = c & 3U;
    uint32_t f3 = (c >> 13) & 7U;
    uint32_t rd_p = 8U + ((c >> 2) & 7U);
    uint32_t rs1_p = 8U + ((c >> 7) & 7U);

    if (q == 0U) {
        if (f3 == 0U) {
            uint32_t imm = (((c >> 6) & 1U) << 2) | (((c >> 5) & 1U) << 3) |
                (((c >> 11) & 3U) << 4) | (((c >> 7) & 0xfU) << 6);
            if (imm == 0U) return 0U;
            return 0x13U | (rd_p << 7) | (2U << 15) | (imm << 20);
        }
        if (f3 == 1U || f3 == 3U || f3 == 5U || f3 == 7U) {
            uint32_t imm = (((c >> 10) & 7U) << 3) | (((c >> 5) & 3U) << 6);
            if (f3 == 1U) return 0x07U | (rd_p << 7) | (3U << 12) | (rs1_p << 15) | (imm << 20);
            if (f3 == 3U) return 0x03U | (rd_p << 7) | (3U << 12) | (rs1_p << 15) | (imm << 20);
            uint32_t op = (f3 == 5U) ? 0x27U : 0x23U;
            return op | ((imm & 0x1fU) << 7) | (3U << 12) | (rs1_p << 15) | (rd_p << 20) | ((imm >> 5) << 25);
        }
        if (f3 == 2U || f3 == 6U) {
            uint32_t imm = (((c >> 6) & 1U) << 2) | (((c >> 10) & 7U) << 3) | (((c >> 5) & 1U) << 6);
            if (f3 == 2U) return 0x03U | (rd_p << 7) | (2U << 12) | (rs1_p << 15) | (imm << 20);
            return 0x23U | ((imm & 0x1fU) << 7) | (2U << 12) | (rs1_p << 15) | (rd_p << 20) | ((imm >> 5) << 25);
        }
        return 0U;
    }
    if (q == 1U) {
        uint32_t rd = (c >> 7) & 0x1fU;
        uint32_t imm6 = ((c >> 2) & 0x1fU) | (((c >> 12) & 1U) << 5);
        uint32_t simm6 = (imm6 & 0x20U) ? (imm6 | 0xffffffc0U) : imm6;
        if (f3 == 0U) return 0x13U | (rd << 7) | (rd << 15) | ((simm6 & 0xfffU) << 20);
        if (f3 == 1U) return 0x1bU | (rd << 7) | (rd << 15) | ((simm6 & 0xfffU) << 20);
        if (f3 == 2U) return 0x13U | (rd << 7) | ((simm6 & 0xfffU) << 20);
        if (f3 == 3U) {
            if (rd == 2U) {
                uint32_t imm = (((c >> 6) & 1U) << 4) | (((c >> 2) & 1U) << 5) |
                    (((c >> 5) & 1U) << 6) | (((c >> 3) & 3U) << 7) | (((c >> 12) & 1U) << 9);
                if (imm == 0U) return 0U;
                if (imm & 0x200U) imm |= 0xfffffc00U;
                return 0x13U | (2U << 7) | (2U << 15) | ((imm & 0xfffU) << 20);
            }
            if (imm6 == 0U) return 0U;
            return 0x37U | (rd << 7) | (simm6 << 12);
        }
        if (f3 == 4U) {
            uint32_t sub = (c >> 10) & 3U;
            if (sub == 0U) return 0x13U | (rs1_p << 7) | (5U << 12) | (rs1_p << 15) | (imm6 << 20);
            if (sub == 1U) return 0x13U | (rs1_p << 7) | (5U << 12) | (rs1_p << 15) | (imm6 << 20) | (0x20U << 25);
            if (sub == 2U) return 0x13U | (rs1_p << 7) | (7U << 12) | (rs1_p << 15) | ((simm6 & 0xfffU) << 20);
            uint32_t b12 = (c >> 12) & 1U;
            uint32_t op2 = (c >> 5) & 3U;
            if (!b12) {
                if (op2 == 0U) return 0x33U | (rs1_p << 7) | (rs1_p << 15) | (rd_p << 20) | (0x20U << 25);
                if (op2 == 1U) return 0x33U | (rs1_p << 7) | (4U << 12) | (rs1_p << 15) | (rd_p << 20);
                if (op2 == 2U) return 0x33U | (rs1_p << 7) | (6U << 12) | (rs1_p << 15) | (rd_p << 20);
                return 0x33U | (rs1_p << 7) | (7U << 12) | (rs1_p << 15) | (rd_p << 20);
            } else {
                if (op2 == 0U) return 0x3bU | (rs1_p << 7) | (rs1_p << 15) | (rd_p << 20) | (0x20U << 25);
                if (op2 == 1U) return 0x3bU | (rs1_p << 7) | (rs1_p << 15) | (rd_p << 20);
                return 0U;
            }
        }
        if (f3 == 5U) {
            uint32_t imm = (((c >> 3) & 7U) << 1) | (((c >> 11) & 1U) << 4) |
                (((c >> 2) & 1U) << 5) | (((c >> 7) & 1U) << 6) | (((c >> 6) & 1U) << 7) |
                (((c >> 9) & 3U) << 8) | (((c >> 8) & 1U) << 10) | (((c >> 12) & 1U) << 11);
            if (imm & 0x800U) imm |= 0xfffff000U;
            return 0x6fU | (((imm >> 1) & 0x3ffU) << 21) | (((imm >> 11) & 1U) << 20) |
                (((imm >> 12) & 0xffU) << 12) | (((imm >> 20) & 1U) << 31);
        }
        if (f3 == 6U || f3 == 7U) {
            uint32_t imm = (((c >> 3) & 3U) << 1) | (((c >> 10) & 3U) << 3) |
                (((c >> 2) & 1U) << 5) | (((c >> 5) & 3U) << 6) | (((c >> 12) & 1U) << 8);
            if (imm & 0x100U) imm |= 0xfffffe00U;
            uint32_t bf3 = (f3 == 6U) ? 0U : 1U;
            return 0x63U | (bf3 << 12) | (rs1_p << 15) |
                (((imm >> 1) & 0xfU) << 8) | (((imm >> 5) & 0x3fU) << 25) |
                (((imm >> 11) & 1U) << 7) | (((imm >> 12) & 1U) << 31);
        }
        return 0U;
    }
    if (q == 2U) {
        uint32_t rd = (c >> 7) & 0x1fU;
        uint32_t rs2 = (c >> 2) & 0x1fU;
        uint32_t sh = rs2 | (((c >> 12) & 1U) << 5);
        if (f3 == 0U) return 0x13U | (rd << 7) | (1U << 12) | (rd << 15) | (sh << 20);
        if (f3 == 1U || f3 == 3U) {
            uint32_t imm = (((c >> 5) & 3U) << 3) | (((c >> 12) & 1U) << 5) | (((c >> 2) & 7U) << 6);
            return ((f3 == 1U) ? 0x07U : 0x03U) | (rd << 7) | (3U << 12) | (2U << 15) | (imm << 20);
        }
        if (f3 == 2U) {
            uint32_t imm = (((c >> 4) & 7U) << 2) | (((c >> 12) & 1U) << 5) | (((c >> 2) & 3U) << 6);
            return 0x03U | (rd << 7) | (2U << 12) | (2U << 15) | (imm << 20);
        }
        if (f3 == 4U) {
            uint32_t b12 = (c >> 12) & 1U;
            if (!b12) {
                if (rs2 == 0U) return rd ? (0x67U | (rd << 15)) : 0U;
                return 0x33U | (rd << 7) | (rs2 << 20);
            } else {
                if (rs2 == 0U && rd == 0U) return 0x00100073U;
                if (rs2 == 0U) return 0x67U | (1U << 7) | (rd << 15);
                return 0x33U | (rd << 7) | (rd << 15) | (rs2 << 20);
            }
        }
        if (f3 == 5U || f3 == 7U) {
            uint32_t imm = (((c >> 10) & 7U) << 3) | (((c >> 7) & 7U) << 6);
            uint32_t op = (f3 == 5U) ? 0x27U : 0x23U;
            return op | ((imm & 0x1fU) << 7) | (3U << 12) | (2U << 15) | (rs2 << 20) | ((imm >> 5) << 25);
        }
        if (f3 == 6U) {
            uint32_t imm = (((c >> 9) & 0xfU) << 2) | (((c >> 7) & 3U) << 6);
            return 0x23U | ((imm & 0x1fU) << 7) | (2U << 12) | (2U << 15) | (rs2 << 20) | ((imm >> 5) << 25);
        }
    }
    return 0U;
}

#ifdef HOST_SIM
COLD_FN
int exec_fp_op(struct vm64_ctx *v, uint32_t ir)
{
    struct mvpu_rv64_cpu *c = &v->s->cpu;
    uint32_t op = ir & 0x7fU;
    uint32_t rd = (ir >> 7) & 0x1fU;
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint32_t rs2 = (ir >> 20) & 0x1fU;
    uint32_t rs3 = (ir >> 27) & 0x1fU;
    uint32_t fmt = (ir >> 25) & 3U; // 0=S, 1=D

    if (op == 0x43U || op == 0x47U || op == 0x4bU || op == 0x4fU) {
        uint64_t a = fmt ? c->f[rs1] : f32_to_f64(F32_UNBOX(c->f[rs1]));
        uint64_t b = fmt ? c->f[rs2] : f32_to_f64(F32_UNBOX(c->f[rs2]));
        uint64_t d = fmt ? c->f[rs3] : f32_to_f64(F32_UNBOX(c->f[rs3]));
        uint64_t p = f64_mul(a, b);
        if (op == 0x4bU || op == 0x4fU) p ^= (1ULL << 63);
        if (op == 0x47U || op == 0x4bU) d ^= (1ULL << 63);
        uint64_t r = f64_add(p, d);
        c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r));
        return 0;
    }

    uint32_t f7 = ir >> 25;
    uint32_t f5 = f7 >> 2;
    uint64_t a = fmt ? c->f[rs1] : f32_to_f64(F32_UNBOX(c->f[rs1]));
    uint64_t b = fmt ? c->f[rs2] : f32_to_f64(F32_UNBOX(c->f[rs2]));

    switch (f5) {
    case 0x00: { uint64_t r = f64_add(a, b); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x01: { uint64_t r = f64_sub(a, b); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x02: { uint64_t r = f64_mul(a, b); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x03: { uint64_t r = f64_div(a, b); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x0b: { uint64_t r = f64_sqrt(a); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x04:
        if (fmt == 0U) {
            uint32_t u1 = F32_UNBOX(c->f[rs1]), u2 = F32_UNBOX(c->f[rs2]);
            uint32_t s = (f3 == 0U) ? (u2 & 0x80000000U) : ((f3 == 1U) ? ((~u2) & 0x80000000U) : ((u1 ^ u2) & 0x80000000U));
            c->f[rd] = F32_BOX((u1 & 0x7fffffffU) | s);
        } else {
            uint64_t u1 = c->f[rs1], u2 = c->f[rs2];
            uint64_t s = (f3 == 0U) ? (u2 & (1ULL << 63)) : ((f3 == 1U) ? ((~u2) & (1ULL << 63)) : ((u1 ^ u2) & (1ULL << 63)));
            c->f[rd] = (u1 & 0x7fffffffffffffffULL) | s;
        }
        break;
    case 0x05: {
        int an = f64_is_nan(a), bn = f64_is_nan(b);
        uint64_t r;
        if (an && bn) r = F64_QNAN;
        else if (an) r = b;
        else if (bn) r = a;
        else if (f64_cmp_eq(a, b)) r = (f3 == 0U) ? (a | b) : (a & b);
        else r = (f3 == 0U) ? (f64_cmp_lt(a, b) ? a : b) : (f64_cmp_lt(b, a) ? a : b);
        c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r));
        break;
    }
    case 0x08:
        if (fmt == 0U) c->f[rd] = F32_BOX(f64_to_f32(c->f[rs1]));
        else c->f[rd] = f32_to_f64(F32_UNBOX(c->f[rs1]));
        break;
    case 0x14: {
        uint64_t r = 0ULL;
        if (f3 == 2U) r = f64_cmp_eq(a, b) ? 1ULL : 0ULL;
        else if (f3 == 1U) r = f64_cmp_lt(a, b) ? 1ULL : 0ULL;
        else if (f3 == 0U) r = (f64_cmp_lt(a, b) || f64_cmp_eq(a, b)) ? 1ULL : 0ULL;
        if (rd) c->x[rd] = r;
        break;
    }
    case 0x18: {
        int is_u = (rs2 & 1U) != 0U;
        int is_32 = (rs2 < 2U);
        int64_t r = f64_to_i64(a, is_u, is_32);
        if (rd) c->x[rd] = (uint64_t)r;
        break;
    }
    case 0x1a: {
        uint64_t r;
        if (rs2 == 0U) r = i64_to_f64((int64_t)(int32_t)c->x[rs1]);
        else if (rs2 == 1U) r = u64_to_f64((uint64_t)(uint32_t)c->x[rs1]);
        else if (rs2 == 2U) r = i64_to_f64((int64_t)c->x[rs1]);
        else r = u64_to_f64(c->x[rs1]);
        c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r));
        break;
    }
    case 0x1c:
        if (f3 == 0U) {
            if (rd) c->x[rd] = fmt ? c->f[rs1] : (uint64_t)(int64_t)(int32_t)c->f[rs1];
        } else if (f3 == 1U) {
            if (rd) c->x[rd] = f64_class(a);
        }
        break;
    case 0x1e:
        c->f[rd] = fmt ? c->x[rs1] : F32_BOX((uint32_t)c->x[rs1]);
        break;
    default:
        return 2;
    }
    return 0;
}
#endif

__attribute__((noinline))
COLD_FN
uint64_t exec_m64(uint32_t f3, uint64_t a, uint64_t b)
{
    uint64_t rem = 0ULL;
    switch (f3) {
    case 0: return a * b;
    case 1: return (uint64_t)mulh64((int64_t)a, (int64_t)b);
    case 2: return (uint64_t)mulhsu64((int64_t)a, b);
    case 3: return mulhu64(a, b);
    case 4: return (uint64_t)sdiv64((int64_t)a, (int64_t)b);
    case 5: return udivmod64(a, b, 0);
    case 6: return (uint64_t)srem64((int64_t)a, (int64_t)b);
    case 7: udivmod64(a, b, &rem); return rem;
    }
    return 0ULL;
}

__attribute__((noinline))
COLD_FN
int exec_m32(uint32_t f3, uint32_t a, uint32_t b, uint32_t *out)
{
    switch (f3) {
    case 0: *out = a * b; return 0;
    case 4:
        if (b == 0U) *out = 0xffffffffU;
        else if (a == 0x80000000U && b == 0xffffffffU) *out = a;
        else *out = (uint32_t)((int32_t)a / (int32_t)b);
        return 0;
    case 5: *out = (b == 0U) ? 0xffffffffU : (a / b); return 0;
    case 6:
        if (b == 0U) *out = a;
        else if (a == 0x80000000U && b == 0xffffffffU) *out = 0U;
        else *out = (uint32_t)((int32_t)a % (int32_t)b);
        return 0;
    case 7: *out = (b == 0U) ? a : (a % b); return 0;
    default: return 2;
    }
}

COLD_FN
int exec_amo(struct vm64_ctx *v, uint32_t ir)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint64_t *x = c->x;
    uint32_t rd = (ir >> 7) & 0x1fU;
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint32_t rs2 = (ir >> 20) & 0x1fU;
    uint64_t va = x[rs1];
    uint32_t sz = (f3 == 2U) ? 4U : 8U;
    uint32_t amo = ir >> 27;

    if (v->smp_mode && v->vlm_locks) {
        uint64_t pa = 0ULL;
        int acc = (amo == 2U) ? 1 : 2;
        int err = sv39_translate(v, va, acc, &pa);
        if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
        if (pa >= MVPU64_RAM_BASE && pa - MVPU64_RAM_BASE <= (uint64_t)v->ram_size - sz) {
            uint32_t ofs = (uint32_t)(pa - MVPU64_RAM_BASE);
            uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
            int hit = -1;
            int in_m = 0;
            if (amo != 2U && amo != 3U) {
                if (ir & (1U << 25)) smp_pub_flush(v);
                if (ir & (1U << 26)) smp_sync_peer(v);
                hit = smp_dc_find(v, line_ofs);
                if (hit >= 0 && (v->smp_dc_tags[hit] & SMP_DC_DIRTY))
                    in_m = 1;
            } else {
                hit = smp_dc_find(v, line_ofs);
                if (hit >= 0 && (v->smp_dc_tags[hit] & SMP_DC_DIRTY))
                    smp_wb_flush_one(v, (uint32_t)hit);
            }
            if (amo == 2U) {
                for (;;) {
                    smp_wb_wait_peer(v, line_ofs);
                    smp_amo_acquire(v);
                    if (!smp_peer_has_m(v, line_ofs)) break;
                    smp_amo_release(v);
                }
                volatile uint32_t *wptr = (volatile uint32_t *)(v->ram + ofs);
                uint64_t val = (sz == 4U) ? (uint64_t)wptr[0] :
                    ((uint64_t)wptr[0] | ((uint64_t)wptr[1] << 32));
                smp_amo_release(v);
                smp_sync_peer(v);
                c->lr_addr = va;
                c->lr_valid = 1U;
                if (rd) x[rd] = (sz == 4U) ? (uint64_t)(int64_t)(int32_t)val : val;
                return 0;
            }
            if (amo == 3U) {
                if (c->lr_valid && c->lr_addr == va) {
                    for (;;) {
                        smp_wb_wait_peer(v, line_ofs);
                        smp_amo_acquire(v);
                        if (!smp_peer_has_m(v, line_ofs)) break;
                        smp_amo_release(v);
                    }
                    volatile uint32_t *wptr = (volatile uint32_t *)(v->ram + ofs);
                    if (sz == 4U) wptr[0] = (uint32_t)x[rs2];
                    else { wptr[0] = (uint32_t)x[rs2]; wptr[1] = (uint32_t)(x[rs2] >> 32); }
                    smp_inv_line(v, ofs);
                    smp_pub_line(v, line_ofs);
                    smp_pub_flush(v);
                    smp_amo_release(v);
                    smp_sync_peer(v);
                    c->lr_valid = 0U;
                    if (rd) x[rd] = 0ULL;
                } else {
                    c->lr_valid = 0U;
                    if (rd) x[rd] = 1ULL;
                }
                return 0;
            }
            volatile uint32_t *wptr;
            if (in_m) {
                wptr = (volatile uint32_t *)(v->smp_dc_data +
                    ((uint32_t)hit << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK));
            } else {
                for (;;) {
                    smp_wb_wait_peer(v, line_ofs);
                    smp_amo_acquire(v);
                    if (!smp_peer_has_m(v, line_ofs)) break;
                    smp_amo_release(v);
                }
                wptr = (volatile uint32_t *)(v->ram + ofs);
            }
            uint64_t oldv = (sz == 4U) ? (uint64_t)wptr[0] :
                ((uint64_t)wptr[0] | ((uint64_t)wptr[1] << 32));
            uint64_t src = x[rs2];
            uint64_t newv = src;
            int bad = 0;
            if (sz == 4U) {
                uint32_t o32 = (uint32_t)oldv, s32 = (uint32_t)src;
                switch (amo) {
                case 1: newv = s32; break;
                case 0: newv = o32 + s32; break;
                case 4: newv = o32 ^ s32; break;
                case 12: newv = o32 & s32; break;
                case 8: newv = o32 | s32; break;
                case 16: newv = ((int32_t)o32 < (int32_t)s32) ? o32 : s32; break;
                case 20: newv = ((int32_t)o32 > (int32_t)s32) ? o32 : s32; break;
                case 24: newv = (o32 < s32) ? o32 : s32; break;
                case 28: newv = (o32 > s32) ? o32 : s32; break;
                default: bad = 1; break;
                }
                if (!bad) {
                    wptr[0] = (uint32_t)newv;
                    if (!in_m) {
                        smp_inv_line(v, ofs);
                        smp_pub_line(v, line_ofs);
                    }
                }
                if (!in_m) {
                    smp_pub_flush(v);
                    smp_amo_release(v);
                    smp_sync_peer(v);
                }
                if (bad) { raise_s_trap(v, 2ULL, ir); return 1; }
                if (rd) x[rd] = (uint64_t)(int64_t)(int32_t)o32;
            } else {
                switch (amo) {
                case 1: newv = src; break;
                case 0: newv = oldv + src; break;
                case 4: newv = oldv ^ src; break;
                case 12: newv = oldv & src; break;
                case 8: newv = oldv | src; break;
                case 16: newv = ((int64_t)oldv < (int64_t)src) ? oldv : src; break;
                case 20: newv = ((int64_t)oldv > (int64_t)src) ? oldv : src; break;
                case 24: newv = (oldv < src) ? oldv : src; break;
                case 28: newv = (oldv > src) ? oldv : src; break;
                default: bad = 1; break;
                }
                if (!bad) {
                    wptr[0] = (uint32_t)newv;
                    wptr[1] = (uint32_t)(newv >> 32);
                    if (!in_m) {
                        smp_inv_line(v, ofs);
                        smp_pub_line(v, line_ofs);
                    }
                }
                if (!in_m) {
                    smp_pub_flush(v);
                    smp_amo_release(v);
                    smp_sync_peer(v);
                }
                if (bad) { raise_s_trap(v, 2ULL, ir); return 1; }
                if (rd) x[rd] = oldv;
            }
            return 0;
        }
    }

    if (amo == 2U) {
        uint64_t val = 0ULL;
        int err = vmem_read(v, va, sz, &val);
        if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
        c->lr_addr = va;
        c->lr_valid = 1U;
        if (rd) x[rd] = (sz == 4U) ? (uint64_t)(int64_t)(int32_t)val : val;
        return 0;
    }
    if (amo == 3U) {
        if (c->lr_valid && c->lr_addr == va) {
            int err = vmem_write(v, va, sz, x[rs2]);
            if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
            c->lr_valid = 0U;
            if (rd) x[rd] = 0ULL;
        } else {
            c->lr_valid = 0U;
            if (rd) x[rd] = 1ULL;
        }
        return 0;
    }
    uint64_t oldv = 0ULL;
    int err = vmem_read(v, va, sz, &oldv);
    if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
    uint64_t src = x[rs2];
    uint64_t newv = src;
    if (sz == 4U) {
        uint32_t o32 = (uint32_t)oldv, s32 = (uint32_t)src;
        switch (amo) {
        case 1: newv = s32; break;
        case 0: newv = o32 + s32; break;
        case 4: newv = o32 ^ s32; break;
        case 12: newv = o32 & s32; break;
        case 8: newv = o32 | s32; break;
        case 16: newv = ((int32_t)o32 < (int32_t)s32) ? o32 : s32; break;
        case 20: newv = ((int32_t)o32 > (int32_t)s32) ? o32 : s32; break;
        case 24: newv = (o32 < s32) ? o32 : s32; break;
        case 28: newv = (o32 > s32) ? o32 : s32; break;
        default: raise_s_trap(v, 2ULL, ir); return 1;
        }
        err = vmem_write(v, va, 4U, newv);
        if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
        if (rd) x[rd] = (uint64_t)(int64_t)(int32_t)o32;
    } else {
        switch (amo) {
        case 1: newv = src; break;
        case 0: newv = oldv + src; break;
        case 4: newv = oldv ^ src; break;
        case 12: newv = oldv & src; break;
        case 8: newv = oldv | src; break;
        case 16: newv = ((int64_t)oldv < (int64_t)src) ? oldv : src; break;
        case 20: newv = ((int64_t)oldv > (int64_t)src) ? oldv : src; break;
        case 24: newv = (oldv < src) ? oldv : src; break;
        case 28: newv = (oldv > src) ? oldv : src; break;
        default: raise_s_trap(v, 2ULL, ir); return 1;
        }
        err = vmem_write(v, va, 8U, newv);
        if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
        if (rd) x[rd] = oldv;
    }
    return 0;
}

COLD_FN
int exec_system(struct vm64_ctx *v, uint32_t ir, uint64_t next_pc, uint64_t cur_cycle)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint64_t *x = c->x;
    uint32_t rd = (ir >> 7) & 0x1fU;
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint32_t f7 = ir >> 25;
    uint32_t csr = ir >> 20;

    if (f3 == 0U) {
        if (csr == 0x000U) {
            if (c->priv == 1U) {
                handle_sbi(v);
                c->pc = next_pc;
                return (v->exit_code != MVPU64_EXIT_BUDGET) ? 2 : 1;
            }
            raise_s_trap(v, 8ULL, 0ULL);
            return 1;
        }
        if (csr == 0x001U) {
            raise_s_trap(v, 3ULL, c->pc);
            return 1;
        }
        if (csr == 0x102U) {
            if (c->priv < 1U) { raise_s_trap(v, 2ULL, ir); return 1; }
            uint64_t spie = (c->sstatus >> 5) & 1ULL;
            uint64_t spp = (c->sstatus >> 8) & 1ULL;
            c->sstatus = (c->sstatus & ~0x122ULL) | (spie << 1) | (1ULL << 5);
            c->priv = (uint32_t)spp;
            c->pc = c->sepc;
            vl_sync_gen(v);
            l0_clear_all(v);
            if ((c->sip & c->sie) && (c->priv == 0U || (c->sstatus & 2ULL)))
                return 2;
            return 1;
        }
        if (csr == 0x105U) {
            c->pc = next_pc;
            if (c->sip & c->sie)
                return 1;
            if (v->smp_mode && v->vlm_locks && smp_wfi_wait(v))
                return 2;
            c->wfi = 1U;
            v->exit_code = MVPU64_EXIT_WFI;
            return 2;
        }
        if (f7 == 0x09U) {
            tlb_flush(v);
            return 0;
        }
        raise_s_trap(v, 2ULL, ir);
        return 1;
    }

    uint64_t old = 0ULL;
    switch (csr) {
    case 0x001U: old = c->fcsr & 0x1fU; break;
    case 0x002U: old = (c->fcsr >> 5) & 7U; break;
    case 0x003U: old = c->fcsr & 0xffU; break;
    case 0x100U: old = c->sstatus; break;
    case 0x104U: old = c->sie; break;
    case 0x105U: old = c->stvec; break;
    case 0x106U: old = c->scounteren; break;
    case 0x140U: old = c->sscratch; break;
    case 0x141U: old = c->sepc; break;
    case 0x142U: old = c->scause; break;
    case 0x143U: old = c->stval; break;
    case 0x144U: old = c->sip; break;
    case 0x14dU: old = c->stimecmp; break;
    case 0x180U: old = c->satp; break;
    case 0xc00U: old = cur_cycle; break;
    case 0xc01U: old = c->timer; break;
    case 0xc02U: old = cur_cycle; break;
    default: old = 0ULL; break;
    }
    uint64_t src = (f3 & 4U) ? (uint64_t)rs1 : x[rs1];
    uint64_t nv = old;
    uint32_t op2 = f3 & 3U;
    int do_wr = (op2 == 1U) || (rs1 != 0U);
    if (op2 == 1U) nv = src;
    else if (op2 == 2U) nv = old | src;
    else if (op2 == 3U) nv = old & ~src;
    if (rd) x[rd] = old;
    if (do_wr) {
        switch (csr) {
        case 0x001U: c->fcsr = (c->fcsr & ~0x1fU) | ((uint32_t)nv & 0x1fU); break;
        case 0x002U: c->fcsr = (c->fcsr & ~0xe0U) | (((uint32_t)nv & 7U) << 5); break;
        case 0x003U: c->fcsr = (uint32_t)nv & 0xffU; break;
        case 0x100U: {
            uint64_t prev_s = c->sstatus;
            c->sstatus = (nv & 0x000de762ULL) | (2ULL << 32) | (3ULL << 13);
            if ((prev_s ^ c->sstatus) & 0xc0000ULL) {
                vl_bump_data_pc(v, 1);
                l0_clear_all(v);
            }
            if ((c->sip & c->sie) && (c->sstatus & 2ULL)) {
                c->pc = next_pc;
                return 2;
            }
            break;
        }
        case 0x104U:
            c->sie = nv & 0x222ULL;
            if ((c->sip & c->sie) && (c->sstatus & 2ULL)) {
                c->pc = next_pc;
                return 2;
            }
            break;
        case 0x105U: c->stvec = nv; break;
        case 0x106U: c->scounteren = nv; break;
        case 0x140U: c->sscratch = nv; break;
        case 0x141U: c->sepc = nv; break;
        case 0x142U: c->scause = nv; break;
        case 0x143U: c->stval = nv; break;
        case 0x144U: c->sip = (c->sip & ~2ULL) | (nv & 2ULL); break;
        case 0x14dU: c->stimecmp = nv; c->sip &= ~(1ULL << 5); break;
        case 0x180U:
            if ((nv >> 60) == 0ULL || (nv >> 60) == 8ULL) {
                c->satp = nv;
                tlb_flush(v);
            }
            break;
        default: break;
        }
    }
    return 0;
}

COLD_FN

int exec_load_fp(struct vm64_ctx *v, uint32_t ir, uint64_t pc)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint32_t rd = (ir >> 7) & 0x1fU;
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint64_t va = c->x[rs1] + (uint64_t)(int64_t)((int32_t)ir >> 20);
    uint32_t sz = (f3 == 2U) ? 4U : 8U;
    uint64_t val = 0ULL;
    int err = vmem_read(v, va, sz, &val);
    if (err) {
        c->pc = pc;
        raise_s_trap(v, (uint64_t)err, va);
        return 1;
    }
    c->f[rd] = (sz == 4U) ? F32_BOX((uint32_t)val) : val;
    return 0;
}

COLD_FN
int exec_store_fp(struct vm64_ctx *v, uint32_t ir, uint64_t pc)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint32_t rs2 = (ir >> 20) & 0x1fU;
    int32_t imm = (int32_t)(((ir >> 7) & 0x1fU) | ((ir & 0xfe000000U) >> 20));
    if (imm & 0x800) imm |= (int32_t)0xfffff000U;
    uint64_t va = c->x[rs1] + (uint64_t)(int64_t)imm;
    uint32_t sz = (f3 == 2U) ? 4U : 8U;
    int err = vmem_write(v, va, sz, c->f[rs2]);
    if (err) {
        c->pc = pc;
        raise_s_trap(v, (uint64_t)err, va);
        return 1;
    }
    return 0;
}

COLD_FN

void handle_fence_op(struct vm64_ctx *v, uint32_t f3)
{
    if (f3 == 0U && v->smp_mode) {
        smp_pub_flush(v);
        smp_amo_release(v);
#ifndef HOST_SIM
        __asm__ volatile("fence rw,rw" ::: "memory");
#else
        __sync_synchronize();
#endif
        smp_sync_peer(v);
    } else if (f3 == 1U) {
        v->ctrl->vlm_l2_flags |= 32U;
        if (v->smp_mode) {
            smp_wb_flush_all(v);
            smp_pub_flush(v);
            smp_inv_l1(v);
            if (v->vlm_locks) v->peer_inv_tail = v->vlm_locks->inv_head[v->hart_id ^ 1U];
        } else {
            vl_bump_data_pc(v, 1);
            v->l0_pc_base = L0_INVALID_BASE;
            v->l0_pc_ptr = NULL;
        }
    }
}

#ifndef HOST_SIM
#endif

