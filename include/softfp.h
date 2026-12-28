#ifndef MVPU_SOFTFP_H
#define MVPU_SOFTFP_H

#include <stdint.h>

// 64-bit math and f32/f64 softfp
#if defined(__clang__) && !defined(HOST_SIM)
#define SFP_COLD __attribute__((minsize))
#else
#define SFP_COLD
#endif

static inline uint64_t udivmod64(uint64_t n, uint64_t d, uint64_t *rem_out)
{
    if (d == 0ULL) {
        if (rem_out) *rem_out = n;
        return ~0ULL;
    }
    if ((n >> 32) == 0ULL && (d >> 32) == 0ULL) {
        uint32_t n32 = (uint32_t)n;
        uint32_t d32 = (uint32_t)d;
        uint32_t q32 = n32 / d32;
        if (rem_out) *rem_out = (uint64_t)(n32 - q32 * d32);
        return (uint64_t)q32;
    }
    uint64_t q = 0ULL, r = 0ULL;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1ULL);
        if (r >= d) {
            r -= d;
            q |= (1ULL << i);
        }
    }
    if (rem_out) *rem_out = r;
    return q;
}

static inline int64_t sdiv64(int64_t a, int64_t b)
{
    if (b == 0) return -1;
    if (a == (int64_t)0x8000000000000000ULL && b == -1) return a;
    int neg = (a < 0) ^ (b < 0);
    uint64_t ua = (a < 0) ? (uint64_t)(-(a + 1)) + 1ULL : (uint64_t)a;
    uint64_t ub = (b < 0) ? (uint64_t)(-(b + 1)) + 1ULL : (uint64_t)b;
    uint64_t q = udivmod64(ua, ub, 0);
    return neg ? -(int64_t)q : (int64_t)q;
}

static inline int64_t srem64(int64_t a, int64_t b)
{
    if (b == 0) return a;
    if (a == (int64_t)0x8000000000000000ULL && b == -1) return 0;
    int neg = (a < 0);
    uint64_t ua = (a < 0) ? (uint64_t)(-(a + 1)) + 1ULL : (uint64_t)a;
    uint64_t ub = (b < 0) ? (uint64_t)(-(b + 1)) + 1ULL : (uint64_t)b;
    uint64_t r = 0ULL;
    udivmod64(ua, ub, &r);
    return neg ? -(int64_t)r : (int64_t)r;
}

static inline uint64_t mulhu64(uint64_t a, uint64_t b)
{
    uint64_t a0 = (uint32_t)a, a1 = a >> 32;
    uint64_t b0 = (uint32_t)b, b1 = b >> 32;
    uint64_t p00 = a0 * b0;
    uint64_t p01 = a0 * b1;
    uint64_t p10 = a1 * b0;
    uint64_t p11 = a1 * b1;
    uint64_t mid = (p00 >> 32) + (uint32_t)p01 + (uint32_t)p10;
    return p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
}

static inline int64_t mulh64(int64_t a, int64_t b)
{
    uint64_t hi = mulhu64((uint64_t)a, (uint64_t)b);
    if (a < 0) hi -= (uint64_t)b;
    if (b < 0) hi -= (uint64_t)a;
    return (int64_t)hi;
}

static inline int64_t mulhsu64(int64_t a, uint64_t b)
{
    uint64_t hi = mulhu64((uint64_t)a, b);
    if (a < 0) hi -= b;
    return (int64_t)hi;
}

#define F32_BOX(x) (0xffffffff00000000ULL | (uint64_t)(uint32_t)(x))
#ifndef SOFTFP_INT_ONLY
#define F32_QNAN 0x7fc00000U
#define F64_QNAN 0x7ff8000000000000ULL
#define F32_UNBOX(x) ((((x) >> 32) == 0xffffffffULL) ? (uint32_t)(x) : F32_QNAN)

static inline int f32_is_nan(uint32_t x) { return ((x & 0x7fffffffU) > 0x7f800000U); }
static inline int f64_is_nan(uint64_t x) { return ((x & 0x7fffffffffffffffULL) > 0x7ff0000000000000ULL); }

