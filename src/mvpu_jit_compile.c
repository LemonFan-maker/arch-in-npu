#include "mvpu_jit_internal.h"

#include <string.h>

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

static void jit_record_miss(struct mvpu_jit_state *js, struct emit_buf *e,
    const struct rcache *rc, uint32_t pc_lo, uint32_t done)
{
    if (e->overflow)
        return;
    if (js->nmisses >= MVPU64_JIT_MAX_MISSES) {
        e->overflow = 1;
        return;
    }
    uint32_t rc0 = (rc->n > 0 && (rc->self_loop ? rc->any_dirty[0] : rc->dirty[0])) ? (uint32_t)rc->guest[0] : 0U;
    uint32_t rc1 = (rc->n > 1 && (rc->self_loop ? rc->any_dirty[1] : rc->dirty[1])) ? (uint32_t)rc->guest[1] : 0U;
    uint32_t rc2 = (rc->n > 2 && (rc->self_loop ? rc->any_dirty[2] : rc->dirty[2])) ? (uint32_t)rc->guest[2] : 0U;
    struct mvpu_jit_miss_ent *me = &js->misses[js->nmisses++];
    if (e->page_id <= MVPU64_JIT_HOT_SLOTS)
        me->pool_off = MVPU64_JIT_PAGE_SIZE + e->off;
    else
        me->pool_off = (e->page_id << MVPU64_JIT_PAGE_SHIFT) | e->off;
    me->pc_lo = pc_lo;
    me->info = (uint16_t)((done & 0x3fU) | ((rc0 & 31U) << 6) | ((rc1 & 31U) << 11));
    me->pad = (uint16_t)(rc2 & 31U);
}

