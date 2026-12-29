#ifndef MVPU_JIT_INTERNAL_H
#define MVPU_JIT_INTERNAL_H

#include "mvpu_jit.h"

static inline uint32_t jit_set_base(uint32_t pc_lo)
{
    return (((pc_lo >> 1) ^ (pc_lo >> 12)) & MVPU64_JIT_SET_MASK) << 1;
}

static inline int jit_table_find(const struct mvpu_jit_state *js, uint32_t pc_lo)
{
    uint32_t b = jit_set_base(pc_lo);
    if (js->table[b].pc_lo == pc_lo && js->table[b].entry)
        return (int)b;
    if (js->table[b + 1U].pc_lo == pc_lo && js->table[b + 1U].entry)
        return (int)(b + 1U);
    return -1;
}

static inline void jit_mark_page_dirty(struct mvpu_jit_state *js, uint32_t page)
{
    if (page <= MVPU64_JIT_HOT_SLOTS) {
        if (page < js->hot_dirty_lo) js->hot_dirty_lo = page;
        if (page + 1U > js->hot_dirty_hi) js->hot_dirty_hi = page + 1U;
    } else {
        if (page < js->warm_dirty_lo) js->warm_dirty_lo = page;
        if (page + 1U > js->warm_dirty_hi) js->warm_dirty_hi = page + 1U;
    }
}

static inline void jit_mark_hot_range_dirty(struct mvpu_jit_state *js, uint32_t off_lo, uint32_t off_hi)
{
    if (off_hi <= off_lo)
        return;
    uint32_t p0 = 1U + (off_lo >> MVPU64_JIT_PAGE_SHIFT);
    uint32_t p1 = 1U + ((off_hi - 1U) >> MVPU64_JIT_PAGE_SHIFT);
    if (p0 < js->hot_dirty_lo) js->hot_dirty_lo = p0;
    if (p1 + 1U > js->hot_dirty_hi) js->hot_dirty_hi = p1 + 1U;
}

#define R_ZERO 0
#define R_RA 1
#define R_SP 2
#define R_GP 3
#define R_TP 4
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

#define MAX_RCACHE 9
#define RC_64 0U
#define RC_RO32 1U
#define RC_S32 2U

static const int g_rc_lo[3] = { R_T4, R_T6, R_S10 };
static const int g_rc_hi[3] = { R_T5, R_A3, R_S11 };
static const int g_pin_guest[3] = { 2, 10, 11 };
static const int g_pin_lo[3] = { R_S1, R_S6, R_S8 };
static const int g_pin_hi[3] = { R_S2, R_S7, R_S9 };

static inline int pin_find(int reg, int *lo, int *hi)
{
    if (reg == 2) { *lo = R_S1; *hi = R_S2; return 1; }
    if (reg == 10) { *lo = R_S6; *hi = R_S7; return 1; }
    if (reg == 11) { *lo = R_S8; *hi = R_S9; return 1; }
    return 0;
}

struct rcache {
    int n;
    int guest[MAX_RCACHE];
    int lo[MAX_RCACHE];
    int hi[MAX_RCACHE];
    uint8_t mode[MAX_RCACHE];
    int dirty[MAX_RCACHE];
    int any_dirty[MAX_RCACHE];
    uint32_t borrow_desc;
    int self_loop;
    int has_load;
    int has_store;
};

struct vl_memo {
    int mode;
    int base_reg;
    int32_t base_imm;
    uint32_t aligned_sz;
    uint32_t checked_hi;
    int32_t checked_lo;
};

struct emit_buf {
    uint8_t *base;
    uint32_t off;
    uint32_t cap;
    uint32_t imem_base;
    uint32_t page_id;
    int overflow;
};

static inline uint32_t jit_page_imem_base(uint32_t page_id)
{
    uint32_t slot = (page_id <= MVPU64_JIT_HOT_SLOTS) ? (page_id - 1U) :
        (MVPU64_JIT_HOT_SLOTS + ((page_id - 1U - MVPU64_JIT_HOT_SLOTS) & (MVPU64_JIT_WARM_SLOTS - 1U)));
    return MVPU64_JIT_PAGE_BASE + (slot << MVPU64_JIT_PAGE_SHIFT);
}

