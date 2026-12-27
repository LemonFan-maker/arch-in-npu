#include "mvpu_jit.h"
#include <string.h>

#define R_ZERO 0
#define R_RA 1
#define R_SP 2
#define R_T0 5
#define R_T1 6
#define R_T2 7
#define R_S0 8
#define R_S1 9
#define R_A0 10
#define R_A1 11
#define R_A2 12
#define R_A3 13
#define R_A4 14
#define R_A5 15
#define R_A6 16
#define R_A7 17
#define R_S2 18
#define R_S3 19
#define R_S4 20
#define R_S5 21
#define R_T3 28
#define R_T4 29
#define R_T5 30
#define R_T6 31

// trampoline saves only ra,s0,s3,s4,s5 (5 regs)
// s0=x, s3=cur_gen, s4=rem, s5=done
// caller-saved cache pairs: (t4,t5), (t6,a3) (0 save/restore cost)
// vl reuse across ops: a4=line_off, a7=line_ptr
#define MAX_RCACHE 2

static const int g_rc_lo[MAX_RCACHE] = { R_T4, R_T6 };
static const int g_rc_hi[MAX_RCACHE] = { R_T5, R_A3 };

struct rcache {
    int n;
    int guest[MAX_RCACHE];
    int dirty[MAX_RCACHE];
    int any_dirty[MAX_RCACHE];
    int self_loop;
};

struct vl_memo {
    int mode;
    int base_reg;
    int32_t base_imm;
};

struct miss_fixup {
    uint32_t brs[8];
    int n;
    uint32_t pc_lo;
    uint32_t done;
};

struct emit_buf {
    uint8_t *base;
    uint32_t off;
    uint32_t cap;
    int overflow;
};

static void emit32(struct emit_buf *e, uint32_t w)
{
    if (e->off + 4U > e->cap) {
        e->overflow = 1;
        return;
    }
    e->base[e->off + 0] = (uint8_t)(w & 0xffU);
    e->base[e->off + 1] = (uint8_t)((w >> 8) & 0xffU);
    e->base[e->off + 2] = (uint8_t)((w >> 16) & 0xffU);
    e->base[e->off + 3] = (uint8_t)((w >> 24) & 0xffU);
    e->off += 4U;
}

static void patch_j(struct emit_buf *e, uint32_t at, uint32_t target)
{
    if (at + 4U > e->cap) {
        e->overflow = 1;
        return;
    }
    int32_t imm = (int32_t)(target - at);
    uint32_t u = (uint32_t)imm;
    uint32_t w = 0x6fU | (((u >> 20) & 1U) << 31) | (((u >> 1) & 0x3ffU) << 21) |
        (((u >> 11) & 1U) << 20) | (((u >> 12) & 0xffU) << 12);
    e->base[at + 0] = (uint8_t)(w & 0xffU);
    e->base[at + 1] = (uint8_t)((w >> 8) & 0xffU);
    e->base[at + 2] = (uint8_t)((w >> 16) & 0xffU);
    e->base[at + 3] = (uint8_t)((w >> 24) & 0xffU);
}

static void patch_b(struct emit_buf *e, uint32_t at, uint32_t f3, int rs1, int rs2, uint32_t target)
{
    if (at + 4U > e->cap) {
        e->overflow = 1;
        return;
    }
    int32_t imm = (int32_t)(target - at);
    uint32_t u = (uint32_t)imm;
    uint32_t w = 0x63U | ((f3 & 7U) << 12) | ((uint32_t)rs1 << 15) | ((uint32_t)rs2 << 20) |
        (((u >> 11) & 1U) << 7) | (((u >> 1) & 0xfU) << 8) |
        (((u >> 5) & 0x3fU) << 25) | (((u >> 12) & 1U) << 31);
    e->base[at + 0] = (uint8_t)(w & 0xffU);
    e->base[at + 1] = (uint8_t)((w >> 8) & 0xffU);
    e->base[at + 2] = (uint8_t)((w >> 16) & 0xffU);
    e->base[at + 3] = (uint8_t)((w >> 24) & 0xffU);
}

static uint32_t emit_i(uint32_t op, uint32_t f3, int rd, int rs1, int32_t imm)
{
    return op | ((uint32_t)rd << 7) | (f3 << 12) | ((uint32_t)rs1 << 15) |
        (((uint32_t)imm & 0xfffU) << 20);
}

static uint32_t emit_s(uint32_t op, uint32_t f3, int rs1, int rs2, int32_t imm)
{
    uint32_t u = (uint32_t)imm & 0xfffU;
    return op | ((u & 0x1fU) << 7) | (f3 << 12) | ((uint32_t)rs1 << 15) |
        ((uint32_t)rs2 << 20) | ((u >> 5) << 25);
}

static uint32_t emit_r(uint32_t op, uint32_t f3, uint32_t f7, int rd, int rs1, int rs2)
{
    return op | ((uint32_t)rd << 7) | (f3 << 12) | ((uint32_t)rs1 << 15) |
        ((uint32_t)rs2 << 20) | (f7 << 25);
}

