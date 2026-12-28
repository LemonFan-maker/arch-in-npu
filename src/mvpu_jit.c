#include "mvpu_jit.h"
#include <stdlib.h>
#include <string.h>

static inline uint32_t jit_slot_idx(uint32_t pc_lo)
{
    return ((pc_lo >> 1) ^ (pc_lo >> 13)) & MVPU64_JIT_SLOT_MASK;
}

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
#define R_S6 22
#define R_S7 23
#define R_S8 24
#define R_S9 25
#define R_S10 26
#define R_S11 27
#define R_T3 28
#define R_T4 29
#define R_T5 30
#define R_T6 31

// s0=x, s3=cur_gen, s4=rem, s5=done
// pinned guest reg: sp=(s1,s2)
// per-block cache pairs: (t4,t5), (t6,a3)
// vl reuse across ops: a4=line_off, a5=line_ptr
#define MAX_RCACHE 2

static const int g_rc_lo[MAX_RCACHE] = { R_T4, R_T6 };
static const int g_rc_hi[MAX_RCACHE] = { R_T5, R_A3 };

static int pin_find(int reg, int *lo, int *hi)
{
    if (reg == 2) { *lo = R_S1; *hi = R_S2; return 1; }
    return 0;
}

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
    uint32_t aligned_sz;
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

static void emit16(struct emit_buf *e, uint16_t h)
{
    if (e->off + 2U > e->cap) {
        e->overflow = 1;
        return;
    }
    e->base[e->off + 0] = (uint8_t)(h & 0xffU);
    e->base[e->off + 1] = (uint8_t)((h >> 8) & 0xffU);
    e->off += 2U;
}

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

static void emit_jal_off(struct emit_buf *e, int rd, uint32_t target)
{
    uint32_t at = e->off;
    int32_t imm = (int32_t)(target - at);
    uint32_t u = (uint32_t)imm;
    emit32(e, 0x6fU | ((uint32_t)rd << 7) | (((u >> 20) & 1U) << 31) |
        (((u >> 1) & 0x3ffU) << 21) | (((u >> 11) & 1U) << 20) | (((u >> 12) & 0xffU) << 12));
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

static void e_addi(struct emit_buf *e, int rd, int rs1, int32_t imm)
{
    if (rs1 == R_ZERO && rd != R_ZERO && imm >= -32 && imm <= 31) {
        uint32_t u = (uint32_t)imm;
        emit16(e, (uint16_t)(0x4001U | (((u >> 5) & 1U) << 12) | ((uint32_t)rd << 7) | ((u & 31U) << 2)));
        return;
    }
    if (rd == rs1 && rd != R_ZERO && imm != 0 && imm >= -32 && imm <= 31) {
        uint32_t u = (uint32_t)imm;
        emit16(e, (uint16_t)(0x0001U | (((u >> 5) & 1U) << 12) | ((uint32_t)rd << 7) | ((u & 31U) << 2)));
        return;
    }
    emit32(e, emit_i(0x13U, 0, rd, rs1, imm));
}
static void e_sltiu(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x13U, 3, rd, rs1, imm)); }
static void e_xori(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x13U, 4, rd, rs1, imm)); }
static void e_ori(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x13U, 6, rd, rs1, imm)); }
static void e_andi(struct emit_buf *e, int rd, int rs1, int32_t imm)
{
    if (rd == rs1 && rd >= 8 && rd <= 15 && imm >= -32 && imm <= 31) {
        uint32_t u = (uint32_t)imm;
        emit16(e, (uint16_t)(0x8801U | (((u >> 5) & 1U) << 12) | ((uint32_t)(rd - 8) << 7) | ((u & 31U) << 2)));
        return;
    }
    emit32(e, emit_i(0x13U, 7, rd, rs1, imm));
}
static void e_slli(struct emit_buf *e, int rd, int rs1, uint32_t sh)
{
    uint32_t s = sh & 31U;
    if (rd == rs1 && rd != R_ZERO && s != 0U) {
        emit16(e, (uint16_t)(0x0002U | ((uint32_t)rd << 7) | (s << 2)));
        return;
    }
    emit32(e, emit_i(0x13U, 1, rd, rs1, (int32_t)s));
}
static void e_srli(struct emit_buf *e, int rd, int rs1, uint32_t sh)
{
    uint32_t s = sh & 31U;
    if (rd == rs1 && rd >= 8 && rd <= 15 && s != 0U) {
        emit16(e, (uint16_t)(0x8001U | ((uint32_t)(rd - 8) << 7) | (s << 2)));
        return;
    }
    emit32(e, emit_i(0x13U, 5, rd, rs1, (int32_t)s));
}
static void e_srai(struct emit_buf *e, int rd, int rs1, uint32_t sh)
{
    uint32_t s = sh & 31U;
    if (rd == rs1 && rd >= 8 && rd <= 15 && s != 0U) {
        emit16(e, (uint16_t)(0x8401U | ((uint32_t)(rd - 8) << 7) | (s << 2)));
        return;
    }
    emit32(e, emit_i(0x13U, 5, rd, rs1, (int32_t)(0x400U | s)));
}
static void e_lui(struct emit_buf *e, int rd, uint32_t imm20)
{
    uint32_t u = imm20 & 0xfffffU;
    if (rd != R_ZERO && rd != R_SP && u != 0U && (u <= 31U || u >= 0xfffe0U)) {
        emit16(e, (uint16_t)(0x6001U | (((u >> 5) & 1U) << 12) | ((uint32_t)rd << 7) | ((u & 31U) << 2)));
        return;
    }
    emit32(e, 0x37U | ((uint32_t)rd << 7) | (u << 12));
}
static void e_add(struct emit_buf *e, int rd, int rs1, int rs2)
{
    if (rd != R_ZERO && rd == rs1 && rs2 != R_ZERO) {
        emit16(e, (uint16_t)(0x9002U | ((uint32_t)rd << 7) | ((uint32_t)rs2 << 2)));
        return;
    }
    if (rd != R_ZERO && rd == rs2 && rs1 != R_ZERO) {
        emit16(e, (uint16_t)(0x9002U | ((uint32_t)rd << 7) | ((uint32_t)rs1 << 2)));
        return;
    }
    emit32(e, emit_r(0x33U, 0, 0x00, rd, rs1, rs2));
}
static void e_sub(struct emit_buf *e, int rd, int rs1, int rs2)
{
    if (rd == rs1 && rd >= 8 && rd <= 15 && rs2 >= 8 && rs2 <= 15) {
        emit16(e, (uint16_t)(0x8c01U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs2 - 8) << 2)));
        return;
    }
    emit32(e, emit_r(0x33U, 0, 0x20, rd, rs1, rs2));
}
static void e_mul(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 0, 0x01, rd, rs1, rs2)); }
static void e_mulhu(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 3, 0x01, rd, rs1, rs2)); }
static void e_sll(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 1, 0x00, rd, rs1, rs2)); }
static void e_slt(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 2, 0x00, rd, rs1, rs2)); }
static void e_sltu(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 3, 0x00, rd, rs1, rs2)); }
static void e_xor(struct emit_buf *e, int rd, int rs1, int rs2)
{
    if (rd >= 8 && rd <= 15) {
        if (rd == rs1 && rs2 >= 8 && rs2 <= 15) {
            emit16(e, (uint16_t)(0x8c21U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs2 - 8) << 2)));
            return;
        }
        if (rd == rs2 && rs1 >= 8 && rs1 <= 15) {
            emit16(e, (uint16_t)(0x8c21U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs1 - 8) << 2)));
            return;
        }
    }
    emit32(e, emit_r(0x33U, 4, 0x00, rd, rs1, rs2));
}
static void e_srl(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 5, 0x00, rd, rs1, rs2)); }
static void e_sra(struct emit_buf *e, int rd, int rs1, int rs2) { emit32(e, emit_r(0x33U, 5, 0x20, rd, rs1, rs2)); }
static void e_or(struct emit_buf *e, int rd, int rs1, int rs2)
{
    if (rd >= 8 && rd <= 15) {
        if (rd == rs1 && rs2 >= 8 && rs2 <= 15) {
            emit16(e, (uint16_t)(0x8c41U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs2 - 8) << 2)));
            return;
        }
        if (rd == rs2 && rs1 >= 8 && rs1 <= 15) {
            emit16(e, (uint16_t)(0x8c41U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs1 - 8) << 2)));
            return;
        }
    }
    emit32(e, emit_r(0x33U, 6, 0x00, rd, rs1, rs2));
}
static void e_and(struct emit_buf *e, int rd, int rs1, int rs2)
{
    if (rd >= 8 && rd <= 15) {
        if (rd == rs1 && rs2 >= 8 && rs2 <= 15) {
            emit16(e, (uint16_t)(0x8c61U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs2 - 8) << 2)));
            return;
        }
        if (rd == rs2 && rs1 >= 8 && rs1 <= 15) {
            emit16(e, (uint16_t)(0x8c61U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs1 - 8) << 2)));
            return;
        }
    }
    emit32(e, emit_r(0x33U, 7, 0x00, rd, rs1, rs2));
}
static void e_lb(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x03U, 0, rd, rs1, imm)); }
static void e_lh(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x03U, 1, rd, rs1, imm)); }
static void e_lw(struct emit_buf *e, int rd, int rs1, int32_t imm)
{
    if (rs1 == R_SP && rd != R_ZERO && imm >= 0 && imm <= 252 && (imm & 3) == 0) {
        uint32_t u = (uint32_t)imm;
        emit16(e, (uint16_t)(0x4002U | (((u >> 5) & 1U) << 12) | ((uint32_t)rd << 7) |
            (((u >> 2) & 7U) << 4) | (((u >> 6) & 3U) << 2)));
        return;
    }
    if (rs1 >= 8 && rs1 <= 15 && rd >= 8 && rd <= 15 && imm >= 0 && imm <= 124 && (imm & 3) == 0) {
        uint32_t u = (uint32_t)imm;
        emit16(e, (uint16_t)(0x4000U | (((u >> 3) & 7U) << 10) | ((uint32_t)(rs1 - 8) << 7) |
            (((u >> 2) & 1U) << 6) | (((u >> 6) & 1U) << 5) | ((uint32_t)(rd - 8) << 2)));
        return;
    }
    emit32(e, emit_i(0x03U, 2, rd, rs1, imm));
}
static void e_lbu(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x03U, 4, rd, rs1, imm)); }
static void e_lhu(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x03U, 5, rd, rs1, imm)); }
static void e_sb(struct emit_buf *e, int rs1, int rs2, int32_t imm) { emit32(e, emit_s(0x23U, 0, rs1, rs2, imm)); }
static void e_sh(struct emit_buf *e, int rs1, int rs2, int32_t imm) { emit32(e, emit_s(0x23U, 1, rs1, rs2, imm)); }
static void e_sw(struct emit_buf *e, int rs1, int rs2, int32_t imm)
{
    if (rs1 == R_SP && imm >= 0 && imm <= 252 && (imm & 3) == 0) {
        uint32_t u = (uint32_t)imm;
        emit16(e, (uint16_t)(0xc002U | (((u >> 2) & 0xfU) << 9) | (((u >> 6) & 3U) << 7) | ((uint32_t)rs2 << 2)));
        return;
    }
    if (rs1 >= 8 && rs1 <= 15 && rs2 >= 8 && rs2 <= 15 && imm >= 0 && imm <= 124 && (imm & 3) == 0) {
        uint32_t u = (uint32_t)imm;
        emit16(e, (uint16_t)(0xc000U | (((u >> 3) & 7U) << 10) | ((uint32_t)(rs1 - 8) << 7) |
            (((u >> 2) & 1U) << 6) | (((u >> 6) & 1U) << 5) | ((uint32_t)(rs2 - 8) << 2)));
        return;
    }
    emit32(e, emit_s(0x23U, 2, rs1, rs2, imm));
}
static void e_jalr(struct emit_buf *e, int rd, int rs1, int32_t imm) { emit32(e, emit_i(0x67U, 0, rd, rs1, imm)); }
static void e_mv(struct emit_buf *e, int rd, int rs1)
{
    if (rd == rs1) return;
    if (rd != R_ZERO && rs1 != R_ZERO) {
        emit16(e, (uint16_t)(0x8002U | ((uint32_t)rd << 7) | ((uint32_t)rs1 << 2)));
        return;
    }
    e_addi(e, rd, rs1, 0);
}
static void e_ret(struct emit_buf *e) { emit16(e, 0x8082U); }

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
    int plo, phi;
    if (pin_find(reg, &plo, &phi)) {
        e_mv(e, lo, plo);
        e_mv(e, hi, phi);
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
    int plo, phi;
    if (pin_find(reg, &plo, &phi)) {
        e_mv(e, plo, lo);
        e_mv(e, phi, hi);
        return;
    }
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
    int plo, phi;
    if (pin_find(reg, &plo, &phi)) {
        e_mv(e, lo, plo);
        return;
    }
    int slot = rc_find(rc, reg);
    if (slot >= 0) {
        e_mv(e, lo, g_rc_lo[slot]);
        return;
    }
    e_lw(e, lo, R_S0, reg * 8);
}

