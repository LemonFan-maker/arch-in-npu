#include "mdla5.h"

#include <errno.h>
#include <string.h>

uint32_t mdla5_dw_weight_bytes(uint32_t c, uint32_t kh, uint32_t kw)
{
    uint32_t nbanks = c >> 4;
    uint32_t quad_raw = nbanks * kh * kw * 16U;
    uint32_t sram_wt = (quad_raw + 63U) >> 6;
    return 4U * sram_wt * 64U;
}

int mdla5_emit_conv_seq(uint32_t *out, const struct mdla5_conv_desc *d, uint32_t *io_seq)
{
    uint32_t hi = d->h_in;
    uint32_t wi = d->w_in;
    uint32_t k = d->k_in;
    uint32_t n = d->depthwise ? d->k_in : d->n_out;
    uint32_t kh = d->kh;
    uint32_t kw = d->kw;
    uint32_t sh = d->sh ? d->sh : 1U;
    uint32_t sw = d->sw ? d->sw : 1U;
    uint32_t pt = d->pad_t;
    uint32_t pb = d->pad_b;
    uint32_t pl = d->pad_l;
    uint32_t pr = d->pad_r;
    uint32_t pad16 = ((pb & 15U) << 12) | ((pt & 15U) << 8) | ((pr & 15U) << 4) | (pl & 15U);
    uint32_t ho, wo;
    int is_fp16 = (d->in_dtype == MDLA5_DTYPE_FP16);
    int is_w8a16 = (d->in_dtype == MDLA5_DTYPE_W8A16);
    int is_i16 = (d->in_dtype == MDLA5_DTYPE_INT16);
    uint32_t in_elem_b = (is_fp16 || is_w8a16 || is_i16) ? 2U : 1U;
    uint32_t wt_elem_b = (is_fp16 || is_i16) ? 2U : 1U;
    uint32_t out_elem_b = (is_fp16 || is_w8a16) ? 2U : 1U;
    uint32_t in_bytes, pad_in_bytes, out_bytes, wt_bytes;
    uint32_t sram_in, sram_wt, sram_end;
    uint32_t hi16_out;
    uint32_t has_perch = d->iova_mult != 0;
    uint32_t has_bias = (d->iova_bias != 0) || has_perch;
    uint32_t dw = d->depthwise != 0;
    uint32_t *p = out;
    uint32_t seq = io_seq ? *io_seq : 0U;
    uint32_t raw_words = has_perch ? 103U : (has_bias ? 99U : 89U);

    if (!hi || !wi || !k || !n || !kh || !kw || kh > 31U || kw > 31U)
        return -EINVAL;
    if (dw && (in_elem_b != 1U || wt_elem_b != 1U))
        return -EINVAL;
    if (has_perch && (!d->iova_bias || !d->iova_lshift || !d->iova_rshift || is_fp16))
        return -EINVAL;
    if (sh > 7U || sw > 7U || pt > 15U || pb > 15U || pl > 15U || pr > 15U)
        return -EINVAL;
    if (hi + pt + pb < kh || wi + pl + pr < kw)
        return -EINVAL;
    ho = (hi + pt + pb - kh) / sh + 1U;
    wo = (wi + pl + pr - kw) / sw + 1U;

    in_bytes = hi * wi * k * in_elem_b;
    pad_in_bytes = (hi + pt + pb) * (wi + pl + pr) * k * in_elem_b;
    out_bytes = ho * wo * n * out_elem_b;

    if (dw) {
        if ((k & 31U) || (in_bytes & 127U))
            return -EINVAL;
        wt_bytes = mdla5_dw_weight_bytes(k, kh, kw);
        sram_wt = wt_bytes >> 8;
    } else {
        wt_bytes = kh * kw * k * n * wt_elem_b;
        if (((k * wt_elem_b) & 15U) || (n & 31U) || (in_bytes & 127U) || (wt_bytes & 255U))
            return -EINVAL;
        sram_wt = wt_bytes >> 8;
    }
    if (d->shift > 31U)
        return -EINVAL;

    sram_in = (pad_in_bytes + 127U) >> 7;
    sram_end = sram_in + sram_wt;
    // 256KB sram limit
    if (sram_end > 0x7ffU)
        return -E2BIG;
    // 128B aligned
    uint32_t sram_in_bytes = sram_in << 7;

    memset(out, 0, io_seq ? (raw_words * 4U) : mdla5_cmd_bytes(d));

    p[0] = 0xa500000dU | ((seq++ & 0xfffU) << 12);
    p[1] = 1U;
    if (is_fp16)
        p[2] = 0x00400001U;
    else if (is_i16 || is_w8a16)
        p[2] = 0x00100001U;
    else if (has_perch)
        p[2] = 0x00200001U;
    else
        p[2] = 1U;
    p[3] = hi;
    p[4] = wi;
    p[5] = 0x06000000U | n;
    p[7] = ((hi + pt + pb) << 16) | (wi + pl + pr);
    p[8] = n << 16;
    p[11] = 0x00010000U | pad16;
    if (is_fp16 || is_w8a16 || has_perch)
        p[13] = 0x0807051fU;
    else
        p[13] = (in_elem_b == 2U) ? 0x0706050fU : 0x0705050fU;
    p += 14;

    if (has_perch) {
        p[0] = 0xa500008dU | ((seq++ & 0xfffU) << 12);
        p[1] = 0x0001d231U;
        p[4] = n << 16;
        p[5] = 1U;
        p[6] = 2U;
        p[7] = (uint32_t)(d->iova_lshift >> 4);
        p[9] = (uint32_t)(d->iova_bias >> 4);
        p[10] = 3U;
        p[11] = (uint32_t)(d->iova_mult >> 4);
        p[12] = (uint32_t)(d->iova_rshift >> 4);
        p += 14;
    } else if (has_bias) {
        p[0] = 0xa5000089U | ((seq++ & 0xfffU) << 12);
        p[1] = (is_fp16 || is_w8a16) ? 0x00004231U : 0x00004211U;
        p[4] = n << 16;
        p[5] = 1U;
        p[6] = 2U;
        p[9] = (uint32_t)(d->iova_bias >> 4);
        p += 10;
    }

    p[0] = 0xa500011eU | ((seq++ & 0xfffU) << 12);
    p[1] = 0x00202051U;
    p[3] = pad16;
    p[4] = k;
    p[5] = 0x08000000U | (sram_in_bytes << 4);
    p[6] = (dw ? 0x00100000U : 0U) | k;
    p[9] = 0x00002000U | ((sh * 2U) << 8) | ((sw * 2U) << 4);
    p[10] = d->pad_val & 0xffU;
    p[11] = (wt_elem_b == 2U) ? 0x00000240U : 0x00000200U;
    p[12] = 0xffffffffU;
    p[13] = 0xffffffffU;
    p[15] = (dw ? 0x70000005U : 0x40000005U) | (sram_end << 16) | (sram_in << 4);
    p[16] = (uint32_t)(d->iova_w >> 4);
    p[17] = sram_wt;
    p[19] = k;
    p[20] = dw ? 4U : n;
    p[21] = (kh * kw) << 16;
    p[22] = 2U;
    p[24] = (uint32_t)(d->iova_in >> 4);
    p[26] = in_bytes >> 4;
    p[27] = wi * k;
    p[28] = k;
    if (is_fp16 || is_w8a16 || has_perch) {
        p[29] = 0xffffffffU;
        p[30] = 0xffffffffU;
    }
    p += 31;

    p[0] = 0xa5000211U | ((seq++ & 0xfffU) << 12);
    p[1] = has_bias ? 0x00000011U : 1U;
    if (dw)
        p[2] = 0x000007a1U;
    else if (is_fp16)
        p[2] = 0x01180613U;
    else if (is_w8a16)
        p[2] = 0x01680611U;
    else if (is_i16)
        p[2] = 0x00000613U;
    else
        p[2] = has_perch ? 0x01180611U : 0x00000611U;
    p[3] = (kh << 5) | kw;
    p[4] = 0x10000000U | ((n >> 4) << 16);
    p[5] = sram_in_bytes << 4;
    p[6] = (((sh << 4) | sw) << 24) | (sram_end << 12) | sram_in;
    p[7] = k;
    p[8] = k;
    p[10] = has_bias ? 0x00200000U : 0U;
    if (is_fp16) {
        p[11] = has_bias ? 0x0000000cU : 0x00000004U;
        p[12] = 0x00057c00U;
        p[13] = 0U;
        p[14] = 0x04000000U;
        p[15] = 0x00013f80U;
        p[16] = 0U;
        p[17] = 3U;
    } else if (is_w8a16) {
        p[11] = has_perch ? 0x0000001fU : (has_bias ? 0x0000000fU : 7U);
        p[12] = 0x002b6400U;
        p[13] = (0x0020U << 16) | ((has_perch ? 0U : d->shift) << 3) | 4U;
        p[14] = has_perch ? 0x03180000U : 0x01180000U;
        p[15] = 0x00013f80U;
        p[16] = has_perch ? 0U : d->mult;
        p[17] = 3U;
    } else {
        p[11] = has_perch ? 0x0000001fU : (has_bias ? 0x0000000fU : 7U);
        if (has_perch)
            p[12] = 0x00008300U;
        hi16_out = d->out_unsigned ? 0x0000U : 0x0020U;
        p[13] = (hi16_out << 16) | ((has_perch ? 0U : d->shift) << 3) | 4U;
        if (has_perch)
            p[14] = 0x02140000U;
        p[15] = 0x00013f80U;
        p[16] = has_perch ? 0U : d->mult;
        p[17] = dw ? 3U : (has_perch ? 3U : 2U);
    }
    p += 18;

    uint32_t out_c_stride = d->out_c_stride ? d->out_c_stride : n;
    p[0] = 0xa5000499U | ((seq++ & 0xfffU) << 12);
    p[1] = 0x00000431U;
    p[2] = 0x01003f80U;
    p[3] = 0xffffffffU;
    p[4] = 0xffffffffU;
    p[5] = (uint32_t)(d->iova_out >> 4);
    p[9] = out_bytes >> 4;
    p[10] = wo * out_c_stride;
    p[11] = out_c_stride;
    p[12] = 0x0000000fU;
    p[13] = 0xffffffffU;
    p[14] = ho * wo * n;
    p[15] = 0xffffffffU;
    p[16] = 0xffffffffU;
    p[20] = 2U;
    p[21] = wo;
    p[22] = n;
    p[23] = (ho << 16) | 1U;
    p[24] = (n << 16) | wo;

    if (io_seq)
        *io_seq = seq;
    return (int)raw_words;
}