static void e_addi(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x13U, 0, rd, rs1, imm)); }
static void e_sltiu(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x13U, 3, rd, rs1, imm)); }
static void e_xori(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x13U, 4, rd, rs1, imm)); }
static void e_ori(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x13U, 6, rd, rs1, imm)); }
static void e_andi(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x13U, 7, rd, rs1, imm)); }
static void e_slli(struct emit_buf *e, int rd, int rs1, uint32_t sh) { emit32(e, emit_i(0x13U, 1, rd, rs1, (int32_t)(sh & 31U))); }
static void e_srli(struct emit_buf *e, int rd, int rs1, uint32_t sh) { emit32(e, emit_i(0x13U, 5, rd, rs1, (int32_t)(sh & 31U))); }
static void e_srai(struct emit_buf *e, int rd, int rs1, uint32_t sh) { emit32(e, emit_i(0x13U, 5, rd, rs1, (int32_t)(0x400U | (sh & 31U)))); }
static void e_lui(struct emit_buf *e, int rd, uint32_t imm20) { emit32(e, 0x37U | ((uint32_t)rd << 7) | (imm20 << 12)); }
static void e_add(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 0, 0x00, rd, rs1, rs2)); }
static void e_sub(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 0, 0x20, rd, rs1, rs2)); }
static void e_sll(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 1, 0x00, rd, rs1, rs2)); }
static void e_slt(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 2, 0x00, rd, rs1, rs2)); }
static void e_sltu(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 3, 0x00, rd, rs1, rs2)); }
static void e_xor(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 4, 0x00, rd, rs1, rs2)); }
static void e_srl(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 5, 0x00, rd, rs1, rs2)); }
static void e_sra(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 5, 0x20, rd, rs1, rs2)); }
static void e_or(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 6, 0x00, rd, rs1, rs2)); }
static void e_and(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 7, 0x00, rd, rs1, rs2)); }
static void e_lb(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x03U, 0, rd, rs1, imm)); }
static void e_lh(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x03U, 1, rd, rs1, imm)); }
static void e_lw(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x03U, 2, rd, rs1, imm)); }
static void e_lbu(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x03U, 4, rd, rs1, imm)); }
static void e_lhu(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x03U, 5, rd, rs1, imm)); }
static void e_sb(struct emit_buf *e, int rs1, int rs2, int32_t imm) { emit32(e, emit_s(0x23U, 0, rs1, rs2, imm)); }
static void e_sh(struct emit_buf *e, int rs1, int rs2, int32_t imm) { emit32(e, emit_s(0x23U, 1, rs1, rs2, imm)); }
static void e_sw(struct emit_buf *e, int rs1, int rs2, int32_t imm) { emit32(e, emit_s(0x23U, 2, rs1, rs2, imm)); }
static void e_jalr(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x67U, 0, rd, rs1, imm)); }
static void e_mv(struct emit_buf *e, int rd, int rs1) { if (rd != rs1) e_addi(e, rd, rs1, 0); }
static void e_ret(struct emit_buf *e) { e_jalr(e, R_ZERO, R_RA, 0); }

static void e_li32(struct emit_buf *e, int rd, uint32_t val)
{
    int32_t s = (int32_t)val;
    if (s >= -2048 && s <= 2047) {
        e_addi(e, rd, R_ZERO, s);
        return;
    }
    uint32_t hi = (val + 0x800U) >> 12;
    int32_t lo = (int32_t)(val - (hi << 12));
    e_lui(e, rd, hi);
    if (lo)
        e_addi(e, rd, rd, lo);
}

static uint32_t e_br_ph(struct emit_buf *e)
{
    uint32_t at = e->off;
    emit32(e, 0);
    return at;
}

static int rc_find(const struct rcache *rc, int reg)
{
    for (int i = 0; i < rc->n; i++) {
        if (rc->guest[i] == reg)
            return i;
    }
    return -1;
}

static void e_flush_rc(struct emit_buf *e, const struct rcache *rc, int use_any)
{
    int all = use_any || rc->self_loop;
    for (int i = 0; i < rc->n; i++) {
        if (all ? rc->any_dirty[i] : rc->dirty[i]) {
            int g = rc->guest[i];
            e_sw(e, R_S0, g_rc_lo[i], g * 8);
            e_sw(e, R_S0, g_rc_hi[i], g * 8 + 4);
        }
    }
}

static void e_load_x64(struct emit_buf *e, const struct rcache *rc, int reg, int lo, int hi)
{
    if (reg == 0) {
        e_mv(e, lo, R_ZERO);
        e_mv(e, hi, R_ZERO);
        return;
    }
    int slot = rc_find(rc, reg);
    if (slot >= 0) {
        e_mv(e, lo, g_rc_lo[slot]);
        e_mv(e, hi, g_rc_hi[slot]);
        return;
    }
    e_lw(e, lo, R_S0, reg * 8);
    e_lw(e, hi, R_S0, reg * 8 + 4);
}

static void e_store_x64(struct emit_buf *e, struct rcache *rc, int reg, int lo, int hi)
{
    if (reg == 0)
        return;
    int slot = rc_find(rc, reg);
    if (slot >= 0) {
        e_mv(e, g_rc_lo[slot], lo);
        e_mv(e, g_rc_hi[slot], hi);
        rc->dirty[slot] = 1;
        return;
    }
    e_sw(e, R_S0, lo, reg * 8);
    e_sw(e, R_S0, hi, reg * 8 + 4);
}

static void e_load_x32(struct emit_buf *e, const struct rcache *rc, int reg, int lo)
{
    if (reg == 0) {
        e_mv(e, lo, R_ZERO);
        return;
    }
    int slot = rc_find(rc, reg);
    if (slot >= 0) {
        e_mv(e, lo, g_rc_lo[slot]);
        return;
    }
    e_lw(e, lo, R_S0, reg * 8);
}

static void e_chain_const(struct emit_buf *e, const struct rcache *rc, int use_any,
    uint32_t pc_lo, uint32_t add_done)
{
    e_flush_rc(e, rc, use_any);
    e_li32(e, R_T0, pc_lo);
    e_addi(e, R_T1, R_ZERO, -1);
    e_addi(e, R_A0, R_ZERO, (int32_t)add_done);
    uint32_t j = e_br_ph(e);
    patch_j(e, j, MVPU64_JIT_CHAIN_OFF);
}

static void e_chain_reg(struct emit_buf *e, const struct rcache *rc,
    int lo, int hi, uint32_t add_done)
{
    e_flush_rc(e, rc, 0);
    e_mv(e, R_T0, lo);
    e_mv(e, R_T1, hi);
    e_addi(e, R_A0, R_ZERO, (int32_t)add_done);
    uint32_t j = e_br_ph(e);
    patch_j(e, j, MVPU64_JIT_CHAIN_OFF);
}

static void e_exit_const(struct emit_buf *e, const struct rcache *rc, int use_any,
    uint32_t pc_lo, uint32_t add_done)
{
    e_flush_rc(e, rc, use_any);
    e_li32(e, R_T0, pc_lo);
    e_sw(e, R_S0, R_T0, 0x200);
    e_addi(e, R_T1, R_ZERO, -1);
    e_sw(e, R_S0, R_T1, 0x204);
    if (add_done)
        e_addi(e, R_S5, R_S5, (int32_t)add_done);
    e_ret(e);
}

static void e_cmp_lt64(struct emit_buf *e, int is_signed, int dst, int lo1, int hi1, int lo2, int hi2)
{
    if (is_signed) e_slt(e, R_A0, hi1, hi2);
    else e_sltu(e, R_A0, hi1, hi2);
    e_xor(e, R_A1, hi1, hi2);
    e_sltiu(e, R_A1, R_A1, 1);
    e_sltu(e, R_A2, lo1, lo2);
    e_and(e, R_A1, R_A1, R_A2);
    e_or(e, dst, R_A0, R_A1);
}