static void e_u_pc_add(struct emit_buf *e, int32_t delta, int dst_lo, int dst_hi)
{
    e_lw(e, R_A2, R_S0, 0x200);
    e_srli(e, R_A2, R_A2, 12);
    e_slli(e, R_A2, R_A2, 12);
    e_li32(e, R_A0, (uint32_t)delta);
    e_add(e, dst_lo, R_A2, R_A0);
    e_sltu(e, R_A1, dst_lo, R_A2);
    e_srai(e, R_A2, R_A0, 31);
    e_add(e, R_A1, R_A1, R_A2);
    e_lw(e, dst_hi, R_S0, 0x204);
    e_add(e, dst_hi, dst_hi, R_A1);
}

static void e_chain_edge(struct mvpu_jit_state *js, struct emit_buf *e,
    int is_user, uint32_t start_pc, uint32_t pc_lo)
{
    int can_chain = 0;
    if (is_user)
        can_chain = (((pc_lo ^ start_pc) & ~0xfffU) == 0U && !(pc_lo & 1U));
    else
        can_chain = (pc_lo >= js->text_lo && pc_lo < js->text_hi && !(pc_lo & 1U));
    if (can_chain) {
        uint32_t slot = jit_slot_idx(pc_lo);
        uint32_t target_off = 0U;
        if (js->table[slot].pc_lo == pc_lo && js->table[slot].entry)
            target_off = js->table[slot].entry - MVPU64_JIT_BASE;
        if (target_off || js->npatches < MVPU64_JIT_MAX_PATCHES) {
            int is_fwd = (pc_lo > start_pc);
            uint32_t b_exit = 0U;
            if (!is_fwd) {
                e_addi(e, R_A1, R_ZERO, 48);
                b_exit = e_br_ph(e);
            }
            uint32_t j_site = e->off;
            emit32(e, 0x00000013U); // patched to j target_off
            if (target_off) {
                patch_j(e, j_site, target_off);
                if (is_fwd)
                    return;
            } else {
                js->patches[js->npatches].site_off = j_site;
                js->patches[js->npatches].tgt_pc = pc_lo;
                js->npatches++;
            }
            if (!is_fwd)
                patch_b(e, b_exit, 4, R_S4, R_A1, e->off);
        }
    }
    if (is_user) {
        e_li32(e, R_T0, pc_lo - (start_pc & ~0xfffU));
        uint32_t j_exit = e_br_ph(e);
        patch_j(e, j_exit, MVPU64_JIT_UEXIT_OFF);
    } else {
        e_li32(e, R_T0, pc_lo);
        uint32_t j_exit = e_br_ph(e);
        patch_j(e, j_exit, MVPU64_JIT_EXIT_OFF);
    }
}

