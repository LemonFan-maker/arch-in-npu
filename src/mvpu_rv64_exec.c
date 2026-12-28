#include "mvpu_rv64_internal.h"
#ifndef HOST_SIM
#define SOFTFP_INT_ONLY
#endif
#include "softfp.h"

COLD_FN
uint32_t expand_rvc(uint16_t c)
{
    uint32_t q = c & 3U;
    uint32_t f3 = c >> 13;
    uint32_t rd = (c >> 7) & 0x1fU;
    uint32_t rs2 = (c >> 2) & 0x1fU;
    uint32_t rd_p = 8U + (rs2 & 7U);
    uint32_t rs1_p = 8U + (rd & 7U);
    uint32_t sign = (c >> 12) & 1U;
    uint32_t imm6 = rs2 | (sign << 5);

    if (q == 3U)
        return 0U;

    if (q != 1U) {
        if (f3 == 0U) {
            if (q == 2U)
                return 0x1013U | (rd << 7) | (rd << 15) | (imm6 << 20);
            uint32_t imm = (((c >> 6) & 1U) << 2) | (((c >> 5) & 1U) << 3) |
                (((c >> 11) & 3U) << 4) | (((c >> 7) & 0xfU) << 6);
            return imm ? 0x10013U | (rd_p << 7) | (imm << 20) : 0U;
        }
        if (f3 == 4U) {
            if (q == 0U)
                return 0U;
            if (rs2)
                return 0x33U | (rd << 7) | ((sign ? rd : 0U) << 15) | (rs2 << 20);
            if (rd)
                return 0x67U | (sign << 7) | (rd << 15);
            return sign ? 0x00100073U : 0U;
        }

        int store = f3 >= 5U;
        uint32_t width = (f3 & 1U) ? 3U : 2U;
        uint32_t op = (f3 & 3U) == 1U ? 0x07U : 0x03U;
        uint32_t rs1, reg, imm;
        if (q == 0U) {
            rs1 = rs1_p;
            reg = rd_p;
            imm = (((c >> 10) & 7U) << 3) | (((c >> 5) & 1U) << 6);
            if (c & 0x40U)
                imm |= width == 2U ? 4U : 128U;
        } else {
            rs1 = 2U;
            reg = store ? rs2 : rd;
            if (store)
                imm = width == 2U ? (((c >> 9) & 0xfU) << 2) | (((c >> 7) & 3U) << 6) :
                    (((c >> 10) & 7U) << 3) | (((c >> 7) & 7U) << 6);
            else
                imm = width == 2U ? (((c >> 4) & 7U) << 2) | (((c >> 2) & 3U) << 6) | (sign << 5) :
                    (((c >> 5) & 3U) << 3) | (((c >> 2) & 7U) << 6) | (sign << 5);
        }
        op |= (width << 12) | (rs1 << 15);
        if (store)
            return (op | 0x20U) | ((imm & 0x1fU) << 7) | (reg << 20) | ((imm >> 5) << 25);
        return op | (reg << 7) | (imm << 20);
    }

    uint32_t simm6 = (imm6 ^ 0x20U) - 0x20U;
    if (f3 <= 2U) {
        uint32_t op = f3 == 1U ? 0x1bU : 0x13U;
        return op | (rd << 7) | ((f3 == 2U ? 0U : rd) << 15) | (simm6 << 20);
    }
    if (f3 == 3U) {
        if (rd == 2U) {
            uint32_t imm = (((c >> 6) & 1U) << 4) | (((c >> 2) & 1U) << 5) |
                (((c >> 5) & 1U) << 6) | (((c >> 3) & 3U) << 7) | (sign << 9);
            if (imm == 0U) return 0U;
            imm = (imm ^ 0x200U) - 0x200U;
            return 0x10113U | (imm << 20);
        }
        return imm6 ? 0x37U | (rd << 7) | (simm6 << 12) : 0U;
    }
    if (f3 == 4U) {
        uint32_t sub = (c >> 10) & 3U;
        uint32_t regs = (rs1_p << 7) | (rs1_p << 15);
        if (sub < 2U)
            return 0x5013U | regs | (imm6 << 20) | (sub << 30);
        if (sub == 2U)
            return 0x7013U | regs | (simm6 << 20);
        uint32_t op2 = (c >> 5) & 3U;
        if (sign && op2 >= 2U)
            return 0U;
        regs |= rd_p << 20;
        if (op2 == 0U)
            return (sign ? 0x4000003bU : 0x40000033U) | regs;
        if (sign)
            return 0x3bU | regs;
        uint32_t alu = op2 == 1U ? 4U : op2 + 4U;
        return 0x33U | (alu << 12) | regs;
    }
    if (f3 == 5U) {
        uint32_t imm = (((c >> 3) & 7U) << 1) | (((c >> 11) & 1U) << 4) |
            (((c >> 2) & 1U) << 5) | (((c >> 7) & 1U) << 6) | (((c >> 6) & 1U) << 7) |
            (((c >> 9) & 3U) << 8) | (((c >> 8) & 1U) << 10);
        return 0x6fU | ((imm & 0x7feU) << 20) | ((0U - sign) & 0x801ff000U);
    }
    uint32_t imm = (((c >> 3) & 3U) << 1) | (((c >> 10) & 3U) << 3) |
        (((c >> 2) & 1U) << 5) | (((c >> 5) & 3U) << 6);
    return 0x63U | ((f3 & 1U) << 12) | (rs1_p << 15) |
        ((imm & 0x1eU) << 7) | ((imm & 0xe0U) << 20) | ((0U - sign) & 0xf0000080U);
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

COLD_FN uint64_t exec_m64(uint32_t f3, uint64_t a, uint64_t b)
{
    if (f3 == 0U)
        return a * b;
    if (f3 < 4U) {
        uint64_t hi = mulhu64(a, b);
        if (f3 != 3U && (int64_t)a < 0)
            hi -= b;
        if (f3 == 1U && (int64_t)b < 0)
            hi -= a;
        return hi;
    }
    int remainder = f3 & 2U;
    if (!b)
        return remainder ? a : UINT64_MAX;
    int signed_op = !(f3 & 1U);
    int neg_a = signed_op && (int64_t)a < 0;
    int neg_b = signed_op && (int64_t)b < 0;
    uint64_t n = neg_a ? -a : a;
    uint64_t d = neg_b ? -b : b;
    uint64_t r = n;
    uint64_t q = n < d ? 0ULL : udivmod64(n, d, &r);
    uint64_t result = remainder ? r : q;
    int neg = remainder ? neg_a : (neg_a ^ neg_b);
    return neg ? -result : result;
}

COLD_FN int exec_m32(uint32_t f3, uint32_t a, uint32_t b, uint32_t *out)
{
    switch (f3) {
    case 0: *out = a * b; return 0;
#ifndef HOST_SIM
    case 4: __asm__("div %0, %1, %2" : "=r"(*out) : "r"(a), "r"(b)); return 0;
    case 5: __asm__("divu %0, %1, %2" : "=r"(*out) : "r"(a), "r"(b)); return 0;
    case 6: __asm__("rem %0, %1, %2" : "=r"(*out) : "r"(a), "r"(b)); return 0;
    case 7: __asm__("remu %0, %1, %2" : "=r"(*out) : "r"(a), "r"(b)); return 0;
#else
    case 4:
        if (b == 0U) *out = UINT32_MAX;
        else if (a == 0x80000000U && b == UINT32_MAX) *out = a;
        else *out = (uint32_t)((int32_t)a / (int32_t)b);
        return 0;
    case 5: *out = (b == 0U) ? UINT32_MAX : a / b; return 0;
    case 6:
        if (b == 0U) *out = a;
        else if (a == 0x80000000U && b == UINT32_MAX) *out = 0U;
        else *out = (uint32_t)((int32_t)a % (int32_t)b);
        return 0;
    case 7: *out = (b == 0U) ? a : a % b; return 0;
#endif
    default: return 2;
    }
}

static COLD_FN uint64_t amo_compute(uint32_t amo, uint32_t size, uint64_t old, uint64_t src)
{
    switch (amo) {
    case 0: return old + src;
    case 4: return old ^ src;
    case 8: return old | src;
    case 12: return old & src;
    case 16:
    case 20:
        if (size == 4U) {
            old = (uint64_t)(int64_t)(int32_t)old;
            src = (uint64_t)(int64_t)(int32_t)src;
        }
        return ((int64_t)old < (int64_t)src) == (amo == 16U) ? old : src;
    case 24:
    case 28:
        if (size == 4U) {
            old = (uint32_t)old;
            src = (uint32_t)src;
        }
        return (old < src) == (amo == 24U) ? old : src;
    default: return src;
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
    if (!(0x1111111fU & (1U << amo))) {
        raise_s_trap(v, 2ULL, ir);
        return 1;
    }

    if (v->smp_mode && v->vlm_locks) {
        if (v->vlm_locks->wb_req[v->hart_id])
            smp_wb_service_req(v);
        uint64_t pa;
        int err = sv39_translate(v, va, amo == 2U ? 1 : 2, &pa);
        if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
        if (pa >= MVPU64_RAM_BASE && pa - MVPU64_RAM_BASE <= (uint64_t)v->ram_size - sz) {
            uint32_t ofs = (uint32_t)(pa - MVPU64_RAM_BASE);
            uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
            int lr_or_sc = (amo == 2U || amo == 3U);
            if (!lr_or_sc) {
                if (ir & (1U << 25)) smp_pub_flush(v);
                if (ir & (1U << 26)) smp_sync_peer(v);
            }
            int hit = smp_dc_find(v, line_ofs);
            int in_m = hit >= 0 && (v->smp_dc_tags[hit] & SMP_DC_DIRTY);
            if (amo == 3U && (in_m || c->lr_valid != 2U || c->lr_addr != pa)) {
                c->lr_valid = 0U;
                if (rd) x[rd] = 1ULL;
                return 0;
            }
            if (amo == 2U && in_m) {
                smp_wb_flush_one(v, (uint32_t)hit);
                in_m = 0;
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
            if (lr_or_sc) {
                uint32_t head = v->vlm_locks->inv_head[v->hart_id ^ 1U];
                if (amo == 2U) {
                    v->lr_inv_head = head;
                } else if (head - v->lr_inv_head > MVPU64_INV_RING_SIZE ||
                    smp_peer_updated(v, line_ofs, v->lr_inv_head, head)) {
                    c->lr_valid = 0U;
                    smp_amo_release(v);
                    if (rd) x[rd] = 1ULL;
                    return 0;
                }
            }

            uint64_t old = 0ULL;
            uint64_t value = x[rs2];
            if (amo != 3U) {
                old = wptr[0];
                if (sz == 8U)
                    old |= (uint64_t)wptr[1] << 32;
                if (amo != 2U)
                    value = amo_compute(amo, sz, old, value);
            }
            if (amo != 2U) {
                wptr[0] = (uint32_t)value;
                if (sz == 8U)
                    wptr[1] = (uint32_t)(value >> 32);
                if (!in_m) {
                    smp_inv_line(v, ofs);
                    smp_pub_line(v, line_ofs);
                }
            }
            if (!in_m) {
                if (amo != 2U) smp_pub_flush(v);
                smp_amo_release(v);
                smp_sync_peer(v);
            }
            if (amo == 2U) {
                c->lr_addr = pa;
                c->lr_valid = 2U;
            } else if (amo == 3U) {
                c->lr_valid = 0U;
            }
            if (rd)
                x[rd] = sz == 4U ? (uint64_t)(int64_t)(int32_t)old : old;
            return 0;
        }
    }

    if (amo == 3U) {
        uint64_t result = 1ULL;
        if (c->lr_valid && c->lr_addr == va) {
            int err = vmem_write(v, va, sz, x[rs2]);
            if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
            result = 0ULL;
        }
        c->lr_valid = 0U;
        if (rd) x[rd] = result;
        return 0;
    }

    uint64_t old;
    int err = vmem_read(v, va, sz, &old);
    if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
    if (amo == 2U) {
        c->lr_addr = va;
        c->lr_valid = 1U;
    } else {
        uint64_t value = amo_compute(amo, sz, old, x[rs2]);
        err = vmem_write(v, va, sz, value);
        if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
    }
    if (rd)
        x[rd] = sz == 4U ? (uint64_t)(int64_t)(int32_t)old : old;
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
            uint32_t status = (uint32_t)c->sstatus;
            uint32_t spp = (status >> 8) & 1U;
            c->sstatus = (c->sstatus & ~0x122ULL) | ((status >> 4) & 2U) | 0x20U;
            c->priv = spp;
            c->pc = c->sepc;
            vl_sync_gen(v);
            l0_clear_all(v);
            if ((!spp || (status & 0x20U)) && (c->sip & c->sie))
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

    uint64_t *reg = NULL;
    uint64_t old = 0ULL;
    switch (csr) {
    case 0x001U: old = c->fcsr & 0x1fU; break;
    case 0x002U: old = (c->fcsr >> 5) & 7U; break;
    case 0x003U: old = c->fcsr & 0xffU; break;
    case 0x100U: reg = &c->sstatus; break;
    case 0x104U: reg = &c->sie; break;
    case 0x105U: reg = &c->stvec; break;
    case 0x106U: reg = &c->scounteren; break;
    case 0x140U: reg = &c->sscratch; break;
    case 0x141U: reg = &c->sepc; break;
    case 0x142U: reg = &c->scause; break;
    case 0x143U: reg = &c->stval; break;
    case 0x144U: reg = &c->sip; break;
    case 0x14dU: reg = &c->stimecmp; break;
    case 0x180U: reg = &c->satp; break;
    case 0xc00U:
    case 0xc02U: old = cur_cycle; break;
    case 0xc01U: old = c->timer; break;
    case 0xcc0U: old = v->ctrl->bench_wall_us; break;
    default: break;
    }
    if (reg)
        old = *reg;
    uint64_t src = (f3 & 4U) ? (uint64_t)rs1 : x[rs1];
    if (rd)
        x[rd] = old;
    uint32_t op2 = f3 & 3U;
    if (op2 != 1U && rs1 == 0U)
        return 0;
    uint64_t nv = old;
    if (op2 == 1U) nv = src;
    else if (op2 == 2U) nv = old | src;
    else if (op2 == 3U) nv = old & ~src;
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
    case 0x144U: c->sip = (c->sip & ~2ULL) | (nv & 2ULL); break;
    case 0x14dU: c->stimecmp = nv; c->sip &= ~(1ULL << 5); break;
    case 0x180U:
        if ((nv >> 60) == 0ULL || (nv >> 60) == 8ULL) {
            c->satp = nv;
            tlb_flush(v);
        }
        break;
    default:
        if (reg) *reg = nv;
        break;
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