int mdla5_emit_conv(uint32_t *out, const struct mdla5_conv_desc *d)
{
    int r = mdla5_emit_conv_seq(out, d, NULL);
    return (r < 0) ? r : 0;
}

int mdla5_emit_gemm_i8(uint32_t *out, const struct mdla5_gemm_desc *d)
{
    struct mdla5_conv_desc c;

    memset(&c, 0, sizeof(c));
    c.h_in = d->h;
    c.w_in = d->w;
    c.k_in = d->k;
    c.n_out = d->n;
    c.kh = 1;
    c.kw = 1;
    c.mult = d->mult;
    c.shift = d->shift;
    c.in_dtype = MDLA5_DTYPE_INT8;
    c.iova_w = d->iova_w;
    c.iova_in = d->iova_in;
    c.iova_out = d->iova_out;
    return mdla5_emit_conv(out, &c);
}

int mdla5_emit_gemm_i16(uint32_t *out, const struct mdla5_gemm_desc *d)
{
    struct mdla5_conv_desc c;

    memset(&c, 0, sizeof(c));
    c.h_in = d->h;
    c.w_in = d->w;
    c.k_in = d->k;
    c.n_out = d->n;
    c.kh = 1;
    c.kw = 1;
    c.mult = d->mult;
    c.shift = d->shift;
    c.in_dtype = MDLA5_DTYPE_INT16;
    c.iova_w = d->iova_w;
    c.iova_in = d->iova_in;
    c.iova_out = d->iova_out;
    return mdla5_emit_conv(out, &c);
}

