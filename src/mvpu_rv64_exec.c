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

#define FP_FF_NX 1U
#define FP_FF_NV 16U
#define FP_F32_QNAN 0x7fc00000U
#define FP_F64_QNAN 0x7ff8000000000000ULL
#define FP_FALLBACK 0x7ff0000000000001ULL

static COLD_FN uint64_t fp_pack_d(struct mvpu_rv64_cpu *c, uint32_t sign, int32_t exp, uint64_t sig)
{
    if ((int64_t)sig < 0) {
        sig = (sig >> 1) | (sig & 1ULL);
        exp++;
    } else {
        while (!((uint32_t)(sig >> 32) & 0x40000000U)) {
            sig += sig;
            exp--;
        }
    }
    if (exp <= 0)
        return FP_FALLBACK;
    uint32_t rem = (uint32_t)sig & 0x3ffU;
    uint64_t frac = sig >> 10;
    if (rem > 0x200U || (rem == 0x200U && ((uint32_t)frac & 1U))) {
        frac++;
        if ((uint32_t)(frac >> 32) == 0x00200000U)
            exp++;
    }
    if (exp >= 0x7ff)
        return FP_FALLBACK;
    if (rem) c->fcsr |= FP_FF_NX;
    return ((uint64_t)((sign << 31) | ((uint32_t)exp << 20)) << 32) | (frac & 0x000fffffffffffffULL);
}

static COLD_FN uint32_t fp_classify(uint64_t v, uint32_t is_d)
{
    uint32_t hi = (uint32_t)(v >> 32), lo = (uint32_t)v;
    uint32_t s = hi >> 31, mag = hi & 0x7fffffffU;
    uint32_t inf = is_d ? 0x7ff00000U : 0x7f800000U;
    if (mag > inf || (mag == inf && lo))
        return (hi & (is_d ? 0x80000U : 0x400000U)) ? 512U : 256U;
    uint32_t b = 1U;
    if (mag == inf) b = 0U;
    else if (!(mag | lo)) b = 3U;
    else if (mag < (is_d ? 0x100000U : 0x800000U)) b = 2U;
    return 1U << (s ? b : (7U - b));
}

static COLD_FN int fp_cmp(uint64_t a, uint64_t b)
{
    // 0=eq, 1=lt, 2=gt
    if (a == b || !((a | b) << 1)) return 0;
    int64_t sa = (int64_t)a, sb = (int64_t)b;
    return ((sa < 0 && sb < 0) ? (a > b) : (sa < sb)) ? 1 : 2;
}

static COLD_FN uint64_t fp_load_norm(const struct mvpu_rv64_cpu *c, uint32_t r, uint32_t is_d)
{
    uint64_t v = c->f[r];
    if (is_d) return v;
    uint32_t u = ((uint32_t)(v >> 32) == 0xffffffffU) ? (uint32_t)v : FP_F32_QNAN;
    return (uint64_t)u << 32;
}

static COLD_FN uint64_t fp_sig_d(uint64_t v)
{
    uint32_t hi = ((uint32_t)(v >> 32) & 0xfffffU) | 0x100000U;
    return (((uint64_t)hi << 32) | (uint32_t)v) << 10;
}

static COLD_FN uint64_t fp_add_d(struct mvpu_rv64_cpu *c, uint64_t a, uint64_t b)
{
    uint32_t ca = fp_classify(a, 1U), cb = fp_classify(b, 1U);
    if ((ca | cb) & 0x3a5U)
        return FP_FALLBACK;
    if (ca & 0x18U)
        return (cb & 0x18U) ? ((a & b) & (1ULL << 63)) : b;
    if (cb & 0x18U)
        return a;
    if (fp_cmp(a & ~(1ULL << 63), b & ~(1ULL << 63)) == 1) {
        uint64_t t = a; a = b; b = t;
    }
    int32_t xa = (int32_t)(((uint32_t)(a >> 32) >> 20) & 0x7ffU);
    int32_t xb = (int32_t)(((uint32_t)(b >> 32) >> 20) & 0x7ffU);
    uint64_t ma = fp_sig_d(a), mb = fp_sig_d(b);
    int32_t diff = xa - xb;
    if (diff >= 63) mb = 1ULL;
    else while (diff-- > 0) mb = (mb >> 1) | (mb & 1ULL);
    uint64_t sum = ((int64_t)(a ^ b) >= 0) ? (ma + mb) : (ma - mb);
    if (!sum) return 0ULL;
    return fp_pack_d(c, (uint32_t)(a >> 63), xa, sum);
}