static void e_chain_const(struct mvpu_jit_state *js, struct emit_buf *e, const struct rcache *rc,
    int use_any, int is_user, uint32_t start_pc, uint32_t pc_lo, uint32_t add_done)
{
    e_flush_rc(e, rc, use_any);
    e_addi(e, R_S5, R_S5, (int32_t)add_done);
    e_addi(e, R_S4, R_S4, -(int32_t)add_done);
    e_chain_edge(js, e, is_user, start_pc, pc_lo);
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
    int is_user, uint32_t start_pc, uint32_t pc_lo, uint32_t add_done)
{
    e_flush_rc(e, rc, use_any);
    if (add_done)
        e_addi(e, R_S5, R_S5, (int32_t)add_done);
    if (is_user) {
        e_li32(e, R_T0, pc_lo - (start_pc & ~0xfffU));
        uint32_t j_exit = e_br_ph(e);
        patch_j(e, j_exit, MVPU64_JIT_UEXIT_OFF);
    } else {
        e_li32(e, R_T0, pc_lo);
        uint32_t j_exit = e_br_ph(e);
        patch_j(e, j_exit, MVPU64_JIT_EXIT_OFF);
    }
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
static void build_trampoline(struct emit_buf *e, uint32_t text_lo, uint32_t text_hi)
{
    e_addi(e, R_SP, R_SP, -32);
    e_sw(e, R_SP, R_RA, 28);
    e_sw(e, R_SP, R_S0, 24);
    e_sw(e, R_SP, R_S1, 20);
    e_sw(e, R_SP, R_S2, 16);
    e_sw(e, R_SP, R_S3, 12);
    e_sw(e, R_SP, R_S4, 8);
    e_sw(e, R_SP, R_S5, 4);
    e_li32(e, R_S0, MVPU64_JIT_X_ADDR);
    e_mv(e, R_S3, R_A0);
    e_mv(e, R_S4, R_A1);
    e_mv(e, R_S5, R_ZERO);
    e_lw(e, R_S1, R_S0, 16);
    e_lw(e, R_S2, R_S0, 20);
    e_jalr(e, R_RA, R_A2, 0);
    e_sw(e, R_S0, R_S1, 16);
    e_sw(e, R_S0, R_S2, 20);
    e_slli(e, R_A0, R_S5, 1U);
    e_srli(e, R_A0, R_A0, 1U);
    e_lw(e, R_RA, R_SP, 28);
    e_lw(e, R_S0, R_SP, 24);
    e_lw(e, R_S1, R_SP, 20);
    e_lw(e, R_S2, R_SP, 16);
    e_lw(e, R_S3, R_SP, 12);
    e_lw(e, R_S4, R_SP, 8);
    e_lw(e, R_S5, R_SP, 4);
    e_addi(e, R_SP, R_SP, 32);
    e_ret(e);

    // dynamic chain dispatch at MVPU64_JIT_CHAIN_OFF (kernel + userspace)
    e->off = MVPU64_JIT_CHAIN_OFF;
    e_add(e, R_S5, R_S5, R_A0);
    e_addi(e, R_A1, R_ZERO, 48);
    uint32_t b1 = e_br_ph(e);
    e_addi(e, R_A1, R_ZERO, -1);
    uint32_t b_user = e_br_ph(e);
    e_li32(e, R_A1, text_lo);
    uint32_t b3 = e_br_ph(e);
    e_li32(e, R_A1, text_hi);
    uint32_t b4 = e_br_ph(e);
    e_mv(e, R_A6, R_T0);
    uint32_t j_lookup = e_br_ph(e);

    uint32_t user_path = e->off;
    e_lw(e, R_A1, R_S0, 0x27c);
    uint32_t bu0 = e_br_ph(e);
    e_addi(e, R_A6, R_T1, 0x40);
    e_srli(e, R_A2, R_A6, 7);
    uint32_t bu2 = e_br_ph(e);
    e_srli(e, R_A1, R_T0, 8);
    e_andi(e, R_A1, R_A1, MVPU64_VL_MASK_JIT);
    e_slli(e, R_A1, R_A1, 4);
    e_lui(e, R_A2, MVPU64_JIT_VL_PC_ADDR >> 12);
    e_add(e, R_A1, R_A1, R_A2);
    e_srli(e, R_A2, R_T0, 17);
    e_slli(e, R_A2, R_A2, 17);
    e_slli(e, R_A6, R_A6, 10);
    e_or(e, R_A6, R_A6, R_A2);
    e_or(e, R_A6, R_A6, R_S3);
    e_lw(e, R_A2, R_A1, 0);
    uint32_t bu1 = e_br_ph(e);
    e_lw(e, R_A2, R_A1, 12);
    e_andi(e, R_A6, R_T0, 0xff);
    e_or(e, R_A6, R_A2, R_A6);
    uint32_t bu3 = e_br_ph(e);

    uint32_t do_lookup = e->off;
    patch_j(e, j_lookup, do_lookup);
    e_srli(e, R_A1, R_A6, 1);
    e_srli(e, R_A2, R_A6, 13);
    e_xor(e, R_A1, R_A1, R_A2);
    e_slli(e, R_A1, R_A1, 20);
    e_srli(e, R_A1, R_A1, 17);
    e_lui(e, R_A2, MVPU64_JIT_TBL_ADDR >> 12);
    e_add(e, R_A1, R_A1, R_A2);
    e_lw(e, R_A2, R_A1, 0);
    uint32_t b5 = e_br_ph(e);
    e_lw(e, R_A2, R_A1, 4);
    uint32_t b6 = e_br_ph(e);
    uint32_t b_kern = e_br_ph(e);
    e_sw(e, R_S0, R_T0, 0x200);
    e_sw(e, R_S0, R_T1, 0x204);
    uint32_t go_target = e->off;
    patch_b(e, b_kern, 4, R_A6, R_ZERO, go_target);
    e_sub(e, R_S4, R_S4, R_A0);
    e_jalr(e, R_ZERO, R_A2, 0);

    uint32_t no_chain = e->off;
    patch_b(e, b_user, 1, R_T1, R_A1, user_path);
    patch_b(e, b1, 4, R_S4, R_A1, no_chain);
    patch_b(e, b3, 6, R_T0, R_A1, no_chain);
    patch_b(e, b4, 7, R_T0, R_A1, no_chain);
    patch_b(e, bu0, 1, R_A1, R_ZERO, no_chain);
    patch_b(e, bu1, 1, R_A2, R_A6, no_chain);
    patch_b(e, bu2, 1, R_A2, R_ZERO, no_chain);
    patch_b(e, bu3, 0, R_A6, R_ZERO, no_chain);
    patch_b(e, b5, 1, R_A2, R_A6, no_chain);
    patch_b(e, b6, 0, R_A2, R_ZERO, no_chain);
    e_sw(e, R_S0, R_T0, 0x200);
    e_sw(e, R_S0, R_T1, 0x204);
    e_ret(e);

    // kernel exit stub at MVPU64_JIT_EXIT_OFF (t0=pc_lo, s5 already updated)
    e->off = MVPU64_JIT_EXIT_OFF;
    e_sw(e, R_S0, R_T0, 0x200);
    e_addi(e, R_T1, R_ZERO, -1);
    e_sw(e, R_S0, R_T1, 0x204);
    e_ret(e);

    // userspace exit stub at MVPU64_JIT_UEXIT_OFF (t0=delta from entry 4KB page)
    e->off = MVPU64_JIT_UEXIT_OFF;
    e_lw(e, R_T2, R_S0, 0x200);
    e_srli(e, R_T2, R_T2, 12);
    e_slli(e, R_T2, R_T2, 12);
    e_add(e, R_T3, R_T2, R_T0);
    e_sw(e, R_S0, R_T3, 0x200);
    e_sltu(e, R_A0, R_T3, R_T2);
    e_srai(e, R_A1, R_T0, 31);
    e_add(e, R_A0, R_A0, R_A1);
    e_lw(e, R_T1, R_S0, 0x204);
    e_add(e, R_T1, R_T1, R_A0);
    e_sw(e, R_S0, R_T1, 0x204);
    e_ret(e);

    // shared vl_dr / vl_dw lookup stubs (t0=va_lo, t1=va_hi, a0=sz-1, a2=ret -> a5=ptr or 0, a4=off)
    e->off = MVPU64_JIT_VL_DR_OFF;
    e_lui(e, R_A7, MVPU64_JIT_VL_DR_ADDR >> 12);
    uint32_t j_vl = e_br_ph(e);
    e->off = MVPU64_JIT_VL_DW_OFF;
    e_lui(e, R_A7, MVPU64_JIT_VL_DW_ADDR >> 12);
    patch_j(e, j_vl, e->off);
    e_addi(e, R_A4, R_T1, 0x40);
    e_srli(e, R_A6, R_A4, 7);
    uint32_t b_m2 = e_br_ph(e);
    e_srli(e, R_A6, R_T0, 8);
    e_andi(e, R_A6, R_A6, MVPU64_VL_MASK_JIT);
    e_slli(e, R_A6, R_A6, 4);
    e_add(e, R_A6, R_A6, R_A7);
    e_srli(e, R_A5, R_T0, 17);
    e_slli(e, R_A5, R_A5, 17);
    e_slli(e, R_A4, R_A4, 10);
    e_or(e, R_A4, R_A4, R_A5);
    e_or(e, R_A4, R_A4, R_S3);
    e_lw(e, R_A7, R_A6, 0);
    uint32_t b_m1 = e_br_ph(e);
    e_andi(e, R_A4, R_T0, 0xff);
    e_and(e, R_A7, R_A4, R_A0);
    uint32_t b_m3 = e_br_ph(e);
    e_lw(e, R_A5, R_A6, 8);
    e_add(e, R_A5, R_A5, R_A4);
    e_jalr(e, R_ZERO, R_A2, 0);
    uint32_t vl_miss = e->off;
    patch_b(e, b_m1, 1, R_A7, R_A4, vl_miss);
    patch_b(e, b_m2, 1, R_A6, R_ZERO, vl_miss);
    patch_b(e, b_m3, 1, R_A7, R_ZERO, vl_miss);
    e_mv(e, R_A5, R_ZERO);
    e_jalr(e, R_ZERO, R_A2, 0);
}

void mvpu_jit_init(struct mvpu_jit_state *js, uint32_t text_lo, uint32_t text_hi)
{
    memset(js, 0, sizeof(*js));
    js->text_lo = text_lo;
    js->text_hi = text_hi;
    struct emit_buf eb = { js->code, 0, MVPU64_JIT_CODE_OFF, 0 };
    build_trampoline(&eb, text_lo, text_hi);
    js->code_len = MVPU64_JIT_CODE_OFF;
    js->dirty = 1U;
}

void mvpu_jit_reset(struct mvpu_jit_state *js)
{
    memset(js->table, 0, sizeof(js->table));
    memset(js->user_fp, 0, sizeof(js->user_fp));
    memset(js->user_len, 0, sizeof(js->user_len));
    memset(js->prof, 0, sizeof(js->prof));
    js->code_len = MVPU64_JIT_CODE_OFF;
    js->blocks = 0U;
    js->user_blocks = 0U;
    js->npatches = 0U;
    js->full_rejects = 0U;
    js->resets++;
    js->dirty = 1U;
}

static uint32_t hash_ram_bytes(const uint8_t *ram, uint32_t ofs, uint32_t len)
{
    uint32_t h = 2166136261U;
    for (uint32_t i = 0; i < len; i += 2U) {
        uint32_t hw = (uint32_t)ram[ofs + i] | ((uint32_t)ram[ofs + i + 1U] << 8);
        h = (h ^ hw) * 16777619U;
    }
    return h;
}

void mvpu_jit_check_smc(struct mvpu_jit_state *js, const uint8_t *ram, uint32_t ram_size)
{
    if (!js->user_blocks)
        return;
    for (uint32_t s = 0; s < MVPU64_JIT_SLOTS; s++) {
        uint32_t len = js->user_len[s];
        if (!len)
            continue;
        uint32_t ofs = js->table[s].pc_lo;
        if (ofs + len > ram_size || hash_ram_bytes(ram, ofs, len) != js->user_fp[s]) {
            uint32_t page = ofs & ~0xfffU;
            for (uint32_t k = 0; k < MVPU64_JIT_SLOTS; k++) {
                if (js->user_len[k] && (js->table[k].pc_lo & ~0xfffU) == page) {
                    js->table[k].pc_lo = 0U;
                    js->table[k].entry = 0U;
                    js->user_fp[k] = 0U;
                    js->user_len[k] = 0U;
                    if (js->user_blocks) js->user_blocks--;
                }
            }
            for (uint32_t p = 0; p < js->npatches; p++) {
                if (js->patches[p].tgt_pc && (js->patches[p].tgt_pc & ~0xfffU) == page)
                    js->patches[p].tgt_pc = 0U;
            }
            js->dirty = 1U;
        }
    }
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
    (void)va_lo;
    (void)va_hi;
    e_addi(e, R_A0, R_ZERO, (int32_t)(sz - 1U));
    emit_jal_off(e, R_A2, (tbl_addr == MVPU64_JIT_VL_DR_ADDR) ?
        MVPU64_JIT_VL_DR_OFF : MVPU64_JIT_VL_DW_OFF);
    mf->brs[mf->n++] = e_br_ph(e);
    patch_b(e, mf->brs[mf->n - 1], 0, R_A5, R_ZERO, 0);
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
    uint32_t ofs = (pc_lo >= 0x80000000U) ? ((pc_lo - 0x80000000U) + 0x200000U) : pc_lo;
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
    if (pc_lo < 0x80000000U && (pc_lo & 0xfffU) > 0xffcU)
        return -1;
    uint16_t h1 = (uint16_t)ram[ofs + 2] | ((uint16_t)ram[ofs + 3] << 8);
    *ir_out = (uint32_t)h0 | ((uint32_t)h1 << 16);
    *ilen_out = 4U;
    return 0;
}

static int op_supported(const struct mvpu_jit_state *js, int is_user, uint32_t ir, int *is_term)
{
    uint32_t op = ir & 0x7fU;
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t f7 = ir >> 25;
    *is_term = 0;
    switch (op) {
    case 0x37U: case 0x17U: case 0x03U: case 0x23U: case 0x13U:
        return 1;
    case 0x0fU:
        if (f3 != 0U)
            return 0;
        return (!js->no_fence_nop || (ir & 0x00a00000U) == 0U);
    case 0x2fU: {
        if (js->no_stores)
            return 0;
        if (js->no_fence_nop && (ir & (1U << 26)))
            return 0;
        if (f3 != 2U && f3 != 3U)
            return 0;
        uint32_t f5 = ir >> 27;
        return (f5 == 0x00U || f5 == 0x01U || f5 == 0x04U || f5 == 0x08U || f5 == 0x0cU);
    }
    case 0x73U: {
        if (is_user)
            return 0;
        uint32_t csr = ir >> 20;
        uint32_t rd = (ir >> 7) & 0x1fU;
        uint32_t rs1 = (ir >> 15) & 0x1fU;
        if (csr != 0x100U)
            return 0;
        if (f3 == 7U && rs1 == 2U) return 1; // csrrci rd, sstatus, 2
        if (f3 == 6U && rd == 0U && rs1 == 2U) return 1; // csrsi sstatus, 2
        if (f3 == 2U && (rd == 0U || rs1 == 0U)) return 1; // csrs/csrr sstatus
        return 0;
    }
    case 0x1bU:
        return (f3 == 0U || f3 == 1U || f3 == 5U);
    case 0x33U:
        return (f7 != 1U || f3 == 0U);
    case 0x3bU:
        return ((f7 != 1U && (f3 == 0U || f3 == 1U || f3 == 5U)) || (f7 == 1U && f3 == 0U));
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
    case 0x33U: case 0x3bU: case 0x2fU:
        if (rs1) uses[rs1]++;
        if (rs2) uses[rs2]++;
        if (rd) { uses[rd]++; writes[rd] = 1U; }
        break;
    case 0x23U: case 0x63U:
        if (rs1) uses[rs1]++;
        if (rs2) uses[rs2]++;
        break;
    case 0x73U:
        if (((ir >> 12) & 7U) == 2U && rs1) uses[rs1]++;
        if (rd) { uses[rd]++; writes[rd] = 1U; }
        break;
    }
}

static int emit_one_op(struct mvpu_jit_state *js, struct emit_buf *e, struct rcache *rc, struct vl_memo *vm,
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
    int is_user = (start_pc < 0x80000000U);

    *is_term = 0;

    switch (op) {
    case 0x0fU:
        if (js->no_fence_nop)
            emit32(e, 0x0330000fU);
        return 0;
    case 0x73U: {
        if (f3 == 7U) { // csrrci rd, sstatus, 2
            e_lw(e, R_A0, R_S0, 0x208);
            e_andi(e, R_A1, R_A0, ~2);
            e_sw(e, R_S0, R_A1, 0x208);
            if (rd) {
                e_lw(e, R_A1, R_S0, 0x20c);
                e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
            return 0;
        }
        if (f3 == 2U && rs1 == 0U) { // csrr rd, sstatus
            if (rd) {
                e_lw(e, R_A0, R_S0, 0x208);
                e_lw(e, R_A1, R_S0, 0x20c);
                e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
            return 0;
        }
        struct miss_fixup *mf = &mfs[*nmfs];
        mf->n = 0;
        mf->pc_lo = cur_pc;
        mf->done = done_so_far;
        if (f3 == 2U) { // csrs sstatus, rs1 (rd==0)
            e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
            e_andi(e, R_A2, R_A0, ~2);
            e_or(e, R_A2, R_A2, R_A1);
            mf->brs[mf->n++] = e_br_ph(e);
            patch_b(e, mf->brs[mf->n - 1], 1, R_A2, R_ZERO, 0);
            e_lw(e, R_A1, R_S0, 0x210);
            e_lw(e, R_A2, R_S0, 0x218);
            e_and(e, R_A1, R_A1, R_A2);
            mf->brs[mf->n++] = e_br_ph(e);
            patch_b(e, mf->brs[mf->n - 1], 1, R_A1, R_ZERO, 0);
            e_lw(e, R_A1, R_S0, 0x208);
            e_or(e, R_A1, R_A1, R_A0);
            e_sw(e, R_S0, R_A1, 0x208);
        } else { // csrsi sstatus, 2 (rd==0)
            e_lw(e, R_A1, R_S0, 0x210);
            e_lw(e, R_A2, R_S0, 0x218);
            e_and(e, R_A1, R_A1, R_A2);
            mf->brs[mf->n++] = e_br_ph(e);
            patch_b(e, mf->brs[mf->n - 1], 1, R_A1, R_ZERO, 0);
            e_lw(e, R_A1, R_S0, 0x208);
            e_ori(e, R_A1, R_A1, 2);
            e_sw(e, R_S0, R_A1, 0x208);
        }
        (*nmfs)++;
        return 0;
    }
    case 0x2fU: {
        uint32_t sz = (f3 == 3U) ? 8U : 4U;
        uint32_t f5 = ir >> 27;
        struct miss_fixup *mf = &mfs[*nmfs];
        mf->n = 0;
        mf->pc_lo = cur_pc;
        mf->done = done_so_far;
        e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
        emit_vl_check(e, MVPU64_JIT_VL_DW_ADDR, R_T0, R_T1, sz, mf);
        vm->mode = 2;
        vm->base_reg = (int)rs1;
        vm->base_imm = 0;
        vm->aligned_sz = sz;
        (*nmfs)++;
        if (sz == 4U) {
            e_lw(e, R_A0, R_A5, 0);
            e_load_x32(e, rc, (int)rs2, R_A1);
            if (f5 == 0x00U) e_add(e, R_A2, R_A0, R_A1);
            else if (f5 == 0x01U) e_mv(e, R_A2, R_A1);
            else if (f5 == 0x04U) e_xor(e, R_A2, R_A0, R_A1);
            else if (f5 == 0x08U) e_or(e, R_A2, R_A0, R_A1);
            else e_and(e, R_A2, R_A0, R_A1);
            e_sw(e, R_A5, R_A2, 0);
            if (rd) {
                e_srai(e, R_A1, R_A0, 31U);
                e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
        } else {
            e_lw(e, R_A0, R_A5, 0);
            e_lw(e, R_A1, R_A5, 4);
            e_load_x64(e, rc, (int)rs2, R_T0, R_T1);
            if (f5 == 0x00U) {
                e_add(e, R_A2, R_A0, R_T0);
                e_sltu(e, R_T2, R_A2, R_A0);
                e_add(e, R_T3, R_A1, R_T1);
                e_add(e, R_T3, R_T3, R_T2);
            } else if (f5 == 0x01U) {
                e_mv(e, R_A2, R_T0);
                e_mv(e, R_T3, R_T1);
            } else if (f5 == 0x04U) {
                e_xor(e, R_A2, R_A0, R_T0);
                e_xor(e, R_T3, R_A1, R_T1);
            } else if (f5 == 0x08U) {
                e_or(e, R_A2, R_A0, R_T0);
                e_or(e, R_T3, R_A1, R_T1);
            } else {
                e_and(e, R_A2, R_A0, R_T0);
                e_and(e, R_T3, R_A1, R_T1);
            }
            e_sw(e, R_A5, R_A2, 0);
            e_sw(e, R_A5, R_T3, 4);
            if (rd) {
                e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
        }
        return 0;
    }
    case 0x37U: {
        uint32_t lo = ir & 0xfffff000U;
        if (rd) {
            e_li32(e, R_A0, lo);
            e_srai(e, R_A1, R_A0, 31);
            e_store_x64(e, rc, (int)rd, R_A0, R_A1);
            if ((int)rd == vm->base_reg) vm->mode = 0;
        }
        return 0;
    }
    case 0x17U: {
        int32_t uimm = (int32_t)(ir & 0xfffff000U);
        if (rd) {
            if (is_user) {
                e_u_pc_add(e, (int32_t)(cur_pc & 0xfffU) + uimm, R_T0, R_T1);
                e_store_x64(e, rc, (int)rd, R_T0, R_T1);
            } else {
                e_li32(e, R_A0, cur_pc + (uint32_t)uimm);
                e_addi(e, R_A1, R_ZERO, -1);
                e_store_x64(e, rc, (int)rd, R_A0, R_A1);
            }
            if ((int)rd == vm->base_reg) vm->mode = 0;
        }
        return 0;
    }
    case 0x13U: {
        int32_t imm = (int32_t)ir >> 20;
        if (!rd) return 0;
        if (f3 == 0U) {
            if (rs1 == 0U) {
                e_addi(e, R_A0, R_ZERO, imm);
                e_srai(e, R_A1, R_A0, 31);
            } else {
                e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
                if (imm != 0) {
                    e_addi(e, R_A2, R_A0, imm);
                    e_sltu(e, R_T0, R_A2, R_A0);
                    if (imm > 0) e_add(e, R_A1, R_A1, R_T0);
                    else { e_addi(e, R_A1, R_A1, -1); e_add(e, R_A1, R_A1, R_T0); }
                    e_mv(e, R_A0, R_A2);
                }
            }
        } else if (f3 == 2U || f3 == 3U) {
            e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
            e_addi(e, R_T2, R_ZERO, imm);
            e_srai(e, R_T3, R_T2, 31);
            e_cmp_lt64(e, f3 == 2U, R_A0, R_T0, R_T1, R_T2, R_T3);
            e_mv(e, R_A1, R_ZERO);
        } else if (f3 == 7U) {
            e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
            e_andi(e, R_A0, R_A0, imm);
            if (imm >= 0) e_mv(e, R_A1, R_ZERO);
        } else if (f3 == 6U) {
            e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
            e_ori(e, R_A0, R_A0, imm);
            if (imm < 0) e_addi(e, R_A1, R_ZERO, -1);
        } else if (f3 == 4U) {
            e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
            e_xori(e, R_A0, R_A0, imm);
            if (imm < 0) e_xori(e, R_A1, R_A1, -1);
        } else if (f3 == 1U) {
            uint32_t sh = (uint32_t)imm & 0x3fU;
            e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
            if (sh == 0U) {
            } else if (sh < 32U) {
                e_slli(e, R_A1, R_A1, sh);
                e_srli(e, R_A2, R_A0, 32U - sh);
                e_or(e, R_A1, R_A1, R_A2);
                e_slli(e, R_A0, R_A0, sh);
            } else {
                e_slli(e, R_A1, R_A0, sh - 32U);
                e_mv(e, R_A0, R_ZERO);
            }
        } else if (f3 == 5U) {
            uint32_t sh = (uint32_t)imm & 0x3fU;
            int arith = (ir & 0x40000000U) != 0U;
            e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
            if (sh == 0U) {
            } else if (sh < 32U) {
                e_srli(e, R_A0, R_A0, sh);
                e_slli(e, R_A2, R_A1, 32U - sh);
                e_or(e, R_A0, R_A0, R_A2);
                if (arith) e_srai(e, R_A1, R_A1, sh);
                else e_srli(e, R_A1, R_A1, sh);
            } else if (arith) {
                e_srai(e, R_A0, R_A1, sh - 32U);
                e_srai(e, R_A1, R_A1, 31U);
            } else {
                e_srli(e, R_A0, R_A1, sh - 32U);
                e_mv(e, R_A1, R_ZERO);
            }
        } else {
            return -1;
        }
        e_store_x64(e, rc, (int)rd, R_A0, R_A1);
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return 0;
    }
    case 0x1bU: {
        int32_t imm = (int32_t)ir >> 20;
        if (!rd) return 0;
        e_load_x32(e, rc, (int)rs1, R_A0);
        if (f3 == 0U) e_addi(e, R_A0, R_A0, imm);
        else if (f3 == 1U) e_slli(e, R_A0, R_A0, (uint32_t)imm & 31U);
        else if (f3 == 5U) {
            if (ir & 0x40000000U) e_srai(e, R_A0, R_A0, (uint32_t)imm & 31U);
            else e_srli(e, R_A0, R_A0, (uint32_t)imm & 31U);
        } else return -1;
        e_srai(e, R_A1, R_A0, 31U);
        e_store_x64(e, rc, (int)rd, R_A0, R_A1);
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return 0;
    }
    case 0x33U: {
        if (!rd) return 0;
        e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
        if (f7 == 1U) {
            if (f3 != 0U) return -1;
            e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
            e_mul(e, R_A0, R_T0, R_T2);
            e_mulhu(e, R_A1, R_T0, R_T2);
            e_mul(e, R_A2, R_T0, R_T3);
            e_add(e, R_A1, R_A1, R_A2);
            e_mul(e, R_A2, R_T1, R_T2);
            e_add(e, R_T1, R_A1, R_A2);
            e_mv(e, R_T0, R_A0);
        } else if (f3 == 0U) {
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
        if (!rd) return 0;
        e_load_x32(e, rc, (int)rs1, R_A0);
        e_load_x32(e, rc, (int)rs2, R_A2);
        if (f7 == 1U) {
            if (f3 != 0U) return -1;
            e_mul(e, R_A0, R_A0, R_A2);
        } else if (f3 == 0U) {
            if (f7 & 0x20U) e_sub(e, R_A0, R_A0, R_A2);
            else e_add(e, R_A0, R_A0, R_A2);
        } else if (f3 == 1U) e_sll(e, R_A0, R_A0, R_A2);
        else if (f3 == 5U) {
            if (f7 & 0x20U) e_sra(e, R_A0, R_A0, R_A2);
            else e_srl(e, R_A0, R_A0, R_A2);
        } else return -1;
        e_srai(e, R_A1, R_A0, 31U);
        e_store_x64(e, rc, (int)rd, R_A0, R_A1);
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
        int ptr_reg = R_A5;
        int32_t ptr_off = 0;
        int32_t delta = imm - vm->base_imm;
        if (vm->mode == 1 && vm->base_reg == (int)rs1 && delta >= -255 && delta <= 255) {
            e_addi(e, R_A7, R_A4, delta);
            e_sltiu(e, R_A6, R_A7, (int32_t)(257U - sz));
            mf->brs[mf->n++] = e_br_ph(e);
            patch_b(e, mf->brs[mf->n - 1], 0, R_A6, R_ZERO, 0);
            if (sz > 1U && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
                e_andi(e, R_A6, R_A7, (int32_t)(sz - 1U));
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
            vm->aligned_sz = sz;
        }
        (*nmfs)++;
        if (rd) {
            if (sz == 8U) {
                e_lw(e, R_A0, ptr_reg, ptr_off);
                e_lw(e, R_A1, ptr_reg, ptr_off + 4);
            } else if (sz == 4U) {
                e_lw(e, R_A0, ptr_reg, ptr_off);
                if (f3 == 2U) e_srai(e, R_A1, R_A0, 31U);
                else e_mv(e, R_A1, R_ZERO);
            } else if (sz == 2U) {
                if (f3 == 1U) { e_lh(e, R_A0, ptr_reg, ptr_off); e_srai(e, R_A1, R_A0, 31U); }
                else { e_lhu(e, R_A0, ptr_reg, ptr_off); e_mv(e, R_A1, R_ZERO); }
            } else {
                if (f3 == 0U) { e_lb(e, R_A0, ptr_reg, ptr_off); e_srai(e, R_A1, R_A0, 31U); }
                else { e_lbu(e, R_A0, ptr_reg, ptr_off); e_mv(e, R_A1, R_ZERO); }
            }
            e_store_x64(e, rc, (int)rd, R_A0, R_A1);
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
        int ptr_reg = R_A5;
        int32_t ptr_off = 0;
        int32_t delta = imm - vm->base_imm;
        if (vm->mode == 2 && vm->base_reg == (int)rs1 && delta >= -255 && delta <= 255) {
            e_addi(e, R_A7, R_A4, delta);
            e_sltiu(e, R_A6, R_A7, (int32_t)(257U - sz));
            mf->brs[mf->n++] = e_br_ph(e);
            patch_b(e, mf->brs[mf->n - 1], 0, R_A6, R_ZERO, 0);
            if (sz > 1U && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
                e_andi(e, R_A6, R_A7, (int32_t)(sz - 1U));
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
            vm->aligned_sz = sz;
        }
        (*nmfs)++;
        e_load_x64(e, rc, (int)rs2, R_A0, R_A1);
        if (sz == 8U) {
            e_sw(e, ptr_reg, R_A0, ptr_off);
            e_sw(e, ptr_reg, R_A1, ptr_off + 4);
        } else if (sz == 4U) e_sw(e, ptr_reg, R_A0, ptr_off);
        else if (sz == 2U) e_sh(e, ptr_reg, R_A0, ptr_off);
        else e_sb(e, ptr_reg, R_A0, ptr_off);
        return 0;
    }
    case 0x63U: {
        int32_t imm = (int32_t)(((ir & 0xf00U) >> 7) | ((ir & 0x7e000000U) >> 20) |
            ((ir & 0x80U) << 4) | ((ir >> 31) << 12));
        if (imm & 0x1000) imm |= (int32_t)0xffffe000U;
        uint32_t tgt_pc = cur_pc + (uint32_t)imm;
        e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
        uint32_t br_skip = 0, skip_f3 = 0;
        if (f3 == 0U || f3 == 1U) {
            if (rs2 != 0U) {
                e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
                e_xor(e, R_T0, R_T0, R_T2);
                e_xor(e, R_T1, R_T1, R_T3);
            }
            e_or(e, R_T0, R_T0, R_T1);
            skip_f3 = (f3 == 0U) ? 1U : 0U;
        } else if (f3 == 4U || f3 == 5U || f3 == 6U || f3 == 7U) {
            e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
            e_cmp_lt64(e, (f3 == 4U || f3 == 5U), R_T0, R_T0, R_T1, R_T2, R_T3);
            skip_f3 = (f3 == 4U || f3 == 6U) ? 0U : 1U;
        } else {
            return -1;
        }
        if (tgt_pc == start_pc) {
            br_skip = e_br_ph(e);
            uint32_t blen = done_so_far + 1U;
            e_addi(e, R_S5, R_S5, (int32_t)blen);
            e_li32(e, R_T0, blen + 48U);
            uint32_t b_exit = e_br_ph(e);
            e_addi(e, R_S4, R_S4, -(int32_t)blen);
            uint32_t j_loop = e_br_ph(e);
            patch_j(e, j_loop, loop_off);
            patch_b(e, b_exit, 4, R_S4, R_T0, e->off);
            e_exit_const(e, rc, 1, is_user, start_pc, tgt_pc, 0U);
            patch_b(e, br_skip, skip_f3, R_T0, R_ZERO, e->off);
            e_chain_const(js, e, rc, 0, is_user, start_pc, next_pc, done_so_far + 1U);
        } else {
            e_flush_rc(e, rc, 0);
            uint32_t blen = done_so_far + 1U;
            e_addi(e, R_S5, R_S5, (int32_t)blen);
            e_addi(e, R_S4, R_S4, -(int32_t)blen);
            br_skip = e_br_ph(e);
            e_chain_edge(js, e, is_user, start_pc, tgt_pc);
            patch_b(e, br_skip, skip_f3, R_T0, R_ZERO, e->off);
            e_chain_edge(js, e, is_user, start_pc, next_pc);
        }
        *is_term = 1;
        return 0;
    }
    case 0x6fU: {
        int32_t rel = (int32_t)(((ir & 0x80000000U) >> 11) |
            ((ir & 0x7fe00000U) >> 20) | ((ir & 0x00100000U) >> 9) | (ir & 0x000ff000U));
        if (rel & 0x00100000) rel |= (int32_t)0xffe00000U;
        uint32_t tgt_pc = cur_pc + (uint32_t)rel;
        if (rd) {
            if (is_user) {
                e_u_pc_add(e, (int32_t)(next_pc - (start_pc & ~0xfffU)), R_T0, R_T1);
            } else {
                e_li32(e, R_T0, next_pc);
                e_addi(e, R_T1, R_ZERO, -1);
            }
            e_store_x64(e, rc, (int)rd, R_T0, R_T1);
        }
        e_chain_const(js, e, rc, 0, is_user, start_pc, tgt_pc, done_so_far + 1U);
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
            if (is_user) {
                e_u_pc_add(e, (int32_t)(next_pc - (start_pc & ~0xfffU)), R_T2, R_T3);
            } else {
                e_li32(e, R_T2, next_pc);
                e_addi(e, R_T3, R_ZERO, -1);
            }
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

static int compile_block_depth(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, uint32_t pc_lo, int depth)
{
    int is_user = (pc_lo < 0x80000000U);
    if (pc_lo & 1U)
        return -1;
    if (is_user) {
        if (pc_lo >= ram_size)
            return -1;
    } else if (pc_lo < js->text_lo || pc_lo >= js->text_hi) {
        return -1;
    }
    if (js->blocks >= MVPU64_JIT_MAX_BLOCKS)
        return -1;
    uint32_t slot = jit_slot_idx(pc_lo);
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
        if (is_user && ((cur_pc ^ pc_lo) & ~0xfffU) != 0U)
            break;
        uint32_t ir = 0, ilen = 0;
        if (fetch_guest_rvi(ram, ram_size, cur_pc, &ir, &ilen) < 0)
            break;
        int is_term = 0;
        if (!op_supported(js, is_user, ir, &is_term))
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
    if (nops == 0U || (nops < 2U && !ended_term))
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
    if (depth == 0 && !rc.self_loop && nops < 3U)
        return -1;
    uint32_t min_use = rc.self_loop ? 1U : 2U;
    for (int k = 0; k < MAX_RCACHE; k++) {
        int best = -1;
        uint32_t best_u = min_use;
        for (int r = 1; r < 32; r++) {
            int plo, phi;
            if (pin_find(r, &plo, &phi))
                continue;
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
        return -2;
    uint32_t cap = start_off + 3600U;
    if (cap > MVPU64_JIT_SIZE)
        cap = MVPU64_JIT_SIZE;
    struct emit_buf eb = { js->code, start_off, cap, 0 };
    uint32_t saved_npatches = js->npatches;

    for (int i = 0; i < rc.n; i++) {
        int g = rc.guest[i];
        e_lw(&eb, g_rc_lo[i], R_S0, g * 8);
        e_lw(&eb, g_rc_hi[i], R_S0, g * 8 + 4);
    }
    uint32_t loop_off = eb.off;

    struct vl_memo vm = { 0, -1, 0, 0U };
    struct miss_fixup mfs[MVPU64_JIT_MAX_OPS];
    int nmfs = 0;

    for (uint32_t i = 0; i < nops; i++) {
        int is_term = 0;
        if (emit_one_op(js, &eb, &rc, &vm, mfs, &nmfs, pc_lo, loop_off, pcs[i], irs[i], ilens[i], i, &is_term) < 0 || eb.overflow) {
            js->npatches = saved_npatches;
            return -1;
        }
    }
    if (!ended_term)
        e_chain_const(js, &eb, &rc, 0, is_user, pc_lo, cur_pc, nops);

    if (nmfs > 0) {
        uint32_t miss_js[MVPU64_JIT_MAX_OPS];
        for (int i = 0; i < nmfs; i++) {
            patch_miss_list(&eb, mfs[i].brs, mfs[i].n, eb.off);
            e_addi(&eb, R_T0, R_ZERO, (int32_t)(mfs[i].pc_lo - pc_lo));
            e_addi(&eb, R_T1, R_ZERO, (int32_t)mfs[i].done);
            miss_js[i] = e_br_ph(&eb);
        }
        uint32_t miss_tail = eb.off;
        for (int i = 0; i < nmfs; i++)
            patch_j(&eb, miss_js[i], miss_tail);
        if (is_user)
            e_li32(&eb, R_T2, pc_lo & 0xfffU);
        else
            e_li32(&eb, R_T2, pc_lo);
        e_add(&eb, R_T0, R_T0, R_T2);
        e_flush_rc(&eb, &rc, 1);
        e_add(&eb, R_S5, R_S5, R_T1);
        e_lui(&eb, R_A1, 0x80000U);
        e_or(&eb, R_S5, R_S5, R_A1);
        uint32_t j_exit = e_br_ph(&eb);
        patch_j(&eb, j_exit, is_user ? MVPU64_JIT_UEXIT_OFF : MVPU64_JIT_EXIT_OFF);
    }
    if (eb.overflow) {
        js->npatches = saved_npatches;
        return (cap == MVPU64_JIT_SIZE) ? -2 : -1;
    }

    js->code_len = eb.off;
    js->table[slot].pc_lo = pc_lo;
    js->table[slot].entry = MVPU64_JIT_BASE + start_off;
    if (is_user) {
        uint32_t blen = cur_pc - pc_lo;
        js->user_fp[slot] = hash_ram_bytes(ram, pc_lo, blen);
        js->user_len[slot] = (uint16_t)blen;
        js->user_blocks++;
    }
    js->blocks++;
    struct emit_buf pb = { js->code, 0, MVPU64_JIT_SIZE, 0 };
    for (uint32_t i = 0; i < js->npatches; i++) {
        if (js->patches[i].tgt_pc == pc_lo) {
            patch_j(&pb, js->patches[i].site_off, start_off);
            js->patches[i].tgt_pc = 0U;
        }
    }
    js->dirty = 1U;
    (void)depth;
    (void)saved_npatches;
    return 1;
}

int mvpu_jit_compile_block(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, uint32_t pc_lo)
{
    return compile_block_depth(js, ram, ram_size, pc_lo, 0);
}

static struct mvpu_jit_prof *prof_lookup(struct mvpu_jit_state *js, uint32_t pc)
{
    uint32_t h = ((pc >> 1) ^ (pc >> 14)) & 8191U;
    for (uint32_t i = 0; i < 8U; i++) {
        struct mvpu_jit_prof *e = &js->prof[(h + i) & 8191U];
        if (e->pc == pc)
            return e;
        if (!e->pc)
            return NULL;
    }
    return NULL;
}

static struct mvpu_jit_prof *prof_find(struct mvpu_jit_state *js, uint32_t pc)
{
    uint32_t h = ((pc >> 1) ^ (pc >> 14)) & 8191U;
    struct mvpu_jit_prof *victim = &js->prof[h];
    for (uint32_t i = 0; i < 8U; i++) {
        struct mvpu_jit_prof *e = &js->prof[(h + i) & 8191U];
        if (e->pc == pc)
            return e;
        if (!e->pc) {
            e->pc = pc;
            e->score = 0U;
            e->bad = 0U;
            return e;
        }
        if (e->score < victim->score)
            victim = e;
    }
    victim->pc = pc;
    victim->score = 0U;
    victim->bad = 0U;
    return victim;
}

static int prof_cmp_desc(const void *a, const void *b)
{
    uint32_t sa = ((const struct mvpu_jit_prof *)a)->score;
    uint32_t sb = ((const struct mvpu_jit_prof *)b)->score;
    if (sb > sa) return 1;
    if (sb < sa) return -1;
    return 0;
}

void mvpu_jit_repack(struct mvpu_jit_state *js, const uint8_t *ram, uint32_t ram_size)
{
    struct mvpu_jit_prof cand[4096];
    uint32_t ncand = 0U;
    for (uint32_t i = 0; i < 8192U; i++) {
        struct mvpu_jit_prof *e = &js->prof[i];
        if (!e->pc || e->bad || e->score < 4U)
            continue;
        if (e->pc >= 0x80000000U) {
            if (e->pc < js->text_lo || e->pc >= js->text_hi)
                continue;
        } else if (e->pc >= ram_size) {
            continue;
        }
        if (ncand < 4096U)
            cand[ncand++] = *e;
    }
    qsort(cand, ncand, sizeof(cand[0]), prof_cmp_desc);

    memset(js->table, 0, sizeof(js->table));
    memset(js->user_fp, 0, sizeof(js->user_fp));
    memset(js->user_len, 0, sizeof(js->user_len));
    js->code_len = MVPU64_JIT_CODE_OFF;
    js->blocks = 0U;
    js->user_blocks = 0U;
    js->npatches = 0U;
    js->full_rejects = 0U;
    js->resets++;
    js->dirty = 1U;

    for (uint32_t i = 0; i < ncand; i++) {
        if (js->code_len + 256U > MVPU64_JIT_SIZE)
            break;
        uint32_t p0 = js->npatches;
        if (mvpu_jit_compile_block(js, ram, ram_size, cand[i].pc) > 0 && cand[i].score >= 16U) {
            uint32_t p1 = js->npatches;
            for (uint32_t p = p0; p < p1; p++) {
                uint32_t tgt = js->patches[p].tgt_pc;
                if (!tgt || js->code_len + 512U > MVPU64_JIT_SIZE)
                    continue;
                struct mvpu_jit_prof *te = prof_lookup(js, tgt);
                if (!te || te->bad || te->score < 4U)
                    continue;
                if (te->score < (cand[i].score >> 1))
                    te->score = cand[i].score >> 1;
                mvpu_jit_compile_block(js, ram, ram_size, tgt);
            }
        }
    }
    for (uint32_t i = 0; i < 8192U; i++)
        js->prof[i].score >>= 1;
}

int mvpu_jit_record_hot(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, const uint32_t *pcs, uint32_t n)
{
    int compiled = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t raw = pcs[i];
        if (!raw)
            continue;
        uint32_t add = (raw & 1U) ? 32U : 4U;
        uint32_t pc = raw & ~1U;
        if (pc >= 0x80000000U) {
            if (pc < js->text_lo || pc >= js->text_hi)
                continue;
        } else if (pc >= ram_size) {
            continue;
        }
        struct mvpu_jit_prof *e = prof_find(js, pc);
        if (e->score < 0x70000000U)
            e->score += add;
        if (e->bad || (raw & 1U))
            continue;
        uint32_t slot = jit_slot_idx(pc);
        if (js->table[slot].pc_lo == pc && js->table[slot].entry)
            continue;
        if (e->score >= 8U) {
            int rc = mvpu_jit_compile_block(js, ram, ram_size, pc);
            if (rc > 0) compiled++;
            else if (rc == -2) js->full_rejects++;
            else if (rc == -1 && !js->table[slot].entry) e->bad = 1U;
        }
    }
    return compiled;
}