static void pack_weights_chunks16(const uint8_t *b_bytes, uint8_t *dst, uint32_t n, uint32_t row_bytes)
{
    uint32_t k_blks = row_bytes >> 4;
    uint32_t nbanks = n >> 4;

    for (uint32_t co = 0; co < n; co++) {
        uint32_t bank = co >> 4;
        uint32_t quad = (co >> 2) & 3U;
        uint32_t lane = co & 3U;
        uint32_t grp = quad * nbanks + bank;
        for (uint32_t cib = 0; cib < k_blks; cib++) {
            uint32_t chunk = grp * (k_blks * 4U) + cib * 4U + lane;
            memcpy(dst + (size_t)chunk * 16U, b_bytes + (size_t)co * row_bytes + (size_t)cib * 16U, 16U);
        }
    }
}

void mdla5_pack_weights_i8(const int8_t *b_nk, int8_t *dst, uint32_t n, uint32_t k_eff)
{
    pack_weights_chunks16((const uint8_t *)b_nk, (uint8_t *)dst, n, k_eff);
}

void mdla5_pack_conv_weights_i8(const int8_t *w_nkhkwk, int8_t *dst, uint32_t n, uint32_t kh, uint32_t kw, uint32_t k)
{
    uint32_t k_blks = k >> 4;
    uint32_t taps = kh * kw;
    uint32_t nbanks = n >> 4;
    uint32_t grp_stride = k_blks * taps * 4U;

    for (uint32_t co = 0; co < n; co++) {
        uint32_t bank = co >> 4;
        uint32_t quad = (co >> 2) & 3U;
        uint32_t lane = co & 3U;
        uint32_t grp = quad * nbanks + bank;
        for (uint32_t cib = 0; cib < k_blks; cib++) {
            for (uint32_t t = 0; t < taps; t++) {
                uint32_t chunk = grp * grp_stride + (cib * taps + t) * 4U + lane;
                size_t src_off = ((size_t)co * taps + t) * k + (size_t)cib * 16U;
                memcpy(dst + (size_t)chunk * 16U, w_nkhkwk + src_off, 16U);
            }
        }
    }
}