COLD_FN
int exec_fp_fast(struct vm64_ctx *v, uint32_t ir)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    (void)v;
    if ((ir & 0x7fU) != 0x53U || !((c->sstatus >> 13) & 3U))
        return 0;
    uint32_t is_d = (ir >> 25) & 3U;
    if (is_d > 1U)
        return 0;
    uint32_t f5 = ir >> 27;
    uint32_t rd = (ir >> 7) & 0x1fU;
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint32_t rs2 = (ir >> 20) & 0x1fU;
    uint32_t rm = (f3 == 7U) ? ((c->fcsr >> 5) & 7U) : f3;
    uint64_t res = 0ULL;
    uint32_t out_f = 1U;
    uint32_t nv = 0U;

    if (f5 == 0x1eU) {
        if (rs2 || f3) return 0;
        res = c->x[rs1];
        goto store;
    }
    if (f5 == 0x1aU) {
        if (!is_d || rs2 > 3U || rm) return 0;
        uint64_t uv = c->x[rs1];
        uint32_t sign = 0U;
        if (rs2 < 2U)
            uv = (rs2 & 1U) ? (uint32_t)uv : (uint64_t)(int64_t)(int32_t)uv;
        if (!(rs2 & 1U) && (int64_t)uv < 0) {
            sign = 1U;
            uv = 0ULL - uv;
        }
        if (uv) res = fp_pack_d(c, sign, 1085, uv);
        goto store;
    }
    if (f5 == 0x1cU) {
        if (rs2 || f3 > 1U) return 0;
        res = !f3 ? (is_d ? c->f[rs1] : (uint64_t)(int64_t)(int32_t)c->f[rs1]) :
            fp_classify(fp_load_norm(c, rs1, is_d), is_d);
        out_f = 0U;
        goto store;
    }

    uint64_t a = fp_load_norm(c, rs1, is_d);
    uint64_t b = fp_load_norm(c, rs2, is_d);
    if (f5 == 0x04U) {
        if (f3 > 2U) return 0;
        uint32_t h1 = (uint32_t)(a >> 32), h2 = (uint32_t)(b >> 32);
        uint32_t sg = !f3 ? h2 : (f3 == 1U ? ~h2 : (h1 ^ h2));
        uint32_t r32 = (h1 & 0x7fffffffU) | (sg & 0x80000000U);
        res = is_d ? (((uint64_t)r32 << 32) | (uint32_t)a) : (uint64_t)r32;
        goto store;
    }
    if (f5 == 0x05U || f5 == 0x14U) {
        if (f3 > (f5 == 0x05U ? 1U : 2U)) return 0;
        uint32_t na = fp_classify(a, is_d) >> 8;
        uint32_t nb = fp_classify(b, is_d) >> 8;
        int cmp = (na | nb) ? 0 : fp_cmp(a, b);
        if (f5 == 0x05U) {
            nv = (na | nb) & 1U;
            uint64_t sel;
            if (na && nb)
                sel = is_d ? FP_F64_QNAN : ((uint64_t)FP_F32_QNAN << 32);
            else if (na) sel = b;
            else if (nb) sel = a;
            else if (!cmp) sel = f3 ? (a & b) : (a | b);
            else sel = ((cmp == 1) ^ (int)f3) ? a : b;
            res = is_d ? sel : (sel >> 32);
            goto store;
        }
        out_f = 0U;
        if (na | nb) {
            if (f3 != 2U || ((na | nb) & 1U)) nv = 1U;
        } else {
            res = ((3U - f3) >> cmp) & 1U;
        }
        goto store;
    }

    if (!is_d || rm || f5 > 1U)
        return 0;
    if (f5 == 1U) b ^= (1ULL << 63);
    res = fp_add_d(c, a, b);
    if (res == FP_FALLBACK)
        return 0;