// entry(a0=cur_gen, a1=rem, a2=target_entry) -> a0=ran
static void build_trampoline(struct emit_buf *e)
{
    e_addi(e, R_SP, R_SP, -32);
    e_sw(e, R_SP, R_RA, 20);
    e_sw(e, R_SP, R_S0, 16);
    e_sw(e, R_SP, R_S3, 12);
    e_sw(e, R_SP, R_S4, 8);
    e_sw(e, R_SP, R_S5, 4);
    e_li32(e, R_S0, MVPU64_JIT_X_ADDR);
    e_mv(e, R_S3, R_A0);
    e_mv(e, R_S4, R_A1);
    e_mv(e, R_S5, R_ZERO);
    e_jalr(e, R_RA, R_A2, 0);
    e_mv(e, R_A0, R_S5);
    e_lw(e, R_RA, R_SP, 20);
    e_lw(e, R_S0, R_SP, 16);
    e_lw(e, R_S3, R_SP, 12);
    e_lw(e, R_S4, R_SP, 8);
    e_lw(e, R_S5, R_SP, 4);
    e_addi(e, R_SP, R_SP, 32);
    e_ret(e);

    // shared chain dispatch at MVPU64_JIT_CHAIN_OFF
    e->off = MVPU64_JIT_CHAIN_OFF;
    e_add(e, R_S5, R_S5, R_A0);
    e_addi(e, R_A1, R_ZERO, 48);
    uint32_t b1 = e_br_ph(e);
    e_addi(e, R_A1, R_ZERO, -1);
    uint32_t b2 = e_br_ph(e);
    e_li32(e, R_A1, 0x80001000U);
    uint32_t b3 = e_br_ph(e);
    e_li32(e, R_A1, 0x80403000U);
    uint32_t b4 = e_br_ph(e);
    e_srli(e, R_A1, R_T0, 1);
    e_lui(e, R_A2, MVPU64_JIT_TBL_ADDR >> 12);
    e_andi(e, R_A1, R_A1, MVPU64_JIT_SLOT_MASK);
    e_slli(e, R_A1, R_A1, 3);
    e_add(e, R_A1, R_A1, R_A2);
    e_lw(e, R_A2, R_A1, 0);
    uint32_t b5 = e_br_ph(e);
    e_lw(e, R_A2, R_A1, 4);
    uint32_t b6 = e_br_ph(e);
    e_sub(e, R_S4, R_S4, R_A0);
    e_jalr(e, R_ZERO, R_A2, 0);
    uint32_t no_chain = e->off;
    patch_b(e, b1, 6, R_S4, R_A1, no_chain);
    patch_b(e, b2, 1, R_T1, R_A1, no_chain);
    patch_b(e, b3, 6, R_T0, R_A1, no_chain);
    patch_b(e, b4, 7, R_T0, R_A1, no_chain);
    patch_b(e, b5, 1, R_A2, R_T0, no_chain);
    patch_b(e, b6, 0, R_A2, R_ZERO, no_chain);
    e_sw(e, R_S0, R_T0, 0x200);
    e_sw(e, R_S0, R_T1, 0x204);
    e_ret(e);
}

void mvpu_jit_init(struct mvpu_jit_state *js, uint32_t text_lo, uint32_t text_hi)
{
    memset(js, 0, sizeof(*js));
    js->text_lo = text_lo;
    js->text_hi = text_hi;
    struct emit_buf eb = { js->code, 0, MVPU64_JIT_CODE_OFF, 0 };
    build_trampoline(&eb);
    js->code_len = MVPU64_JIT_CODE_OFF;
    js->dirty = 1U;
}

static uint32_t expand_rvc_local(uint16_t c)
{
    uint32_t q = c & 3U;
    uint32_t f3 = (c >> 13) & 7U;
    uint32_t rd_p = 8U + ((c >> 2) & 7U);
    uint32_t rs1_p = 8U + ((c >> 7) & 7U);
    if (q == 0U) {
        if (f3 == 0U) {
            uint32_t imm = (((c >> 6) & 1U) << 2) | (((c >> 5) & 1U) << 3) |
                (((c >> 11) & 3U) << 4) | (((c >> 7) & 0xfU) << 6);
            return imm ? (0x13U | (rd_p << 7) | (2U << 15) | (imm << 20)) : 0U;
        }
        if (f3 == 3U || f3 == 7U) {
            uint32_t imm = (((c >> 10) & 7U) << 3) | (((c >> 5) & 3U) << 6);
            if (f3 == 3U) return 0x03U | (rd_p << 7) | (3U << 12) | (rs1_p << 15) | (imm << 20);
            return 0x23U | ((imm & 0x1fU) << 7) | (3U << 12) | (rs1_p << 15) | (rd_p << 20) | ((imm >> 5) << 25);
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
                if (!imm) return 0U;
                if (imm & 0x200U) imm |= 0xfffffc00U;
                return 0x13U | (2U << 7) | (2U << 15) | ((imm & 0xfffU) << 20);
            }
            return imm6 ? (0x37U | (rd << 7) | (simm6 << 12)) : 0U;
        }
        if (f3 == 4U) {
            uint32_t sub = (c >> 10) & 3U;
            if (sub == 0U) return 0x13U | (rs1_p << 7) | (5U << 12) | (rs1_p << 15) | (imm6 << 20);
            if (sub == 1U) return 0x13U | (rs1_p << 7) | (5U << 12) | (rs1_p << 15) | (imm6 << 20) | (0x20U << 25);
            if (sub == 2U) return 0x13U | (rs1_p << 7) | (7U << 12) | (rs1_p << 15) | ((simm6 & 0xfffU) << 20);
            uint32_t op2 = (c >> 5) & 3U;
            if (!((c >> 12) & 1U)) {
                if (op2 == 0U) return 0x33U | (rs1_p << 7) | (rs1_p << 15) | (rd_p << 20) | (0x20U << 25);
                if (op2 == 1U) return 0x33U | (rs1_p << 7) | (4U << 12) | (rs1_p << 15) | (rd_p << 20);
                if (op2 == 2U) return 0x33U | (rs1_p << 7) | (6U << 12) | (rs1_p << 15) | (rd_p << 20);
                return 0x33U | (rs1_p << 7) | (7U << 12) | (rs1_p << 15) | (rd_p << 20);
            }
            if (op2 == 0U) return 0x3bU | (rs1_p << 7) | (rs1_p << 15) | (rd_p << 20) | (0x20U << 25);
            if (op2 == 1U) return 0x3bU | (rs1_p << 7) | (rs1_p << 15) | (rd_p << 20);
            return 0U;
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
        if (f3 == 2U) {
            uint32_t imm = (((c >> 4) & 7U) << 2) | (((c >> 12) & 1U) << 5) | (((c >> 2) & 3U) << 6);
            return 0x03U | (rd << 7) | (2U << 12) | (2U << 15) | (imm << 20);
        }
        if (f3 == 3U) {
            uint32_t imm = (((c >> 5) & 3U) << 3) | (((c >> 12) & 1U) << 5) | (((c >> 2) & 7U) << 6);
            return 0x03U | (rd << 7) | (3U << 12) | (2U << 15) | (imm << 20);
        }
        if (f3 == 4U) {
            if (!((c >> 12) & 1U)) {
                if (rs2 == 0U) return rd ? (0x67U | (rd << 15)) : 0U;
                return 0x33U | (rd << 7) | (rs2 << 20);
            }
            if (rs2 == 0U) return rd ? (0x67U | (1U << 7) | (rd << 15)) : 0U;
            return 0x33U | (rd << 7) | (rd << 15) | (rs2 << 20);
        }
        if (f3 == 6U) {
            uint32_t imm = (((c >> 9) & 0xfU) << 2) | (((c >> 7) & 3U) << 6);
            return 0x23U | ((imm & 0x1fU) << 7) | (2U << 12) | (2U << 15) | (rs2 << 20) | ((imm >> 5) << 25);
        }
        if (f3 == 7U) {
            uint32_t imm = (((c >> 10) & 7U) << 3) | (((c >> 7) & 7U) << 6);
            return 0x23U | ((imm & 0x1fU) << 7) | (3U << 12) | (2U << 15) | (rs2 << 20) | ((imm >> 5) << 25);
        }
    }
    return 0U;
}