void mdla5_pack_dw_weights_i8(const int8_t *w_ctaps, int8_t *dst, uint32_t c, uint32_t kh, uint32_t kw)
{
    uint32_t taps = kh * kw;
    uint32_t nbanks = c >> 4;
    uint32_t sram_wt = (nbanks * taps * 16U + 63U) >> 6;
    uint32_t quad_stride = sram_wt * 64U;

    memset(dst, 0, (size_t)4U * quad_stride);
    for (uint32_t ch = 0; ch < c; ch++) {
        uint32_t bank = ch >> 4;
        uint32_t quad = (ch >> 2) & 3U;
        for (uint32_t t = 0; t < taps; t++) {
            size_t off = (size_t)quad * quad_stride + (size_t)(bank * taps + t) * 16U + (ch & 15U);
            dst[off] = w_ctaps[(size_t)ch * taps + t];
        }
    }
}

void mdla5_pack_weights_i16(const int16_t *b_nk, int16_t *dst, uint32_t n, uint32_t k_eff)
{
    pack_weights_chunks16((const uint8_t *)b_nk, (uint8_t *)dst, n, k_eff * 2U);
}

void mdla5_pack_weights_f16(const uint16_t *b_nk, uint16_t *dst, uint32_t n, uint32_t k_eff)
{
    pack_weights_chunks16((const uint8_t *)b_nk, (uint8_t *)dst, n, k_eff * 2U);
}