store:
    if (nv) c->fcsr |= FP_FF_NV;
    if (out_f || nv) c->sstatus |= (3ULL << 13);
    if (out_f && !is_d) res = F32_BOX((uint32_t)res);
    if (out_f || rd) (out_f ? c->f : c->x)[rd] = res;
    return 1;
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
    if (amo >= 16U) {
        int uns = amo >= 24U;
        if (size == 4U) {
            old = uns ? (uint32_t)old : (uint64_t)(int64_t)(int32_t)old;
            src = uns ? (uint32_t)src : (uint64_t)(int64_t)(int32_t)src;
        }
        int lt = uns ? (old < src) : ((int64_t)old < (int64_t)src);
        return (lt == !(amo & 4U)) ? old : src;
    }
    if (amo == 0U) return old + src;
    if (amo == 4U) return old ^ src;
    if (amo == 8U) return old | src;
    if (amo == 12U) return old & src;
    return src;
}

_Static_assert(offsetof(struct mvpu_rv64_cpu, stimecmp) ==
    offsetof(struct mvpu_rv64_cpu, sstatus) + 80U, "cpu csr layout");
_Static_assert(offsetof(struct mvpu_rv64_cpu, satp) ==
    offsetof(struct mvpu_rv64_cpu, sstatus) + 72U, "cpu satp layout");
_Static_assert(offsetof(struct mvpu_rv64_cpu, sip) ==
    offsetof(struct mvpu_rv64_cpu, sstatus) + 16U, "cpu sip layout");
_Static_assert(offsetof(struct mvpu_rv64_cpu, sscratch) ==
    offsetof(struct mvpu_rv64_cpu, sstatus) + 40U, "cpu sscratch layout");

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
    uint64_t old = 0ULL;
    int err;

    if (!(0x1111111fU & (1U << amo))) {
        raise_s_trap(v, 2ULL, ir);
        return 1;
    }

    if (v->smp_mode && v->vlm_locks) {
        if (v->vlm_locks->wb_req[v->hart_id])
            smp_wb_service_req(v);
        uint64_t pa;
        err = sv39_translate(v, va, amo == 2U ? 1 : 2, &pa);
        if (err) goto trap;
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
            if (amo == 3U && (in_m || c->lr_valid != 2U || c->lr_addr != pa))
                goto sc_fail;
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
                    smp_amo_release(v);
                    goto sc_fail;
                }
            }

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
            goto done;
        }
    }

    if (amo == 3U) {
        if (!c->lr_valid || c->lr_addr != va)
            goto sc_fail;
        err = vmem_write(v, va, sz, x[rs2]);
        if (err) goto trap;
        c->lr_valid = 0U;
        goto done;
    }

    err = vmem_read(v, va, sz, &old);
    if (err) goto trap;
    if (amo == 2U) {
        c->lr_addr = va;
        c->lr_valid = 1U;
    } else {
        err = vmem_write(v, va, sz, amo_compute(amo, sz, old, x[rs2]));
        if (err) goto trap;
    }
done:
    if (rd)
        x[rd] = sz == 4U ? (uint64_t)(int64_t)(int32_t)old : old;
    return 0;
sc_fail:
    c->lr_valid = 0U;
    if (rd) x[rd] = 1ULL;
    return 0;