static void emit_vl_check(struct mvpu_jit_state *js, struct emit_buf *e,
    const struct rcache *rc, uint32_t tbl_addr, uint32_t sz, uint32_t pc_lo, uint32_t done)
{
    if (sz == 8U) {
        jit_emit_jal_off(e, R_A2, (tbl_addr == MVPU64_JIT_VL_DR_ADDR) ?
            MVPU64_JIT_VL_DR8_OFF : MVPU64_JIT_VL_DW8_OFF);
    } else {
        jit_e_addi(e, R_A0, R_ZERO, (int32_t)(sz - 1U));
        jit_emit_jal_off(e, R_A2, (tbl_addr == MVPU64_JIT_VL_DR_ADDR) ?
            MVPU64_JIT_VL_DR_OFF : MVPU64_JIT_VL_DW_OFF);
    }
    jit_record_miss(js, e, rc, pc_lo, done);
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
        return (f3 == 0U);
    case 0x2fU: {
        if (js->no_stores)
            return 0;
        if (f3 != 2U && f3 != 3U)
            return 0;
        uint32_t f5 = ir >> 27;
        if (js->no_fence_nop)
            return (f5 == 0x03U && ((ir >> 7) & 0x1fU) == 0U);
        return (f5 == 0x00U || f5 == 0x01U || f5 == 0x02U || f5 == 0x03U ||
            f5 == 0x04U || f5 == 0x08U || f5 == 0x0cU);
    }
    case 0x73U: {
        if (is_user) {
            if (ir == 0x00000073U) {
                *is_term = 1;
                return 1;
            }
            return 0;
        }
        if (ir == 0x10200073U) {
            *is_term = 1;
            return 1;
        }
        uint32_t csr = ir >> 20;
        uint32_t rd = (ir >> 7) & 0x1fU;
        uint32_t rs1 = (ir >> 15) & 0x1fU;
        if (csr == 0xc01U)
            return (f3 == 2U && rs1 == 0U);
        if (csr >= 0x140U && csr <= 0x143U)
            return (f3 == 1U || (f3 == 2U && rs1 == 0U));
        if (csr != 0x100U)
            return 0;
        if (f3 == 7U && rs1 == 2U) return 1; // csrrci rd, sstatus, 2
        if (f3 == 6U && rd == 0U && rs1 == 2U) return 1; // csrsi sstatus, 2
        if (f3 == 2U && (rd == 0U || rs1 == 0U)) return 1; // csrs/csrr sstatus
        if (f3 == 1U && rd == 0U) return 1; // csrw sstatus
        if (f3 == 3U) return 1; // csrrc rd, sstatus, rs1
        return 0;
    }
    case 0x1bU:
        return (f3 == 0U || f3 == 1U || f3 == 5U);
    case 0x33U:
        return 1;
    case 0x3bU:
        return ((f7 != 1U && (f3 == 0U || f3 == 1U || f3 == 5U)) ||
            (f7 == 1U && (f3 == 0U || f3 >= 4U)));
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

static void tally_reg_use(uint32_t ir, uint32_t *uses, uint32_t *writes, uint8_t *rbw)
{
    uint32_t op = ir & 0x7fU;
    uint32_t rd = (ir >> 7) & 0x1fU;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint32_t rs2 = (ir >> 20) & 0x1fU;
    int has_rs1 = 0, has_rs2 = 0, has_rd = 0;
    switch (op) {
    case 0x37U: case 0x17U: case 0x6fU: has_rd = 1; break;
    case 0x13U: case 0x1bU: case 0x03U: case 0x67U: has_rs1 = 1; has_rd = 1; break;
    case 0x33U: case 0x3bU: case 0x2fU: has_rs1 = 1; has_rs2 = 1; has_rd = 1; break;
    case 0x23U: case 0x63U: has_rs1 = 1; has_rs2 = 1; break;
    case 0x73U: {
        uint32_t cf3 = (ir >> 12) & 7U;
        if (cf3 == 1U || cf3 == 2U || cf3 == 3U) has_rs1 = 1;
        has_rd = 1;
        break;
    }
    }
    if (has_rs1 && rs1) { uses[rs1]++; if (!writes[rs1]) rbw[rs1] = 1U; }
    if (has_rs2 && rs2) { uses[rs2]++; if (!writes[rs2]) rbw[rs2] = 1U; }
    if (has_rd && rd) { uses[rd]++; writes[rd] = 1U; }
}

#define HI_Z 1U
#define HI_S 2U
#define HI_N1 4U

struct side_exit {
    uint32_t br_at;
    uint32_t f3;
    uint32_t tgt_pc;
    uint32_t done;
    uint8_t dirty_mask;
};

static uint32_t vl_lookahead_max(const uint32_t *irs, uint32_t nops, uint32_t idx,
    int is_store, int base_reg, int32_t base_imm, uint32_t cur_end)
{
    uint32_t max_end = cur_end;
    uint32_t win = (cur_end + 63U) & ~63U;
    if (win > 256U) win = 256U;
    uint32_t want_op = is_store ? 0x23U : 0x03U;
    for (uint32_t j = idx + 1U; j < nops; j++) {
        uint32_t nir = irs[j];
        uint32_t nop = nir & 0x7fU;
        if (nop == 0x63U || nop == 0x6fU || nop == 0x67U || nop == 0x73U || nop == 0x2fU || nop == 0x0fU)
            break;
        if (nop == want_op) {
            int nrs1 = (int)((nir >> 15) & 0x1fU);
            if (nrs1 != base_reg)
                break;
            int32_t nimm = is_store ?
                (int32_t)(((nir >> 7) & 0x1fU) | ((nir & 0xfe000000U) >> 20)) :
                ((int32_t)nir >> 20);
            if (is_store && (nimm & 0x800)) nimm |= (int32_t)0xfffff000U;
            uint32_t nsz = 1U << (((nir >> 12) & 7U) & 3U);
            int32_t ndelta = nimm - base_imm;
            if (ndelta >= 0) {
                uint32_t nend = (uint32_t)ndelta + nsz;
                if (nend <= win && nend > max_end)
                    max_end = nend;
            }
            if (!is_store && (int)((nir >> 7) & 0x1fU) == base_reg)
                break;
        } else if (nop == 0x03U || nop == 0x23U) {
            break;
        } else {
            int nrd = (int)((nir >> 7) & 0x1fU);
            if (nrd == base_reg)
                break;
        }
    }
    return max_end;
}

static int emit_one_op(struct mvpu_jit_state *js, struct emit_buf *e, struct rcache *rc, struct vl_memo *vm,
    uint8_t *hi_k, struct side_exit *sides, int *nsides, int as_side,
    const uint32_t *irs, uint32_t nops, uint32_t op_idx,
    uint32_t start_pc, uint32_t loop_off,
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
        if (js->no_fence_nop) {
            if (ir & 0x00a00000U) {
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_SMP_CHK_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                vm->mode = 0;
            } else {
                jit_emit32(e, 0x0330000fU);
            }
        }
        return 0;
    case 0x73U: {
        if (f3 == 0U) {
            if (ir == 0x00000073U && is_user) {
                jit_e_flush_rc(e, rc, 0);
                jit_e_u_pc_add(e, (int32_t)(cur_pc & 0xfffU), R_T0, R_T1);
                jit_e_sw(e, R_S0, R_T0, 0x238);
                jit_e_sw(e, R_S0, R_T1, 0x23c);
                jit_e_addi(e, R_A0, R_ZERO, 8);
                jit_e_sw(e, R_S0, R_A0, 0x240);
                jit_e_sw(e, R_S0, R_ZERO, 0x244);
                jit_e_sw(e, R_S0, R_ZERO, 0x248);
                jit_e_sw(e, R_S0, R_ZERO, 0x24c);
                jit_e_lw(e, R_A0, R_S0, 0x208);
                jit_e_andi(e, R_A1, R_A0, 2);
                jit_e_slli(e, R_A1, R_A1, 4);
                jit_e_andi(e, R_A0, R_A0, ~0x122);
                jit_e_or(e, R_A0, R_A0, R_A1);
                jit_e_sw(e, R_S0, R_A0, 0x208);
                jit_e_addi(e, R_A0, R_ZERO, 1);
                jit_e_sw(e, R_S0, R_A0, 0x27c);
                jit_e_ori(e, R_S3, R_S3, 1);
                jit_e_lw(e, R_T0, R_S0, 0x220);
                jit_e_andi(e, R_T0, R_T0, -4);
                jit_e_lw(e, R_T1, R_S0, 0x224);
                jit_e_addi(e, R_A0, R_ZERO, (int32_t)(done_so_far + 1U));
                jit_emit_jal_off(e, R_ZERO, MVPU64_JIT_CHAIN_OFF);
                if (((next_pc ^ start_pc) & ~0xfffU) == 0U)
                    js->last_cont_pc = next_pc;
                *is_term = 1;
                return 0;
            }
            if (ir == 0x10200073U && !is_user) {
                jit_e_lw(e, R_A1, R_S0, 0x210);
                jit_e_lw(e, R_A2, R_S0, 0x218);
                jit_e_and(e, R_A1, R_A1, R_A2);
                jit_e_c_beqz6(e, R_A1);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                jit_e_flush_rc(e, rc, 0);
                jit_e_lw(e, R_A0, R_S0, 0x208);
                jit_e_srli(e, R_A1, R_A0, 8);
                jit_e_andi(e, R_A1, R_A1, 1);
                jit_e_srli(e, R_A2, R_A0, 4);
                jit_e_andi(e, R_A2, R_A2, 2);
                jit_e_andi(e, R_A0, R_A0, ~0x122);
                jit_e_ori(e, R_A2, R_A2, 0x20);
                jit_e_or(e, R_A0, R_A0, R_A2);
                jit_e_sw(e, R_S0, R_A0, 0x208);
                jit_e_sw(e, R_S0, R_A1, 0x27c);
                jit_e_andi(e, R_S3, R_S3, -2);
                jit_e_or(e, R_S3, R_S3, R_A1);
                jit_e_lw(e, R_T0, R_S0, 0x238);
                jit_e_lw(e, R_T1, R_S0, 0x23c);
                jit_e_addi(e, R_A0, R_ZERO, (int32_t)(done_so_far + 1U));
                jit_emit_jal_off(e, R_ZERO, MVPU64_JIT_CHAIN_OFF);
                *is_term = 1;
                return 0;
            }
            return -1;
        }
        uint32_t csr = ir >> 20;
        if (csr == 0xc01U) {
            if (rd) {
                jit_e_lw(e, R_A0, R_S0, 0x260);
                jit_e_lw(e, R_A1, R_S0, 0x264);
                jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                hi_k[rd] = 0U;
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
            return 0;
        }
        if (csr >= 0x140U && csr <= 0x143U) {
            int32_t ofs = 0x230 + (int32_t)(csr - 0x140U) * 8;
            if (rd) {
                jit_e_lw(e, R_A0, R_S0, ofs);
                jit_e_lw(e, R_A1, R_S0, ofs + 4);
            }
            if (f3 == 1U) {
                jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                jit_e_sw(e, R_S0, R_T0, ofs);
                jit_e_sw(e, R_S0, R_T1, ofs + 4);
            }
            if (rd) {
                jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                hi_k[rd] = 0U;
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
            return 0;
        }
        if (f3 == 7U) { // csrrci rd, sstatus, 2
            jit_e_lw(e, R_A0, R_S0, 0x208);
            jit_e_andi(e, R_A1, R_A0, ~2);
            jit_e_sw(e, R_S0, R_A1, 0x208);
            if (rd) {
                jit_e_lw(e, R_A1, R_S0, 0x20c);
                jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                hi_k[rd] = 0U;
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
            return 0;
        }
        if (f3 == 2U && rs1 == 0U) { // csrr rd, sstatus
            if (rd) {
                jit_e_lw(e, R_A0, R_S0, 0x208);
                jit_e_lw(e, R_A1, R_S0, 0x20c);
                jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                hi_k[rd] = 0U;
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
            return 0;
        }
        if (f3 == 1U) { // csrw sstatus, rs1 (rd==0)
            jit_e_load_x32(e, rc, (int)rs1, R_A0);
            jit_e_li32(e, R_A1, 0x000de762U);
            jit_e_and(e, R_A0, R_A0, R_A1);
            jit_e_lui(e, R_A1, 6U);
            jit_e_or(e, R_A0, R_A0, R_A1);
            jit_e_lw(e, R_A1, R_S0, 0x208);
            jit_e_xor(e, R_A1, R_A1, R_A0);
            jit_e_lui(e, R_A2, 0xc0U);
            jit_e_and(e, R_A1, R_A1, R_A2);
            jit_e_c_beqz6(e, R_A1);
            jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
            jit_record_miss(js, e, rc, cur_pc, done_so_far);
            jit_e_andi(e, R_A1, R_A0, 2);
            uint32_t b_nosie = jit_e_br_ph(e);
            jit_e_lw(e, R_A1, R_S0, 0x210);
            jit_e_lw(e, R_A2, R_S0, 0x218);
            jit_e_and(e, R_A1, R_A1, R_A2);
            jit_e_c_beqz6(e, R_A1);
            jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
            jit_record_miss(js, e, rc, cur_pc, done_so_far);
            jit_patch_b(e, b_nosie, 0, R_A1, R_ZERO, e->off);
            jit_e_sw(e, R_S0, R_A0, 0x208);
            jit_e_addi(e, R_A1, R_ZERO, 2);
            jit_e_sw(e, R_S0, R_A1, 0x20c);
            return 0;
        }
        if (f3 == 3U) { // csrrc rd, sstatus, rs1
            jit_e_load_x32(e, rc, (int)rs1, R_A0);
            jit_e_lw(e, R_A1, R_S0, 0x208);
            jit_e_and(e, R_A2, R_A0, R_A1);
            jit_e_lui(e, R_T0, 0xc0U);
            jit_e_and(e, R_A2, R_A2, R_T0);
            jit_e_c_beqz6(e, R_A2);
            jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
            jit_record_miss(js, e, rc, cur_pc, done_so_far);
            if (rd)
                jit_e_mv(e, R_T1, R_A1);
            jit_e_li32(e, R_T0, 0x000de762U);
            jit_e_and(e, R_A0, R_A0, R_T0);
            jit_e_xori(e, R_A0, R_A0, -1);
            jit_e_and(e, R_A1, R_A1, R_A0);
            jit_e_lui(e, R_T0, 6U);
            jit_e_or(e, R_A1, R_A1, R_T0);
            jit_e_sw(e, R_S0, R_A1, 0x208);
            if (rd) {
                jit_e_lw(e, R_A0, R_S0, 0x20c);
                jit_e_store_x64(e, rc, (int)rd, R_T1, R_A0);
                hi_k[rd] = 0U;
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
            return 0;
        }
        if (f3 == 2U) { // csrs sstatus, rs1 (rd==0)
            jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
            jit_e_andi(e, R_A2, R_A0, ~2);
            jit_e_or(e, R_A2, R_A2, R_A1);
            jit_e_c_beqz6(e, R_A2);
            jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
            jit_record_miss(js, e, rc, cur_pc, done_so_far);
            jit_e_lw(e, R_A1, R_S0, 0x210);
            jit_e_lw(e, R_A2, R_S0, 0x218);
            jit_e_and(e, R_A1, R_A1, R_A2);
            jit_e_c_beqz6(e, R_A1);
            jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
            jit_record_miss(js, e, rc, cur_pc, done_so_far);
            jit_e_lw(e, R_A1, R_S0, 0x208);
            jit_e_or(e, R_A1, R_A1, R_A0);
            jit_e_sw(e, R_S0, R_A1, 0x208);
        } else { // csrsi sstatus, 2 (rd==0)
            jit_e_lw(e, R_A1, R_S0, 0x210);
            jit_e_lw(e, R_A2, R_S0, 0x218);
            jit_e_and(e, R_A1, R_A1, R_A2);
            jit_e_c_beqz6(e, R_A1);
            jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
            jit_record_miss(js, e, rc, cur_pc, done_so_far);
            jit_e_lw(e, R_A1, R_S0, 0x208);
            jit_e_ori(e, R_A1, R_A1, 2);
            jit_e_sw(e, R_S0, R_A1, 0x208);
        }
        return 0;
    }
    case 0x2fU: {
        uint32_t sz = (f3 == 3U) ? 8U : 4U;
        uint32_t f5 = ir >> 27;
        if (js->no_fence_nop && f5 == 0x03U && rd == 0U) {
            jit_e_lw(e, R_A0, R_S0, 0x284);
            jit_e_c_beqz6(e, R_A0);
            jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
            jit_record_miss(js, e, rc, cur_pc, done_so_far);
            return 0;
        }
        if (js->no_fence_nop && ((ir & (1U << 26)) || f5 == 0x02U || f5 == 0x03U)) {
            jit_emit_jal_off(e, R_A2, MVPU64_JIT_SMP_CHK_OFF);
            jit_record_miss(js, e, rc, cur_pc, done_so_far);
        }
        jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
        if (f5 == 0x02U) { // lr
            emit_vl_check(js, e, rc, MVPU64_JIT_VL_DR_ADDR, sz, cur_pc, done_so_far);
            vm->mode = 1;
            vm->base_reg = (int)rs1;
            vm->base_imm = 0;
            vm->aligned_sz = sz;
            vm->checked_hi = sz;
            jit_e_sw(e, R_S0, R_T0, 0x270);
            jit_e_sw(e, R_S0, R_T1, 0x274);
            jit_e_addi(e, R_A0, R_ZERO, 1);
            jit_e_sw(e, R_S0, R_A0, 0x284);
            if (rd) {
                jit_e_lw(e, R_A0, R_A5, 0);
                if (sz == 4U) jit_e_srai(e, R_A1, R_A0, 31U);
                else jit_e_lw(e, R_A1, R_A5, 4);
                jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                hi_k[rd] = (sz == 4U) ? HI_S : 0U;
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
            return 0;
        }
        if (f5 == 0x03U) { // sc
            jit_e_lw(e, R_A0, R_S0, 0x284);
            uint32_t b_f1 = jit_e_br_ph(e);
            jit_e_lw(e, R_A0, R_S0, 0x270);
            uint32_t b_f2 = jit_e_br_ph(e);
            jit_e_lw(e, R_A0, R_S0, 0x274);
            uint32_t b_f3 = jit_e_br_ph(e);
            emit_vl_check(js, e, rc, MVPU64_JIT_VL_DW_ADDR, sz, cur_pc, done_so_far);
            vm->mode = 0;
            jit_e_load_x64(e, rc, (int)rs2, R_A0, R_A1);
            jit_e_sw(e, R_A5, R_A0, 0);
            if (sz == 8U) jit_e_sw(e, R_A5, R_A1, 4);
            jit_e_sw(e, R_S0, R_ZERO, 0x284);
            jit_e_mv(e, R_A0, R_ZERO);
            uint32_t j_done = jit_e_br_ph(e);
            uint32_t sc_fail = e->off;
            jit_patch_b(e, b_f1, 0, R_A0, R_ZERO, sc_fail);
            jit_patch_b(e, b_f2, 1, R_A0, R_T0, sc_fail);
            jit_patch_b(e, b_f3, 1, R_A0, R_T1, sc_fail);
            jit_e_sw(e, R_S0, R_ZERO, 0x284);
            jit_e_addi(e, R_A0, R_ZERO, 1);
            jit_patch_j(e, j_done, e->off);
            if (rd) {
                jit_e_store_x64(e, rc, (int)rd, R_A0, R_ZERO);
                hi_k[rd] = HI_Z | HI_S;
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
            return 0;
        }
        emit_vl_check(js, e, rc, MVPU64_JIT_VL_DW_ADDR, sz, cur_pc, done_so_far);
        vm->mode = 2;
        vm->base_reg = (int)rs1;
        vm->base_imm = 0;
        vm->aligned_sz = sz;
        vm->checked_hi = sz;
        if (sz == 4U) {
            jit_e_lw(e, R_A0, R_A5, 0);
            jit_e_load_x32(e, rc, (int)rs2, R_A1);
            if (f5 == 0x00U) jit_e_add(e, R_A2, R_A0, R_A1);
            else if (f5 == 0x01U) jit_e_mv(e, R_A2, R_A1);
            else if (f5 == 0x04U) jit_e_xor(e, R_A2, R_A0, R_A1);
            else if (f5 == 0x08U) jit_e_or(e, R_A2, R_A0, R_A1);
            else jit_e_and(e, R_A2, R_A0, R_A1);
            jit_e_sw(e, R_A5, R_A2, 0);
            if (rd) {
                jit_e_srai(e, R_A1, R_A0, 31U);
                jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                hi_k[rd] = HI_S;
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
        } else {
            jit_e_lw(e, R_A0, R_A5, 0);
            jit_e_lw(e, R_A1, R_A5, 4);
            jit_e_load_x64(e, rc, (int)rs2, R_T0, R_T1);
            if (f5 == 0x00U) {
                jit_e_add(e, R_A2, R_A0, R_T0);
                jit_e_sltu(e, R_T2, R_A2, R_A0);
                jit_e_add(e, R_T3, R_A1, R_T1);
                jit_e_add(e, R_T3, R_T3, R_T2);
            } else if (f5 == 0x01U) {
                jit_e_mv(e, R_A2, R_T0);
                jit_e_mv(e, R_T3, R_T1);
            } else if (f5 == 0x04U) {
                jit_e_xor(e, R_A2, R_A0, R_T0);
                jit_e_xor(e, R_T3, R_A1, R_T1);
            } else if (f5 == 0x08U) {
                jit_e_or(e, R_A2, R_A0, R_T0);
                jit_e_or(e, R_T3, R_A1, R_T1);
            } else {
                jit_e_and(e, R_A2, R_A0, R_T0);
                jit_e_and(e, R_T3, R_A1, R_T1);
            }
            jit_e_sw(e, R_A5, R_A2, 0);
            jit_e_sw(e, R_A5, R_T3, 4);
            if (rd) {
                jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                hi_k[rd] = 0U;
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
        }
        return 0;
    }
    case 0x37U: {
        uint32_t lo = ir & 0xfffff000U;
        if (rd) {
            if (op_idx + 1U < nops) {
                uint32_t nir = irs[op_idx + 1U];
                uint32_t nop = nir & 0x7fU;
                if ((nop == 0x13U || nop == 0x1bU) && ((nir >> 12) & 7U) == 0U &&
                    ((nir >> 7) & 0x1fU) == rd && ((nir >> 15) & 0x1fU) == rd) {
                    int32_t nimm = (int32_t)nir >> 20;
                    uint32_t vlo, vhi;
                    if (nop == 0x1bU) {
                        vlo = lo + (uint32_t)nimm;
                        vhi = ((int32_t)vlo < 0) ? 0xffffffffU : 0U;
                    } else {
                        int64_t val = (int64_t)(int32_t)lo + (int64_t)nimm;
                        vlo = (uint32_t)val;
                        vhi = (uint32_t)((uint64_t)val >> 32);
                    }
                    int dlo = R_A0, dhi = R_A1, dslot = -1;
                    int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                    jit_e_li32(e, dlo, vlo);
                    if (vhi == 0U) jit_e_mv(e, dhi, R_ZERO);
                    else if (vhi == 0xffffffffU) jit_e_addi(e, dhi, R_ZERO, -1);
                    else jit_e_li32(e, dhi, vhi);
                    if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                    else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
                    if (vhi == 0U) hi_k[rd] = (vlo < 0x80000000U) ? (HI_Z | HI_S) : HI_Z;
                    else if (vhi == 0xffffffffU) hi_k[rd] = (vlo >= 0x80000000U) ? (HI_S | HI_N1) : HI_N1;
                    else hi_k[rd] = 0U;
                    if ((int)rd == vm->base_reg) vm->mode = 0;
                    return 1;
                }
            }
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            jit_e_li32(e, dlo, lo);
            jit_e_srai(e, dhi, dlo, 31);
            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
            hi_k[rd] = HI_S;
            if ((int)rd == vm->base_reg) vm->mode = 0;
        }
        return 0;
    }
    case 0x17U: {
        int32_t uimm = (int32_t)(ir & 0xfffff000U);
        if (rd) {
            if (op_idx + 1U < nops) {
                uint32_t nir = irs[op_idx + 1U];
                if ((nir & 0x7fU) == 0x13U && ((nir >> 12) & 7U) == 0U &&
                    ((nir >> 7) & 0x1fU) == rd && ((nir >> 15) & 0x1fU) == rd) {
                    int32_t nimm = (int32_t)nir >> 20;
                    if (is_user) {
                        int64_t d64 = (int64_t)(cur_pc & 0xfffU) + (int64_t)uimm + (int64_t)nimm;
                        if (d64 >= -2147483648LL && d64 <= 2147483647LL) {
                            jit_e_u_pc_add(e, (int32_t)d64, R_T0, R_T1);
                            jit_e_store_x64(e, rc, (int)rd, R_T0, R_T1);
                            hi_k[rd] = 0U;
                            if ((int)rd == vm->base_reg) vm->mode = 0;
                            return 1;
                        }
                    } else {
                        uint64_t val = (0xffffffff00000000ULL | (uint64_t)cur_pc) +
                            (uint64_t)(int64_t)uimm + (uint64_t)(int64_t)nimm;
                        uint32_t vlo = (uint32_t)val;
                        uint32_t vhi = (uint32_t)(val >> 32);
                        int dlo = R_A0, dhi = R_A1, dslot = -1;
                        int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                        jit_e_li32(e, dlo, vlo);
                        jit_e_li32(e, dhi, vhi);
                        if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                        else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
                        if (vhi == 0xffffffffU) hi_k[rd] = (vlo >= 0x80000000U) ? (HI_S | HI_N1) : HI_N1;
                        else if (vhi == 0U) hi_k[rd] = (vlo < 0x80000000U) ? (HI_Z | HI_S) : HI_Z;
                        else hi_k[rd] = 0U;
                        if ((int)rd == vm->base_reg) vm->mode = 0;
                        return 1;
                    }
                }
            }
            if (is_user) {
                jit_e_u_pc_add(e, (int32_t)(cur_pc & 0xfffU) + uimm, R_T0, R_T1);
                jit_e_store_x64(e, rc, (int)rd, R_T0, R_T1);
                hi_k[rd] = 0U;
            } else {
                int dlo = R_A0, dhi = R_A1, dslot = -1;
                int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                jit_e_li32(e, dlo, cur_pc + (uint32_t)uimm);
                jit_e_addi(e, dhi, R_ZERO, -1);
                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
                hi_k[rd] = HI_N1;
            }
            if ((int)rd == vm->base_reg) vm->mode = 0;
        }
        return 0;
    }
    case 0x13U: {
        int32_t imm = (int32_t)ir >> 20;
        if (!rd) return 0;
        if (f3 == 0U) {
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            if (rs1 == 0U) {
                jit_e_addi(e, dlo, R_ZERO, imm);
                if (imm == 0) jit_e_mv(e, dhi, R_ZERO);
                else jit_e_srai(e, dhi, dlo, 31);
                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                else jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                hi_k[rd] = (imm >= 0) ? (HI_Z | HI_S) : HI_S;
            } else if (imm == 0) {
                if (rd != rs1) {
                    int slo, shi, sslot;
                    int sl = jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot);
                    if (dl) {
                        if (sl) {
                            jit_e_mv(e, dlo, slo);
                            jit_e_mv(e, dhi, shi);
                        } else {
                            jit_e_lw(e, dlo, R_S0, (int)rs1 * 8);
                            jit_e_lw(e, dhi, R_S0, (int)rs1 * 8 + 4);
                        }
                        if (dslot >= 0) rc->dirty[dslot] = 1;
                    } else if (sl) {
                        jit_e_sw(e, R_S0, slo, (int)rd * 8);
                        jit_e_sw(e, R_S0, shi, (int)rd * 8 + 4);
                    } else {
                        jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                        jit_e_lw(e, R_A1, R_S0, (int)rs1 * 8 + 4);
                        jit_e_sw(e, R_S0, R_A0, (int)rd * 8);
                        jit_e_sw(e, R_S0, R_A1, (int)rd * 8 + 4);
                    }
                    hi_k[rd] = hi_k[rs1];
                }
            } else {
                int slo = R_A0, shi = R_A1, sslot = -1;
                int sl = jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot);
                int tlo = (dlo != slo) ? dlo : R_A2;
                if (imm > 0 && (hi_k[rs1] & HI_Z)) {
                    if (!sl) jit_e_load_x32(e, rc, (int)rs1, R_A0);
                    jit_e_addi(e, tlo, slo, imm);
                    jit_e_sltu(e, dhi, tlo, slo);
                } else {
                    if (!sl) jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
                    jit_e_addi(e, tlo, slo, imm);
                    jit_e_sltu(e, R_T0, tlo, slo);
                    if (imm > 0) {
                        jit_e_add(e, dhi, shi, R_T0);
                    } else {
                        jit_e_addi(e, dhi, shi, -1);
                        jit_e_add(e, dhi, dhi, R_T0);
                    }
                }
                if (tlo != dlo)
                    jit_e_mv(e, dlo, tlo);
                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
                hi_k[rd] = 0U;
            }
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        } else if (f3 == 2U || f3 == 3U) {
            if (f3 == 2U && (hi_k[rs1] & HI_S)) {
                jit_e_load_x32(e, rc, (int)rs1, R_T0);
                jit_e_addi(e, R_T2, R_ZERO, imm);
                jit_e_slt(e, R_A0, R_T0, R_T2);
            } else if (f3 == 3U && ((hi_k[rs1] & HI_S) || (imm >= 0 && (hi_k[rs1] & HI_Z)))) {
                jit_e_load_x32(e, rc, (int)rs1, R_T0);
                jit_e_sltiu(e, R_A0, R_T0, imm);
            } else {
                jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                jit_e_addi(e, R_T2, R_ZERO, imm);
                jit_e_srai(e, R_T3, R_T2, 31);
                jit_e_cmp_lt64(e, f3 == 2U, R_A0, R_T0, R_T1, R_T2, R_T3);
            }
            jit_e_mv(e, R_A1, R_ZERO);
            hi_k[rd] = HI_Z | HI_S;
        } else if (f3 == 7U || f3 == 6U || f3 == 4U) {
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int slo = R_A0, shi = R_A1, sslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            int sl = jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot);
            int hi_z = (hi_k[rs1] & HI_Z) != 0U;
            int need_hi = !hi_z && !((f3 == 7U && imm >= 0) || (f3 == 6U && imm < 0));
            if (!sl) {
                if (rs1 == 0U) { slo = R_ZERO; shi = R_ZERO; }
                else if (need_hi) jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
                else jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
            }
            if (f3 == 7U) {
                jit_e_andi(e, dlo, slo, imm);
                if (imm >= 0 || hi_z) jit_e_mv(e, dhi, R_ZERO);
                else if (dhi != shi) jit_e_mv(e, dhi, shi);
                hi_k[rd] = (imm >= 0) ? (HI_Z | HI_S) : hi_k[rs1];
            } else if (f3 == 6U) {
                jit_e_ori(e, dlo, slo, imm);
                if (imm < 0) jit_e_addi(e, dhi, R_ZERO, -1);
                else if (hi_z) jit_e_mv(e, dhi, R_ZERO);
                else if (dhi != shi) jit_e_mv(e, dhi, shi);
                hi_k[rd] = (imm < 0) ? HI_N1 : hi_k[rs1];
            } else {
                jit_e_xori(e, dlo, slo, imm);
                if (hi_z) {
                    if (imm < 0) jit_e_addi(e, dhi, R_ZERO, -1);
                    else jit_e_mv(e, dhi, R_ZERO);
                } else if (imm < 0) {
                    jit_e_xori(e, dhi, shi, -1);
                } else if (dhi != shi) {
                    jit_e_mv(e, dhi, shi);
                }
                hi_k[rd] = (imm >= 0) ? hi_k[rs1] : 0U;
            }
            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        } else if (f3 == 1U) {
            uint32_t sh = (uint32_t)imm & 0x3fU;
            if (sh >= 32U && op_idx + 1U < nops) {
                uint32_t nir = irs[op_idx + 1U];
                if ((nir & 0x7fU) == 0x13U && ((nir >> 12) & 7U) == 5U &&
                    ((nir >> 7) & 0x1fU) == rd && ((nir >> 15) & 0x1fU) == rd) {
                    uint32_t m = ((uint32_t)nir >> 20) & 0x3fU;
                    if (m >= 32U) {
                        int arith = (nir & 0x40000000U) != 0U;
                        uint32_t lsh = sh - 32U;
                        uint32_t rsh = m - 32U;
                        if (rd == rs1 && lsh == 0U && rsh == 0U &&
                            ((!arith && (hi_k[rs1] & HI_Z)) || (arith && (hi_k[rs1] & HI_S))))
                            return 1;
                        int dlo = R_A0, dhi = R_A1, dslot = -1;
                        int slo = R_A0, shi = R_A1, sslot = -1;
                        int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                        if (!jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                            if (rs1 == 0U) slo = R_ZERO;
                            else jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                        }
                        if (lsh > 0U) {
                            jit_e_slli(e, dlo, slo, lsh);
                            slo = dlo;
                        }
                        if (rsh > 0U) {
                            if (arith) jit_e_srai(e, dlo, slo, rsh);
                            else jit_e_srli(e, dlo, slo, rsh);
                        } else if (dlo != slo) {
                            jit_e_mv(e, dlo, slo);
                        }
                        if (arith) {
                            jit_e_srai(e, dhi, dlo, 31U);
                            hi_k[rd] = HI_S;
                        } else {
                            jit_e_mv(e, dhi, R_ZERO);
                            hi_k[rd] = (rsh > 0U) ? (HI_Z | HI_S) : HI_Z;
                        }
                        if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                        else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
                        if ((int)rd == vm->base_reg) vm->mode = 0;
                        return 1;
                    }
                }
            }
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int slo = R_A0, shi = R_A1, sslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            int sl = jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot);
            int hi_z = (hi_k[rs1] & HI_Z) != 0U;
            if (!sl) {
                if (rs1 == 0U) { slo = R_ZERO; shi = R_ZERO; }
                else if (sh >= 32U || hi_z) jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                else jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
            }
            if (sh == 0U) {
                if (dlo != slo) jit_e_mv(e, dlo, slo);
                if (hi_z) jit_e_mv(e, dhi, R_ZERO);
                else if (dhi != shi) jit_e_mv(e, dhi, shi);
            } else if (sh < 32U) {
                if (hi_z) {
                    jit_e_srli(e, dhi, slo, 32U - sh);
                    jit_e_slli(e, dlo, slo, sh);
                } else {
                    jit_e_slli(e, dhi, shi, sh);
                    jit_e_srli(e, R_A2, slo, 32U - sh);
                    jit_e_or(e, dhi, dhi, R_A2);
                    jit_e_slli(e, dlo, slo, sh);
                }
            } else {
                jit_e_slli(e, dhi, slo, sh - 32U);
                jit_e_mv(e, dlo, R_ZERO);
            }
            hi_k[rd] = (sh == 0U) ? hi_k[rs1] : 0U;
            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        } else if (f3 == 5U) {
            uint32_t sh = (uint32_t)imm & 0x3fU;
            int arith = (ir & 0x40000000U) != 0U;
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int slo = R_A0, shi = R_A1, sslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            int sl = jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot);
            int hi_z = (hi_k[rs1] & HI_Z) != 0U;
            if (!sl) {
                if (rs1 == 0U) { slo = R_ZERO; shi = R_ZERO; }
                else if (sh >= 32U) jit_e_lw(e, R_A1, R_S0, (int)rs1 * 8 + 4);
                else if (hi_z && !arith) jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                else jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
            }
            if (sh == 0U) {
                if (dlo != slo) jit_e_mv(e, dlo, slo);
                if (hi_z && !arith) jit_e_mv(e, dhi, R_ZERO);
                else if (dhi != shi) jit_e_mv(e, dhi, shi);
            } else if (sh < 32U) {
                if (hi_z && !arith) {
                    jit_e_srli(e, dlo, slo, sh);
                    jit_e_mv(e, dhi, R_ZERO);
                } else {
                    jit_e_srli(e, dlo, slo, sh);
                    jit_e_slli(e, R_A2, shi, 32U - sh);
                    jit_e_or(e, dlo, dlo, R_A2);
                    if (arith) jit_e_srai(e, dhi, shi, sh);
                    else jit_e_srli(e, dhi, shi, sh);
                }
            } else if (arith) {
                jit_e_srai(e, dlo, shi, sh - 32U);
                jit_e_srai(e, dhi, shi, 31U);
            } else {
                jit_e_srli(e, dlo, shi, sh - 32U);
                jit_e_mv(e, dhi, R_ZERO);
            }
            if (sh == 0U) hi_k[rd] = hi_k[rs1];
            else if (sh >= 32U) hi_k[rd] = arith ? HI_S : ((sh > 32U) ? (HI_Z | HI_S) : HI_Z);
            else if (hi_z && !arith) hi_k[rd] = HI_Z | HI_S;
            else hi_k[rd] = 0U;
            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        } else {
            return -1;
        }
        jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return 0;
    }
    case 0x1bU: {
        int32_t imm = (int32_t)ir >> 20;
        if (!rd) return 0;
        if (f3 == 0U && imm == 0 && rd == rs1 && (hi_k[rs1] & HI_S))
            return 0;
        int dlo = R_A0, dhi = R_A1, dslot = -1;
        int slo = R_A0, shi = R_A1, sslot = -1;
        int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
        if (!jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
            if (rs1 == 0U) slo = R_ZERO;
            else jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
        }
        int srl_pos = (f3 == 5U && !(ir & 0x40000000U) && ((imm & 31) > 0));
        if (f3 == 0U) jit_e_addi(e, dlo, slo, imm);
        else if (f3 == 1U) jit_e_slli(e, dlo, slo, (uint32_t)imm & 31U);
        else if (f3 == 5U) {
            if (ir & 0x40000000U) jit_e_srai(e, dlo, slo, (uint32_t)imm & 31U);
            else jit_e_srli(e, dlo, slo, (uint32_t)imm & 31U);
        } else return -1;
        if (srl_pos) jit_e_mv(e, dhi, R_ZERO);
        else jit_e_srai(e, dhi, dlo, 31U);
        if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
        else jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
        hi_k[rd] = srl_pos ? (HI_Z | HI_S) : HI_S;
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return 0;
    }
    case 0x33U: {
        if (!rd) return 0;
        if (f7 == 1U && f3 >= 4U) {
            if (rs2 == 0U) {
                if (f3 == 4U || f3 == 5U) {
                    jit_e_addi(e, R_A0, R_ZERO, -1);
                    jit_e_store_x64(e, rc, (int)rd, R_A0, R_A0);
                    hi_k[rd] = HI_S | HI_N1;
                    if ((int)rd == vm->base_reg) vm->mode = 0;
                } else if (rd != rs1) {
                    jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
                    jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                    hi_k[rd] = hi_k[rs1];
                    if ((int)rd == vm->base_reg) vm->mode = 0;
                }
                return 0;
            }
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int s1lo = R_T0, s1hi = R_T1, s1slot = -1;
            int s2lo = R_T2, s2hi = R_T3, s2slot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            int s1l = jit_reg_live(rc, (int)rs1, &s1lo, &s1hi, &s1slot);
            int s2l = jit_reg_live(rc, (int)rs2, &s2lo, &s2hi, &s2slot);
            int is_u = (f3 & 1U) != 0U;
            int is_rem = (f3 & 2U) != 0U;
            if (is_u) {
                int z1 = (hi_k[rs1] & HI_Z) != 0U;
                int z2 = (hi_k[rs2] & HI_Z) != 0U;
                if (!s1l) {
                    if (rs1 == 0U) { s1lo = R_ZERO; s1hi = R_ZERO; }
                    else if (z1) jit_e_lw(e, R_T0, R_S0, (int)rs1 * 8);
                    else jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                }
                if (!s2l) {
                    if (z2) jit_e_lw(e, R_T2, R_S0, (int)rs2 * 8);
                    else jit_e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
                }
                if (z1 && z2) {
                    if (!is_rem) {
                        jit_e_sltiu(e, dhi, s2lo, 1);
                        jit_e_sub(e, dhi, R_ZERO, dhi);
                        jit_e_divu(e, dlo, s1lo, s2lo);
                        hi_k[rd] = 0U;
                    } else {
                        jit_e_remu(e, dlo, s1lo, s2lo);
                        jit_e_mv(e, dhi, R_ZERO);
                        hi_k[rd] = HI_Z;
                    }
                } else {
                    if (!z1 && !z2) jit_e_or(e, R_A0, s1hi, s2hi);
                    else if (!z1) jit_e_mv(e, R_A0, s1hi);
                    else jit_e_mv(e, R_A0, s2hi);
                    if (!is_rem) {
                        jit_e_sltiu(e, R_A1, s2lo, 1);
                        jit_e_or(e, R_A0, R_A0, R_A1);
                    }
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                    if (!is_rem) jit_e_divu(e, dlo, s1lo, s2lo);
                    else jit_e_remu(e, dlo, s1lo, s2lo);
                    jit_e_mv(e, dhi, R_ZERO);
                    hi_k[rd] = HI_Z;
                }
            } else {
                int s1_ok = (hi_k[rs1] & HI_S) != 0U;
                int s2_ok = (hi_k[rs2] & HI_S) != 0U;
                int need_ovf = !is_rem &&
                    ((hi_k[rs1] & (HI_Z | HI_S)) != (HI_Z | HI_S)) &&
                    ((hi_k[rs2] & (HI_Z | HI_S)) != (HI_Z | HI_S));
                if (!s1l) {
                    if (rs1 == 0U) { s1lo = R_ZERO; s1hi = R_ZERO; }
                    else if (s1_ok) jit_e_lw(e, R_T0, R_S0, (int)rs1 * 8);
                    else jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                }
                if (!s2l) {
                    if (s2_ok) jit_e_lw(e, R_T2, R_S0, (int)rs2 * 8);
                    else jit_e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
                }
                if (!s1_ok || !s2_ok || need_ovf) {
                    int has_a0 = 0;
                    if (!s1_ok) {
                        jit_e_srai(e, R_A1, s1lo, 31U);
                        jit_e_xor(e, R_A0, s1hi, R_A1);
                        has_a0 = 1;
                    }
                    if (!s2_ok) {
                        jit_e_srai(e, R_A1, s2lo, 31U);
                        if (has_a0) {
                            jit_e_xor(e, R_A1, s2hi, R_A1);
                            jit_e_or(e, R_A0, R_A0, R_A1);
                        } else {
                            jit_e_xor(e, R_A0, s2hi, R_A1);
                            has_a0 = 1;
                        }
                    }
                    if (need_ovf) {
                        jit_e_lui(e, R_A1, 0x80000U);
                        jit_e_xor(e, R_A1, s1lo, R_A1);
                        jit_e_addi(e, R_A2, s2lo, 1);
                        jit_e_or(e, R_A1, R_A1, R_A2);
                        jit_e_sltiu(e, R_A1, R_A1, 1);
                        if (has_a0) jit_e_or(e, R_A0, R_A0, R_A1);
                        else jit_e_mv(e, R_A0, R_A1);
                    }
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
                if (!is_rem) jit_e_div(e, dlo, s1lo, s2lo);
                else jit_e_rem(e, dlo, s1lo, s2lo);
                jit_e_srai(e, dhi, dlo, 31U);
                hi_k[rd] = HI_S;
            }
            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        }
        if (f7 != 1U && (f3 == 0U || f3 == 4U || f3 == 6U || f3 == 7U)) {
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int s1lo = R_A0, s1hi = R_A1, s1slot = -1;
            int s2lo = R_A2, s2hi = R_T2, s2slot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            int s1l = jit_reg_live(rc, (int)rs1, &s1lo, &s1hi, &s1slot);
            int s2l = jit_reg_live(rc, (int)rs2, &s2lo, &s2hi, &s2slot);
            int z1 = (hi_k[rs1] & HI_Z) != 0U;
            int z2 = (hi_k[rs2] & HI_Z) != 0U;
            int hi_zero_res = ((f3 == 7U) && (z1 || z2)) || ((f3 == 4U || f3 == 6U) && z1 && z2);
            int add_both_z = (f3 == 0U && !(f7 & 0x20U) && z1 && z2);
            int need_hi1 = !hi_zero_res && !add_both_z && !((f3 == 4U || f3 == 6U) && z1);
            int need_hi2 = !hi_zero_res && !add_both_z && !((f3 == 4U || f3 == 6U) && z2);
            if (!s1l) {
                if (rs1 == 0U) { s1lo = R_ZERO; s1hi = R_ZERO; }
                else if (need_hi1) jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
                else jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
            }
            if (!s2l) {
                if (rs2 == 0U) { s2lo = R_ZERO; s2hi = R_ZERO; }
                else if (need_hi2) jit_e_load_x64(e, rc, (int)rs2, R_A2, R_T2);
                else jit_e_lw(e, R_A2, R_S0, (int)rs2 * 8);
            }
            if (f3 == 0U) {
                if (f7 & 0x20U) {
                    jit_e_sltu(e, R_T0, s1lo, s2lo);
                    jit_e_sub(e, dlo, s1lo, s2lo);
                    jit_e_sub(e, dhi, s1hi, s2hi);
                    jit_e_sub(e, dhi, dhi, R_T0);
                } else if (add_both_z) {
                    int tlo = (dlo != s1lo && dlo != s2lo) ? dlo : R_T0;
                    jit_e_add(e, tlo, s1lo, s2lo);
                    jit_e_sltu(e, dhi, tlo, s1lo);
                    if (tlo != dlo) jit_e_mv(e, dlo, tlo);
                } else {
                    int tlo = (dlo != s1lo && dlo != s2lo) ? dlo : R_T0;
                    jit_e_add(e, tlo, s1lo, s2lo);
                    jit_e_sltu(e, R_T1, tlo, s1lo);
                    jit_e_add(e, dhi, s1hi, s2hi);
                    jit_e_add(e, dhi, dhi, R_T1);
                    if (tlo != dlo) jit_e_mv(e, dlo, tlo);
                }
            } else if (f3 == 4U) {
                jit_e_xor(e, dlo, s1lo, s2lo);
                if (hi_zero_res) jit_e_mv(e, dhi, R_ZERO);
                else if (z1) { if (dhi != s2hi) jit_e_mv(e, dhi, s2hi); }
                else if (z2) { if (dhi != s1hi) jit_e_mv(e, dhi, s1hi); }
                else jit_e_xor(e, dhi, s1hi, s2hi);
            } else if (f3 == 6U) {
                jit_e_or(e, dlo, s1lo, s2lo);
                if (hi_zero_res) jit_e_mv(e, dhi, R_ZERO);
                else if (z1) { if (dhi != s2hi) jit_e_mv(e, dhi, s2hi); }
                else if (z2) { if (dhi != s1hi) jit_e_mv(e, dhi, s1hi); }
                else jit_e_or(e, dhi, s1hi, s2hi);
            } else {
                jit_e_and(e, dlo, s1lo, s2lo);
                if (hi_zero_res) jit_e_mv(e, dhi, R_ZERO);
                else jit_e_and(e, dhi, s1hi, s2hi);
            }
            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
            if (f3 == 7U && (z1 || z2))
                hi_k[rd] = (((hi_k[rs1] & (HI_Z | HI_S)) == (HI_Z | HI_S)) ||
                    ((hi_k[rs2] & (HI_Z | HI_S)) == (HI_Z | HI_S))) ? (HI_Z | HI_S) : HI_Z;
            else if ((f3 == 4U || f3 == 6U) && z1 && z2)
                hi_k[rd] = (((hi_k[rs1] & HI_S) && (hi_k[rs2] & HI_S)) ? (HI_Z | HI_S) : HI_Z);
            else if (f3 != 0U && (hi_k[rs1] & HI_S) && (hi_k[rs2] & HI_S))
                hi_k[rd] = HI_S;
            else
                hi_k[rd] = 0U;
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        }
        if (f7 != 1U && (f3 == 2U || f3 == 3U)) {
            uint8_t hk = hi_k[rs1] & hi_k[rs2];
            if (f3 == 2U && (hk & (HI_S | HI_Z))) {
                jit_e_load_x32(e, rc, (int)rs1, R_T0);
                jit_e_load_x32(e, rc, (int)rs2, R_T2);
                if (hk & HI_S) jit_e_slt(e, R_T0, R_T0, R_T2);
                else jit_e_sltu(e, R_T0, R_T0, R_T2);
            } else if (f3 == 3U && hk) {
                jit_e_load_x32(e, rc, (int)rs1, R_T0);
                jit_e_load_x32(e, rc, (int)rs2, R_T2);
                jit_e_sltu(e, R_T0, R_T0, R_T2);
            } else {
                jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                jit_e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
                jit_e_cmp_lt64(e, f3 == 2U, R_T0, R_T0, R_T1, R_T2, R_T3);
            }
            jit_e_mv(e, R_T1, R_ZERO);
            jit_e_store_x64(e, rc, (int)rd, R_T0, R_T1);
            hi_k[rd] = HI_Z | HI_S;
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        }
        if (f7 == 1U && f3 == 0U) {
            int z1 = (hi_k[rs1] & HI_Z) != 0U;
            int z2 = (hi_k[rs2] & HI_Z) != 0U;
            if (z1) jit_e_load_x32(e, rc, (int)rs1, R_T0);
            else jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
            if (z2) jit_e_load_x32(e, rc, (int)rs2, R_T2);
            else jit_e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
            jit_e_mul(e, R_A0, R_T0, R_T2);
            jit_e_mulhu(e, R_A1, R_T0, R_T2);
            if (!z2) {
                jit_e_mul(e, R_A2, R_T0, R_T3);
                jit_e_add(e, R_A1, R_A1, R_A2);
            }
            if (!z1) {
                jit_e_mul(e, R_A2, R_T1, R_T2);
                jit_e_add(e, R_A1, R_A1, R_A2);
            }
            jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
            hi_k[rd] = 0U;
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        }
        if (f7 != 1U && f3 == 5U && !(f7 & 0x20U) && (hi_k[rs1] & HI_Z)) {
            jit_e_load_x32(e, rc, (int)rs1, R_T0);
            jit_e_load_x32(e, rc, (int)rs2, R_T2);
            jit_e_andi(e, R_T2, R_T2, 0x3f);
            jit_e_andi(e, R_A0, R_T2, 0x20);
            uint32_t b_ge32 = jit_e_br_ph(e);
            jit_e_srl(e, R_T0, R_T0, R_T2);
            uint32_t j_done = jit_e_cj_ph(e);
            jit_patch_b(e, b_ge32, 1, R_A0, R_ZERO, e->off);
            jit_e_mv(e, R_T0, R_ZERO);
            jit_patch_cj(e, j_done, e->off);
            jit_e_store_x64(e, rc, (int)rd, R_T0, R_ZERO);
            hi_k[rd] = HI_Z;
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        }
        jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
        if (f7 == 1U) {
            jit_e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
            if (f3 <= 3U) {
                // p01_hi + c1 and p10_hi + c2 never wrap (mulhu <= 2^32 - 2)
                jit_e_mulhu(e, R_A0, R_T0, R_T2);
                jit_e_mul(e, R_A1, R_T0, R_T3);
                jit_e_add(e, R_A0, R_A0, R_A1);
                jit_e_sltu(e, R_A1, R_A0, R_A1);
                jit_e_mulhu(e, R_A2, R_T0, R_T3);
                jit_e_add(e, R_A6, R_A2, R_A1);
                jit_e_mul(e, R_A1, R_T1, R_T2);
                jit_e_add(e, R_A0, R_A0, R_A1);
                jit_e_sltu(e, R_A1, R_A0, R_A1);
                jit_e_mulhu(e, R_A2, R_T1, R_T2);
                jit_e_add(e, R_A7, R_A2, R_A1);
                jit_e_mul(e, R_A0, R_T1, R_T3);
                jit_e_mulhu(e, R_A1, R_T1, R_T3);
                jit_e_add(e, R_A0, R_A0, R_A6);
                jit_e_sltu(e, R_A2, R_A0, R_A6);
                jit_e_add(e, R_A1, R_A1, R_A2);
                jit_e_add(e, R_A0, R_A0, R_A7);
                jit_e_sltu(e, R_A2, R_A0, R_A7);
                jit_e_add(e, R_A1, R_A1, R_A2);
                if (f3 != 3U) {
                    jit_e_srai(e, R_A2, R_T1, 31U);
                    jit_e_and(e, R_A6, R_T2, R_A2);
                    jit_e_and(e, R_A7, R_T3, R_A2);
                    jit_e_sltu(e, R_A2, R_A0, R_A6);
                    jit_e_sub(e, R_A0, R_A0, R_A6);
                    jit_e_sub(e, R_A1, R_A1, R_A7);
                    jit_e_sub(e, R_A1, R_A1, R_A2);
                }
                if (f3 == 1U) {
                    jit_e_srai(e, R_A2, R_T3, 31U);
                    jit_e_and(e, R_A6, R_T0, R_A2);
                    jit_e_and(e, R_A7, R_T1, R_A2);
                    jit_e_sltu(e, R_A2, R_A0, R_A6);
                    jit_e_sub(e, R_A0, R_A0, R_A6);
                    jit_e_sub(e, R_A1, R_A1, R_A7);
                    jit_e_sub(e, R_A1, R_A1, R_A2);
                }
                jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                hi_k[rd] = 0U;
                if ((int)rd == vm->base_reg) vm->mode = 0;
                return 0;
            } else {
                return -1;
            }
        } else if (f3 == 1U || f3 == 5U) {
            jit_e_load_x32(e, rc, (int)rs2, R_T2);
            jit_e_andi(e, R_T2, R_T2, 0x3f);
            uint32_t b_zero = jit_e_br_ph(e);
            jit_e_andi(e, R_A0, R_T2, 0x20);
            uint32_t b_ge32 = jit_e_br_ph(e);
            jit_e_addi(e, R_A1, R_ZERO, 32);
            jit_e_sub(e, R_A1, R_A1, R_T2);
            if (f3 == 1U) {
                jit_e_sll(e, R_T1, R_T1, R_T2);
                jit_e_srl(e, R_A2, R_T0, R_A1);
                jit_e_or(e, R_T1, R_T1, R_A2);
                jit_e_sll(e, R_T0, R_T0, R_T2);
            } else {
                jit_e_srl(e, R_T0, R_T0, R_T2);
                jit_e_sll(e, R_A2, R_T1, R_A1);
                jit_e_or(e, R_T0, R_T0, R_A2);
                if (f7 & 0x20U) jit_e_sra(e, R_T1, R_T1, R_T2);
                else jit_e_srl(e, R_T1, R_T1, R_T2);
            }
            uint32_t j_done1 = jit_e_br_ph(e);
            jit_patch_b(e, b_ge32, 1, R_A0, R_ZERO, e->off);
            if (f3 == 1U) {
                jit_e_sll(e, R_T1, R_T0, R_T2);
                jit_e_mv(e, R_T0, R_ZERO);
            } else if (f7 & 0x20U) {
                jit_e_sra(e, R_T0, R_T1, R_T2);
                jit_e_srai(e, R_T1, R_T1, 31);
            } else {
                jit_e_srl(e, R_T0, R_T1, R_T2);
                jit_e_mv(e, R_T1, R_ZERO);
            }
            jit_patch_b(e, b_zero, 0, R_T2, R_ZERO, e->off);
            jit_patch_j(e, j_done1, e->off);
        } else {
            return -1;
        }
        jit_e_store_x64(e, rc, (int)rd, R_T0, R_T1);
        hi_k[rd] = 0U;
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return 0;
    }
    case 0x3bU: {
        if (!rd) return 0;
        int dlo = R_A0, dhi = R_A1, dslot = -1;
        int s1lo = R_A0, s1hi = R_A1, s1slot = -1;
        int s2lo = R_A2, s2hi = R_T2, s2slot = -1;
        int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
        if (!jit_reg_live(rc, (int)rs1, &s1lo, &s1hi, &s1slot)) {
            if (rs1 == 0U) s1lo = R_ZERO;
            else jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
        }
        if (!jit_reg_live(rc, (int)rs2, &s2lo, &s2hi, &s2slot)) {
            if (rs2 == 0U) s2lo = R_ZERO;
            else jit_e_lw(e, R_A2, R_S0, (int)rs2 * 8);
        }
        if (f7 == 1U) {
            if (f3 == 0U) jit_e_mul(e, dlo, s1lo, s2lo);
            else if (f3 == 4U) jit_e_div(e, dlo, s1lo, s2lo);
            else if (f3 == 5U) jit_e_divu(e, dlo, s1lo, s2lo);
            else if (f3 == 6U) jit_e_rem(e, dlo, s1lo, s2lo);
            else if (f3 == 7U) jit_e_remu(e, dlo, s1lo, s2lo);
            else return -1;
        } else if (f3 == 0U) {
            if (f7 & 0x20U) jit_e_sub(e, dlo, s1lo, s2lo);
            else jit_e_add(e, dlo, s1lo, s2lo);
        } else if (f3 == 1U) jit_e_sll(e, dlo, s1lo, s2lo);
        else if (f3 == 5U) {
            if (f7 & 0x20U) jit_e_sra(e, dlo, s1lo, s2lo);
            else jit_e_srl(e, dlo, s1lo, s2lo);
        } else return -1;
        jit_e_srai(e, dhi, dlo, 31U);
        if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
        else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
        hi_k[rd] = HI_S;
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return 0;
    }
    case 0x03U: {
        int32_t imm = (int32_t)ir >> 20;
        uint32_t sz = 1U << (f3 & 3U);
        int use_ua = (sz > 1U && rs1 != 2U);
        int ptr_reg = R_A5;
        int32_t ptr_off = 0;
        int32_t delta = imm - vm->base_imm;
        int memo_ok = (vm->mode != 0 && vm->base_reg == (int)rs1 && delta >= -255 && delta <= 255);
        if (memo_ok && use_ua && sz != 2U && (delta < 0 || delta > 120 || (delta & 3) != 0))
            memo_ok = 0;
        if (memo_ok) {
            if (delta >= 0 && (uint32_t)delta + sz <= vm->checked_hi) {
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
                    jit_e_addi(e, R_A7, R_A4, delta);
                    jit_e_andi(e, R_A0, R_A7, (int32_t)(sz - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
            } else if (delta > 0 && (uint32_t)delta + sz <= 256U) {
                uint32_t end = vl_lookahead_max(irs, nops, op_idx, 0, (int)rs1, vm->base_imm, (uint32_t)delta + sz);
                jit_e_sltiu(e, R_A0, R_A4, (int32_t)(257U - end));
                jit_e_c_bnez6(e, R_A0);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                vm->checked_hi = end;
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
                    jit_e_addi(e, R_A7, R_A4, delta);
                    jit_e_andi(e, R_A0, R_A7, (int32_t)(sz - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
            } else {
                jit_e_addi(e, R_A7, R_A4, delta);
                jit_e_sltiu(e, R_A0, R_A7, (int32_t)(257U - sz));
                jit_e_c_bnez6(e, R_A0);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
                    jit_e_andi(e, R_A0, R_A7, (int32_t)(sz - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
            }
            ptr_off = delta;
            if (use_ua) {
                uint32_t amask = (sz == 2U) ? 1U : 3U;
                if (((uint32_t)delta & amask) == 0U) {
                    jit_e_andi(e, R_A0, R_A4, (int32_t)amask);
                } else {
                    jit_e_addi(e, R_A0, R_A4, delta);
                    jit_e_andi(e, R_A0, R_A0, (int32_t)amask);
                }
                jit_e_c_beqz(e, R_A0, (delta == 0) ? 8 : 10);
                if (delta == 0) jit_e_mv(e, R_A6, R_A5);
                else jit_e_addi(e, R_A6, R_A5, delta);
                uint32_t ua_off = (sz == 8U) ? MVPU64_JIT_UA_RD_D_OFF :
                    (sz == 4U) ? MVPU64_JIT_UA_RD_W_OFF :
                    (f3 == 1U) ? MVPU64_JIT_UA_RD_H_OFF : MVPU64_JIT_UA_RD_HU_OFF;
                jit_emit_jal_off(e, R_A2, ua_off);
            }
        } else {
            int slo, shi, sslot;
            if (imm != 0 && jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                jit_e_addi(e, R_T0, slo, imm);
                jit_e_sltu(e, R_A0, R_T0, slo);
                if (imm > 0) jit_e_add(e, R_T1, shi, R_A0);
                else { jit_e_addi(e, R_T1, shi, -1); jit_e_add(e, R_T1, R_T1, R_A0); }
            } else {
                jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                if (imm != 0) {
                    jit_e_addi(e, R_T2, R_T0, imm);
                    jit_e_sltu(e, R_A0, R_T2, R_T0);
                    if (imm > 0) jit_e_add(e, R_T1, R_T1, R_A0);
                    else { jit_e_addi(e, R_T1, R_T1, -1); jit_e_add(e, R_T1, R_T1, R_A0); }
                    jit_e_mv(e, R_T0, R_T2);
                }
            }
            if (use_ua) {
                uint32_t vl_off = (sz == 8U) ? MVPU64_JIT_VL_LD_D_OFF :
                    (sz == 4U) ? MVPU64_JIT_VL_LD_W_OFF :
                    (f3 == 1U) ? MVPU64_JIT_VL_LD_H_OFF : MVPU64_JIT_VL_LD_HU_OFF;
                jit_emit_jal_off(e, R_A2, vl_off);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                vm->mode = 1;
                vm->base_reg = (int)rs1;
                vm->base_imm = imm;
                vm->aligned_sz = 1U;
                vm->checked_hi = sz;
            } else {
                emit_vl_check(js, e, rc, MVPU64_JIT_VL_DR_ADDR, sz, cur_pc, done_so_far);
                vm->mode = 1;
                vm->base_reg = (int)rs1;
                vm->base_imm = imm;
                vm->aligned_sz = sz;
                vm->checked_hi = sz;
            }
        }
        if (use_ua) {
            if (sz == 8U) {
                jit_e_lw(e, R_A0, ptr_reg, ptr_off);
                jit_e_lw(e, R_A1, ptr_reg, ptr_off + 4);
            } else if (sz == 4U) {
                jit_e_lw(e, R_A0, ptr_reg, ptr_off);
            } else if (f3 == 1U) {
                jit_e_lh(e, R_A0, ptr_reg, ptr_off);
            } else {
                jit_e_lhu(e, R_A0, ptr_reg, ptr_off);
            }
            if (rd) {
                int dlo = R_A0, dhi = R_A1, dslot = -1;
                int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                if (sz == 8U) {
                    if (dl) {
                        jit_e_mv(e, dlo, R_A0);
                        jit_e_mv(e, dhi, R_A1);
                        if (dslot >= 0) rc->dirty[dslot] = 1;
                    } else {
                        jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                    }
                } else if (dl) {
                    jit_e_mv(e, dlo, R_A0);
                    if (f3 == 1U || f3 == 2U) jit_e_srai(e, dhi, dlo, 31U);
                    else jit_e_mv(e, dhi, R_ZERO);
                    if (dslot >= 0) rc->dirty[dslot] = 1;
                } else {
                    if (f3 == 1U || f3 == 2U) {
                        jit_e_srai(e, R_A1, R_A0, 31U);
                        jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                    } else {
                        jit_e_store_x64(e, rc, (int)rd, R_A0, R_ZERO);
                    }
                }
                if (f3 == 1U || f3 == 2U) hi_k[rd] = HI_S;
                else if (f3 == 5U) hi_k[rd] = HI_Z | HI_S;
                else if (f3 == 6U) hi_k[rd] = HI_Z;
                else hi_k[rd] = 0U;
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
            return 0;
        }
        if (rd) {
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            if (sz == 8U) {
                jit_e_lw(e, dlo, ptr_reg, ptr_off);
                jit_e_lw(e, dhi, ptr_reg, ptr_off + 4);
            } else if (sz == 4U) {
                jit_e_lw(e, dlo, ptr_reg, ptr_off);
                if (f3 == 2U) jit_e_srai(e, dhi, dlo, 31U);
                else jit_e_mv(e, dhi, R_ZERO);
            } else if (sz == 2U) {
                if (f3 == 1U) { jit_e_lh(e, dlo, ptr_reg, ptr_off); jit_e_srai(e, dhi, dlo, 31U); }
                else { jit_e_lhu(e, dlo, ptr_reg, ptr_off); jit_e_mv(e, dhi, R_ZERO); }
            } else {
                if (f3 == 0U) { jit_e_lb(e, dlo, ptr_reg, ptr_off); jit_e_srai(e, dhi, dlo, 31U); }
                else { jit_e_lbu(e, dlo, ptr_reg, ptr_off); jit_e_mv(e, dhi, R_ZERO); }
            }
            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
            if (f3 == 0U || f3 == 1U || f3 == 2U) hi_k[rd] = HI_S;
            else if (f3 == 4U || f3 == 5U) hi_k[rd] = HI_Z | HI_S;
            else if (f3 == 6U) hi_k[rd] = HI_Z;
            else hi_k[rd] = 0U;
            if ((int)rd == vm->base_reg) vm->mode = 0;
        }
        return 0;
    }
    case 0x23U: {
        int32_t imm = (int32_t)(((ir >> 7) & 0x1fU) | ((ir & 0xfe000000U) >> 20));
        if (imm & 0x800) imm |= (int32_t)0xfffff000U;
        uint32_t sz = 1U << (f3 & 3U);
        int use_ua = (sz > 1U && rs1 != 2U);
        int ptr_reg = R_A5;
        int32_t ptr_off = 0;
        int32_t delta = imm - vm->base_imm;
        int memo_ok = (vm->mode == 2 && vm->base_reg == (int)rs1 && delta >= -255 && delta <= 255);
        if (memo_ok && use_ua && sz != 2U && (delta < 0 || delta > 120 || (delta & 3) != 0))
            memo_ok = 0;
        if (memo_ok) {
            if (delta >= 0 && (uint32_t)delta + sz <= vm->checked_hi) {
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
                    jit_e_addi(e, R_A7, R_A4, delta);
                    jit_e_andi(e, R_A0, R_A7, (int32_t)(sz - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
            } else if (delta > 0 && (uint32_t)delta + sz <= 256U) {
                uint32_t end = vl_lookahead_max(irs, nops, op_idx, 1, (int)rs1, vm->base_imm, (uint32_t)delta + sz);
                jit_e_sltiu(e, R_A0, R_A4, (int32_t)(257U - end));
                jit_e_c_bnez6(e, R_A0);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                vm->checked_hi = end;
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
                    jit_e_addi(e, R_A7, R_A4, delta);
                    jit_e_andi(e, R_A0, R_A7, (int32_t)(sz - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
            } else {
                jit_e_addi(e, R_A7, R_A4, delta);
                jit_e_sltiu(e, R_A0, R_A7, (int32_t)(257U - sz));
                jit_e_c_bnez6(e, R_A0);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
                    jit_e_andi(e, R_A0, R_A7, (int32_t)(sz - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
            }
            ptr_off = delta;
            if (use_ua) {
                if (sz == 8U) jit_e_load_x64(e, rc, (int)rs2, R_A1, R_T2);
                else jit_e_load_x32(e, rc, (int)rs2, R_A1);
                uint32_t amask = (sz == 2U) ? 1U : 3U;
                if (((uint32_t)delta & amask) == 0U) {
                    jit_e_andi(e, R_A0, R_A4, (int32_t)amask);
                } else {
                    jit_e_addi(e, R_A0, R_A4, delta);
                    jit_e_andi(e, R_A0, R_A0, (int32_t)amask);
                }
                jit_e_c_beqz(e, R_A0, (delta == 0) ? 8 : 10);
                if (delta == 0) jit_e_mv(e, R_A6, R_A5);
                else jit_e_addi(e, R_A6, R_A5, delta);
                uint32_t ua_off = (sz == 8U) ? MVPU64_JIT_UA_WR_D_OFF :
                    (sz == 4U) ? MVPU64_JIT_UA_WR_W_OFF : MVPU64_JIT_UA_WR_H_OFF;
                jit_emit_jal_off(e, R_A2, ua_off);
            }
        } else {
            int slo, shi, sslot;
            if (imm != 0 && jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                jit_e_addi(e, R_T0, slo, imm);
                jit_e_sltu(e, R_A0, R_T0, slo);
                if (imm > 0) jit_e_add(e, R_T1, shi, R_A0);
                else { jit_e_addi(e, R_T1, shi, -1); jit_e_add(e, R_T1, R_T1, R_A0); }
            } else {
                jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                if (imm != 0) {
                    jit_e_addi(e, R_T2, R_T0, imm);
                    jit_e_sltu(e, R_A0, R_T2, R_T0);
                    if (imm > 0) jit_e_add(e, R_T1, R_T1, R_A0);
                    else { jit_e_addi(e, R_T1, R_T1, -1); jit_e_add(e, R_T1, R_T1, R_A0); }
                    jit_e_mv(e, R_T0, R_T2);
                }
            }
            if (use_ua) {
                if (sz == 8U) jit_e_load_x64(e, rc, (int)rs2, R_A1, R_T2);
                else jit_e_load_x32(e, rc, (int)rs2, R_A1);
                uint32_t vl_off = (sz == 8U) ? MVPU64_JIT_VL_ST_D_OFF :
                    (sz == 4U) ? MVPU64_JIT_VL_ST_W_OFF : MVPU64_JIT_VL_ST_H_OFF;
                jit_emit_jal_off(e, R_A2, vl_off);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                vm->mode = 2;
                vm->base_reg = (int)rs1;
                vm->base_imm = imm;
                vm->aligned_sz = 1U;
                vm->checked_hi = sz;
            } else {
                emit_vl_check(js, e, rc, MVPU64_JIT_VL_DW_ADDR, sz, cur_pc, done_so_far);
                vm->mode = 2;
                vm->base_reg = (int)rs1;
                vm->base_imm = imm;
                vm->aligned_sz = sz;
                vm->checked_hi = sz;
            }
        }
        if (use_ua) {
            if (sz == 8U) {
                jit_e_sw(e, ptr_reg, R_A1, ptr_off);
                jit_e_sw(e, ptr_reg, R_T2, ptr_off + 4);
            } else if (sz == 4U) {
                jit_e_sw(e, ptr_reg, R_A1, ptr_off);
            } else {
                jit_e_sh(e, ptr_reg, R_A1, ptr_off);
            }
            return 0;
        }
        if (rs2 == 0U) {
            if (sz == 8U) {
                jit_e_sw(e, ptr_reg, R_ZERO, ptr_off);
                jit_e_sw(e, ptr_reg, R_ZERO, ptr_off + 4);
            } else if (sz == 4U) jit_e_sw(e, ptr_reg, R_ZERO, ptr_off);
            else if (sz == 2U) jit_e_sh(e, ptr_reg, R_ZERO, ptr_off);
            else jit_e_sb(e, ptr_reg, R_ZERO, ptr_off);
        } else {
            int slo = R_A0, shi = R_A1, sslot = -1;
            int sl = jit_reg_live(rc, (int)rs2, &slo, &shi, &sslot);
            if (sz == 8U) {
                if (!sl) jit_e_load_x64(e, rc, (int)rs2, R_A0, R_A1);
                jit_e_sw(e, ptr_reg, slo, ptr_off);
                jit_e_sw(e, ptr_reg, shi, ptr_off + 4);
            } else {
                if (!sl) jit_e_load_x32(e, rc, (int)rs2, R_A0);
                if (sz == 4U) jit_e_sw(e, ptr_reg, slo, ptr_off);
                else if (sz == 2U) jit_e_sh(e, ptr_reg, slo, ptr_off);
                else jit_e_sb(e, ptr_reg, slo, ptr_off);
            }
        }
        return 0;
    }
    case 0x63U: {
        int32_t imm = (int32_t)(((ir & 0xf00U) >> 7) | ((ir & 0x7e000000U) >> 20) |
            ((ir & 0x80U) << 4) | ((ir >> 31) << 12));
        if (imm & 0x1000) imm |= (int32_t)0xffffe000U;
        uint32_t tgt_pc = cur_pc + (uint32_t)imm;
        uint8_t hk = hi_k[rs1] & hi_k[rs2];
        int lo_only = 0;
        if (f3 == 0U || f3 == 1U) lo_only = (hk != 0U);
        else if (f3 == 4U || f3 == 5U) lo_only = ((hk & (HI_S | HI_Z)) != 0U);
        else if (f3 == 6U || f3 == 7U) lo_only = (hk != 0U);
        else return -1;

        int s1lo = R_T0, s1hi = R_T1, s1slot = -1;
        if (!jit_reg_live(rc, (int)rs1, &s1lo, &s1hi, &s1slot)) {
            if (rs1 == 0U) { s1lo = R_ZERO; s1hi = R_ZERO; }
            else if (lo_only) jit_e_load_x32(e, rc, (int)rs1, R_T0);
            else jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
        }
        uint32_t br_skip = 0, skip_f3 = 0;
        if (f3 == 0U || f3 == 1U) {
            if (rs2 != 0U) {
                int s2lo = R_T2, s2hi = R_T3, s2slot = -1;
                if (!jit_reg_live(rc, (int)rs2, &s2lo, &s2hi, &s2slot)) {
                    if (lo_only) jit_e_load_x32(e, rc, (int)rs2, R_T2);
                    else jit_e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
                }
                jit_e_xor(e, R_T0, s1lo, s2lo);
                if (!lo_only) {
                    jit_e_xor(e, R_T1, s1hi, s2hi);
                    jit_e_or(e, R_T0, R_T0, R_T1);
                }
            } else if (lo_only) {
                jit_e_mv(e, R_T0, s1lo);
            } else {
                jit_e_or(e, R_T0, s1lo, s1hi);
            }
            skip_f3 = (f3 == 0U) ? 1U : 0U;
        } else {
            int s2lo = R_T2, s2hi = R_T3, s2slot = -1;
            if (!jit_reg_live(rc, (int)rs2, &s2lo, &s2hi, &s2slot)) {
                if (rs2 == 0U) { s2lo = R_ZERO; s2hi = R_ZERO; }
                else if (lo_only) jit_e_load_x32(e, rc, (int)rs2, R_T2);
                else jit_e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
            }
            if (lo_only) {
                if ((f3 == 4U || f3 == 5U) && (hk & HI_S))
                    jit_e_slt(e, R_T0, s1lo, s2lo);
                else
                    jit_e_sltu(e, R_T0, s1lo, s2lo);
            } else {
                jit_e_cmp_lt64(e, (f3 == 4U || f3 == 5U), R_T0, s1lo, s1hi, s2lo, s2hi);
            }
            skip_f3 = (f3 == 4U || f3 == 6U) ? 0U : 1U;
        }
        if (as_side) {
            struct side_exit *se = &sides[(*nsides)++];
            se->br_at = jit_e_br_ph(e);
            se->f3 = skip_f3 ^ 1U;
            se->tgt_pc = tgt_pc;
            se->done = done_so_far + 1U;
            uint8_t dm = 0U;
            for (int k = 0; k < rc->n; k++) {
                if (rc->self_loop ? rc->any_dirty[k] : rc->dirty[k])
                    dm |= (uint8_t)(1U << k);
            }
            se->dirty_mask = dm;
            return 0;
        }
        if (tgt_pc == start_pc) {
            br_skip = jit_e_br_ph(e);
            uint32_t blen = done_so_far + 1U;
            if (js->no_fence_nop && rc->has_load && !rc->has_store && blen <= 8U) {
                jit_e_addi(e, R_A0, R_S5, (int32_t)blen);
                jit_e_xor(e, R_A1, R_A0, R_S5);
                jit_e_mv(e, R_S5, R_A0);
                jit_e_andi(e, R_A1, R_A1, 512);
                uint32_t b_nosync = jit_e_br_ph(e);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_SMP_CHK_OFF);
                jit_patch_b(e, b_nosync, 0, R_A1, R_ZERO, e->off);
            } else {
                jit_e_addi(e, R_S5, R_S5, (int32_t)blen);
            }
            jit_e_li32(e, R_T0, blen * 2U);
            uint32_t b_exit = jit_e_br_ph(e);
            jit_e_addi(e, R_S4, R_S4, -(int32_t)blen);
            uint32_t j_loop = jit_e_br_ph(e);
            jit_patch_j(e, j_loop, loop_off);
            jit_patch_b(e, b_exit, 4, R_S4, R_T0, e->off);
            jit_e_exit_const(e, rc, 1, is_user, start_pc, tgt_pc, 0U);
            jit_patch_b(e, br_skip, skip_f3, R_T0, R_ZERO, e->off);
            jit_e_chain_const(js, e, rc, 0, is_user, start_pc, next_pc, done_so_far + 1U);
        } else {
            jit_e_flush_rc(e, rc, 0);
            uint32_t blen = done_so_far + 1U;
            jit_e_addi(e, R_S5, R_S5, (int32_t)blen);
            jit_e_addi(e, R_S4, R_S4, -(int32_t)blen);
            br_skip = jit_e_br_ph(e);
            jit_e_chain_edge(js, e, is_user, start_pc, tgt_pc);
            jit_patch_b(e, br_skip, skip_f3, R_T0, R_ZERO, e->off);
            jit_e_chain_edge(js, e, is_user, start_pc, next_pc);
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
                jit_e_u_pc_add(e, (int32_t)(next_pc - (start_pc & ~0xfffU)), R_T0, R_T1);
                if (rd == 1U && ((next_pc ^ start_pc) & ~0xfffU) == 0U)
                    js->last_ret_pc = next_pc;
            } else {
                jit_e_li32(e, R_T0, next_pc);
                jit_e_addi(e, R_T1, R_ZERO, -1);
                if (rd == 1U)
                    js->last_ret_pc = next_pc;
            }
            jit_e_store_x64(e, rc, (int)rd, R_T0, R_T1);
        }
        jit_e_chain_const(js, e, rc, 0, is_user, start_pc, tgt_pc, done_so_far + 1U);
        *is_term = 1;
        return 0;
    }
    case 0x67U: {
        int32_t imm = (int32_t)ir >> 20;
        jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
        if (imm != 0) {
            jit_e_addi(e, R_T2, R_T0, imm);
            jit_e_sltu(e, R_A0, R_T2, R_T0);
            if (imm > 0) jit_e_add(e, R_T1, R_T1, R_A0);
            else { jit_e_addi(e, R_T1, R_T1, -1); jit_e_add(e, R_T1, R_T1, R_A0); }
            jit_e_mv(e, R_T0, R_T2);
        }
        jit_e_andi(e, R_T0, R_T0, ~1);
        if (rd) {
            if (is_user) {
                jit_e_u_pc_add(e, (int32_t)(next_pc - (start_pc & ~0xfffU)), R_T2, R_T3);
                if (rd == 1U && ((next_pc ^ start_pc) & ~0xfffU) == 0U)
                    js->last_ret_pc = next_pc;
            } else {
                jit_e_li32(e, R_T2, next_pc);
                jit_e_addi(e, R_T3, R_ZERO, -1);
                if (rd == 1U)
                    js->last_ret_pc = next_pc;
            }
            jit_e_store_x64(e, rc, (int)rd, R_T2, R_T3);
        }
        jit_e_chain_reg(e, rc, R_T0, R_T1, done_so_far + 1U);
        *is_term = 1;
        return 0;
    }
    default:
        return -1;
    }
}

static inline void jit_user_ram_sync(const uint8_t *ram, uint32_t ram_size, uint32_t pc_lo)
{
#if defined(__aarch64__) && !defined(HOST_SIM)
    uint32_t pg = pc_lo & ~0xfffU;
    uint32_t len = (pg + 0x1000U <= ram_size) ? 0x1000U : (ram_size - pg);
    uintptr_t p = (uintptr_t)(ram + pg) & ~(uintptr_t)63U;
    uintptr_t end = ((uintptr_t)(ram + pg + len) + 63U) & ~(uintptr_t)63U;
    for (; p < end; p += 64U)
        __asm__ volatile("dc civac, %0" : : "r"(p) : "memory");
    __asm__ volatile("dsb sy" : : : "memory");
#else
    (void)ram;
    (void)ram_size;
    (void)pc_lo;
#endif
}

static int compile_block_depth(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, uint32_t pc_lo, int want_hot, int force_slot)
{
    int is_user = (pc_lo < 0x80000000U);
    if (pc_lo & 1U)
        return -1;
    if (is_user) {
        if (pc_lo >= ram_size)
            return -1;
        jit_user_ram_sync(ram, ram_size, pc_lo);
    } else if (pc_lo < js->text_lo || pc_lo >= js->text_hi) {
        return -1;
    } else {
        for (size_t i = 0; i < sizeof(js->fmem_pcs) / sizeof(js->fmem_pcs[0]); i++) {
            if (js->fmem_pcs[i] && pc_lo == js->fmem_pcs[i])
                return -1;
        }
    }
    int promoting = 0;
    uint32_t slot;
    if (force_slot >= 0) {
        slot = (uint32_t)force_slot;
        if (js->table[slot].pc_lo == pc_lo && js->table[slot].entry)
            promoting = 1;
    } else {
        if (jit_table_find(js, pc_lo) >= 0)
            return 0;
        uint32_t base = jit_set_base(pc_lo);
        if (!js->table[base].entry) slot = base;
        else if (!js->table[base + 1U].entry) slot = base + 1U;
        else return -1;
    }
    if (!promoting && !js->table[slot].entry && js->blocks >= MVPU64_JIT_MAX_BLOCKS)
        return -1;

    uint32_t irs[MVPU64_JIT_MAX_OPS], ilens[MVPU64_JIT_MAX_OPS], pcs[MVPU64_JIT_MAX_OPS];
    uint8_t is_side[MVPU64_JIT_MAX_OPS];
    uint32_t uses[32], writes[32];
    uint8_t rbw[32];
    memset(uses, 0, sizeof(uses));
    memset(writes, 0, sizeof(writes));
    memset(rbw, 0, sizeof(rbw));
    memset(is_side, 0, sizeof(is_side));
    uint32_t cur_pc = pc_lo;
    uint32_t nops = 0;
    uint32_t side_cnt = 0;
    uint32_t j_inlines = 0;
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
        if (is_term && (ir & 0x7fU) == 0x6fU && ((ir >> 7) & 0x1fU) == 0U &&
            j_inlines < 2U && nops + 2U < MVPU64_JIT_MAX_OPS) {
            int32_t rel = (int32_t)(((ir & 0x80000000U) >> 11) |
                ((ir & 0x7fe00000U) >> 20) | ((ir & 0x00100000U) >> 9) | (ir & 0x000ff000U));
            if (rel & 0x00100000) rel |= (int32_t)0xffe00000U;
            if (rel > 0 && rel <= 64 && !(rel & 1)) {
                uint32_t nxt = cur_pc + (uint32_t)rel;
                uint32_t nir = 0, nilen = 0;
                int nterm = 0;
                if ((is_user ? (((nxt ^ pc_lo) & ~0xfffU) == 0U) : (nxt < js->text_hi)) &&
                    fetch_guest_rvi(ram, ram_size, nxt, &nir, &nilen) == 0 &&
                    op_supported(js, is_user, nir, &nterm) &&
                    !(js->no_stores && (nir & 0x7fU) == 0x23U)) {
                    irs[nops] = 0x00000013U;
                    ilens[nops] = ilen;
                    pcs[nops] = cur_pc;
                    nops++;
                    cur_pc = nxt;
                    j_inlines++;
                    continue;
                }
            }
        }
        irs[nops] = ir;
        ilens[nops] = ilen;
        pcs[nops] = cur_pc;
        tally_reg_use(ir, uses, writes, rbw);
        if (is_term && (ir & 0x7fU) == 0x63U && side_cnt < 3U && nops + 2U < MVPU64_JIT_MAX_OPS) {
            int32_t bimm = (int32_t)(((ir & 0xf00U) >> 7) | ((ir & 0x7e000000U) >> 20) |
                ((ir & 0x80U) << 4) | ((ir >> 31) << 12));
            if (bimm & 0x1000) bimm |= (int32_t)0xffffe000U;
            if (bimm > 0) {
                uint32_t nxt = cur_pc + ilen;
                uint32_t nir = 0, nilen = 0;
                int nterm = 0;
                if ((!is_user || ((nxt ^ pc_lo) & ~0xfffU) == 0U) &&
                    fetch_guest_rvi(ram, ram_size, nxt, &nir, &nilen) == 0 &&
                    op_supported(js, is_user, nir, &nterm) &&
                    !(js->no_stores && (nir & 0x7fU) == 0x23U)) {
                    is_side[nops] = 1U;
                    side_cnt++;
                    is_term = 0;
                }
            }
        }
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
    for (uint32_t i = 0; i < nops; i++) {
        uint32_t op = irs[i] & 0x7fU;
        if (op == 0x03U || op == 0x2fU) rc.has_load = 1;
        if (op == 0x23U || op == 0x2fU) rc.has_store = 1;
    }
    if (!ended_term && nops < 2U)
        return -1;
    uint32_t min_use = rc.self_loop ? 1U : 2U;
    for (int k = 0; k < 3; k++) {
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
        rc.lo[rc.n] = g_rc_lo[k];
        rc.hi[rc.n] = g_rc_hi[k];
        rc.any_dirty[rc.n] = (int)writes[best];
        rc.n++;
        uses[best] = 0U;
    }
    if (rc.self_loop) {
        for (int p = 0; p < 3; p++) {
            if (uses[g_pin_guest[p]] != 0U)
                continue;
            int best = -1;
            uint32_t best_u = 0U;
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
            int idx = rc.n++;
            rc.guest[idx] = best;
            rc.lo[idx] = g_pin_lo[p];
            rc.hi[idx] = g_pin_hi[p];
            rc.any_dirty[idx] = (int)writes[best];
            rc.borrow_desc |= ((uint32_t)best << (p * 5));
            uses[best] = 0U;
        }
    }

    int use_hot = want_hot && (((js->cur_hot_off + 3U) & ~3U) + 96U <= MVPU64_JIT_HOT_SIZE);
    uint32_t page = 1U, start_off = 0U;
    int packed_existing = 0;
    if (use_hot) {
        start_off = (js->cur_hot_off + 3U) & ~3U;
    } else {
        if (promoting)
            return 0;
        uint32_t min_p = (js->cur_warm_page > MVPU64_JIT_HOT_SLOTS + 64U) ?
            (js->cur_warm_page - 64U) : (MVPU64_JIT_HOT_SLOTS + 1U);
        uint32_t need = 48U + nops * 14U;
        if (need > 240U) need = 240U;
        uint32_t best_p = 0U, best_rem = 0xffffffffU;
        for (uint32_t p = min_p; p <= js->cur_warm_page && p < MVPU64_JIT_MAX_PAGES; p++) {
            uint32_t po = (js->warm_off[p] + 3U) & ~3U;
            if (po > 0U && po + need <= MVPU64_JIT_PAGE_SIZE) {
                uint32_t rem = MVPU64_JIT_PAGE_SIZE - po;
                if (rem < best_rem) {
                    best_rem = rem;
                    best_p = p;
                }
            }
        }
        if (best_p) {
            page = best_p;
            start_off = (js->warm_off[best_p] + 3U) & ~3U;
            packed_existing = 1;
        } else {
            page = js->cur_warm_page;
            start_off = (js->cur_warm_off + 3U) & ~3U;
            if (start_off + 96U > MVPU64_JIT_PAGE_SIZE) {
                page++;
                start_off = 0U;
            }
        }
        if (page >= MVPU64_JIT_MAX_PAGES)
            return -2;
    }

    uint32_t saved_npatches = js->npatches;
    uint32_t saved_nmisses = js->nmisses;
    struct emit_buf eb;
    int attempt;
    for (attempt = 0; attempt < 5; attempt++) {
        if (!use_hot && page >= MVPU64_JIT_MAX_PAGES)
            return -2;
        if (use_hot) {
            eb.base = js->pool + MVPU64_JIT_PAGE_SIZE;
            eb.off = start_off;
            eb.cap = MVPU64_JIT_HOT_SIZE;
            eb.imem_base = MVPU64_JIT_PAGE_BASE;
            eb.page_id = 1U;
        } else {
            eb.base = js->pool + (page << MVPU64_JIT_PAGE_SHIFT);
            eb.off = start_off;
            eb.cap = MVPU64_JIT_PAGE_SIZE;
            eb.imem_base = 0U;
            eb.page_id = page;
        }
        eb.overflow = 0;
        js->npatches = saved_npatches;
        js->nmisses = saved_nmisses;
        js->last_ret_pc = 0U;
        js->last_cont_pc = 0U;

        struct rcache rc_try = rc;
        if (rc_try.borrow_desc) {
            for (int p = 0; p < 3; p++) {
                if ((rc_try.borrow_desc >> (p * 5)) & 31U) {
                    jit_e_sw(&eb, R_S0, g_pin_lo[p], g_pin_guest[p] * 8);
                    jit_e_sw(&eb, R_S0, g_pin_hi[p], g_pin_guest[p] * 8 + 4);
                }
            }
        }
        for (int i = 0; i < rc_try.n; i++) {
            int g = rc_try.guest[i];
            if (rc_try.self_loop || rbw[g]) {
                jit_e_lw(&eb, rc_try.lo[i], R_S0, g * 8);
                jit_e_lw(&eb, rc_try.hi[i], R_S0, g * 8 + 4);
            }
        }
        if (rc_try.borrow_desc) {
            jit_e_lui(&eb, R_A0, 0x1964fU);
            jit_e_li32(&eb, R_A1, rc_try.borrow_desc);
            jit_e_sw(&eb, R_A0, R_A1, -0x360);
        }
        uint32_t loop_off = eb.off;

        struct vl_memo vm = { 0, -1, 0, 0U, 0U };
        uint8_t hi_k[32];
        memset(hi_k, 0, sizeof(hi_k));
        hi_k[0] = HI_Z | HI_S;
        struct side_exit sides[4];
        int nsides = 0;
        int bad_op = 0;

        for (uint32_t i = 0; i < nops; i++) {
            int is_term = 0;
            int er = emit_one_op(js, &eb, &rc_try, &vm, hi_k, sides, &nsides, (int)is_side[i],
                irs, nops, i, pc_lo, loop_off, pcs[i], irs[i], ilens[i], i, &is_term);
            if (er < 0) {
                bad_op = 1;
                break;
            }
            if (er > 0)
                i += (uint32_t)er;
            if (eb.overflow)
                break;
        }
        if (bad_op) {
            js->npatches = saved_npatches;
            js->nmisses = saved_nmisses;
            return -1;
        }
        if (!eb.overflow && !ended_term)
            jit_e_chain_const(js, &eb, &rc_try, 0, is_user, pc_lo, cur_pc, nops);
        for (int i = 0; !eb.overflow && i < nsides; i++) {
            jit_patch_b(&eb, sides[i].br_at, sides[i].f3, R_T0, R_ZERO, eb.off);
            jit_e_flush_rc_mask(&eb, &rc_try, sides[i].dirty_mask);
            jit_e_addi(&eb, R_S5, R_S5, (int32_t)sides[i].done);
            jit_e_addi(&eb, R_S4, R_S4, -(int32_t)sides[i].done);
            jit_e_chain_edge(js, &eb, is_user, pc_lo, sides[i].tgt_pc);
        }
        if (!eb.overflow)
            break;
        js->npatches = saved_npatches;
        js->nmisses = saved_nmisses;
        if (js->nmisses >= MVPU64_JIT_MAX_MISSES)
            return -2;
        if (use_hot) {
            if (promoting)
                return 0;
            use_hot = 0;
            page = js->cur_warm_page;
            start_off = (js->cur_warm_off + 3U) & ~3U;
            if (start_off + 96U > MVPU64_JIT_PAGE_SIZE) {
                page++;
                start_off = 0U;
            }
            continue;
        }
        if (packed_existing) {
            packed_existing = 0;
            page = js->cur_warm_page;
            start_off = (js->cur_warm_off + 3U) & ~3U;
            if (start_off + 96U > MVPU64_JIT_PAGE_SIZE) {
                page++;
                start_off = 0U;
            }
            continue;
        }
        if (start_off > 0U) {
            page++;
            start_off = 0U;
            continue;
        }
        if (nops > 6U) {
            nops >>= 1;
            ended_term = 0;
            cur_pc = pcs[nops];
            rc.self_loop = 0;
            rc.borrow_desc = 0U;
            if (rc.n > 3) rc.n = 3;
            continue;
        }
        return -1;
    }
    if (eb.overflow) {
        js->npatches = saved_npatches;
        js->nmisses = saved_nmisses;
        return -1;
    }
    if (!js->last_cont_pc && !ended_term && (!is_user || ((cur_pc ^ pc_lo) & ~0xfffU) == 0U))
        js->last_cont_pc = cur_pc;

    uint32_t imem_entry, packed;
    if (use_hot) {
        js->cur_hot_off = eb.off;
        uint32_t hp = (eb.off + MVPU64_JIT_PAGE_SIZE - 1U) >> MVPU64_JIT_PAGE_SHIFT;
        if (hp > js->hot_pages)
            js->hot_pages = hp;
        jit_mark_hot_range_dirty(js, start_off, eb.off);
        imem_entry = MVPU64_JIT_PAGE_BASE + start_off;
        packed = (1U << 17) | imem_entry;
        page = 1U;
    } else {
        js->warm_off[page] = (uint16_t)eb.off;
        if (page > js->cur_warm_page || (page == js->cur_warm_page && eb.off > js->cur_warm_off)) {
            js->cur_warm_page = page;
            js->cur_warm_off = eb.off;
        }
        jit_mark_page_dirty(js, page);
        imem_entry = start_off;
        packed = (page << 17) | start_off;
    }
    js->code_len += eb.off - start_off;
    if (js->nmisses > saved_nmisses)
        js->misses_dirty = 1U;
    int was_empty = (js->table[slot].entry == 0U);
    int was_user = (!was_empty && js->table[slot].pc_lo < 0x80000000U);
    js->table[slot].pc_lo = pc_lo;
    js->table[slot].entry = packed;
    uint32_t blen = cur_pc - pc_lo;
    uint32_t bofs = is_user ? pc_lo : ((pc_lo - 0x80000000U) + 0x200000U);
    js->user_fp[slot] = jit_hash_ram_bytes(ram, bofs, blen);
    js->user_len[slot] = (uint16_t)blen;
    if (!promoting) {
        if (was_empty) {
            if (is_user) js->user_blocks++;
            js->blocks++;
        } else if (was_user != is_user) {
            if (is_user) js->user_blocks++;
            else if (js->user_blocks) js->user_blocks--;
        }
    }
    for (uint32_t i = 0; i < js->npatches; i++) {
        if (js->patches[i].tgt_pc == pc_lo) {
            uint32_t pp = js->patches[i].page_id;
            struct emit_buf pb;
            if (pp <= MVPU64_JIT_HOT_SLOTS) {
                pb.base = js->pool + MVPU64_JIT_PAGE_SIZE;
                pb.off = js->patches[i].site_off;
                pb.cap = MVPU64_JIT_HOT_SIZE;
                pb.imem_base = MVPU64_JIT_PAGE_BASE;
                pb.page_id = 1U;
                pb.overflow = 0;
            } else {
                pb.base = js->pool + (pp << MVPU64_JIT_PAGE_SHIFT);
                pb.off = js->patches[i].site_off;
                pb.cap = MVPU64_JIT_PAGE_SIZE;
                pb.imem_base = 0U;
                pb.page_id = pp;
                pb.overflow = 0;
            }
            if ((pp <= MVPU64_JIT_HOT_SLOTS && page <= MVPU64_JIT_HOT_SLOTS) || pp == page) {
                jit_patch_j_imem(&pb, js->patches[i].site_off, imem_entry);
            } else {
                jit_e_li32_fixed(&pb, R_A2, packed);
                jit_emit_jal_off(&pb, R_A1, MVPU64_JIT_DISPATCH_OFF);
            }
            if (pp <= MVPU64_JIT_HOT_SLOTS)
                jit_mark_hot_range_dirty(js, js->patches[i].site_off, js->patches[i].site_off + 12U);
            else
                jit_mark_page_dirty(js, pp);
            js->patches[i].tgt_pc = 0U;
        }
    }
    js->dirty = 1U;
    return 1;
}

int mvpu_jit_compile_zone(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, uint32_t pc_lo, int want_hot, int force_slot)
{
    return compile_block_depth(js, ram, ram_size, pc_lo, want_hot, force_slot);
}

int mvpu_jit_compile_block(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, uint32_t pc_lo)
{
    return compile_block_depth(js, ram, ram_size, pc_lo, 0, -1);
}