#define MVPU64_JIT_VL_LD_W_OFF 0x08cU
#define MVPU64_JIT_VL_LD_H_OFF 0x092U
#define MVPU64_JIT_VL_LD_HU_OFF 0x098U
#define MVPU64_JIT_VL_LD_D_OFF 0x09eU
#define MVPU64_JIT_VL_ST_W_OFF 0x0a8U
#define MVPU64_JIT_VL_ST_H_OFF 0x0aeU
#define MVPU64_JIT_VL_ST_D_OFF 0x0b4U
#define MVPU64_JIT_UA_WR_W_OFF 0x0beU
#define MVPU64_JIT_UA_RD_D_OFF 0x1b8U
#define MVPU64_JIT_UA_RD_HU_OFF 0x1fcU
#define MVPU64_JIT_UA_RD_H_OFF 0x206U
#define MVPU64_JIT_UA_WR_H_OFF 0x22cU
#define MVPU64_JIT_UA_WR_D_OFF 0x266U
#define MVPU64_JIT_UA_RD_W_OFF 0x738U
#define MVPU64_JIT_VL_XDR_OFF 0x75cU
#define MVPU64_JIT_VL_XDW_OFF 0x762U

void jit_emit16(struct emit_buf *e, uint16_t h);
void jit_emit32(struct emit_buf *e, uint32_t w);
void jit_emit_jal_off(struct emit_buf *e, int rd, uint32_t target);
void jit_emit_j_imem(struct emit_buf *e, uint32_t target_imem);
void jit_e_li32_fixed(struct emit_buf *e, int rd, uint32_t val);
void jit_patch_j(struct emit_buf *e, uint32_t at, uint32_t target);
void jit_patch_j_imem(struct emit_buf *e, uint32_t at, uint32_t target_imem);
void jit_patch_cj(struct emit_buf *e, uint32_t at, uint32_t target);
void jit_patch_cb(struct emit_buf *e, uint32_t at, int is_nz, int rs1, uint32_t target);
void jit_patch_b(struct emit_buf *e, uint32_t at, uint32_t f3, int rs1, int rs2, uint32_t target);
uint32_t jit_e_cj_ph(struct emit_buf *e);
void jit_e_addi(struct emit_buf *e, int rd, int rs1, int32_t imm);
void jit_e_slti(struct emit_buf *e, int rd, int rs1, int32_t imm);
void jit_e_sltiu(struct emit_buf *e, int rd, int rs1, int32_t imm);
void jit_e_xori(struct emit_buf *e, int rd, int rs1, int32_t imm);
void jit_e_ori(struct emit_buf *e, int rd, int rs1, int32_t imm);
void jit_e_andi(struct emit_buf *e, int rd, int rs1, int32_t imm);
void jit_e_slli(struct emit_buf *e, int rd, int rs1, uint32_t sh);
void jit_e_srli(struct emit_buf *e, int rd, int rs1, uint32_t sh);
void jit_e_srai(struct emit_buf *e, int rd, int rs1, uint32_t sh);
void jit_e_lui(struct emit_buf *e, int rd, uint32_t imm20);
void jit_e_add(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_sub(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_mul(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_mulhu(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_div(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_divu(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_rem(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_remu(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_sll(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_slt(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_sltu(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_xor(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_srl(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_sra(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_or(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_and(struct emit_buf *e, int rd, int rs1, int rs2);
void jit_e_lb(struct emit_buf *e, int rd, int rs1, int32_t imm);
void jit_e_lh(struct emit_buf *e, int rd, int rs1, int32_t imm);
void jit_e_lw(struct emit_buf *e, int rd, int rs1, int32_t imm);
void jit_e_lbu(struct emit_buf *e, int rd, int rs1, int32_t imm);
void jit_e_lhu(struct emit_buf *e, int rd, int rs1, int32_t imm);
void jit_e_sb(struct emit_buf *e, int rs1, int rs2, int32_t imm);
void jit_e_sh(struct emit_buf *e, int rs1, int rs2, int32_t imm);
void jit_e_sw(struct emit_buf *e, int rs1, int rs2, int32_t imm);
void jit_e_jalr(struct emit_buf *e, int rd, int rs1, int32_t imm);
void jit_e_c_beqz(struct emit_buf *e, int rs1, int32_t imm);
void jit_e_c_bnez(struct emit_buf *e, int rs1, int32_t imm);
void jit_e_c_beqz6(struct emit_buf *e, int rs1);
void jit_e_c_bnez6(struct emit_buf *e, int rs1);
void jit_e_mv(struct emit_buf *e, int rd, int rs1);
void jit_e_ret(struct emit_buf *e);
void jit_e_li32(struct emit_buf *e, int rd, uint32_t val);
uint32_t jit_e_br_ph(struct emit_buf *e);
int jit_rc_find(const struct rcache *rc, int reg);
static inline int jit_reg_live(const struct rcache *rc, int reg, int *lo, int *hi, int *rc_slot)
{
    int s = jit_rc_find(rc, reg);
    if (s >= 0) {
        if (rc->mode[s] != RC_64)
            return 0;
        *lo = rc->lo[s];
        *hi = rc->hi[s];
        *rc_slot = s;
        return 1;
    }
    if (pin_find(reg, lo, hi)) {
        *rc_slot = -1;
        return 1;
    }
    return 0;
}
static inline int jit_reg_live32(const struct rcache *rc, int reg, int *lo, int *rc_slot)
{
    int s = jit_rc_find(rc, reg);
    if (s >= 0) {
        *lo = rc->lo[s];
        *rc_slot = s;
        return 1;
    }
    int phi;
    if (pin_find(reg, lo, &phi)) {
        *rc_slot = -1;
        return 1;
    }
    return 0;
}
void jit_e_flush_rc(struct emit_buf *e, const struct rcache *rc, int use_any);
void jit_e_flush_rc_mask(struct emit_buf *e, const struct rcache *rc, uint16_t mask);
void jit_e_load_x64(struct emit_buf *e, const struct rcache *rc, int reg, int lo, int hi);
void jit_e_store_x64(struct emit_buf *e, struct rcache *rc, int reg, int lo, int hi);
void jit_e_store_x32(struct emit_buf *e, struct rcache *rc, int reg, int lo);
void jit_e_load_x32(struct emit_buf *e, const struct rcache *rc, int reg, int lo);
void jit_e_u_pc_add(struct emit_buf *e, int32_t delta, int dst_lo, int dst_hi);
void jit_e_u_pc_add_lo(struct emit_buf *e, int32_t delta, int dst_lo);
void jit_e_chain_edge(struct mvpu_jit_state *js, struct emit_buf *e,
    int is_user, uint32_t start_pc, uint32_t pc_lo);
void jit_e_chain_const(struct mvpu_jit_state *js, struct emit_buf *e, const struct rcache *rc,
    int use_any, int is_user, uint32_t start_pc, uint32_t pc_lo, uint32_t add_done);
void jit_e_chain_reg(struct emit_buf *e, const struct rcache *rc,
    int lo, int hi, uint32_t add_done);
void jit_e_exit_const(struct emit_buf *e, const struct rcache *rc, int use_any,
    int is_user, uint32_t start_pc, uint32_t pc_lo, uint32_t add_done);
void jit_e_cmp_lt64(struct emit_buf *e, int is_signed, int dst, int lo1, int hi1, int lo2, int hi2);
void jit_build_trampoline(struct emit_buf *e, uint32_t text_lo, uint32_t text_hi);
uint32_t jit_hash_ram_bytes(const uint8_t *ram, uint32_t ofs, uint32_t len);

#endif
