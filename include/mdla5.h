#ifndef MDLA5_H
#define MDLA5_H

#include <stddef.h>
#include <stdint.h>

#define MDLA5_CMD_WORDS 92
#define MDLA5_CMD_BYTES (MDLA5_CMD_WORDS * 4)
#define MDLA5_CMD_BIAS_WORDS 100
#define MDLA5_CMD_BIAS_BYTES (MDLA5_CMD_BIAS_WORDS * 4)
#define MDLA5_CMD_PERCH_WORDS 104
#define MDLA5_CMD_PERCH_BYTES (MDLA5_CMD_PERCH_WORDS * 4)
#define MDLA5_EWE_BIN_WORDS 96
#define MDLA5_EWE_BIN_BYTES (MDLA5_EWE_BIN_WORDS * 4)
#define MDLA5_EWE_UNARY_WORDS 84
#define MDLA5_EWE_UNARY_BYTES (MDLA5_EWE_UNARY_WORDS * 4)
#define MDLA5_EWE_LUT_WORDS 92
#define MDLA5_EWE_LUT_BYTES (MDLA5_EWE_LUT_WORDS * 4)

enum mdla5_dtype {
    MDLA5_DTYPE_INT8 = 0,
    MDLA5_DTYPE_INT16 = 1,
    MDLA5_DTYPE_FP16 = 2,
    MDLA5_DTYPE_W8A16 = 3,
};

enum mdla5_ewe_op {
    MDLA5_EWE_ADD = 0,
    MDLA5_EWE_MUL = 1,
    MDLA5_EWE_SIGMOID = 2,
    MDLA5_EWE_TANH = 3,
    MDLA5_EWE_LUT_I8 = 4,
};

struct mdla5_ewe_desc {
    uint32_t h;
    uint32_t w;
    uint32_t c;
    enum mdla5_ewe_op op;
    int is_fp16;
    uint64_t iova_a;
    uint64_t iova_b;
    uint64_t iova_lut;
    uint64_t iova_out;
};

struct mdla5_gemm_desc {
    uint32_t h;
    uint32_t w;
    uint32_t k;
    uint32_t n;
    uint32_t mult;
    uint32_t shift;
    uint64_t iova_w;
    uint64_t iova_in;
    uint64_t iova_out;
};

struct mdla5_conv_desc {
    uint32_t h_in;
    uint32_t w_in;
    uint32_t k_in;
    uint32_t n_out;
    uint32_t kh;
    uint32_t kw;
    uint32_t sh;
    uint32_t sw;
    uint32_t pad_t;
    uint32_t pad_b;
    uint32_t pad_l;
    uint32_t pad_r;
    uint32_t pad_val;
    uint32_t mult;
    uint32_t shift;
    enum mdla5_dtype in_dtype;
    int in_unsigned;
    int wt_unsigned;
    int out_unsigned;
    int32_t in_zp;
    int32_t wt_zp;
    int32_t out_zp;
    int depthwise;
    uint32_t out_c_stride;
    uint64_t iova_w;
    uint64_t iova_in;
    uint64_t iova_out;
    uint64_t iova_bias;
    uint64_t iova_mult;
    uint64_t iova_lshift;
    uint64_t iova_rshift;
};

static inline uint32_t mdla5_cmd_bytes(const struct mdla5_conv_desc *d)
{
    if (d->iova_mult)
        return MDLA5_CMD_PERCH_BYTES;
    return d->iova_bias ? MDLA5_CMD_BIAS_BYTES : MDLA5_CMD_BYTES;
}

#define MDLA5_CMD_PERCH_RAW_WORDS 103
uint32_t mdla5_dw_weight_bytes(uint32_t c, uint32_t kh, uint32_t kw);
int mdla5_emit_conv(uint32_t *out, const struct mdla5_conv_desc *d);
int mdla5_emit_conv_seq(uint32_t *out, const struct mdla5_conv_desc *d, uint32_t *io_seq);
int mdla5_emit_gemm_i8(uint32_t *out, const struct mdla5_gemm_desc *d);
int mdla5_emit_gemm_i16(uint32_t *out, const struct mdla5_gemm_desc *d);
int mdla5_emit_ewe(uint32_t *out, const struct mdla5_ewe_desc *d);
void mdla5_pack_weights_i8(const int8_t *b_nk, int8_t *dst, uint32_t n, uint32_t k_eff);
void mdla5_pack_conv_weights_i8(const int8_t *w_nkhkwk, int8_t *dst, uint32_t n, uint32_t kh, uint32_t kw, uint32_t k);
void mdla5_pack_dw_weights_i8(const int8_t *w_ctaps, int8_t *dst, uint32_t c, uint32_t kh, uint32_t kw);
void mdla5_pack_weights_i16(const int16_t *b_nk, int16_t *dst, uint32_t n, uint32_t k_eff);
void mdla5_pack_weights_f16(const uint16_t *b_nk, uint16_t *dst, uint32_t n, uint32_t k_eff);
int8_t mdla5_requant_i8(int32_t acc, int32_t mult, uint32_t shift);
uint8_t mdla5_requant_u8(int32_t acc, int32_t mult, uint32_t shift);
int16_t mdla5_requant_i16(int32_t acc, int32_t mult, uint32_t shift);

#endif