static void emit_vl_check(struct emit_buf *e, uint32_t tbl_addr, int va_lo, int va_hi,
    uint32_t sz, struct miss_fixup *mf)
{
    e_srli(e, R_A6, va_lo, 8);
    e_lui(e, R_A5, tbl_addr >> 12);
    e_andi(e, R_A6, R_A6, MVPU64_VL_MASK_JIT);
    e_slli(e, R_A6, R_A6, 4);
    e_add(e, R_A6, R_A6, R_A5);
    e_lw(e, R_A5, R_A6, 0);
    e_andi(e, R_A4, va_lo, ~0xff);
    e_or(e, R_A4, R_A4, R_S3);
    mf->brs[mf->n++] = e_br_ph(e);
    patch_b(e, mf->brs[mf->n - 1], 1, R_A5, R_A4, 0);
    e_lw(e, R_A5, R_A6, 4);
    mf->brs[mf->n++] = e_br_ph(e);
    patch_b(e, mf->brs[mf->n - 1], 1, R_A5, va_hi, 0);
    e_andi(e, R_A4, va_lo, 0xff);
    if (sz > 1U) {
        e_andi(e, R_A5, R_A4, (int32_t)(sz - 1U));
        mf->brs[mf->n++] = e_br_ph(e);
        patch_b(e, mf->brs[mf->n - 1], 1, R_A5, R_ZERO, 0);
    }
    e_lw(e, R_A7, R_A6, 8);
    e_add(e, R_A7, R_A7, R_A4);
}

static void patch_miss_list(struct emit_buf *e, uint32_t *brs, int n, uint32_t target)
{
    for (int i = 0; i < n; i++) {
        uint32_t at = brs[i];
        uint32_t old = (uint32_t)e->base[at] | ((uint32_t)e->base[at + 1] << 8) |
            ((uint32_t)e->base[at + 2] << 16) | ((uint32_t)e->base[at + 3] << 24);
        patch_b(e, at, (old >> 12) & 7U, (int)((old >> 15) & 0x1fU),
            (int)((old >> 20) & 0x1fU), target);
    }
}

static int fetch_guest_rvi(const uint8_t *ram, uint32_t ram_size, uint32_t pc_lo,
    uint32_t *ir_out, uint32_t *ilen_out)
{
    uint32_t ofs = (pc_lo - 0x80000000U) + 0x200000U;
    if (ofs + 4U > ram_size)
        return -1;
    uint16_t h0 = (uint16_t)ram[ofs] | ((uint16_t)ram[ofs + 1] << 8);
    if ((h0 & 3U) != 3U) {
        uint32_t exp = expand_rvc_local(h0);
        if (!exp)
            return -1;
        *ir_out = exp;
        *ilen_out = 2U;
        return 0;
    }
    uint16_t h1 = (uint16_t)ram[ofs + 2] | ((uint16_t)ram[ofs + 3] << 8);
    *ir_out = (uint32_t)h0 | ((uint32_t)h1 << 16);
    *ilen_out = 4U;
    return 0;
}

static int op_supported(uint32_t ir, int *is_term)
{
    uint32_t op = ir & 0x7fU;
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t f7 = ir >> 25;
    *is_term = 0;
    switch (op) {
    case 0x37U: case 0x17U: case 0x03U: case 0x23U: case 0x13U:
        return 1;
    case 0x1bU:
        return (f3 == 0U || f3 == 1U || f3 == 5U);
    case 0x33U:
        return (f7 != 1U);
    case 0x3bU:
        return (f7 != 1U && (f3 == 0U || f3 == 1U || f3 == 5U));
    case 0x63U:
        *is_term = 1;
        return (f3 != 2U && f3 != 3U);
    case 0x6fU: case 0x67U:
        *is_term = 1;
        return 1;
    default:
        return 0;
    }
}