static inline uint32_t clz64(uint64_t x)
{
    if (x == 0ULL) return 64U;
    uint32_t n = 0U;
    if ((x >> 32) == 0ULL) { n += 32U; x <<= 32; }
    if ((x >> 48) == 0ULL) { n += 16U; x <<= 16; }
    if ((x >> 56) == 0ULL) { n += 8U; x <<= 8; }
    if ((x >> 60) == 0ULL) { n += 4U; x <<= 4; }
    if ((x >> 62) == 0ULL) { n += 2U; x <<= 2; }
    if ((x >> 63) == 0ULL) { n += 1U; }
    return n;
}

SFP_COLD static uint64_t pack_f64(uint32_t sign, int32_t exp, uint64_t sig)
{
    // bit 62 implicit 1
    if (sig == 0ULL)
        return ((uint64_t)sign << 63);
    uint32_t lz = clz64(sig);
    if (lz < 1U) {
        uint64_t sticky = sig & 1ULL;
        sig = (sig >> 1) | sticky;
        exp++;
    } else if (lz > 1U) {
        sig <<= (lz - 1U);
        exp -= (int32_t)(lz - 1U);
    }
    if (exp <= 0) {
        int32_t sh = 1 - exp;
        if (sh >= 63) return ((uint64_t)sign << 63);
        uint64_t sticky = (sig & ((1ULL << sh) - 1ULL)) ? 1ULL : 0ULL;
        sig = (sig >> sh) | sticky;
        exp = 0;
    }
    // round nearest even
    uint64_t rem = sig & 0x3ffULL;
    uint64_t frac = sig >> 10;
    if (rem > 0x200ULL || (rem == 0x200ULL && (frac & 1ULL))) {
        frac++;
        if (frac == (1ULL << 53)) {
            frac >>= 1;
            exp++;
        }
    }
    if (exp >= 0x7ff)
        return ((uint64_t)sign << 63) | 0x7ff0000000000000ULL;
    if (exp == 0 && (frac & (1ULL << 52)))
        exp = 1;
    return ((uint64_t)sign << 63) | ((uint64_t)exp << 52) | (frac & 0x000fffffffffffffULL);
}

SFP_COLD static void unpack_f64(uint64_t a, uint32_t *s, int32_t *e, uint64_t *m)
{
    *s = (uint32_t)(a >> 63);
    int32_t exp = (int32_t)((a >> 52) & 0x7ffU);
    uint64_t frac = a & 0x000fffffffffffffULL;
    if (exp == 0) {
        if (frac == 0ULL) { *e = 0; *m = 0ULL; return; }
        uint32_t lz = clz64(frac) - 11U;
        *e = 1 - (int32_t)lz;
        *m = (frac << lz) << 10;
    } else {
        *e = exp;
        *m = (frac | (1ULL << 52)) << 10;
    }
}

SFP_COLD static uint64_t f32_to_f64(uint32_t a)
{
    uint32_t s = a >> 31;
    uint32_t e = (a >> 23) & 0xffU;
    uint32_t f = a & 0x7fffffU;
    if (e == 0xffU) {
        if (f) return F64_QNAN;
        return ((uint64_t)s << 63) | 0x7ff0000000000000ULL;
    }
    if (e == 0U) {
        if (f == 0U) return ((uint64_t)s << 63);
        int32_t exp = 1 - 127 + 1023;
        while (!(f & 0x800000U)) { f <<= 1; exp--; }
        return ((uint64_t)s << 63) | ((uint64_t)exp << 52) | ((uint64_t)(f & 0x7fffffU) << 29);
    }
    return ((uint64_t)s << 63) | ((uint64_t)(e - 127U + 1023U) << 52) | ((uint64_t)f << 29);
}