trap:
    raise_s_trap(v, (uint64_t)err, va);
    return 1;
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
        uint64_t cause = 2ULL, tval = ir;
        if (csr == 0x000U) {
            if (c->priv == 1U) {
                handle_sbi(v);
                c->pc = next_pc;
                return (v->exit_code != MVPU64_EXIT_BUDGET) ? 2 : 1;
            }
            cause = 8ULL;
            tval = 0ULL;
            goto trap;
        }
        if (csr == 0x001U) {
            cause = 3ULL;
            tval = c->pc;
            goto trap;
        }
        if (csr == 0x102U) {
            if (c->priv < 1U) goto trap;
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
trap:
        raise_s_trap(v, cause, tval);
        return 1;
    }

    uint64_t *reg = NULL;
    uint64_t old = 0ULL;
    if ((csr >> 8) == 1U) {
        uint32_t lo = csr & 0xffU;
        uint32_t idx = 11U;
        if (lo == 0x00U) idx = 0U;
        else if (lo == 0x04U) idx = 1U;
        else if (lo == 0x44U) idx = 2U;
        else if (lo == 0x05U) idx = 3U;
        else if (lo == 0x06U) idx = 4U;
        else if (lo >= 0x40U && lo <= 0x43U) idx = 5U + (lo - 0x40U);
        else if (lo == 0x80U) idx = 9U;
        else if (lo == 0x4dU) idx = 10U;
        if (idx < 11U) {
            reg = &c->sstatus + idx;
            old = *reg;
        }
    } else if (csr >= 1U && csr <= 3U) {
        uint32_t fsh = (csr == 2U) ? 5U : 0U;
        uint32_t fmsk = (csr == 1U) ? 0x1fU : (csr == 2U ? 7U : 0xffU);
        old = (c->fcsr >> fsh) & fmsk;
    } else if (csr == 0xc00U || csr == 0xc02U) old = cur_cycle;
    else if (csr == 0xc01U) old = c->timer;
    else if (csr == 0xcc0U) old = v->ctrl->bench_wall_us;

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
    if (csr >= 1U && csr <= 3U) {
        uint32_t fsh = (csr == 2U) ? 5U : 0U;
        uint32_t fmsk = (csr == 1U) ? 0x1fU : (csr == 2U ? 7U : 0xffU);
        c->fcsr = (c->fcsr & ~(fmsk << fsh)) | (((uint32_t)nv & fmsk) << fsh);
    } else if (csr == 0x100U) {
        uint64_t prev_s = c->sstatus;
        c->sstatus = (nv & 0x000de762ULL) | (2ULL << 32) | (3ULL << 13);
        if ((prev_s ^ c->sstatus) & 0xc0000ULL) {
            vl_bump_data_pc(v, 1);
            l0_clear_all(v);
        }
        goto chk_irq;
    } else if (csr == 0x104U) {
        c->sie = nv & 0x222ULL;
chk_irq:
        if ((c->sip & c->sie) && (c->sstatus & 2ULL)) {
            c->pc = next_pc;
            return 2;
        }
    } else if (csr == 0x144U) {
        c->sip = (c->sip & ~2ULL) | (nv & 2ULL);
    } else if (csr == 0x14dU) {
        c->stimecmp = nv;
        c->sip &= ~(1ULL << 5);
    } else if (csr == 0x180U) {
        if ((nv >> 60) == 0ULL || (nv >> 60) == 8ULL) {
            c->satp = nv;
            tlb_flush(v);
        }
    } else if (reg) {
        *reg = nv;
    }
    return 0;
}

static COLD_FN int exec_fp_mem(struct vm64_ctx *v, uint32_t ir, uint64_t pc, int is_store)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    int32_t imm = is_store ?
        (((int32_t)ir >> 20) & ~0x1f) | (int32_t)((ir >> 7) & 0x1fU) :
        ((int32_t)ir >> 20);
    uint64_t va = c->x[rs1] + (uint64_t)(int64_t)imm;
    uint32_t sz = (f3 == 2U) ? 4U : 8U;
    uint64_t val = 0ULL;
    int err = is_store ? vmem_write(v, va, sz, c->f[(ir >> 20) & 0x1fU]) :
        vmem_read(v, va, sz, &val);
    if (err) {
        c->pc = pc;
        raise_s_trap(v, (uint64_t)err, va);
        return 1;
    }
    if (!is_store)
        c->f[(ir >> 7) & 0x1fU] = (sz == 4U) ? F32_BOX((uint32_t)val) : val;
    return 0;
}

COLD_FN int exec_load_fp(struct vm64_ctx *v, uint32_t ir, uint64_t pc)
{
    return exec_fp_mem(v, ir, pc, 0);
}

COLD_FN int exec_store_fp(struct vm64_ctx *v, uint32_t ir, uint64_t pc)
{
    return exec_fp_mem(v, ir, pc, 1);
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