static void tally_reg_use(uint32_t ir, uint32_t *uses, uint32_t *writes)
{
    uint32_t op = ir & 0x7fU;
    uint32_t rd = (ir >> 7) & 0x1fU;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint32_t rs2 = (ir >> 20) & 0x1fU;
    switch (op) {
    case 0x37U: case 0x17U: case 0x6fU:
        if (rd) { uses[rd]++; writes[rd] = 1U; }
        break;
    case 0x13U: case 0x1bU: case 0x03U: case 0x67U:
        if (rs1) uses[rs1]++;
        if (rd) { uses[rd]++; writes[rd] = 1U; }
        break;
    case 0x33U: case 0x3bU:
        if (rs1) uses[rs1]++;
        if (rs2) uses[rs2]++;
        if (rd) { uses[rd]++; writes[rd] = 1U; }
        break;
    case 0x23U: case 0x63U:
        if (rs1) uses[rs1]++;
        if (rs2) uses[rs2]++;
        break;
    }
}

static int emit_one_op(struct emit_buf *e, struct rcache *rc, struct vl_memo *vm,
    struct miss_fixup *mfs, int *nmfs, uint32_t start_pc, uint32_t loop_off,
    uint32_t cur_pc, uint32_t ir, uint32_t ilen, uint32_t done_so_far, int *is_term)
{
    uint32_t op = ir & 0x7fU;
    uint32_t rd = (ir >> 7) & 0x1fU;
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint32_t rs2 = (ir >> 20) & 0x1fU;
    uint32_t f7 = ir >> 25;
    uint32_t next_pc = cur_pc + ilen;

    *is_term = 0;

    switch (op) {
    case 0x37U: {
        uint32_t lo = ir & 0xfffff000U;
        if (rd) {
            e_li32(e, R_T0, lo);
            e_srai(e, R_T1, R_T0, 31);
            e_store_x64(e, rc, (int)rd, R_T0, R_T1);
            if ((int)rd == vm->base_reg) vm->mode = 0;
        }
        return 0;
    }
    case 0x17U: {
        uint32_t lo = cur_pc + (ir & 0xfffff000U);
        if (rd) {
            e_li32(e, R_T0, lo);
            e_addi(e, R_T1, R_ZERO, -1);
            e_store_x64(e, rc, (int)rd, R_T0, R_T1);
            if ((int)rd == vm->base_reg) vm->mode = 0;
        }
        return 0;
    }
    case 0x13U: {
        int32_t imm = (int32_t)ir >> 20;
        if (!rd) return 0;
        if (f3 == 0U) {
            if (rs1 == 0U) {
                e_addi(e, R_T0, R_ZERO, imm);
                e_srai(e, R_T1, R_T0, 31);
            } else {
                e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                if (imm != 0) {
                    e_addi(e, R_T2, R_T0, imm);
                    e_sltu(e, R_A0, R_T2, R_T0);
                    if (imm > 0) e_add(e, R_T1, R_T1, R_A0);
                    else { e_addi(e, R_T1, R_T1, -1); e_add(e, R_T1, R_T1, R_A0); }
                    e_mv(e, R_T0, R_T2);
                }
            }
        } else if (f3 == 2U || f3 == 3U) {
            e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
            e_addi(e, R_T2, R_ZERO, imm);
            e_srai(e, R_T3, R_T2, 31);
            e_cmp_lt64(e, f3 == 2U, R_T0, R_T0, R_T1, R_T2, R_T3);
            e_mv(e, R_T1, R_ZERO);
        } else if (f3 == 7U) {
            e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
            e_andi(e, R_T0, R_T0, imm);
            if (imm >= 0) e_mv(e, R_T1, R_ZERO);
        } else if (f3 == 6U) {
            e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
            e_ori(e, R_T0, R_T0, imm);
            if (imm < 0) e_addi(e, R_T1, R_ZERO, -1);
        } else if (f3 == 4U) {
            e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
            e_xori(e, R_T0, R_T0, imm);
            if (imm < 0) e_xori(e, R_T1, R_T1, -1);
        } else if (f3 == 1U) {
            uint32_t sh = (uint32_t)imm & 0x3fU;
            e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
            if (sh == 0U) {
            } else if (sh < 32U) {
                e_slli(e, R_T1, R_T1, sh);
                e_srli(e, R_A0, R_T0, 32U - sh);
                e_or(e, R_T1, R_T1, R_A0);
                e_slli(e, R_T0, R_T0, sh);
            } else {
                e_slli(e, R_T1, R_T0, sh - 32U);
                e_mv(e, R_T0, R_ZERO);
            }
        } else if (f3 == 5U) {
            uint32_t sh = (uint32_t)imm & 0x3fU;
            int arith = (ir & 0x40000000U) != 0U;
            e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
            if (sh == 0U) {
            } else if (sh < 32U) {
                e_srli(e, R_T0, R_T0, sh);
                e_slli(e, R_A0, R_T1, 32U - sh);
                e_or(e, R_T0, R_T0, R_A0);
                if (arith) e_srai(e, R_T1, R_T1, sh);
                else e_srli(e, R_T1, R_T1, sh);
            } else if (arith) {
                e_srai(e, R_T0, R_T1, sh - 32U);
                e_srai(e, R_T1, R_T1, 31U);
            } else {
                e_srli(e, R_T0, R_T1, sh - 32U);
                e_mv(e, R_T1, R_ZERO);
            }
        } else {
            return -1;
        }
        e_store_x64(e, rc, (int)rd, R_T0, R_T1);
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return 0;
    }
    case 0x1bU: {
        int32_t imm = (int32_t)ir >> 20;
        if (!rd) return 0;
        e_load_x32(e, rc, (int)rs1, R_T0);
        if (f3 == 0U) e_addi(e, R_T0, R_T0, imm);
        else if (f3 == 1U) e_slli(e, R_T0, R_T0, (uint32_t)imm & 31U);
        else if (f3 == 5U) {
            if (ir & 0x40000000U) e_srai(e, R_T0, R_T0, (uint32_t)imm & 31U);
            else e_srli(e, R_T0, R_T0, (uint32_t)imm & 31U);
        } else return -1;
        e_srai(e, R_T1, R_T0, 31U);
        e_store_x64(e, rc, (int)rd, R_T0, R_T1);
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return 0;
    }
    case 0x33U: {
        if (f7 == 1U) return -1;
        if (!rd) return 0;
        e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
        if (f3 == 0U) {
            e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
            if (f7 & 0x20U) {
                e_sltu(e, R_A0, R_T0, R_T2);
                e_sub(e, R_T0, R_T0, R_T2);
                e_sub(e, R_T1, R_T1, R_T3);
                e_sub(e, R_T1, R_T1, R_A0);
            } else {
                e_add(e, R_A1, R_T0, R_T2);
                e_sltu(e, R_A0, R_A1, R_T0);
                e_add(e, R_T1, R_T1, R_T3);
                e_add(e, R_T1, R_T1, R_A0);
                e_mv(e, R_T0, R_A1);
            }
        } else if (f3 == 2U || f3 == 3U) {
            e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
            e_cmp_lt64(e, f3 == 2U, R_T0, R_T0, R_T1, R_T2, R_T3);
            e_mv(e, R_T1, R_ZERO);
        } else if (f3 == 4U || f3 == 6U || f3 == 7U) {
            e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
            if (f3 == 4U) { e_xor(e, R_T0, R_T0, R_T2); e_xor(e, R_T1, R_T1, R_T3); }
            else if (f3 == 6U) { e_or(e, R_T0, R_T0, R_T2); e_or(e, R_T1, R_T1, R_T3); }
            else { e_and(e, R_T0, R_T0, R_T2); e_and(e, R_T1, R_T1, R_T3); }
        } else if (f3 == 1U || f3 == 5U) {
            e_load_x32(e, rc, (int)rs2, R_T2);
            e_andi(e, R_T2, R_T2, 0x3f);
            uint32_t b_zero = e_br_ph(e);
            e_andi(e, R_A0, R_T2, 0x20);
            uint32_t b_ge32 = e_br_ph(e);
            e_addi(e, R_A1, R_ZERO, 32);
            e_sub(e, R_A1, R_A1, R_T2);
            if (f3 == 1U) {
                e_sll(e, R_T1, R_T1, R_T2);
                e_srl(e, R_A2, R_T0, R_A1);
                e_or(e, R_T1, R_T1, R_A2);
                e_sll(e, R_T0, R_T0, R_T2);
            } else {
                e_srl(e, R_T0, R_T0, R_T2);
                e_sll(e, R_A2, R_T1, R_A1);
                e_or(e, R_T0, R_T0, R_A2);
                if (f7 & 0x20U) e_sra(e, R_T1, R_T1, R_T2);
                else e_srl(e, R_T1, R_T1, R_T2);
            }
            uint32_t j_done1 = e_br_ph(e);
            patch_b(e, b_ge32, 1, R_A0, R_ZERO, e->off);
            if (f3 == 1U) {
                e_sll(e, R_T1, R_T0, R_T2);
                e_mv(e, R_T0, R_ZERO);
            } else if (f7 & 0x20U) {
                e_sra(e, R_T0, R_T1, R_T2);
                e_srai(e, R_T1, R_T1, 31);
            } else {
                e_srl(e, R_T0, R_T1, R_T2);
                e_mv(e, R_T1, R_ZERO);
            }
            patch_b(e, b_zero, 0, R_T2, R_ZERO, e->off);
            patch_j(e, j_done1, e->off);
        } else {
            return -1;
        }
        e_store_x64(e, rc, (int)rd, R_T0, R_T1);
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return 0;
    }
    case 0x3bU: {
        if (f7 == 1U) return -1;
        if (!rd) return 0;
        e_load_x32(e, rc, (int)rs1, R_T0);
        e_load_x32(e, rc, (int)rs2, R_T2);
        if (f3 == 0U) {
            if (f7 & 0x20U) e_sub(e, R_T0, R_T0, R_T2);
            else e_add(e, R_T0, R_T0, R_T2);
        } else if (f3 == 1U) e_sll(e, R_T0, R_T0, R_T2);
        else if (f3 == 5U) {
            if (f7 & 0x20U) e_sra(e, R_T0, R_T0, R_T2);
            else e_srl(e, R_T0, R_T0, R_T2);
        } else return -1;
        e_srai(e, R_T1, R_T0, 31U);
        e_store_x64(e, rc, (int)rd, R_T0, R_T1);
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return 0;
    }
    case 0x03U: {
        int32_t imm = (int32_t)ir >> 20;
        uint32_t sz = 1U << (f3 & 3U);
        struct miss_fixup *mf = &mfs[*nmfs];
        mf->n = 0;
        mf->pc_lo = cur_pc;
        mf->done = done_so_far;
        int ptr_reg = R_A7;
        int32_t ptr_off = 0;
        int32_t delta = imm - vm->base_imm;
        if (vm->mode == 1 && vm->base_reg == (int)rs1 && delta >= -255 && delta <= 255) {
            e_addi(e, R_A5, R_A4, delta);
            e_sltiu(e, R_A6, R_A5, (int32_t)(257U - sz));
            mf->brs[mf->n++] = e_br_ph(e);
            patch_b(e, mf->brs[mf->n - 1], 0, R_A6, R_ZERO, 0);
            if (sz > 1U) {
                e_andi(e, R_A6, R_A5, (int32_t)(sz - 1U));
                mf->brs[mf->n++] = e_br_ph(e);
                patch_b(e, mf->brs[mf->n - 1], 1, R_A6, R_ZERO, 0);
            }
            ptr_off = delta;
        } else {
            e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
            if (imm != 0) {
                e_addi(e, R_T2, R_T0, imm);
                e_sltu(e, R_A0, R_T2, R_T0);
                if (imm > 0) e_add(e, R_T1, R_T1, R_A0);
                else { e_addi(e, R_T1, R_T1, -1); e_add(e, R_T1, R_T1, R_A0); }
                e_mv(e, R_T0, R_T2);
            }
            emit_vl_check(e, MVPU64_JIT_VL_DR_ADDR, R_T0, R_T1, sz, mf);
            vm->mode = 1;
            vm->base_reg = (int)rs1;
            vm->base_imm = imm;
        }
        (*nmfs)++;
        if (rd) {
            if (sz == 8U) {
                e_lw(e, R_T0, ptr_reg, ptr_off);
                e_lw(e, R_T1, ptr_reg, ptr_off + 4);
            } else if (sz == 4U) {
                e_lw(e, R_T0, ptr_reg, ptr_off);
                if (f3 == 2U) e_srai(e, R_T1, R_T0, 31U);
                else e_mv(e, R_T1, R_ZERO);
            } else if (sz == 2U) {
                if (f3 == 1U) { e_lh(e, R_T0, ptr_reg, ptr_off); e_srai(e, R_T1, R_T0, 31U); }
                else { e_lhu(e, R_T0, ptr_reg, ptr_off); e_mv(e, R_T1, R_ZERO); }
            } else {
                if (f3 == 0U) { e_lb(e, R_T0, ptr_reg, ptr_off); e_srai(e, R_T1, R_T0, 31U); }
                else { e_lbu(e, R_T0, ptr_reg, ptr_off); e_mv(e, R_T1, R_ZERO); }
            }
            e_store_x64(e, rc, (int)rd, R_T0, R_T1);
            if ((int)rd == vm->base_reg) vm->mode = 0;
        }
        return 0;
    }
    case 0x23U: {
        int32_t imm = (int32_t)(((ir >> 7) & 0x1fU) | ((ir & 0xfe000000U) >> 20));
        if (imm & 0x800) imm |= (int32_t)0xfffff000U;
        uint32_t sz = 1U << (f3 & 3U);
        struct miss_fixup *mf = &mfs[*nmfs];
        mf->n = 0;
        mf->pc_lo = cur_pc;
        mf->done = done_so_far;
        int ptr_reg = R_A7;
        int32_t ptr_off = 0;
        int32_t delta = imm - vm->base_imm;
        if (vm->mode == 2 && vm->base_reg == (int)rs1 && delta >= -255 && delta <= 255) {
            e_addi(e, R_A5, R_A4, delta);
            e_sltiu(e, R_A6, R_A5, (int32_t)(257U - sz));
            mf->brs[mf->n++] = e_br_ph(e);
            patch_b(e, mf->brs[mf->n - 1], 0, R_A6, R_ZERO, 0);
            if (sz > 1U) {
                e_andi(e, R_A6, R_A5, (int32_t)(sz - 1U));
                mf->brs[mf->n++] = e_br_ph(e);
                patch_b(e, mf->brs[mf->n - 1], 1, R_A6, R_ZERO, 0);
            }
            ptr_off = delta;
        } else {
            e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
            if (imm != 0) {
                e_addi(e, R_T2, R_T0, imm);
                e_sltu(e, R_A0, R_T2, R_T0);
                if (imm > 0) e_add(e, R_T1, R_T1, R_A0);
                else { e_addi(e, R_T1, R_T1, -1); e_add(e, R_T1, R_T1, R_A0); }
                e_mv(e, R_T0, R_T2);
            }
            emit_vl_check(e, MVPU64_JIT_VL_DW_ADDR, R_T0, R_T1, sz, mf);
            vm->mode = 2;
            vm->base_reg = (int)rs1;
            vm->base_imm = imm;
        }
        (*nmfs)++;
        e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
        if (sz == 8U) {
            e_sw(e, ptr_reg, R_T2, ptr_off);
            e_sw(e, ptr_reg, R_T3, ptr_off + 4);
        } else if (sz == 4U) e_sw(e, ptr_reg, R_T2, ptr_off);
        else if (sz == 2U) e_sh(e, ptr_reg, R_T2, ptr_off);
        else e_sb(e, ptr_reg, R_T2, ptr_off);
        return 0;
    }
    case 0x63U: {
        int32_t imm = (int32_t)(((ir & 0xf00U) >> 7) | ((ir & 0x7e000000U) >> 20) |
            ((ir & 0x80U) << 4) | ((ir >> 31) << 12));
        if (imm & 0x1000) imm |= (int32_t)0xffffe000U;
        uint32_t tgt_pc = cur_pc + (uint32_t)imm;
        e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
        e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
        uint32_t br_skip = 0, skip_f3 = 0;
        if (f3 == 0U || f3 == 1U) {
            e_xor(e, R_T0, R_T0, R_T2);
            e_xor(e, R_T1, R_T1, R_T3);
            e_or(e, R_T0, R_T0, R_T1);
            skip_f3 = (f3 == 0U) ? 1U : 0U;
            br_skip = e_br_ph(e);
        } else if (f3 == 4U || f3 == 5U || f3 == 6U || f3 == 7U) {
            e_cmp_lt64(e, (f3 == 4U || f3 == 5U), R_T0, R_T0, R_T1, R_T2, R_T3);
            skip_f3 = (f3 == 4U || f3 == 6U) ? 0U : 1U;
            br_skip = e_br_ph(e);
        } else {
            return -1;
        }
        if (tgt_pc == start_pc) {
            uint32_t blen = done_so_far + 1U;
            e_addi(e, R_S5, R_S5, (int32_t)blen);
            e_li32(e, R_T0, blen + 48U);
            uint32_t b_exit = e_br_ph(e);
            e_addi(e, R_S4, R_S4, -(int32_t)blen);
            uint32_t j_loop = e_br_ph(e);
            patch_j(e, j_loop, loop_off);
            patch_b(e, b_exit, 6, R_S4, R_T0, e->off);
            e_exit_const(e, rc, 1, tgt_pc, 0U);
        } else {
            e_chain_const(e, rc, 0, tgt_pc, done_so_far + 1U);
        }
        patch_b(e, br_skip, skip_f3, R_T0, R_ZERO, e->off);
        e_chain_const(e, rc, 0, next_pc, done_so_far + 1U);
        *is_term = 1;
        return 0;
    }
    case 0x6fU: {
        int32_t rel = (int32_t)(((ir & 0x80000000U) >> 11) |
            ((ir & 0x7fe00000U) >> 20) | ((ir & 0x00100000U) >> 9) | (ir & 0x000ff000U));
        if (rel & 0x00100000) rel |= (int32_t)0xffe00000U;
        uint32_t tgt_pc = cur_pc + (uint32_t)rel;
        if (rd) {
            e_li32(e, R_T0, next_pc);
            e_addi(e, R_T1, R_ZERO, -1);
            e_store_x64(e, rc, (int)rd, R_T0, R_T1);
        }
        e_chain_const(e, rc, 0, tgt_pc, done_so_far + 1U);
        *is_term = 1;
        return 0;
    }
    case 0x67U: {
        int32_t imm = (int32_t)ir >> 20;
        e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
        if (imm != 0) {
            e_addi(e, R_T2, R_T0, imm);
            e_sltu(e, R_A0, R_T2, R_T0);
            if (imm > 0) e_add(e, R_T1, R_T1, R_A0);
            else { e_addi(e, R_T1, R_T1, -1); e_add(e, R_T1, R_T1, R_A0); }
            e_mv(e, R_T0, R_T2);
        }
        e_andi(e, R_T0, R_T0, ~1);
        if (rd) {
            e_li32(e, R_T2, next_pc);
            e_addi(e, R_T3, R_ZERO, -1);
            e_store_x64(e, rc, (int)rd, R_T2, R_T3);
        }
        e_chain_reg(e, rc, R_T0, R_T1, done_so_far + 1U);
        *is_term = 1;
        return 0;
    }
    default:
        return -1;
    }
}