SFP_COLD static uint32_t f64_to_f32(uint64_t a)
{
    uint32_t s = (uint32_t)(a >> 63);
    int32_t e = (int32_t)((a >> 52) & 0x7ffU);
    uint64_t f = a & 0x000fffffffffffffULL;
    if (e == 0x7ff) {
        if (f) return F32_QNAN;
        return (s << 31) | 0x7f800000U;
    }
    if (e == 0 && f == 0ULL) return (s << 31);
    int32_t ne = e - 1023 + 127;
    uint64_t sig = (e ? (f | (1ULL << 52)) : f);
    if (ne <= 0) {
        int32_t sh = 1 - ne + 29;
        if (sh >= 55) return (s << 31);
        uint64_t sticky = (sig & ((1ULL << sh) - 1ULL)) ? 1ULL : 0ULL;
        uint32_t m = (uint32_t)((sig >> sh) | sticky);
        return (s << 31) | (m & 0x7fffffU);
    }
    uint64_t rem = sig & ((1ULL << 29) - 1ULL);
    uint32_t m = (uint32_t)(sig >> 29);
    if (rem > (1ULL << 28) || (rem == (1ULL << 28) && (m & 1U))) {
        m++;
        if (m == (1U << 24)) { m >>= 1; ne++; }
    }
    if (ne >= 0xff) return (s << 31) | 0x7f800000U;
    return (s << 31) | ((uint32_t)ne << 23) | (m & 0x7fffffU);
}

SFP_COLD static uint64_t f64_add(uint64_t a, uint64_t b)
{
    if (f64_is_nan(a) || f64_is_nan(b)) return F64_QNAN;
    uint32_t ea = (uint32_t)((a >> 52) & 0x7ffU), eb = (uint32_t)((b >> 52) & 0x7ffU);
    if (ea == 0x7ffU || eb == 0x7ffU) {
        if (ea == 0x7ffU && eb == 0x7ffU && ((a ^ b) >> 63)) return F64_QNAN;
        return (ea == 0x7ffU) ? a : b;
    }
    uint32_t sa, sb;
    int32_t xa, xb;
    uint64_t ma, mb;
    unpack_f64(a, &sa, &xa, &ma);
    unpack_f64(b, &sb, &xb, &mb);
    if (ma == 0ULL && mb == 0ULL) return ((uint64_t)(sa & sb) << 63);
    if (ma == 0ULL) return b;
    if (mb == 0ULL) return a;
    if (xa < xb || (xa == xb && ma < mb)) {
        uint32_t ts = sa; sa = sb; sb = ts;
        int32_t tx = xa; xa = xb; xb = tx;
        uint64_t tm = ma; ma = mb; mb = tm;
    }
    int32_t diff = xa - xb;
    if (diff >= 63) {
        mb = (mb != 0ULL) ? 1ULL : 0ULL;
    } else if (diff > 0) {
        uint64_t sticky = (mb & ((1ULL << diff) - 1ULL)) ? 1ULL : 0ULL;
        mb = (mb >> diff) | sticky;
    }
    if (sa == sb) {
        uint64_t sum = ma + mb;
        if (sum < ma) { // carry
            uint64_t sticky = sum & 1ULL;
            sum = (1ULL << 63) | (sum >> 1) | sticky;
            xa++;
        }
        return pack_f64(sa, xa, sum);
    }
    uint64_t res = ma - mb;
    if (res == 0ULL) return 0ULL;
    return pack_f64(sa, xa, res);
}

static inline uint64_t f64_sub(uint64_t a, uint64_t b)
{
    return f64_add(a, b ^ (1ULL << 63));
}