int mdla5_emit_ewe(uint32_t *out, const struct mdla5_ewe_desc *d)
{
    uint32_t h = d->h;
    uint32_t w = d->w;
    uint32_t c = d->c;
    uint32_t elem_b = d->is_fp16 ? 2U : 1U;
    uint32_t elems = h * w * c;
    uint32_t bytes = elems * elem_b;
    uint32_t *p = out;
    uint32_t seq = 0;

    if (!h || !w || !c || (c & 15U) || (bytes & 127U))
        return -EINVAL;

    if (d->op == MDLA5_EWE_ADD || d->op == MDLA5_EWE_MUL) {
        memset(out, 0, MDLA5_EWE_BIN_BYTES);
        p[0] = 0xa500000dU | (seq++ << 12);
        p[1] = 1U;
        p[2] = d->is_fp16 ? 0x00400001U : 0x00200001U;
        p[3] = h;
        p[4] = w;
        p[5] = 0x06000000U | c;
        p[7] = (h << 16) | w;
        p[8] = c << 16;
        p[11] = 0x00010000U;
        p[13] = 0x0807051fU;
        p += 14;

        p[0] = 0xa500019bU | (seq++ << 12);
        p[1] = d->is_fp16 ? 0x04002001U : 0x02002001U;
        p[2] = 0x00600012U;
        p[3] = d->is_fp16 ? 0x00200182U : 0x00000081U;
        p[5] = 3U;
        p[8] = (uint32_t)(d->iova_a >> 4);
        p[12] = bytes >> 4;
        p[13] = w * c;
        p[14] = c;
        p[15] = 0xffffffffU;
        p[16] = 0xffffffffU;
        p[17] = 0x00480002U;
        p[18] = (uint32_t)(d->iova_b >> 4);
        p[22] = bytes >> 4;
        p[23] = w * c;
        p[24] = c;
        p[25] = 0xffffffffU;
        p[26] = 0xffffffffU;
        p[27] = c;
        p += 28;

        p[0] = 0xa5000299U | (seq++ << 12);
        p[1] = 0x00005601U;
        if (d->is_fp16) {
            p[2] = (d->op == MDLA5_EWE_MUL) ? 8U : 5U;
            p[3] = 0x00020282U;
            p[4] = 0x0fe10182U;
            p[5] = 0x00000080U;
            p[21] = 0x00078000U;
            p[25] = 0x00044444U;
        } else {
            p[2] = (d->op == MDLA5_EWE_MUL) ? 0x02000008U : 0x02000005U;
            p[3] = 0x00020382U;
            p[4] = 0x0fe08081U;
            p[6] = 0x40000000U;
            p[7] = 0x40000000U;
            p[15] = 0x00001300U;
            p[21] = 0x00078000U;
            p[25] = 0x00022222U;
        }
        p += 26;

        p[0] = 0xa5000499U | (seq++ << 12);
        p[1] = 0x00000431U;
        p[2] = d->is_fp16 ? 0x01003f84U : 0x01003f82U;
        p[3] = 0xffffffffU;
        p[4] = 0xffffffffU;
        p[5] = (uint32_t)(d->iova_out >> 4);
        p[9] = bytes >> 4;
        p[10] = w * c;
        p[11] = c;
        p[12] = 0x0000000fU;
        p[13] = 0xffffffffU;
        p[14] = elems;
        p[15] = 0xffffffffU;
        p[16] = 0xffffffffU;
        p[20] = 2U;
        p[21] = w;
        p[22] = c;
        p[23] = (h << 16) | 1U;
        p[24] = (c << 16) | w;
        return 0;
    }

    if (d->op == MDLA5_EWE_SIGMOID || d->op == MDLA5_EWE_TANH) {
        if (!d->is_fp16)
            return -EINVAL;
        memset(out, 0, MDLA5_EWE_UNARY_BYTES);
        p[0] = 0xa500000dU | (seq++ << 12);
        p[1] = 1U;
        p[2] = 0x00400001U;
        p[3] = h;
        p[4] = w;
        p[5] = 0x06000000U | c;
        p[7] = (h << 16) | w;
        p[8] = c << 16;
        p[11] = 0x00010000U;
        p[13] = 0x0807051fU;
        p += 14;

        p[0] = 0xa500018fU | (seq++ << 12);
        p[1] = 0x04002001U;
        p[2] = 0x00600011U;
        p[3] = 0x00000080U;
        p[5] = 0x00480002U;
        p[6] = (uint32_t)(d->iova_a >> 4);
        p[10] = bytes >> 4;
        p[11] = w * c;
        p[12] = c;
        p[13] = 0xffffffffU;
        p[14] = 0xffffffffU;
        p[15] = c;
        p += 16;

        p[0] = 0xa5000299U | (seq++ << 12);
        p[1] = 0x00001601U;
        p[2] = (d->op == MDLA5_EWE_TANH) ? 0x00032000U : 0x00031000U;
        p[3] = 0x00020002U;
        p[4] = 0x0fe08080U;
        p[14] = 0x3ecf0000U;
        p[15] = 5U;
        p[21] = 0x00078000U;
        p[25] = 0x00044444U;
        p += 26;

        p[0] = 0xa5000499U | (seq++ << 12);
        p[1] = 0x00000431U;
        p[2] = 0x01003f82U;
        p[3] = 0xffffffffU;
        p[4] = 0xffffffffU;
        p[5] = (uint32_t)(d->iova_out >> 4);
        p[9] = bytes >> 4;
        p[10] = w * c;
        p[11] = c;
        p[12] = 0x0000000fU;
        p[13] = 0xffffffffU;
        p[14] = elems;
        p[15] = 0xffffffffU;
        p[16] = 0xffffffffU;
        p[20] = 2U;
        p[21] = w;
        p[22] = c;
        p[23] = (h << 16) | 1U;
        p[24] = (c << 16) | w;
        return 0;
    }

    if (d->op == MDLA5_EWE_LUT_I8) {
        if (d->is_fp16 || !d->iova_lut)
            return -EINVAL;
        memset(out, 0, MDLA5_EWE_LUT_BYTES);
        p[0] = 0xa500000dU | (seq++ << 12);
        p[1] = 1U;
        p[2] = 0x00200001U;
        p[3] = h;
        p[4] = w;
        p[5] = 0x06000000U | c;
        p[7] = (h << 16) | w;
        p[8] = c << 16;
        p[11] = 0x00010000U;
        p[13] = 0x0807051fU;
        p += 14;

        p[0] = 0xa5000087U | (seq++ << 12);
        p[1] = 0x01000891U;
        p[4] = c << 16;
        p[5] = 0x00010000U;
        p[6] = 0x00000026U;
        p[7] = (uint32_t)(d->iova_lut >> 4);
        p += 8;

        p[0] = 0xa500018fU | (seq++ << 12);
        p[1] = 0x02002001U;
        p[2] = 0x00600011U;
        p[5] = 0x00480002U;
        p[6] = (uint32_t)(d->iova_a >> 4);
        p[10] = bytes >> 4;
        p[11] = w * c;
        p[12] = c;
        p[13] = 0xffffffffU;
        p[14] = 0xffffffffU;
        p[15] = c;
        p += 16;

        p[0] = 0xa5000299U | (seq++ << 12);
        p[1] = 0x000016a1U;
        p[2] = 0x00031000U;
        p[3] = 0x0002000aU;
        p[4] = 0x0fe04000U;
        p[14] = 0x3ecf0000U;
        p[15] = 7U;
        p[20] = 0x0ff80000U;
        p[21] = 0x00078000U;
        p[25] = 0x00022222U;
        p += 26;

        p[0] = 0xa5000499U | (seq++ << 12);
        p[1] = 0x00000431U;
        p[2] = 0x01003f81U;
        p[3] = 0xffffffffU;
        p[4] = 0xffffffffU;
        p[5] = (uint32_t)(d->iova_out >> 4);
        p[9] = bytes >> 4;
        p[10] = w * c;
        p[11] = c;
        p[12] = 0x0000000fU;
        p[13] = 0xffffffffU;
        p[14] = elems;
        p[15] = 0xffffffffU;
        p[16] = 0xffffffffU;
        p[20] = 2U;
        p[21] = w;
        p[22] = c;
        p[23] = (h << 16) | 1U;
        p[24] = (c << 16) | w;
        return 0;
    }

    return -EINVAL;
}