int mvpu_jit_compile_block(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, uint32_t pc_lo)
{
    if (pc_lo < js->text_lo || pc_lo >= js->text_hi || (pc_lo & 1U))
        return -1;
    if (js->blocks >= MVPU64_JIT_MAX_BLOCKS)
        return -1;
    uint32_t slot = (pc_lo >> 1) & MVPU64_JIT_SLOT_MASK;
    if (js->table[slot].pc_lo == pc_lo && js->table[slot].entry)
        return 0;
    if (js->table[slot].entry)
        return -1;

    uint32_t irs[MVPU64_JIT_MAX_OPS], ilens[MVPU64_JIT_MAX_OPS], pcs[MVPU64_JIT_MAX_OPS];
    uint32_t uses[32], writes[32];
    memset(uses, 0, sizeof(uses));
    memset(writes, 0, sizeof(writes));
    uint32_t cur_pc = pc_lo;
    uint32_t nops = 0;
    int ended_term = 0;

    while (nops < MVPU64_JIT_MAX_OPS) {
        uint32_t ir = 0, ilen = 0;
        if (fetch_guest_rvi(ram, ram_size, cur_pc, &ir, &ilen) < 0)
            break;
        int is_term = 0;
        if (!op_supported(ir, &is_term))
            break;
        if (js->no_stores && (ir & 0x7fU) == 0x23U)
            break;
        irs[nops] = ir;
        ilens[nops] = ilen;
        pcs[nops] = cur_pc;
        tally_reg_use(ir, uses, writes);
        nops++;
        cur_pc += ilen;
        if (is_term) {
            ended_term = 1;
            break;
        }
    }
    if (nops < 2U)
        return -1;

    struct rcache rc;
    memset(&rc, 0, sizeof(rc));
    if (ended_term) {
        uint32_t last_ir = irs[nops - 1U];
        if ((last_ir & 0x7fU) == 0x63U) {
            int32_t bimm = (int32_t)(((last_ir & 0xf00U) >> 7) | ((last_ir & 0x7e000000U) >> 20) |
                ((last_ir & 0x80U) << 4) | ((last_ir >> 31) << 12));
            if (bimm & 0x1000) bimm |= (int32_t)0xffffe000U;
            if (pcs[nops - 1U] + (uint32_t)bimm == pc_lo)
                rc.self_loop = 1;
        }
    }
    if (nops < 4U && !rc.self_loop)
        return -1;
    uint32_t min_use = rc.self_loop ? 1U : 2U;
    for (int k = 0; k < MAX_RCACHE; k++) {
        int best = -1;
        uint32_t best_u = min_use;
        for (int r = 1; r < 32; r++) {
            if (uses[r] > best_u) {
                best_u = uses[r];
                best = r;
            }
        }
        if (best < 0)
            break;
        rc.guest[rc.n] = best;
        rc.any_dirty[rc.n] = (int)writes[best];
        rc.n++;
        uses[best] = 0U;
    }

    uint32_t start_off = (js->code_len + 3U) & ~3U;
    if (start_off + 128U > MVPU64_JIT_SIZE)
        return -1;
    uint32_t cap = start_off + 3800U;
    if (cap > MVPU64_JIT_SIZE)
        cap = MVPU64_JIT_SIZE;
    struct emit_buf eb = { js->code, start_off, cap, 0 };

    for (int i = 0; i < rc.n; i++) {
        int g = rc.guest[i];
        e_lw(&eb, g_rc_lo[i], R_S0, g * 8);
        e_lw(&eb, g_rc_hi[i], R_S0, g * 8 + 4);
    }
    uint32_t loop_off = eb.off;

    struct vl_memo vm = { 0, -1, 0 };
    struct miss_fixup mfs[MVPU64_JIT_MAX_OPS];
    int nmfs = 0;

    for (uint32_t i = 0; i < nops; i++) {
        int is_term = 0;
        if (emit_one_op(&eb, &rc, &vm, mfs, &nmfs, pc_lo, loop_off, pcs[i], irs[i], ilens[i], i, &is_term) < 0 || eb.overflow)
            return -1;
    }
    if (!ended_term)
        e_chain_const(&eb, &rc, 0, cur_pc, nops);

    if (nmfs > 0) {
        uint32_t miss_js[MVPU64_JIT_MAX_OPS];
        for (int i = 0; i < nmfs; i++) {
            patch_miss_list(&eb, mfs[i].brs, mfs[i].n, eb.off);
            e_li32(&eb, R_T0, mfs[i].pc_lo);
            e_addi(&eb, R_T1, R_ZERO, (int32_t)mfs[i].done);
            miss_js[i] = e_br_ph(&eb);
        }
        uint32_t miss_tail = eb.off;
        for (int i = 0; i < nmfs; i++)
            patch_j(&eb, miss_js[i], miss_tail);
        e_flush_rc(&eb, &rc, 1);
        e_sw(&eb, R_S0, R_T0, 0x200);
        e_addi(&eb, R_T0, R_ZERO, -1);
        e_sw(&eb, R_S0, R_T0, 0x204);
        e_add(&eb, R_S5, R_S5, R_T1);
        e_ret(&eb);
    }
    if (eb.overflow)
        return -1;

    js->code_len = eb.off;
    js->table[slot].pc_lo = pc_lo;
    js->table[slot].entry = MVPU64_JIT_BASE + start_off;
    js->blocks++;
    js->dirty = 1U;
    return 1;
}

int mvpu_jit_record_hot(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, const uint32_t *pcs, uint32_t n)
{
    int compiled = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t pc = pcs[i];
        if (pc < js->text_lo || pc >= js->text_hi || (pc & 1U))
            continue;
        uint32_t h = (pc >> 1) & 4095U;
        if (js->seen_pc[h] != pc) {
            js->seen_pc[h] = pc;
            js->seen_cnt[h] = 1U;
        } else {
            js->seen_cnt[h]++;
            if (js->seen_cnt[h] == 4U) {
                if (mvpu_jit_compile_block(js, ram, ram_size, pc) > 0)
                    compiled++;
            }
        }
    }
    return compiled;
}