SFP_COLD static uint64_t f64_mul(uint64_t a, uint64_t b)
{
    if (f64_is_nan(a) || f64_is_nan(b)) return F64_QNAN;
    uint32_t sign = (uint32_t)((a ^ b) >> 63);
    uint32_t ea = (uint32_t)((a >> 52) & 0x7ffU), eb = (uint32_t)((b >> 52) & 0x7ffU);
    uint64_t fa = a & 0x000fffffffffffffULL, fb = b & 0x000fffffffffffffULL;
    if (ea == 0x7ffU || eb == 0x7ffU) {
        if ((ea == 0U && fa == 0ULL) || (eb == 0U && fb == 0ULL)) return F64_QNAN;
        return ((uint64_t)sign << 63) | 0x7ff0000000000000ULL;
    }
    uint32_t sa, sb;
    int32_t xa, xb;
    uint64_t ma, mb;
    unpack_f64(a, &sa, &xa, &ma);
    unpack_f64(b, &sb, &xb, &mb);
    if (ma == 0ULL || mb == 0ULL) return ((uint64_t)sign << 63);
    // product bit 104/105
    uint64_t p_a = ma >> 10, p_b = mb >> 10;
    uint64_t hi = mulhu64(p_a, p_b);
    uint64_t lo = p_a * p_b;
    // norm to bit 62
    uint64_t sig = (hi << 22) | (lo >> 42) | ((lo & ((1ULL << 42) - 1ULL)) ? 1ULL : 0ULL);
    return pack_f64(sign, xa + xb - 1023, sig);
}

SFP_COLD static uint64_t f64_div(uint64_t a, uint64_t b)
{
    if (f64_is_nan(a) || f64_is_nan(b)) return F64_QNAN;
    uint32_t sign = (uint32_t)((a ^ b) >> 63);
    uint32_t ea = (uint32_t)((a >> 52) & 0x7ffU), eb = (uint32_t)((b >> 52) & 0x7ffU);
    uint64_t fa = a & 0x000fffffffffffffULL, fb = b & 0x000fffffffffffffULL;
    if (ea == 0x7ffU && eb == 0x7ffU) return F64_QNAN;
    if (ea == 0x7ffU) return ((uint64_t)sign << 63) | 0x7ff0000000000000ULL;
    if (eb == 0x7ffU) return ((uint64_t)sign << 63);
    if (eb == 0U && fb == 0ULL) {
        if (ea == 0U && fa == 0ULL) return F64_QNAN;
        return ((uint64_t)sign << 63) | 0x7ff0000000000000ULL;
    }
    if (ea == 0U && fa == 0ULL) return ((uint64_t)sign << 63);
    uint32_t sa, sb;
    int32_t xa, xb;
    uint64_t ma, mb;
    unpack_f64(a, &sa, &xa, &ma);
    unpack_f64(b, &sb, &xb, &mb);
    int32_t exp = xa - xb + 1023;
    uint64_t num = ma >> 10;
    uint64_t den = mb >> 10;
    if (num < den) { num <<= 1; exp--; }
    uint64_t q = 0ULL;
    for (int i = 62; i >= 1; i--) {
        if (num >= den) {
            num -= den;
            q |= (1ULL << i);
        }
        num <<= 1;
    }
    if (num) q |= 1ULL;
    return pack_f64(sign, exp, q);
}

SFP_COLD static uint64_t f64_sqrt(uint64_t a)
{
    if (f64_is_nan(a)) return F64_QNAN;
    uint32_t s = (uint32_t)(a >> 63);
    uint32_t e = (uint32_t)((a >> 52) & 0x7ffU);
    uint64_t f = a & 0x000fffffffffffffULL;
    if (e == 0U && f == 0ULL) return a;
    if (s) return F64_QNAN;
    if (e == 0x7ffU) return a;
    uint32_t sa;
    int32_t xa;
    uint64_t ma;
    unpack_f64(a, &sa, &xa, &ma);
    int32_t exp = xa - 1023;
    uint64_t m = ma >> 10; // [2^52, 2^53)
    if (exp & 1) { m <<= 1; exp--; }
    int32_t rexp = (exp >> 1) + 1023;
    // digit-by-digit sqrt
    uint64_t q = 0ULL, r = 0ULL;
    for (int i = 54; i >= 0; i--) {
        uint64_t bit = (i >= 27) ? ((m >> (2 * (i - 27))) & 3ULL) : 0ULL;
        r = (r << 2) | bit;
        uint64_t trial = (q << 2) | 1ULL;
        q <<= 1;
        if (r >= trial) { r -= trial; q |= 1ULL; }
    }
    return pack_f64(0U, rexp, (q << 8) | (r ? 1ULL : 0ULL));
}