static int64_t requant_raw(int32_t acc, int32_t mult, uint32_t shift)
{
    int64_t ab = (int64_t)acc * (int64_t)mult;
    int64_t nudge = (ab >= 0) ? (1LL << 30) : (1LL - (1LL << 30));
    int64_t s1 = (ab + nudge) / (1LL << 31);

    if (shift == 0)
        return s1;
    int64_t mask = (1LL << shift) - 1;
    int64_t rem = s1 & mask;
    int64_t thr = (mask >> 1) + (s1 < 0 ? 1 : 0);
    return (s1 >> shift) + (rem > thr ? 1 : 0);
}

int8_t mdla5_requant_i8(int32_t acc, int32_t mult, uint32_t shift)
{
    int64_t s2 = requant_raw(acc, mult, shift);
    if (s2 > 127)
        s2 = 127;
    if (s2 < -128)
        s2 = -128;
    return (int8_t)s2;
}

uint8_t mdla5_requant_u8(int32_t acc, int32_t mult, uint32_t shift)
{
    int64_t s2 = requant_raw(acc, mult, shift);
    if (s2 > 255)
        s2 = 255;
    if (s2 < 0)
        s2 = 0;
    return (uint8_t)s2;
}

int16_t mdla5_requant_i16(int32_t acc, int32_t mult, uint32_t shift)
{
    int64_t s2 = requant_raw(acc, mult, shift);
    if (s2 > 32767)
        s2 = 32767;
    if (s2 < -32768)
        s2 = -32768;
    return (int16_t)s2;
}