static int f64_cmp_lt(uint64_t a, uint64_t b)
{
    if (f64_is_nan(a) || f64_is_nan(b)) return 0;
    if (((a | b) & 0x7fffffffffffffffULL) == 0ULL) return 0;
    int64_t sa = (int64_t)a, sb = (int64_t)b;
    if (sa < 0 && sb < 0) return (uint64_t)a > (uint64_t)b;
    return sa < sb;
}

static int f64_cmp_eq(uint64_t a, uint64_t b)
{
    if (f64_is_nan(a) || f64_is_nan(b)) return 0;
    if (((a | b) & 0x7fffffffffffffffULL) == 0ULL) return 1;
    return a == b;
}

SFP_COLD static int64_t f64_to_i64(uint64_t a, int is_unsigned, int is_32)
{
    if (f64_is_nan(a)) {
        if (is_unsigned) return is_32 ? (int64_t)(int32_t)0xffffffffU : (int64_t)~0ULL;
        return is_32 ? (int64_t)0x7fffffff : (int64_t)0x7fffffffffffffffULL;
    }
    uint32_t s;
    int32_t e;
    uint64_t m;
    unpack_f64(a, &s, &e, &m);
    if (m == 0ULL) return 0;
    int32_t exp = e - 1023;
    if (s && is_unsigned) return 0;
    if (exp < 0) return 0;
    int max_exp = is_32 ? (is_unsigned ? 31 : 30) : (is_unsigned ? 63 : 62);
    if (exp > max_exp) {
        if (is_unsigned) return is_32 ? (int64_t)(int32_t)0xffffffffU : (int64_t)~0ULL;
        if (s) return is_32 ? (int64_t)(int32_t)0x80000000U : (int64_t)0x8000000000000000ULL;
        return is_32 ? (int64_t)0x7fffffff : (int64_t)0x7fffffffffffffffULL;
    }
    uint64_t sig = m >> 10; // bit 52 = 1
    uint64_t val = (exp >= 52) ? (sig << (exp - 52)) : (sig >> (52 - exp));
    if (is_32) {
        if (is_unsigned) return (int64_t)(int32_t)(uint32_t)val;
        int32_t sv = s ? -(int32_t)val : (int32_t)val;
        return (int64_t)sv;
    }
    if (is_unsigned) return (int64_t)val;
    return s ? -(int64_t)val : (int64_t)val;
}

SFP_COLD static uint64_t u64_to_f64(uint64_t v)
{
    if (v == 0ULL) return 0ULL;
    uint32_t lz = clz64(v);
    int32_t exp = 1023 + (63 - (int32_t)lz);
    uint64_t sig = v << lz; // bit 63 = 1
    uint64_t sticky = sig & 1ULL;
    return pack_f64(0U, exp, (sig >> 1) | sticky);
}

SFP_COLD static uint64_t i64_to_f64(int64_t v)
{
    if (v == 0) return 0ULL;
    uint32_t s = (v < 0) ? 1U : 0U;
    uint64_t uv = s ? ((uint64_t)(-(v + 1)) + 1ULL) : (uint64_t)v;
    return u64_to_f64(uv) | ((uint64_t)s << 63);
}

SFP_COLD static uint32_t f64_class(uint64_t a)
{
    uint32_t s = (uint32_t)(a >> 63);
    uint32_t e = (uint32_t)((a >> 52) & 0x7ffU);
    uint64_t f = a & 0x000fffffffffffffULL;
    if (e == 0x7ffU) {
        if (f == 0ULL) return s ? (1U << 0) : (1U << 7);
        return (f & (1ULL << 51)) ? (1U << 9) : (1U << 8);
    }
    if (e == 0U) {
        if (f == 0ULL) return s ? (1U << 3) : (1U << 4);
        return s ? (1U << 2) : (1U << 5);
    }
    return s ? (1U << 1) : (1U << 6);
}

#endif
#endif
