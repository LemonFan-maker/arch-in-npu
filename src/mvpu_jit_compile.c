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
        if (f3 == 1U || f3 == 5U) {
            uint32_t imm = (((c >> 10) & 7U) << 3) | (((c >> 5) & 3U) << 6);
            if (f3 == 1U) return 0x07U | (rd_p << 7) | (3U << 12) | (rs1_p << 15) | (imm << 20);
            return 0x27U | ((imm & 0x1fU) << 7) | (3U << 12) | (rs1_p << 15) | (rd_p << 20) | ((imm >> 5) << 25);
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
        if (f3 == 1U) {
            uint32_t imm = (((c >> 5) & 3U) << 3) | (((c >> 12) & 1U) << 5) | (((c >> 2) & 7U) << 6);
            return 0x07U | (rd << 7) | (3U << 12) | (2U << 15) | (imm << 20);
        }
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
        if (f3 == 5U) {
            uint32_t imm = (((c >> 10) & 7U) << 3) | (((c >> 7) & 7U) << 6);
            return 0x27U | ((imm & 0x1fU) << 7) | (3U << 12) | (2U << 15) | (rs2 << 20) | ((imm >> 5) << 25);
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
    uint32_t rc0 = 0U, rc1 = 0U, rc2 = 0U;
    for (int i = 0; i < rc->n; i++) {
        int is_dirty = rc->self_loop ? rc->any_dirty[i] : rc->dirty[i];
        if (!is_dirty)
            continue;
        if (rc->mode[i] != RC_64) {
            e->overflow = 1;
            return;
        }
        if (rc->lo[i] == R_T4) rc0 = (uint32_t)rc->guest[i];
        else if (rc->lo[i] == R_T6) rc1 = (uint32_t)rc->guest[i];
        else if (rc->lo[i] == R_S10) rc2 = (uint32_t)rc->guest[i];
    }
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

static void emit_vl_xcheck(struct mvpu_jit_state *js, struct emit_buf *e,
    const struct rcache *rc, uint32_t tbl_addr, uint32_t rs1, int32_t imm,
    uint32_t ua_code, uint32_t sz, uint32_t pc_lo, uint32_t done)
{
    uint32_t code = (ua_code << 8) | (rs1 << 3) | (sz - 1U);
    jit_e_addi(e, R_A0, R_ZERO, (int32_t)code);
    jit_e_addi(e, R_T0, R_ZERO, imm);
    jit_emit_jal_off(e, R_A2, (tbl_addr == MVPU64_JIT_VL_DR_ADDR) ?
        MVPU64_JIT_VL_XDR_OFF : MVPU64_JIT_VL_XDW_OFF);
    jit_record_miss(js, e, rc, pc_lo, done);
}

static void emit_vl_rebase(struct mvpu_jit_state *js, struct emit_buf *e,
    const struct rcache *rc, struct vl_memo *vm, uint32_t tbl_addr, uint32_t sz,
    uint32_t rs1, int32_t imm, int32_t delta, int use_ua,
    const uint32_t *ck, const uint64_t *cv, uint32_t cur_pc, uint32_t done_so_far)
{
    if (delta > 0)
        jit_e_sltiu(e, R_A0, R_A4, (int32_t)(257U - ((uint32_t)delta + sz)));
    else
        jit_e_sltiu(e, R_A0, R_A4, -delta);
    uint32_t b_slow = jit_e_cj_ph(e);
    jit_e_addi(e, R_A5, R_A5, delta);
    jit_e_addi(e, R_A4, R_A4, delta);
    uint32_t j_done = jit_e_cj_ph(e);
    jit_patch_cb(e, b_slow, (delta > 0) ? 0 : 1, R_A0, e->off);
    int slo, shi, sslot;
    if (!((*ck >> rs1) & 1U) && rs1 != 0U && !jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
        emit_vl_xcheck(js, e, rc, tbl_addr, rs1, imm, 0U, sz, cur_pc, done_so_far);
    } else {
        if ((*ck >> rs1) & 1U) {
            uint64_t va = cv[rs1] + (uint64_t)(int64_t)imm;
            jit_e_li32(e, R_T0, (uint32_t)va);
            jit_e_li32(e, R_T1, (uint32_t)(va >> 32));
        } else if (imm != 0 && jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
            jit_e_addi(e, R_T0, slo, imm);
            jit_e_sltu(e, R_A0, R_T0, slo);
            if (imm > 0) {
                jit_e_add(e, R_T1, shi, R_A0);
            } else {
                jit_e_addi(e, R_T1, shi, -1);
                jit_e_add(e, R_T1, R_T1, R_A0);
            }
        } else {
            jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
            if (imm != 0) {
                jit_e_addi(e, R_T0, R_ZERO, imm);
                if (imm >= 0) jit_e_mv(e, R_T1, R_ZERO);
                else jit_e_addi(e, R_T1, R_ZERO, -1);
            }
        }
        emit_vl_check(js, e, rc, tbl_addr, sz, cur_pc, done_so_far);
    }
    jit_patch_cj(e, j_done, e->off);
    vm->base_imm = imm;
    vm->aligned_sz = use_ua ? 1U : sz;
    vm->checked_lo = 0;
    vm->checked_hi = sz;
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
    case 0x07U:
        return (f3 == 2U || f3 == 3U);
    case 0x27U:
        return (!js->no_stores && (f3 == 2U || f3 == 3U));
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
    case 0x07U: case 0x27U: has_rs1 = 1; break;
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
    uint32_t br_at[2];
    uint32_t br_f3[2];
    uint8_t br_r1[2];
    uint8_t br_r2[2];
    uint8_t nbr;
    uint32_t tgt_pc;
    uint32_t done;
    uint16_t dirty_mask;
};

static int32_t vl_lookahead_min(const uint32_t *irs, uint32_t nops, uint32_t idx,
    int is_store, int base_reg, int32_t base_imm, int32_t cur_min, uint32_t checked_hi)
{
    int32_t min_d = cur_min;
    int32_t step = 0;
    uint32_t win = ((uint32_t)(-cur_min) + 63U) & ~63U;
    if (win > 255U) win = 255U;
    uint32_t want_op = is_store ? 0x23U : 0x03U;
    uint32_t want_fp = is_store ? 0x27U : 0x07U;
    for (uint32_t j = idx + 1U; j < nops; j++) {
        uint32_t nir = irs[j];
        uint32_t nop = nir & 0x7fU;
        if (nop == 0x63U || nop == 0x6fU || nop == 0x67U || nop == 0x73U || nop == 0x2fU || nop == 0x0fU)
            break;
        if (nop == want_op || nop == want_fp) {
            int nrs1 = (int)((nir >> 15) & 0x1fU);
            if (nrs1 != base_reg)
                break;
            int32_t nimm = is_store ?
                (int32_t)(((nir >> 7) & 0x1fU) | ((nir & 0xfe000000U) >> 20)) :
                ((int32_t)nir >> 20);
            if (is_store && (nimm & 0x800)) nimm |= (int32_t)0xfffff000U;
            uint32_t nsz = 1U << (((nir >> 12) & 7U) & 3U);
            int32_t ndelta = (nimm + step) - base_imm;
            if (ndelta < 0 && ndelta + (int32_t)nsz <= (int32_t)checked_hi &&
                (uint32_t)(-ndelta) <= win && ndelta < min_d)
                min_d = ndelta;
            if (nop == 0x03U && (int)((nir >> 7) & 0x1fU) == base_reg)
                break;
        } else if (nop == 0x03U || nop == 0x23U || nop == 0x07U || nop == 0x27U) {
            break;
        } else if (nop == 0x13U && ((nir >> 12) & 7U) == 0U &&
            (int)((nir >> 7) & 0x1fU) == base_reg && (int)((nir >> 15) & 0x1fU) == base_reg) {
            step += (int32_t)nir >> 20;
            if (step < -512 || step > 512)
                break;
        } else {
            int nrd = (int)((nir >> 7) & 0x1fU);
            if (nrd == base_reg)
                break;
        }
    }
    return min_d;
}

static void compute_hi_dead(const uint32_t *irs, uint32_t nops, uint8_t *hi_dead)
{
    uint32_t hi_live = 0xffffffffU;
    for (int i = (int)nops - 1; i >= 0; i--) {
        uint32_t ir = irs[i];
        uint32_t op = ir & 0x7fU;
        uint32_t rd = (ir >> 7) & 0x1fU;
        uint32_t f3 = (ir >> 12) & 7U;
        uint32_t rs1 = (ir >> 15) & 0x1fU;
        uint32_t rs2 = (ir >> 20) & 0x1fU;
        uint32_t f7 = ir >> 25;
        int rdl = (rd != 0U) ? (int)((hi_live >> rd) & 1U) : 1;
        hi_dead[i] = 0U;
        switch (op) {
        case 0x03U:
            if (rd != 0U && !rdl) hi_dead[i] = 1U;
            hi_live = 0xffffffffU;
            break;
        case 0x37U: case 0x17U:
        case 0x1bU: case 0x3bU:
            if (rd != 0U) {
                if (!rdl) hi_dead[i] = 1U;
                hi_live &= ~(1U << rd);
            }
            break;
        case 0x13U:
            if (rd != 0U) {
                if (!rdl) hi_dead[i] = 1U;
                hi_live &= ~(1U << rd);
            }
            if (f3 == 2U || f3 == 3U || f3 == 5U) {
                if (rs1) hi_live |= (1U << rs1);
            } else if (f3 == 1U) {
                uint32_t sh = (ir >> 20) & 0x3fU;
                if (sh < 32U && rd != 0U && rdl && rs1)
                    hi_live |= (1U << rs1);
            } else {
                int32_t imm = (int32_t)ir >> 20;
                int no_hi = (f3 == 7U && imm >= 0) || (f3 == 6U && imm < 0);
                if (!no_hi && rd != 0U && rdl && rs1)
                    hi_live |= (1U << rs1);
            }
            break;
        case 0x33U:
            if (f7 == 1U && f3 >= 4U) {
                hi_live = 0xffffffffU;
                break;
            }
            if (rd != 0U) {
                if (!rdl) hi_dead[i] = 1U;
                hi_live &= ~(1U << rd);
            }
            if ((f7 != 1U && (f3 == 0U || f3 == 4U || f3 == 6U || f3 == 7U)) ||
                (f7 == 1U && f3 == 0U)) {
                if (rd != 0U && rdl) {
                    if (rs1) hi_live |= (1U << rs1);
                    if (rs2) hi_live |= (1U << rs2);
                }
            } else {
                if (rs1) hi_live |= (1U << rs1);
                if (rs2 && (f7 == 1U || f3 == 2U || f3 == 3U))
                    hi_live |= (1U << rs2);
            }
            break;
        default:
            hi_live = 0xffffffffU;
            break;
        }
    }
}

static uint32_t vl_lookahead_max(const uint32_t *irs, uint32_t nops, uint32_t idx,
    int is_store, int base_reg, int32_t base_imm, uint32_t cur_end)
{
    uint32_t max_end = cur_end;
    int32_t step = 0;
    uint32_t win = (cur_end + 63U) & ~63U;
    if (win > 256U) win = 256U;
    uint32_t want_op = is_store ? 0x23U : 0x03U;
    uint32_t want_fp = is_store ? 0x27U : 0x07U;
    for (uint32_t j = idx + 1U; j < nops; j++) {
        uint32_t nir = irs[j];
        uint32_t nop = nir & 0x7fU;
        if (nop == 0x63U || nop == 0x6fU || nop == 0x67U || nop == 0x73U || nop == 0x2fU || nop == 0x0fU)
            break;
        if (nop == want_op || nop == want_fp) {
            int nrs1 = (int)((nir >> 15) & 0x1fU);
            if (nrs1 != base_reg)
                break;
            int32_t nimm = is_store ?
                (int32_t)(((nir >> 7) & 0x1fU) | ((nir & 0xfe000000U) >> 20)) :
                ((int32_t)nir >> 20);
            if (is_store && (nimm & 0x800)) nimm |= (int32_t)0xfffff000U;
            uint32_t nsz = 1U << (((nir >> 12) & 7U) & 3U);
            int32_t ndelta = (nimm + step) - base_imm;
            if (ndelta >= 0) {
                uint32_t nend = (uint32_t)ndelta + nsz;
                if (nend <= win && nend > max_end)
                    max_end = nend;
            }
            if (nop == 0x03U && (int)((nir >> 7) & 0x1fU) == base_reg)
                break;
        } else if (nop == 0x03U || nop == 0x23U || nop == 0x07U || nop == 0x27U) {
            break;
        } else if (nop == 0x13U && ((nir >> 12) & 7U) == 0U &&
            (int)((nir >> 7) & 0x1fU) == base_reg && (int)((nir >> 15) & 0x1fU) == base_reg) {
            step += (int32_t)nir >> 20;
            if (step < -512 || step > 512)
                break;
        } else {
            int nrd = (int)((nir >> 7) & 0x1fU);
            if (nrd == base_reg)
                break;
        }
    }
    return max_end;
}

static inline void c_set(uint32_t *ck, uint64_t *cv, uint32_t rd, uint64_t val)
{
    if (rd) {
        *ck |= (1U << rd);
        cv[rd] = val;
    }
}

static inline void c_clr(uint32_t *ck, uint32_t rd)
{
    if (rd)
        *ck &= ~(1U << rd);
}

static inline uint32_t ctz64_u32(uint64_t v)
{
    uint32_t n = 0U;
    while (n < 64U && !(v & 1ULL)) {
        v >>= 1;
        n++;
    }
    return n;
}

static void emit_const64(struct emit_buf *e, struct rcache *rc, uint8_t *hi_k,
    struct vl_memo *vm, uint32_t *ck, uint64_t *cv, uint32_t rd, uint64_t val, int hd)
{
    if (!rd)
        return;
    uint32_t vlo = (uint32_t)val;
    uint32_t vhi = (uint32_t)(val >> 32);
    int dlo = R_A0, dhi = R_A1, dslot = -1;
    int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
    if (!dl && jit_reg_live32(rc, (int)rd, &dlo, &dslot) && dslot >= 0 && rc->mode[dslot] == RC_S32) {
        if (vlo == 0U) jit_e_mv(e, dlo, R_ZERO);
        else jit_e_li32(e, dlo, vlo);
        rc->dirty[dslot] = 1;
        if (hd) hi_k[rd] = 0U;
        else if (vhi == 0U) hi_k[rd] = (vlo < 0x80000000U) ? (HI_Z | HI_S) : HI_Z;
        else if (vhi == 0xffffffffU) hi_k[rd] = (vlo >= 0x80000000U) ? (HI_S | HI_N1) : HI_N1;
        else hi_k[rd] = 0U;
        c_set(ck, cv, rd, val);
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return;
    }
    if (dl) {
        if (vlo == 0U) jit_e_mv(e, dlo, R_ZERO);
        else jit_e_li32(e, dlo, vlo);
        if (!hd) {
            if (vhi == vlo) jit_e_mv(e, dhi, dlo);
            else if (vhi == 0U) jit_e_mv(e, dhi, R_ZERO);
            else if (vhi == 0xffffffffU) jit_e_addi(e, dhi, R_ZERO, -1);
            else jit_e_li32(e, dhi, vhi);
        }
        if (dslot >= 0) rc->dirty[dslot] = 1;
    } else if (hd) {
        if (vlo == 0U) {
            jit_e_sw(e, R_S0, R_ZERO, (int)rd * 8);
        } else {
            jit_e_li32(e, R_A0, vlo);
            jit_e_sw(e, R_S0, R_A0, (int)rd * 8);
        }
    } else if (vlo == 0U && vhi == 0U) {
        if (rd <= 15U) {
            jit_e_addi(e, R_A0, R_ZERO, 0);
            jit_e_sw(e, R_S0, R_A0, (int)rd * 8);
            jit_e_sw(e, R_S0, R_A0, (int)rd * 8 + 4);
        } else {
            jit_e_sw(e, R_S0, R_ZERO, (int)rd * 8);
            jit_e_sw(e, R_S0, R_ZERO, (int)rd * 8 + 4);
        }
    } else if (vlo == vhi) {
        jit_e_li32(e, R_A0, vlo);
        jit_e_sw(e, R_S0, R_A0, (int)rd * 8);
        jit_e_sw(e, R_S0, R_A0, (int)rd * 8 + 4);
    } else {
        if (vlo == 0U) {
            jit_e_sw(e, R_S0, R_ZERO, (int)rd * 8);
        } else {
            jit_e_li32(e, R_A0, vlo);
            jit_e_sw(e, R_S0, R_A0, (int)rd * 8);
        }
        if (vhi == 0U) {
            jit_e_sw(e, R_S0, R_ZERO, (int)rd * 8 + 4);
        } else {
            jit_e_li32(e, R_A1, vhi);
            jit_e_sw(e, R_S0, R_A1, (int)rd * 8 + 4);
        }
    }
    if (hd) hi_k[rd] = 0U;
    else if (vhi == 0U) hi_k[rd] = (vlo < 0x80000000U) ? (HI_Z | HI_S) : HI_Z;
    else if (vhi == 0xffffffffU) hi_k[rd] = (vlo >= 0x80000000U) ? (HI_S | HI_N1) : HI_N1;
    else hi_k[rd] = 0U;
    c_set(ck, cv, rd, val);
    if ((int)rd == vm->base_reg) vm->mode = 0;
}

static int reg_dead_after(const uint32_t *irs, uint32_t nops, uint32_t start_idx, uint32_t reg)
{
    if (!reg)
        return 1;
    for (uint32_t j = start_idx; j < nops; j++) {
        uint32_t ir = irs[j];
        uint32_t op = ir & 0x7fU;
        uint32_t rd = (ir >> 7) & 0x1fU;
        uint32_t rs1 = (ir >> 15) & 0x1fU;
        uint32_t rs2 = (ir >> 20) & 0x1fU;
        uint32_t f3 = (ir >> 12) & 7U;
        uint32_t f7 = ir >> 25;
        if (op == 0x37U || op == 0x17U) {
            if (rd == reg) return 1;
            continue;
        }
        if (op == 0x13U || op == 0x1bU) {
            if (rs1 == reg) return 0;
            if (rd == reg) return 1;
            continue;
        }
        if (op == 0x33U || op == 0x3bU) {
            if (op == 0x33U && f7 == 1U && f3 >= 4U)
                return 0;
            if (rs1 == reg || rs2 == reg) return 0;
            if (rd == reg) return 1;
            continue;
        }
        return 0;
    }
    return 0;
}

static void emit_fp_fs_check(struct mvpu_jit_state *js, struct emit_buf *e,
    const struct rcache *rc, uint8_t *fs_state, uint32_t pc_lo, uint32_t done)
{
    if (*fs_state != 0U)
        return;
    jit_e_lw(e, R_A0, R_S0, 0x208);
    jit_e_srli(e, R_A0, R_A0, 13U);
    jit_e_andi(e, R_A0, R_A0, 3);
    jit_e_c_bnez6(e, R_A0);
    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
    jit_record_miss(js, e, rc, pc_lo, done);
    *fs_state = 1U;
}

static void emit_fp_fs_dirty(struct emit_buf *e, uint8_t *fs_state)
{
    if (*fs_state >= 2U)
        return;
    jit_e_lw(e, R_A0, R_S0, 0x208);
    jit_e_lui(e, R_A1, 6U);
    jit_e_or(e, R_A0, R_A0, R_A1);
    jit_e_sw(e, R_S0, R_A0, 0x208);
    *fs_state = 2U;
}

static int emit_one_op(struct mvpu_jit_state *js, struct emit_buf *e, struct rcache *rc, struct vl_memo *vm,
    uint8_t *hi_k, const uint8_t *hi_dead, uint32_t *ck, uint64_t *cv, uint8_t *fs_state,
    struct side_exit *sides, int *nsides, int as_side,
    const uint32_t *irs, const uint32_t *ilens, const uint32_t *pcs, uint32_t nops, uint32_t op_idx,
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

    if (rd && (op == 0x33U || op == 0x3bU)) {
        int ck1 = ((*ck >> rs1) & 1U) != 0U;
        int ck2 = ((*ck >> rs2) & 1U) != 0U;
        if (op == 0x33U && (f7 == 0U || f7 == 0x20U || (f7 == 1U && f3 == 0U))) {
            if (ck1 && ck2) {
                uint64_t a = cv[rs1], b = cv[rs2], r = 0ULL;
                if (f7 == 1U) r = a * b;
                else if (f3 == 0U) r = (f7 & 0x20U) ? (a - b) : (a + b);
                else if (f3 == 1U) r = a << (b & 63U);
                else if (f3 == 2U) r = ((int64_t)a < (int64_t)b) ? 1ULL : 0ULL;
                else if (f3 == 3U) r = (a < b) ? 1ULL : 0ULL;
                else if (f3 == 4U) r = a ^ b;
                else if (f3 == 5U) r = (f7 & 0x20U) ? (uint64_t)((int64_t)a >> (b & 63U)) : (a >> (b & 63U));
                else if (f3 == 6U) r = a | b;
                else r = a & b;
                emit_const64(e, rc, hi_k, vm, ck, cv, rd, r, (int)hi_dead[op_idx]);
                return 0;
            }
            if (f7 == 1U && f3 == 0U) {
                int cks = ck2 ? 2 : (ck1 ? 1 : 0);
                if (cks) {
                    uint64_t c = (cks == 2) ? cv[rs2] : cv[rs1];
                    uint32_t other = (cks == 2) ? rs1 : rs2;
                    if (c == 0ULL) {
                        emit_const64(e, rc, hi_k, vm, ck, cv, rd, 0ULL, (int)hi_dead[op_idx]);
                        return 0;
                    }
                    if (c == 1ULL) {
                        op = 0x13U; f3 = 0U; rs1 = other;
                        ir = 0x13U | (rd << 7) | (other << 15);
                    } else if ((c & (c - 1ULL)) == 0ULL) {
                        uint32_t sh = ctz64_u32(c);
                        op = 0x13U; f3 = 1U; rs1 = other;
                        ir = 0x13U | (rd << 7) | (1U << 12) | (other << 15) | (sh << 20);
                    }
                }
            } else if (f7 == 0U || f7 == 0x20U) {
                if (f3 == 7U && ((ck1 && cv[rs1] == 0ULL) || (ck2 && cv[rs2] == 0ULL))) {
                    emit_const64(e, rc, hi_k, vm, ck, cv, rd, 0ULL, (int)hi_dead[op_idx]);
                    return 0;
                }
                if (f3 == 6U && ((ck1 && cv[rs1] == ~0ULL) || (ck2 && cv[rs2] == ~0ULL))) {
                    emit_const64(e, rc, hi_k, vm, ck, cv, rd, ~0ULL, (int)hi_dead[op_idx]);
                    return 0;
                }
                if (f3 == 0U && f7 == 0U) {
                    if (ck2 && (int64_t)cv[rs2] >= -2048 && (int64_t)cv[rs2] <= 2047) {
                        op = 0x13U;
                        ir = 0x13U | (rd << 7) | (rs1 << 15) | (((uint32_t)cv[rs2] & 0xfffU) << 20);
                    } else if (ck1 && (int64_t)cv[rs1] >= -2048 && (int64_t)cv[rs1] <= 2047) {
                        uint32_t imm = (uint32_t)cv[rs1] & 0xfffU;
                        op = 0x13U; rs1 = rs2;
                        ir = 0x13U | (rd << 7) | (rs2 << 15) | (imm << 20);
                    }
                } else if (f3 == 0U && f7 == 0x20U) {
                    if (ck2 && (int64_t)cv[rs2] >= -2047 && (int64_t)cv[rs2] <= 2048) {
                        uint32_t imm = (uint32_t)(-(int64_t)cv[rs2]) & 0xfffU;
                        op = 0x13U; f7 = 0U;
                        ir = 0x13U | (rd << 7) | (rs1 << 15) | (imm << 20);
                    }
                } else if (f7 == 0U && (f3 == 4U || f3 == 6U || f3 == 7U)) {
                    if (ck2 && (int64_t)cv[rs2] >= -2048 && (int64_t)cv[rs2] <= 2047) {
                        op = 0x13U;
                        ir = 0x13U | (rd << 7) | (f3 << 12) | (rs1 << 15) | (((uint32_t)cv[rs2] & 0xfffU) << 20);
                    } else if (ck1 && (int64_t)cv[rs1] >= -2048 && (int64_t)cv[rs1] <= 2047) {
                        uint32_t imm = (uint32_t)cv[rs1] & 0xfffU;
                        op = 0x13U; rs1 = rs2;
                        ir = 0x13U | (rd << 7) | (f3 << 12) | (rs2 << 15) | (imm << 20);
                    }
                } else if ((f3 == 1U || f3 == 5U) && ck2) {
                    uint32_t sh = (uint32_t)cv[rs2] & 63U;
                    op = 0x13U;
                    ir = 0x13U | (rd << 7) | (f3 << 12) | (rs1 << 15) | (sh << 20) | ((f7 & 0x20U) << 25);
                } else if (f7 == 0U && (f3 == 2U || f3 == 3U) && ck2 &&
                    (int64_t)cv[rs2] >= -2048 && (int64_t)cv[rs2] <= 2047) {
                    op = 0x13U;
                    ir = 0x13U | (rd << 7) | (f3 << 12) | (rs1 << 15) | (((uint32_t)cv[rs2] & 0xfffU) << 20);
                }
            }
        } else if (op == 0x3bU && (f7 == 0U || f7 == 0x20U || (f7 == 1U && f3 == 0U))) {
            if (ck1 && ck2) {
                uint32_t a = (uint32_t)cv[rs1], b = (uint32_t)cv[rs2], r = 0U;
                if (f7 == 1U) r = a * b;
                else if (f3 == 0U) r = (f7 & 0x20U) ? (a - b) : (a + b);
                else if (f3 == 1U) r = a << (b & 31U);
                else r = (f7 & 0x20U) ? (uint32_t)((int32_t)a >> (b & 31U)) : (a >> (b & 31U));
                emit_const64(e, rc, hi_k, vm, ck, cv, rd, (uint64_t)(int64_t)(int32_t)r, (int)hi_dead[op_idx]);
                return 0;
            }
            if (f7 == 1U && f3 == 0U) {
                int cks = ck2 ? 2 : (ck1 ? 1 : 0);
                if (cks) {
                    uint32_t c = (uint32_t)((cks == 2) ? cv[rs2] : cv[rs1]);
                    uint32_t other = (cks == 2) ? rs1 : rs2;
                    if (c == 0U) {
                        emit_const64(e, rc, hi_k, vm, ck, cv, rd, 0ULL, (int)hi_dead[op_idx]);
                        return 0;
                    }
                    if (c == 1U) {
                        op = 0x1bU; f3 = 0U; rs1 = other;
                        ir = 0x1bU | (rd << 7) | (other << 15);
                    } else if ((c & (c - 1U)) == 0U) {
                        uint32_t sh = ctz64_u32((uint64_t)c);
                        op = 0x1bU; f3 = 1U; rs1 = other;
                        ir = 0x1bU | (rd << 7) | (1U << 12) | (other << 15) | (sh << 20);
                    }
                }
            } else if (f3 == 0U && f7 == 0U) {
                if (ck2 && (int32_t)cv[rs2] >= -2048 && (int32_t)cv[rs2] <= 2047) {
                    op = 0x1bU;
                    ir = 0x1bU | (rd << 7) | (rs1 << 15) | (((uint32_t)cv[rs2] & 0xfffU) << 20);
                } else if (ck1 && (int32_t)cv[rs1] >= -2048 && (int32_t)cv[rs1] <= 2047) {
                    uint32_t imm = (uint32_t)cv[rs1] & 0xfffU;
                    op = 0x1bU; rs1 = rs2;
                    ir = 0x1bU | (rd << 7) | (rs2 << 15) | (imm << 20);
                }
            } else if (f3 == 0U && f7 == 0x20U) {
                if (ck2 && (int32_t)cv[rs2] >= -2047 && (int32_t)cv[rs2] <= 2048) {
                    uint32_t imm = (uint32_t)(-(int32_t)cv[rs2]) & 0xfffU;
                    op = 0x1bU; f7 = 0U;
                    ir = 0x1bU | (rd << 7) | (rs1 << 15) | (imm << 20);
                }
            } else if ((f3 == 1U || f3 == 5U) && ck2) {
                uint32_t sh = (uint32_t)cv[rs2] & 31U;
                op = 0x1bU;
                ir = 0x1bU | (rd << 7) | (f3 << 12) | (rs1 << 15) | (sh << 20) | ((f7 & 0x20U) << 25);
            }
        }
    }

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
                c_clr(ck, rd);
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
                c_clr(ck, rd);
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
                c_clr(ck, rd);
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
                c_clr(ck, rd);
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
            return 0;
        }
        if (f3 == 1U) { // csrw sstatus, rs1 (rd==0)
            *fs_state = 0U;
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
            *fs_state = 0U;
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
                c_clr(ck, rd);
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
            vm->checked_lo = 0;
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
                c_clr(ck, rd);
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
                c_clr(ck, rd);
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
        vm->checked_lo = 0;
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
                c_clr(ck, rd);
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
                c_clr(ck, rd);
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
                    uint64_t val = (nop == 0x1bU) ?
                        (uint64_t)(int64_t)(int32_t)(lo + (uint32_t)nimm) :
                        (uint64_t)((int64_t)(int32_t)lo + (int64_t)nimm);
                    emit_const64(e, rc, hi_k, vm, ck, cv, rd, val, (int)hi_dead[op_idx + 1U]);
                    return 1;
                }
                if (nop == 0x03U && ((nir >> 7) & 0x1fU) == rd && ((nir >> 15) & 0x1fU) == rd) {
                    int32_t limm = (int32_t)nir >> 20;
                    uint32_t nf3 = (nir >> 12) & 7U;
                    uint32_t sz = 1U << (nf3 & 3U);
                    int use_ua = (is_user && sz > 1U && rd != 2U);
                    uint64_t va = (uint64_t)((int64_t)(int32_t)lo + (int64_t)limm);
                    jit_e_li32(e, R_T0, (uint32_t)va);
                    jit_e_li32(e, R_T1, (uint32_t)(va >> 32));
                    if (use_ua) {
                        uint32_t vl_off = (sz == 8U) ? MVPU64_JIT_VL_LD_D_OFF :
                            (sz == 4U) ? MVPU64_JIT_VL_LD_W_OFF :
                            (nf3 == 1U) ? MVPU64_JIT_VL_LD_H_OFF : MVPU64_JIT_VL_LD_HU_OFF;
                        jit_emit_jal_off(e, R_A2, vl_off);
                        jit_record_miss(js, e, rc, cur_pc, done_so_far);
                    } else {
                        emit_vl_check(js, e, rc, MVPU64_JIT_VL_DR_ADDR, sz, cur_pc, done_so_far);
                    }
                    vm->mode = 0;
                    int fhd = (int)hi_dead[op_idx + 1U];
                    int dlo = R_A0, dhi = R_A1, dslot = -1;
                    int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                    if (use_ua) {
                        if (sz == 8U) {
                            jit_e_lw(e, R_A0, R_A5, 0);
                            jit_e_lw(e, R_A1, R_A5, 4);
                        } else if (sz == 4U) {
                            jit_e_lw(e, R_A0, R_A5, 0);
                        } else if (nf3 == 1U) {
                            jit_e_lh(e, R_A0, R_A5, 0);
                        } else {
                            jit_e_lhu(e, R_A0, R_A5, 0);
                        }
                        if (fhd) {
                            if (dl) {
                                jit_e_mv(e, dlo, R_A0);
                                if (dslot >= 0) rc->dirty[dslot] = 1;
                            } else {
                                jit_e_store_x32(e, rc, (int)rd, R_A0);
                            }
                            hi_k[rd] = 0U;
                        } else if (sz == 8U) {
                            if (dl) {
                                jit_e_mv(e, dlo, R_A0);
                                jit_e_mv(e, dhi, R_A1);
                                if (dslot >= 0) rc->dirty[dslot] = 1;
                            } else {
                                jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                            }
                            hi_k[rd] = 0U;
                        } else {
                            int dlo32 = R_A0, dslot32 = -1;
                            if (!dl && jit_reg_live32(rc, (int)rd, &dlo32, &dslot32) &&
                                dslot32 >= 0 && rc->mode[dslot32] == RC_S32) {
                                jit_e_mv(e, dlo32, R_A0);
                                rc->dirty[dslot32] = 1;
                            } else if (dl) {
                                jit_e_mv(e, dlo, R_A0);
                                if (nf3 == 1U || nf3 == 2U) jit_e_srai(e, dhi, dlo, 31U);
                                else jit_e_mv(e, dhi, R_ZERO);
                                if (dslot >= 0) rc->dirty[dslot] = 1;
                            } else if (nf3 == 1U || nf3 == 2U) {
                                jit_e_srai(e, R_A1, R_A0, 31U);
                                jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                            } else {
                                jit_e_store_x64(e, rc, (int)rd, R_A0, R_ZERO);
                            }
                            if (nf3 == 1U || nf3 == 2U) hi_k[rd] = HI_S;
                            else if (nf3 == 5U) hi_k[rd] = HI_Z | HI_S;
                            else hi_k[rd] = HI_Z;
                        }
                    } else {
                        int dlo32 = R_A0, dslot32 = -1;
                        int dl32 = (!dl && jit_reg_live32(rc, (int)rd, &dlo32, &dslot32) &&
                            dslot32 >= 0 && rc->mode[dslot32] == RC_S32);
                        if (fhd || dl32) {
                            int dst = dl ? dlo : (dl32 ? dlo32 : R_A0);
                            if (sz == 8U || sz == 4U) jit_e_lw(e, dst, R_A5, 0);
                            else if (sz == 2U) {
                                if (nf3 == 1U) jit_e_lh(e, dst, R_A5, 0);
                                else jit_e_lhu(e, dst, R_A5, 0);
                            } else {
                                if (nf3 == 0U) jit_e_lb(e, dst, R_A5, 0);
                                else jit_e_lbu(e, dst, R_A5, 0);
                            }
                            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                            else if (dl32) { rc->dirty[dslot32] = 1; }
                            else jit_e_store_x32(e, rc, (int)rd, dst);
                            hi_k[rd] = fhd ? 0U : ((nf3 <= 2U) ? HI_S : (HI_Z | HI_S));
                        } else {
                            if (sz == 8U) {
                                jit_e_lw(e, dlo, R_A5, 0);
                                jit_e_lw(e, dhi, R_A5, 4);
                            } else if (sz == 4U) {
                                jit_e_lw(e, dlo, R_A5, 0);
                                if (nf3 == 2U) jit_e_srai(e, dhi, dlo, 31U);
                                else jit_e_mv(e, dhi, R_ZERO);
                            } else if (sz == 2U) {
                                if (nf3 == 1U) { jit_e_lh(e, dlo, R_A5, 0); jit_e_srai(e, dhi, dlo, 31U); }
                                else { jit_e_lhu(e, dlo, R_A5, 0); jit_e_mv(e, dhi, R_ZERO); }
                            } else {
                                if (nf3 == 0U) { jit_e_lb(e, dlo, R_A5, 0); jit_e_srai(e, dhi, dlo, 31U); }
                                else { jit_e_lbu(e, dlo, R_A5, 0); jit_e_mv(e, dhi, R_ZERO); }
                            }
                            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                            else jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                            if (nf3 <= 2U) hi_k[rd] = HI_S;
                            else if (nf3 == 4U || nf3 == 5U) hi_k[rd] = HI_Z | HI_S;
                            else if (nf3 == 6U) hi_k[rd] = HI_Z;
                            else hi_k[rd] = 0U;
                        }
                    }
                    c_clr(ck, rd);
                    return 1;
                }
            }
            emit_const64(e, rc, hi_k, vm, ck, cv, rd, (uint64_t)(int64_t)(int32_t)lo, (int)hi_dead[op_idx]);
        }
        return 0;
    }
    case 0x17U: {
        int32_t uimm = (int32_t)(ir & 0xfffff000U);
        if (rd) {
            if (op_idx + 1U < nops) {
                uint32_t nir = irs[op_idx + 1U];
                uint32_t nop = nir & 0x7fU;
                if (nop == 0x67U && ((nir >> 12) & 7U) == 0U &&
                    ((nir >> 15) & 0x1fU) == rd &&
                    (((nir >> 7) & 0x1fU) == rd || ((nir >> 7) & 0x1fU) == 0U)) {
                    uint32_t jrd = (nir >> 7) & 0x1fU;
                    int32_t jimm = (int32_t)nir >> 20;
                    uint32_t ret_pc = pcs[op_idx + 1U] + ilens[op_idx + 1U];
                    if (is_user) {
                        int64_t d64 = ((int64_t)(cur_pc & 0xfffU) + (int64_t)uimm + (int64_t)jimm) & ~1LL;
                        if (d64 >= -2147483648LL && d64 <= 2147483647LL) {
                            int dlo = R_A0, dhi = R_A1, dslot = -1;
                            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                            if (jrd == rd) {
                                jit_e_u_pc_add(e, (int32_t)(ret_pc - (start_pc & ~0xfffU)), dlo, dhi);
                                if (rd == 1U && ((ret_pc ^ start_pc) & ~0xfffU) == 0U)
                                    js->last_ret_pc = ret_pc;
                            } else {
                                jit_e_u_pc_add(e, (int32_t)(cur_pc & 0xfffU) + uimm, dlo, dhi);
                            }
                            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                            else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
                            if (d64 >= 0 && d64 < 4096) {
                                jit_e_chain_const(js, e, rc, 0, 1, start_pc,
                                    (start_pc & ~0xfffU) + (uint32_t)d64, done_so_far + 2U);
                            } else {
                                jit_e_u_pc_add(e, (int32_t)d64, R_T0, R_T1);
                                jit_e_chain_reg(e, rc, R_T0, R_T1, done_so_far + 2U);
                            }
                            *is_term = 1;
                            return 1;
                        }
                    } else {
                        uint64_t tgt64 = ((0xffffffff00000000ULL | (uint64_t)cur_pc) +
                            (uint64_t)(int64_t)uimm + (uint64_t)(int64_t)jimm) & ~1ULL;
                        if ((tgt64 >> 32) == 0xffffffffULL) {
                            int dlo = R_A0, dhi = R_A1, dslot = -1;
                            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                            if (jrd == rd) {
                                jit_e_li32(e, dlo, ret_pc);
                                jit_e_addi(e, dhi, R_ZERO, -1);
                                if (rd == 1U)
                                    js->last_ret_pc = ret_pc;
                            } else {
                                uint64_t aval = (0xffffffff00000000ULL | (uint64_t)cur_pc) +
                                    (uint64_t)(int64_t)uimm;
                                jit_e_li32(e, dlo, (uint32_t)aval);
                                jit_e_li32(e, dhi, (uint32_t)(aval >> 32));
                            }
                            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                            else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
                            jit_e_chain_const(js, e, rc, 0, 0, start_pc, (uint32_t)tgt64, done_so_far + 2U);
                            *is_term = 1;
                            return 1;
                        }
                    }
                }
                if (nop == 0x03U && ((nir >> 7) & 0x1fU) == rd && ((nir >> 15) & 0x1fU) == rd) {
                    int32_t limm = (int32_t)nir >> 20;
                    uint32_t nf3 = (nir >> 12) & 7U;
                    uint32_t sz = 1U << (nf3 & 3U);
                    int use_ua = (is_user && sz > 1U && rd != 2U);
                    int can_fuse = 0;
                    int64_t d64 = 0;
                    uint64_t kval = 0;
                    if (is_user) {
                        d64 = (int64_t)(cur_pc & 0xfffU) + (int64_t)uimm + (int64_t)limm;
                        can_fuse = (d64 >= -2147483648LL && d64 <= 2147483647LL);
                    } else {
                        kval = (0xffffffff00000000ULL | (uint64_t)cur_pc) +
                            (uint64_t)(int64_t)uimm + (uint64_t)(int64_t)limm;
                        can_fuse = 1;
                    }
                    if (can_fuse) {
                        if (is_user) {
                            jit_e_u_pc_add(e, (int32_t)d64, R_T0, R_T1);
                        } else {
                            jit_e_li32(e, R_T0, (uint32_t)kval);
                            jit_e_li32(e, R_T1, (uint32_t)(kval >> 32));
                        }
                        if (use_ua) {
                            uint32_t vl_off = (sz == 8U) ? MVPU64_JIT_VL_LD_D_OFF :
                                (sz == 4U) ? MVPU64_JIT_VL_LD_W_OFF :
                                (nf3 == 1U) ? MVPU64_JIT_VL_LD_H_OFF : MVPU64_JIT_VL_LD_HU_OFF;
                            jit_emit_jal_off(e, R_A2, vl_off);
                            jit_record_miss(js, e, rc, cur_pc, done_so_far);
                        } else {
                            emit_vl_check(js, e, rc, MVPU64_JIT_VL_DR_ADDR, sz, cur_pc, done_so_far);
                        }
                        vm->mode = 0;
                        int fhd = (int)hi_dead[op_idx + 1U];
                        int dlo = R_A0, dhi = R_A1, dslot = -1;
                        int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                        if (use_ua) {
                            if (sz == 8U) {
                                jit_e_lw(e, R_A0, R_A5, 0);
                                jit_e_lw(e, R_A1, R_A5, 4);
                            } else if (sz == 4U) {
                                jit_e_lw(e, R_A0, R_A5, 0);
                            } else if (nf3 == 1U) {
                                jit_e_lh(e, R_A0, R_A5, 0);
                            } else {
                                jit_e_lhu(e, R_A0, R_A5, 0);
                            }
                            if (fhd) {
                                if (dl) {
                                    jit_e_mv(e, dlo, R_A0);
                                    if (dslot >= 0) rc->dirty[dslot] = 1;
                                } else {
                                    jit_e_store_x32(e, rc, (int)rd, R_A0);
                                }
                                hi_k[rd] = 0U;
                            } else {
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
                                    if (nf3 == 1U || nf3 == 2U) jit_e_srai(e, dhi, dlo, 31U);
                                    else jit_e_mv(e, dhi, R_ZERO);
                                    if (dslot >= 0) rc->dirty[dslot] = 1;
                                } else {
                                    if (nf3 == 1U || nf3 == 2U) {
                                        jit_e_srai(e, R_A1, R_A0, 31U);
                                        jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                                    } else {
                                        jit_e_store_x64(e, rc, (int)rd, R_A0, R_ZERO);
                                    }
                                }
                                if (nf3 == 1U || nf3 == 2U) hi_k[rd] = HI_S;
                                else if (nf3 == 5U) hi_k[rd] = HI_Z | HI_S;
                                else if (nf3 == 6U) hi_k[rd] = HI_Z;
                                else hi_k[rd] = 0U;
                            }
                        } else {
                            if (fhd) {
                                if (sz == 8U || sz == 4U) jit_e_lw(e, dlo, R_A5, 0);
                                else if (sz == 2U) {
                                    if (nf3 == 1U) jit_e_lh(e, dlo, R_A5, 0);
                                    else jit_e_lhu(e, dlo, R_A5, 0);
                                } else {
                                    if (nf3 == 0U) jit_e_lb(e, dlo, R_A5, 0);
                                    else jit_e_lbu(e, dlo, R_A5, 0);
                                }
                                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                                else jit_e_store_x32(e, rc, (int)rd, dlo);
                                hi_k[rd] = 0U;
                            } else {
                                if (sz == 8U) {
                                    jit_e_lw(e, dlo, R_A5, 0);
                                    jit_e_lw(e, dhi, R_A5, 4);
                                } else if (sz == 4U) {
                                    jit_e_lw(e, dlo, R_A5, 0);
                                    if (nf3 == 2U) jit_e_srai(e, dhi, dlo, 31U);
                                    else jit_e_mv(e, dhi, R_ZERO);
                                } else if (sz == 2U) {
                                    if (nf3 == 1U) { jit_e_lh(e, dlo, R_A5, 0); jit_e_srai(e, dhi, dlo, 31U); }
                                    else { jit_e_lhu(e, dlo, R_A5, 0); jit_e_mv(e, dhi, R_ZERO); }
                                } else {
                                    if (nf3 == 0U) { jit_e_lb(e, dlo, R_A5, 0); jit_e_srai(e, dhi, dlo, 31U); }
                                    else { jit_e_lbu(e, dlo, R_A5, 0); jit_e_mv(e, dhi, R_ZERO); }
                                }
                                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                                else jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                                if (nf3 == 0U || nf3 == 1U || nf3 == 2U) hi_k[rd] = HI_S;
                                else if (nf3 == 4U || nf3 == 5U) hi_k[rd] = HI_Z | HI_S;
                                else if (nf3 == 6U) hi_k[rd] = HI_Z;
                                else hi_k[rd] = 0U;
                            }
                        }
                        c_clr(ck, rd);
                        return 1;
                    }
                }
                if (nop == 0x13U && ((nir >> 12) & 7U) == 0U &&
                    ((nir >> 7) & 0x1fU) == rd && ((nir >> 15) & 0x1fU) == rd) {
                    int32_t nimm = (int32_t)nir >> 20;
                    int hd = (int)hi_dead[op_idx + 1U];
                    if (is_user) {
                        int64_t d64 = (int64_t)(cur_pc & 0xfffU) + (int64_t)uimm + (int64_t)nimm;
                        if (d64 >= -2147483648LL && d64 <= 2147483647LL) {
                            int dlo = R_A0, dhi = R_A1, dslot = -1;
                            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                            if (hd) {
                                jit_e_u_pc_add_lo(e, (int32_t)d64, dlo);
                                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                                else jit_e_store_x32(e, rc, (int)rd, dlo);
                            } else {
                                jit_e_u_pc_add(e, (int32_t)d64, dlo, dhi);
                                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                                else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
                            }
                            hi_k[rd] = 0U;
                            c_clr(ck, rd);
                            if ((int)rd == vm->base_reg) vm->mode = 0;
                            return 1;
                        }
                    } else {
                        uint64_t val = (0xffffffff00000000ULL | (uint64_t)cur_pc) +
                            (uint64_t)(int64_t)uimm + (uint64_t)(int64_t)nimm;
                        emit_const64(e, rc, hi_k, vm, ck, cv, rd, val, hd);
                        return 1;
                    }
                }
            }
            int hd = (int)hi_dead[op_idx];
            if (is_user) {
                int dlo = R_A0, dhi = R_A1, dslot = -1;
                int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                int32_t delta = (int32_t)(cur_pc & 0xfffU) + uimm;
                if (hd) {
                    jit_e_u_pc_add_lo(e, delta, dlo);
                    if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                    else jit_e_store_x32(e, rc, (int)rd, dlo);
                } else {
                    jit_e_u_pc_add(e, delta, dlo, dhi);
                    if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                    else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
                }
                hi_k[rd] = 0U;
                c_clr(ck, rd);
                if ((int)rd == vm->base_reg) vm->mode = 0;
            } else {
                uint64_t aval = (0xffffffff00000000ULL | (uint64_t)cur_pc) + (uint64_t)(int64_t)uimm;
                emit_const64(e, rc, hi_k, vm, ck, cv, rd, aval, hd);
            }
        }
        return 0;
    }
    case 0x13U: {
        int32_t imm = (int32_t)ir >> 20;
        if (!rd) return 0;
        int hd = (int)hi_dead[op_idx];
        int vm_step = (f3 == 0U && rd == rs1 && vm->mode != 0 && (int)rd == vm->base_reg &&
            vm->base_imm - imm >= -2048 && vm->base_imm - imm <= 2047);
        int32_t saved_base_imm = vm->base_imm;
        int saved_vm_mode = vm->mode;
        if ((*ck >> rs1) & 1U) {
            uint64_t a = cv[rs1];
            if (f3 == 0U && imm == 0) {
                if (rd == rs1)
                    return 0;
                uint32_t vlo = (uint32_t)a, vhi = (uint32_t)(a >> 32);
                int tiny = (vlo == 0U || ((int32_t)vlo >= -32 && (int32_t)vlo <= 31)) &&
                    (vhi == 0U || vhi == 0xffffffffU || vhi == vlo);
                int slo, shi, sslot;
                if (!tiny && jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                    int dlo = R_A0, dhi = R_A1, dslot = -1;
                    int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                    if (hd) {
                        if (dl) { jit_e_mv(e, dlo, slo); if (dslot >= 0) rc->dirty[dslot] = 1; }
                        else jit_e_store_x32(e, rc, (int)rd, slo);
                        hi_k[rd] = 0U;
                    } else {
                        if (dl) {
                            jit_e_mv(e, dlo, slo);
                            jit_e_mv(e, dhi, shi);
                            if (dslot >= 0) rc->dirty[dslot] = 1;
                        } else {
                            jit_e_store_x64(e, rc, (int)rd, slo, shi);
                        }
                        hi_k[rd] = hi_k[rs1];
                    }
                    c_set(ck, cv, rd, a);
                    if ((int)rd == vm->base_reg) vm->mode = 0;
                    return 0;
                }
                emit_const64(e, rc, hi_k, vm, ck, cv, rd, a, hd);
                return 0;
            }
            if (f3 == 1U) {
                uint32_t sh = (uint32_t)imm & 0x3fU;
                uint64_t val = a << sh;
                if (sh >= 32U && op_idx + 1U < nops) {
                    uint32_t nir = irs[op_idx + 1U];
                    if ((nir & 0x7fU) == 0x13U && ((nir >> 12) & 7U) == 5U &&
                        ((nir >> 7) & 0x1fU) == rd && ((nir >> 15) & 0x1fU) == rd) {
                        uint32_t m = ((uint32_t)nir >> 20) & 0x3fU;
                        if (m >= 32U) {
                            int arith = (nir & 0x40000000U) != 0U;
                            uint64_t fval = arith ? (uint64_t)((int64_t)val >> m) : (val >> m);
                            emit_const64(e, rc, hi_k, vm, ck, cv, rd, fval, (int)hi_dead[op_idx + 1U]);
                            return 1;
                        }
                    }
                }
                emit_const64(e, rc, hi_k, vm, ck, cv, rd, val, hd);
                return 0;
            }
            uint64_t val = 0ULL;
            if (f3 == 0U) val = a + (uint64_t)(int64_t)imm;
            else if (f3 == 2U) val = ((int64_t)a < (int64_t)imm) ? 1ULL : 0ULL;
            else if (f3 == 3U) val = (a < (uint64_t)(int64_t)imm) ? 1ULL : 0ULL;
            else if (f3 == 4U) val = a ^ (uint64_t)(int64_t)imm;
            else if (f3 == 6U) val = a | (uint64_t)(int64_t)imm;
            else if (f3 == 7U) val = a & (uint64_t)(int64_t)imm;
            else if (f3 == 5U) {
                uint32_t sh = (uint32_t)imm & 0x3fU;
                val = (ir & 0x40000000U) ? (uint64_t)((int64_t)a >> sh) : (a >> sh);
            } else return -1;
            emit_const64(e, rc, hi_k, vm, ck, cv, rd, val, hd);
            if (vm_step) {
                vm->mode = saved_vm_mode;
                vm->base_imm = saved_base_imm - imm;
            }
            return 0;
        }
        if (f3 == 0U) {
            if (op_idx + 1U < nops && rs1 != 0U) {
                uint32_t nir = irs[op_idx + 1U];
                if ((nir & 0x7fU) == 0x03U && ((nir >> 7) & 0x1fU) == rd &&
                    ((nir >> 15) & 0x1fU) == rd) {
                    int32_t nimm = (int32_t)nir >> 20;
                    int32_t sum = imm + nimm;
                    if (sum >= -2048 && sum <= 2047) {
                        uint32_t fused_ir = (nir & 0x00007fffU) | (rs1 << 15) |
                            (((uint32_t)sum & 0xfffU) << 20);
                        int dummy_term = 0;
                        int r = emit_one_op(js, e, rc, vm, hi_k, hi_dead, ck, cv, fs_state,
                            sides, nsides, 0, irs, ilens, pcs, nops, op_idx + 1U,
                            start_pc, loop_off, cur_pc, fused_ir, ilen, done_so_far, &dummy_term);
                        if (r < 0)
                            return r;
                        return 1;
                    }
                }
            }
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            if (imm == 0) {
                if (rd != rs1) {
                    int slo = R_A0, shi = R_A1, sslot = -1;
                    int sl = jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot);
                    if (hd) {
                        int dlo32 = dlo, dslot32 = dslot, dl32 = dl;
                        int slo32 = slo, sslot32 = sslot, sl32 = sl;
                        if (!dl32) dl32 = jit_reg_live32(rc, (int)rd, &dlo32, &dslot32);
                        if (!sl32) sl32 = jit_reg_live32(rc, (int)rs1, &slo32, &sslot32);
                        if (dl32) {
                            if (sl32) jit_e_mv(e, dlo32, slo32);
                            else jit_e_lw(e, dlo32, R_S0, (int)rs1 * 8);
                            if (dslot32 >= 0) rc->dirty[dslot32] = 1;
                        } else if (sl32) {
                            jit_e_sw(e, R_S0, slo32, (int)rd * 8);
                        } else {
                            jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                            jit_e_sw(e, R_S0, R_A0, (int)rd * 8);
                        }
                        hi_k[rd] = 0U;
                    } else {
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
                    c_clr(ck, rd);
                    if ((int)rd == vm->base_reg) vm->mode = 0;
                }
            } else {
                int slo = R_A0, shi = R_A1, sslot = -1;
                int sl = jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot);
                if (hd) {
                    int dlo32 = dlo, dslot32 = dslot, dl32 = dl;
                    int slo32 = slo, sslot32 = sslot, sl32 = sl;
                    if (!dl32) dl32 = jit_reg_live32(rc, (int)rd, &dlo32, &dslot32);
                    if (!sl32) sl32 = jit_reg_live32(rc, (int)rs1, &slo32, &sslot32);
                    if (!sl32) { slo32 = R_A0; jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8); }
                    jit_e_addi(e, dl32 ? dlo32 : R_A0, slo32, imm);
                    if (dl32) { if (dslot32 >= 0) rc->dirty[dslot32] = 1; }
                    else jit_e_store_x32(e, rc, (int)rd, R_A0);
                    hi_k[rd] = 0U;
                } else {
                    int tlo = (dlo != slo) ? dlo : R_A2;
                    if (imm > 0 && (hi_k[rs1] & HI_Z)) {
                        if (!sl) jit_e_load_x32(e, rc, (int)rs1, R_A0);
                        jit_e_addi(e, tlo, slo, imm);
                        jit_e_sltu(e, dhi, tlo, slo);
                    } else if ((imm < 0 && (hi_k[rs1] & HI_Z)) || (imm > 0 && (hi_k[rs1] & HI_N1))) {
                        if (!sl) jit_e_load_x32(e, rc, (int)rs1, R_A0);
                        jit_e_addi(e, tlo, slo, imm);
                        jit_e_sltu(e, dhi, tlo, slo);
                        jit_e_addi(e, dhi, dhi, -1);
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
                c_clr(ck, rd);
                if (vm_step) vm->base_imm = saved_base_imm - imm;
                else if ((int)rd == vm->base_reg) vm->mode = 0;
            }
            return 0;
        } else if (f3 == 2U || f3 == 3U) {
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            if (f3 == 2U && imm == 0) {
                int slo = R_A0, shi = R_A1, sslot = -1;
                if (!jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                    if (rs1 == 0U) { slo = R_ZERO; shi = R_ZERO; }
                    else if (hi_k[rs1] & HI_S) jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                    else jit_e_lw(e, R_A1, R_S0, (int)rs1 * 8 + 4);
                }
                jit_e_srli(e, dlo, (hi_k[rs1] & HI_S) ? slo : shi, 31U);
            } else if (f3 == 2U && imm < 0 && (hi_k[rs1] & HI_Z)) {
                jit_e_mv(e, dlo, R_ZERO);
            } else if ((f3 == 2U && imm >= 0 && (hi_k[rs1] & HI_N1)) ||
                (f3 == 3U && imm < 0 && (hi_k[rs1] & HI_Z))) {
                jit_e_addi(e, dlo, R_ZERO, 1);
            } else if (f3 == 2U && (hi_k[rs1] & HI_S)) {
                int slo = R_A0, shi = R_A1, sslot = -1;
                if (!jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                    if (rs1 == 0U) slo = R_ZERO;
                    else jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                }
                jit_e_slti(e, dlo, slo, imm);
            } else if ((f3 == 2U && imm >= 0 && (hi_k[rs1] & HI_Z)) ||
                (f3 == 3U && ((hi_k[rs1] & HI_S) || (imm >= 0 && (hi_k[rs1] & HI_Z))))) {
                int slo = R_A0, shi = R_A1, sslot = -1;
                if (!jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                    if (rs1 == 0U) slo = R_ZERO;
                    else jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                }
                jit_e_sltiu(e, dlo, slo, imm);
            } else if (f3 == 3U && imm == 1) {
                int slo = R_A0, shi = R_A1, sslot = -1;
                if (!jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                    if (rs1 == 0U) { slo = R_ZERO; shi = R_ZERO; }
                    else jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
                }
                jit_e_or(e, dlo, slo, shi);
                jit_e_sltiu(e, dlo, dlo, 1);
            } else {
                jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                jit_e_addi(e, R_T2, R_ZERO, imm);
                if (imm >= 0) jit_e_mv(e, R_T3, R_ZERO);
                else jit_e_addi(e, R_T3, R_ZERO, -1);
                jit_e_cmp_lt64(e, f3 == 2U, dlo, R_T0, R_T1, R_T2, R_T3);
            }
            if (hd) {
                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                else jit_e_store_x32(e, rc, (int)rd, dlo);
                hi_k[rd] = 0U;
            } else {
                jit_e_mv(e, dhi, R_ZERO);
                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
                hi_k[rd] = HI_Z | HI_S;
            }
            c_clr(ck, rd);
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        } else if (f3 == 7U || f3 == 6U || f3 == 4U) {
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int slo = R_A0, shi = R_A1, sslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            int sl = jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot);
            int hi_z = (hi_k[rs1] & HI_Z) != 0U;
            int hi_s = (hi_k[rs1] & HI_S) != 0U;
            int use_srai = (!hd && !hi_z && hi_s && !sl && !((f3 == 7U && imm >= 0) || (f3 == 6U && imm < 0)));
            int need_hi = !hd && !hi_z && !use_srai && !((f3 == 7U && imm >= 0) || (f3 == 6U && imm < 0));
            if (!sl) {
                if (rs1 == 0U) { slo = R_ZERO; shi = R_ZERO; }
                else if (need_hi) jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
                else if (!jit_reg_live32(rc, (int)rs1, &slo, &sslot)) jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
            }
            int dlo32 = dlo, dslot32 = dslot, dl32 = dl;
            if (hd && !dl32) dl32 = jit_reg_live32(rc, (int)rd, &dlo32, &dslot32);
            int out_lo = hd ? (dl32 ? dlo32 : R_A0) : dlo;
            if (f3 == 7U) {
                jit_e_andi(e, out_lo, slo, imm);
                if (!hd) {
                    if (imm >= 0 || hi_z) jit_e_mv(e, dhi, R_ZERO);
                    else if (use_srai) jit_e_srai(e, dhi, out_lo, 31U);
                    else if (dhi != shi) jit_e_mv(e, dhi, shi);
                }
                hi_k[rd] = hd ? 0U : ((imm >= 0) ? (HI_Z | HI_S) : hi_k[rs1]);
            } else if (f3 == 6U) {
                jit_e_ori(e, out_lo, slo, imm);
                if (!hd) {
                    if (imm < 0) jit_e_addi(e, dhi, R_ZERO, -1);
                    else if (hi_z) jit_e_mv(e, dhi, R_ZERO);
                    else if (use_srai) jit_e_srai(e, dhi, out_lo, 31U);
                    else if (dhi != shi) jit_e_mv(e, dhi, shi);
                }
                hi_k[rd] = hd ? 0U : ((imm < 0) ? HI_N1 : hi_k[rs1]);
            } else {
                jit_e_xori(e, out_lo, slo, imm);
                if (!hd) {
                    if (hi_z) {
                        if (imm < 0) jit_e_addi(e, dhi, R_ZERO, -1);
                        else jit_e_mv(e, dhi, R_ZERO);
                    } else if (use_srai) {
                        jit_e_srai(e, dhi, out_lo, 31U);
                    } else if (imm < 0) {
                        jit_e_xori(e, dhi, shi, -1);
                    } else if (dhi != shi) {
                        jit_e_mv(e, dhi, shi);
                    }
                }
                hi_k[rd] = hd ? 0U : ((imm >= 0) ? hi_k[rs1] :
                    (hi_z ? (HI_N1 | (hi_s ? HI_S : 0U)) : (hi_s ? HI_S : 0U)));
            }
            if (hd) {
                if (dl32) { if (dslot32 >= 0) rc->dirty[dslot32] = 1; }
                else jit_e_store_x32(e, rc, (int)rd, out_lo);
            } else if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
            c_clr(ck, rd);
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
                        int fhd = (int)hi_dead[op_idx + 1U];
                        if (rd == rs1 && lsh == 0U && rsh == 0U) {
                            if (fhd) {
                                hi_k[rd] = 0U;
                                c_clr(ck, rd);
                                return 1;
                            }
                            if ((!arith && (hi_k[rs1] & HI_Z)) || (arith && (hi_k[rs1] & HI_S)))
                                return 1;
                        }
                        int dlo = R_A0, dhi = R_A1, dslot = -1;
                        int slo = R_A0, sslot = -1;
                        int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                        if (!jit_reg_live32(rc, (int)rs1, &slo, &sslot)) {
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
                        if (fhd) {
                            hi_k[rd] = 0U;
                            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                            else jit_e_store_x32(e, rc, (int)rd, dlo);
                        } else {
                            if (arith) {
                                jit_e_srai(e, dhi, dlo, 31U);
                                hi_k[rd] = HI_S;
                            } else {
                                jit_e_mv(e, dhi, R_ZERO);
                                hi_k[rd] = (rsh > 0U) ? (HI_Z | HI_S) : HI_Z;
                            }
                            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                            else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
                        }
                        c_clr(ck, rd);
                        if ((int)rd == vm->base_reg) vm->mode = 0;
                        return 1;
                    }
                }
            }
            if (sh > 0U && sh < 32U && op_idx + 1U < nops) {
                uint32_t nir = irs[op_idx + 1U];
                if ((nir & 0x7fU) == 0x33U && (nir >> 25) == 0U && ((nir >> 12) & 7U) == 0U &&
                    ((nir >> 7) & 0x1fU) == rd) {
                    uint32_t o1 = (nir >> 15) & 0x1fU;
                    uint32_t o2 = (nir >> 20) & 0x1fU;
                    uint32_t other = (o1 == rd) ? o2 : ((o2 == rd) ? o1 : 0U);
                    if (other != 0U && other != rd) {
                        int fhd = (int)hi_dead[op_idx + 1U];
                        int dlo = R_A0, dhi = R_A1, dslot = -1;
                        int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                        if (!dl) {
                            if (fhd) {
                                int dlo32 = R_A0, dslot32 = -1;
                                int dl32 = jit_reg_live32(rc, (int)rd, &dlo32, &dslot32);
                                int out_lo = dl32 ? dlo32 : R_A0;
                                int slo = R_A0, sslot = -1;
                                if (!jit_reg_live32(rc, (int)rs1, &slo, &sslot))
                                    jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                                jit_e_slli(e, R_A0, slo, sh);
                                int s2lo = R_A2, s2slot = -1;
                                if (!jit_reg_live32(rc, (int)other, &s2lo, &s2slot))
                                    jit_e_lw(e, R_A2, R_S0, (int)other * 8);
                                jit_e_add(e, out_lo, R_A0, s2lo);
                                if (dl32) { if (dslot32 >= 0) rc->dirty[dslot32] = 1; }
                                else jit_e_store_x32(e, rc, (int)rd, out_lo);
                            } else {
                                int slo = R_A0, shi = R_A1, sslot = -1;
                                int sl = jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot);
                                int hi_z = (hi_k[rs1] & HI_Z) != 0U;
                                if (!sl) {
                                    if (hi_z) {
                                        if (!jit_reg_live32(rc, (int)rs1, &slo, &sslot))
                                            jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                                    } else {
                                        jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
                                    }
                                }
                                if (hi_z) {
                                    jit_e_srli(e, R_A1, slo, 32U - sh);
                                    jit_e_slli(e, R_A0, slo, sh);
                                } else {
                                    jit_e_slli(e, R_A1, shi, sh);
                                    jit_e_srli(e, R_A2, slo, 32U - sh);
                                    jit_e_or(e, R_A1, R_A1, R_A2);
                                    jit_e_slli(e, R_A0, slo, sh);
                                }
                                int s2lo = R_A2, s2hi = R_T2, s2slot = -1;
                                int s2l = jit_reg_live(rc, (int)other, &s2lo, &s2hi, &s2slot);
                                int z2 = (hi_k[other] & HI_Z) != 0U;
                                if (!s2l) {
                                    if (z2) {
                                        if (!jit_reg_live32(rc, (int)other, &s2lo, &s2slot))
                                            jit_e_lw(e, R_A2, R_S0, (int)other * 8);
                                    } else {
                                        jit_e_load_x64(e, rc, (int)other, R_A2, R_T2);
                                    }
                                }
                                jit_e_add(e, R_T0, R_A0, s2lo);
                                jit_e_sltu(e, R_A0, R_T0, R_A0);
                                if (z2) {
                                    jit_e_add(e, R_A1, R_A1, R_A0);
                                } else {
                                    jit_e_add(e, R_A1, R_A1, s2hi);
                                    jit_e_add(e, R_A1, R_A1, R_A0);
                                }
                                jit_e_store_x64(e, rc, (int)rd, R_T0, R_A1);
                            }
                            hi_k[rd] = 0U;
                            c_clr(ck, rd);
                            if ((int)rd == vm->base_reg) vm->mode = 0;
                            return 1;
                        }
                    }
                }
            }
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int slo = R_A0, shi = R_A1, sslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            if (hd) {
                int dlo32 = dlo, dslot32 = dslot, dl32 = dl;
                if (!dl32) dl32 = jit_reg_live32(rc, (int)rd, &dlo32, &dslot32);
                int out_lo = dl32 ? dlo32 : R_A0;
                if (sh >= 32U) {
                    jit_e_mv(e, out_lo, R_ZERO);
                } else {
                    if (!jit_reg_live32(rc, (int)rs1, &slo, &sslot)) {
                        if (rs1 == 0U) slo = R_ZERO;
                        else jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                    }
                    if (sh == 0U) {
                        if (out_lo != slo) jit_e_mv(e, out_lo, slo);
                    } else {
                        jit_e_slli(e, out_lo, slo, sh);
                    }
                }
                hi_k[rd] = 0U;
                c_clr(ck, rd);
                if (dl32) { if (dslot32 >= 0) rc->dirty[dslot32] = 1; }
                else jit_e_store_x32(e, rc, (int)rd, out_lo);
                if ((int)rd == vm->base_reg) vm->mode = 0;
                return 0;
            }
            int sl = jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot);
            int hi_z = (hi_k[rs1] & HI_Z) != 0U;
            if (!sl) {
                if (rs1 == 0U) { slo = R_ZERO; shi = R_ZERO; }
                else if (sh >= 32U || hi_z) {
                    if (!jit_reg_live32(rc, (int)rs1, &slo, &sslot))
                        jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                } else jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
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
            c_clr(ck, rd);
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
                if (!hd) {
                    if (hi_z && !arith) jit_e_mv(e, dhi, R_ZERO);
                    else if (dhi != shi) jit_e_mv(e, dhi, shi);
                }
            } else if (sh < 32U) {
                if (hi_z && !arith) {
                    jit_e_srli(e, dlo, slo, sh);
                    if (!hd) jit_e_mv(e, dhi, R_ZERO);
                } else {
                    jit_e_srli(e, dlo, slo, sh);
                    jit_e_slli(e, R_A2, shi, 32U - sh);
                    jit_e_or(e, dlo, dlo, R_A2);
                    if (!hd) {
                        if (arith) jit_e_srai(e, dhi, shi, sh);
                        else jit_e_srli(e, dhi, shi, sh);
                    }
                }
            } else if (arith) {
                jit_e_srai(e, dlo, shi, sh - 32U);
                if (!hd) jit_e_srai(e, dhi, shi, 31U);
            } else {
                jit_e_srli(e, dlo, shi, sh - 32U);
                if (!hd) jit_e_mv(e, dhi, R_ZERO);
            }
            if (hd) {
                hi_k[rd] = 0U;
                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                else jit_e_store_x32(e, rc, (int)rd, dlo);
            } else {
                if (sh == 0U) hi_k[rd] = hi_k[rs1];
                else if (sh >= 32U) hi_k[rd] = arith ? HI_S : ((sh > 32U) ? (HI_Z | HI_S) : HI_Z);
                else if (hi_z && !arith) hi_k[rd] = HI_Z | HI_S;
                else hi_k[rd] = 0U;
                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
            }
            c_clr(ck, rd);
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        } else {
            return -1;
        }
    }
    case 0x1bU: {
        int32_t imm = (int32_t)ir >> 20;
        if (!rd) return 0;
        int hd = (int)hi_dead[op_idx];
        if ((*ck >> rs1) & 1U) {
            uint32_t a32 = (uint32_t)cv[rs1], r32 = 0U;
            if (f3 == 0U) r32 = a32 + (uint32_t)imm;
            else if (f3 == 1U) r32 = a32 << ((uint32_t)imm & 31U);
            else if (f3 == 5U) {
                uint32_t sh = (uint32_t)imm & 31U;
                r32 = (ir & 0x40000000U) ? (uint32_t)((int32_t)a32 >> sh) : (a32 >> sh);
            } else return -1;
            emit_const64(e, rc, hi_k, vm, ck, cv, rd, (uint64_t)(int64_t)(int32_t)r32, hd);
            return 0;
        }
        if ((f3 == 1U || f3 == 5U) && !(ir & 0x40000000U)) {
            uint32_t sh = (uint32_t)imm & 31U;
            if (sh > 0U && op_idx + 2U < nops && rd != rs1) {
                uint32_t ir1 = irs[op_idx + 1U];
                uint32_t ir2 = irs[op_idx + 2U];
                uint32_t rd1 = (ir1 >> 7) & 0x1fU;
                uint32_t f3_1 = (ir1 >> 12) & 7U;
                uint32_t rs1_1 = (ir1 >> 15) & 0x1fU;
                uint32_t sh1 = (ir1 >> 20) & 31U;
                if ((ir1 & 0x7fU) == 0x1bU && !(ir1 & 0x40000000U) &&
                    rd1 != 0U && rd1 != rd && rs1_1 == rs1 &&
                    ((f3 == 1U && f3_1 == 5U) || (f3 == 5U && f3_1 == 1U)) &&
                    sh + sh1 == 32U &&
                    (ir2 & 0x7fU) == 0x33U && (ir2 >> 25) == 0U && ((ir2 >> 12) & 7U) == 6U) {
                    uint32_t rd2 = (ir2 >> 7) & 0x1fU;
                    uint32_t o1 = (ir2 >> 15) & 0x1fU;
                    uint32_t o2 = (ir2 >> 20) & 0x1fU;
                    if (rd2 != 0U && ((o1 == rd && o2 == rd1) || (o1 == rd1 && o2 == rd)) &&
                        (rd2 == rd || rd2 == rd1)) {
                        uint32_t dead_r = (rd2 == rd) ? rd1 : rd;
                        if (reg_dead_after(irs, nops, op_idx + 3U, dead_r)) {
                            uint32_t lsh = (f3 == 1U) ? sh : sh1;
                            uint32_t rsh = 32U - lsh;
                            int fhd = (int)hi_dead[op_idx + 2U];
                            int slo = R_A0, sslot = -1;
                            if (!jit_reg_live32(rc, (int)rs1, &slo, &sslot))
                                jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                            int dlo = R_A0, dhi = R_A1, dslot = -1;
                            int dl = jit_reg_live(rc, (int)rd2, &dlo, &dhi, &dslot);
                            int dlo32 = dlo, dslot32 = dslot, dl32 = dl;
                            if (!dl32) dl32 = jit_reg_live32(rc, (int)rd2, &dlo32, &dslot32);
                            int is_s32 = (!dl && dl32 && dslot32 >= 0 && rc->mode[dslot32] == RC_S32);
                            int out_lo = (dl || is_s32 || (fhd && dl32)) ? dlo32 : R_A0;
                            jit_e_srli(e, R_A2, slo, rsh);
                            jit_e_slli(e, out_lo, slo, lsh);
                            jit_e_or(e, out_lo, out_lo, R_A2);
                            if (fhd || is_s32) {
                                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                                else if (dl32) { if (dslot32 >= 0) rc->dirty[dslot32] = 1; }
                                else jit_e_store_x32(e, rc, (int)rd2, out_lo);
                                hi_k[rd2] = fhd ? 0U : HI_S;
                            } else {
                                jit_e_srai(e, dhi, out_lo, 31U);
                                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                                else jit_e_store_x64(e, rc, (int)rd2, out_lo, dhi);
                                hi_k[rd2] = HI_S;
                            }
                            c_clr(ck, rd2);
                            c_clr(ck, dead_r);
                            hi_k[dead_r] = 0U;
                            if ((int)rd2 == vm->base_reg || (int)dead_r == vm->base_reg) vm->mode = 0;
                            return 2;
                        }
                    }
                }
            }
            if (sh > 0U && op_idx + 1U < nops) {
                uint32_t nir = irs[op_idx + 1U];
                uint32_t nf3 = (nir >> 12) & 7U;
                if ((nir & 0x7fU) == 0x33U && (nir >> 25) == 0U &&
                    (nf3 == 6U || nf3 == 4U) && ((nir >> 7) & 0x1fU) == rd) {
                    uint32_t o1 = (nir >> 15) & 0x1fU;
                    uint32_t o2 = (nir >> 20) & 0x1fU;
                    uint32_t other = (o1 == rd) ? o2 : ((o2 == rd) ? o1 : 0U);
                    if (other != 0U && other != rd) {
                        int fhd = (int)hi_dead[op_idx + 1U];
                        int is_sr = (f3 == 5U);
                        int o_hi_z = (hi_k[other] & HI_Z) != 0U;
                        int o_hi_s = (hi_k[other] & HI_S) != 0U;
                        if (fhd || is_sr || o_hi_s) {
                            int slo = R_A0, sslot = -1;
                            if (!jit_reg_live32(rc, (int)rs1, &slo, &sslot))
                                jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                            if (is_sr) jit_e_srli(e, R_A0, slo, sh);
                            else jit_e_slli(e, R_A0, slo, sh);
                            int s2lo = R_A2, s2hi = R_T2, s2slot = -1;
                            int need_o_hi = (!fhd && is_sr && !o_hi_z);
                            int s2l = jit_reg_live(rc, (int)other, &s2lo, &s2hi, &s2slot);
                            if (!s2l) {
                                if (need_o_hi) jit_e_load_x64(e, rc, (int)other, R_A2, R_T2);
                                else if (!jit_reg_live32(rc, (int)other, &s2lo, &s2slot))
                                    jit_e_lw(e, R_A2, R_S0, (int)other * 8);
                            }
                            int dlo = R_A0, dhi = R_A1, dslot = -1;
                            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
                            int dlo32 = dlo, dslot32 = dslot, dl32 = dl;
                            if (!dl32) dl32 = jit_reg_live32(rc, (int)rd, &dlo32, &dslot32);
                            int out_lo = (dl || (fhd && dl32)) ? dlo32 : R_A0;
                            if (nf3 == 6U) jit_e_or(e, out_lo, R_A0, s2lo);
                            else jit_e_xor(e, out_lo, R_A0, s2lo);
                            if (fhd) {
                                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                                else if (dl32) { if (dslot32 >= 0) rc->dirty[dslot32] = 1; }
                                else jit_e_store_x32(e, rc, (int)rd, out_lo);
                                hi_k[rd] = 0U;
                            } else {
                                if (is_sr) {
                                    if (o_hi_z) jit_e_mv(e, dhi, R_ZERO);
                                    else if (dhi != s2hi) jit_e_mv(e, dhi, s2hi);
                                    hi_k[rd] = o_hi_z ? ((o_hi_s) ? (HI_Z | HI_S) : HI_Z) : (o_hi_s ? HI_S : 0U);
                                } else {
                                    jit_e_srai(e, dhi, out_lo, 31U);
                                    hi_k[rd] = HI_S;
                                }
                                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                                else jit_e_store_x64(e, rc, (int)rd, out_lo, dhi);
                            }
                            c_clr(ck, rd);
                            if ((int)rd == vm->base_reg) vm->mode = 0;
                            return 1;
                        }
                    }
                }
            }
        }
        if (f3 == 0U && imm == 0 && rd == rs1) {
            if (hd) {
                hi_k[rd] = 0U;
                c_clr(ck, rd);
                return 0;
            }
            if (hi_k[rs1] & HI_S)
                return 0;
        }
        int dlo = R_A0, dhi = R_A1, dslot = -1;
        int slo = R_A0, sslot = -1;
        int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
        int dlo32 = dlo, dslot32 = dslot, dl32 = dl;
        if (!dl32) dl32 = jit_reg_live32(rc, (int)rd, &dlo32, &dslot32);
        int is_s32 = (!dl && dl32 && dslot32 >= 0 && rc->mode[dslot32] == RC_S32);
        int out_lo = (dl || is_s32 || (hd && dl32)) ? dlo32 : R_A0;
        if (!jit_reg_live32(rc, (int)rs1, &slo, &sslot)) {
            if (rs1 == 0U) slo = R_ZERO;
            else jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
        }
        int srl_pos = (f3 == 5U && !(ir & 0x40000000U) && ((imm & 31) > 0));
        if (f3 == 0U) jit_e_addi(e, out_lo, slo, imm);
        else if (f3 == 1U) jit_e_slli(e, out_lo, slo, (uint32_t)imm & 31U);
        else if (f3 == 5U) {
            if (ir & 0x40000000U) jit_e_srai(e, out_lo, slo, (uint32_t)imm & 31U);
            else jit_e_srli(e, out_lo, slo, (uint32_t)imm & 31U);
        } else return -1;
        if (hd || is_s32) {
            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else if (dl32) { if (dslot32 >= 0) rc->dirty[dslot32] = 1; }
            else jit_e_store_x32(e, rc, (int)rd, out_lo);
            hi_k[rd] = hd ? 0U : (srl_pos ? (HI_Z | HI_S) : HI_S);
        } else {
            if (srl_pos) jit_e_mv(e, dhi, R_ZERO);
            else jit_e_srai(e, dhi, out_lo, 31U);
            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else jit_e_store_x64(e, rc, (int)rd, out_lo, dhi);
            hi_k[rd] = srl_pos ? (HI_Z | HI_S) : HI_S;
        }
        c_clr(ck, rd);
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return 0;
    }
    case 0x33U: {
        if (!rd) return 0;
        if (f7 == 1U && f3 >= 4U) {
            if (rs2 == 0U) {
                if (f3 == 4U || f3 == 5U) {
                    emit_const64(e, rc, hi_k, vm, ck, cv, rd, ~0ULL, (int)hi_dead[op_idx]);
                } else if (rd != rs1) {
                    jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
                    jit_e_store_x64(e, rc, (int)rd, R_A0, R_A1);
                    hi_k[rd] = hi_k[rs1];
                    if ((*ck >> rs1) & 1U) c_set(ck, cv, rd, cv[rs1]);
                    else c_clr(ck, rd);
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
            c_clr(ck, rd);
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        }
        if (f7 != 1U && (f3 == 0U || f3 == 4U || f3 == 6U || f3 == 7U)) {
            int hd = (int)hi_dead[op_idx];
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int s1lo = R_A0, s1hi = R_A1, s1slot = -1;
            int s2lo = R_A2, s2hi = R_T2, s2slot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            int s1l = jit_reg_live(rc, (int)rs1, &s1lo, &s1hi, &s1slot);
            int s2l = jit_reg_live(rc, (int)rs2, &s2lo, &s2hi, &s2slot);
            if (hd) {
                int dlo32 = dlo, dslot32 = dslot, dl32 = dl;
                if (!dl32) dl32 = jit_reg_live32(rc, (int)rd, &dlo32, &dslot32);
                int out_lo = dl32 ? dlo32 : R_A0;
                if (!s1l) {
                    if (rs1 == 0U) s1lo = R_ZERO;
                    else if (!jit_reg_live32(rc, (int)rs1, &s1lo, &s1slot))
                        jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                }
                if (!s2l) {
                    if (rs2 == 0U) s2lo = R_ZERO;
                    else if (!jit_reg_live32(rc, (int)rs2, &s2lo, &s2slot))
                        jit_e_lw(e, R_A2, R_S0, (int)rs2 * 8);
                }
                if (f3 == 0U) {
                    if (f7 & 0x20U) jit_e_sub(e, out_lo, s1lo, s2lo);
                    else jit_e_add(e, out_lo, s1lo, s2lo);
                } else if (f3 == 4U) {
                    jit_e_xor(e, out_lo, s1lo, s2lo);
                } else if (f3 == 6U) {
                    jit_e_or(e, out_lo, s1lo, s2lo);
                } else {
                    jit_e_and(e, out_lo, s1lo, s2lo);
                }
                if (dl32) { if (dslot32 >= 0) rc->dirty[dslot32] = 1; }
                else jit_e_store_x32(e, rc, (int)rd, out_lo);
                hi_k[rd] = 0U;
                c_clr(ck, rd);
                if ((int)rd == vm->base_reg) vm->mode = 0;
                return 0;
            }
            int z1 = (hi_k[rs1] & HI_Z) != 0U;
            int z2 = (hi_k[rs2] & HI_Z) != 0U;
            int hi_zero_res = ((f3 == 7U) && (z1 || z2)) || ((f3 == 4U || f3 == 6U) && z1 && z2);
            int use_srai = (f3 != 0U && !hi_zero_res && (hi_k[rs1] & HI_S) && (hi_k[rs2] & HI_S) &&
                (!s1l || !s2l));
            int need_hi1 = !hi_zero_res && !use_srai && !z1;
            int need_hi2 = !hi_zero_res && !use_srai && !z2;
            if (!s1l) {
                if (rs1 == 0U) { s1lo = R_ZERO; s1hi = R_ZERO; }
                else if (need_hi1) jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
                else if (!jit_reg_live32(rc, (int)rs1, &s1lo, &s1slot)) jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
            }
            if (!s2l) {
                if (rs2 == 0U) { s2lo = R_ZERO; s2hi = R_ZERO; }
                else if (need_hi2) jit_e_load_x64(e, rc, (int)rs2, R_A2, R_T2);
                else if (!jit_reg_live32(rc, (int)rs2, &s2lo, &s2slot)) jit_e_lw(e, R_A2, R_S0, (int)rs2 * 8);
            }
            if (f3 == 0U) {
                if (f7 & 0x20U) {
                    jit_e_sltu(e, R_T0, s1lo, s2lo);
                    jit_e_sub(e, dlo, s1lo, s2lo);
                    if (z1 && z2) {
                        jit_e_sub(e, dhi, R_ZERO, R_T0);
                    } else if (z2) {
                        jit_e_sub(e, dhi, s1hi, R_T0);
                    } else if (z1) {
                        jit_e_sub(e, dhi, R_ZERO, s2hi);
                        jit_e_sub(e, dhi, dhi, R_T0);
                    } else {
                        jit_e_sub(e, dhi, s1hi, s2hi);
                        jit_e_sub(e, dhi, dhi, R_T0);
                    }
                } else if (z1 && z2) {
                    int tlo = (dlo != s1lo && dlo != s2lo) ? dlo : R_T0;
                    jit_e_add(e, tlo, s1lo, s2lo);
                    jit_e_sltu(e, dhi, tlo, s1lo);
                    if (tlo != dlo) jit_e_mv(e, dlo, tlo);
                } else {
                    int tlo = (dlo != s1lo && dlo != s2lo) ? dlo : R_T0;
                    jit_e_add(e, tlo, s1lo, s2lo);
                    jit_e_sltu(e, R_T1, tlo, s1lo);
                    if (z1) {
                        jit_e_add(e, dhi, s2hi, R_T1);
                    } else if (z2) {
                        jit_e_add(e, dhi, s1hi, R_T1);
                    } else {
                        jit_e_add(e, dhi, s1hi, s2hi);
                        jit_e_add(e, dhi, dhi, R_T1);
                    }
                    if (tlo != dlo) jit_e_mv(e, dlo, tlo);
                }
            } else if (f3 == 4U) {
                jit_e_xor(e, dlo, s1lo, s2lo);
                if (hi_zero_res) jit_e_mv(e, dhi, R_ZERO);
                else if (use_srai) jit_e_srai(e, dhi, dlo, 31U);
                else if (z1) { if (dhi != s2hi) jit_e_mv(e, dhi, s2hi); }
                else if (z2) { if (dhi != s1hi) jit_e_mv(e, dhi, s1hi); }
                else jit_e_xor(e, dhi, s1hi, s2hi);
            } else if (f3 == 6U) {
                jit_e_or(e, dlo, s1lo, s2lo);
                if (hi_zero_res) jit_e_mv(e, dhi, R_ZERO);
                else if (use_srai) jit_e_srai(e, dhi, dlo, 31U);
                else if (z1) { if (dhi != s2hi) jit_e_mv(e, dhi, s2hi); }
                else if (z2) { if (dhi != s1hi) jit_e_mv(e, dhi, s1hi); }
                else jit_e_or(e, dhi, s1hi, s2hi);
            } else {
                jit_e_and(e, dlo, s1lo, s2lo);
                if (hi_zero_res) jit_e_mv(e, dhi, R_ZERO);
                else if (use_srai) jit_e_srai(e, dhi, dlo, 31U);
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
            c_clr(ck, rd);
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        }
        if (f7 != 1U && (f3 == 2U || f3 == 3U)) {
            int hd = (int)hi_dead[op_idx];
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            uint8_t hk = hi_k[rs1] & hi_k[rs2];
            if (f3 == 2U && rs2 == 0U) {
                int s1lo = R_A0, s1hi = R_A1, s1slot = -1;
                if (!jit_reg_live(rc, (int)rs1, &s1lo, &s1hi, &s1slot)) {
                    if (rs1 == 0U) { s1lo = R_ZERO; s1hi = R_ZERO; }
                    else if (hi_k[rs1] & HI_S) jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                    else jit_e_lw(e, R_A1, R_S0, (int)rs1 * 8 + 4);
                }
                jit_e_srli(e, dlo, (hi_k[rs1] & HI_S) ? s1lo : s1hi, 31U);
            } else if (f3 == 3U && rs1 == 0U && !(hk)) {
                int s2lo = R_A0, s2hi = R_A1, s2slot = -1;
                if (!jit_reg_live(rc, (int)rs2, &s2lo, &s2hi, &s2slot)) {
                    if (rs2 == 0U) { s2lo = R_ZERO; s2hi = R_ZERO; }
                    else jit_e_load_x64(e, rc, (int)rs2, R_A0, R_A1);
                }
                jit_e_or(e, dlo, s2lo, s2hi);
                jit_e_sltu(e, dlo, R_ZERO, dlo);
            } else if (f3 == 2U && (hk & (HI_S | HI_Z))) {
                int s1lo = R_A0, s1hi = R_A1, s1slot = -1;
                int s2lo = R_A2, s2hi = R_T2, s2slot = -1;
                if (!jit_reg_live(rc, (int)rs1, &s1lo, &s1hi, &s1slot)) {
                    if (rs1 == 0U) s1lo = R_ZERO;
                    else jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                }
                if (!jit_reg_live(rc, (int)rs2, &s2lo, &s2hi, &s2slot)) {
                    if (rs2 == 0U) s2lo = R_ZERO;
                    else jit_e_lw(e, R_A2, R_S0, (int)rs2 * 8);
                }
                if (hk & HI_S) jit_e_slt(e, dlo, s1lo, s2lo);
                else jit_e_sltu(e, dlo, s1lo, s2lo);
            } else if (f3 == 3U && hk) {
                int s1lo = R_A0, s1hi = R_A1, s1slot = -1;
                int s2lo = R_A2, s2hi = R_T2, s2slot = -1;
                if (!jit_reg_live(rc, (int)rs1, &s1lo, &s1hi, &s1slot)) {
                    if (rs1 == 0U) s1lo = R_ZERO;
                    else jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                }
                if (!jit_reg_live(rc, (int)rs2, &s2lo, &s2hi, &s2slot)) {
                    if (rs2 == 0U) s2lo = R_ZERO;
                    else jit_e_lw(e, R_A2, R_S0, (int)rs2 * 8);
                }
                jit_e_sltu(e, dlo, s1lo, s2lo);
            } else {
                jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                jit_e_load_x64(e, rc, (int)rs2, R_T2, R_T3);
                jit_e_cmp_lt64(e, f3 == 2U, dlo, R_T0, R_T1, R_T2, R_T3);
            }
            if (hd) {
                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                else jit_e_store_x32(e, rc, (int)rd, dlo);
                hi_k[rd] = 0U;
            } else {
                jit_e_mv(e, dhi, R_ZERO);
                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
                hi_k[rd] = HI_Z | HI_S;
            }
            c_clr(ck, rd);
            if ((int)rd == vm->base_reg) vm->mode = 0;
            return 0;
        }
        if (f7 == 1U && f3 == 0U) {
            int hd = (int)hi_dead[op_idx];
            if (hd) {
                int dlo = R_A0, dslot = -1;
                int s1lo = R_A0, s1slot = -1;
                int s2lo = R_A2, s2slot = -1;
                int dl = jit_reg_live32(rc, (int)rd, &dlo, &dslot);
                if (!jit_reg_live32(rc, (int)rs1, &s1lo, &s1slot)) {
                    if (rs1 == 0U) s1lo = R_ZERO;
                    else jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                }
                if (!jit_reg_live32(rc, (int)rs2, &s2lo, &s2slot)) {
                    if (rs2 == 0U) s2lo = R_ZERO;
                    else jit_e_lw(e, R_A2, R_S0, (int)rs2 * 8);
                }
                jit_e_mul(e, dlo, s1lo, s2lo);
                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                else jit_e_store_x32(e, rc, (int)rd, dlo);
                hi_k[rd] = 0U;
                c_clr(ck, rd);
                if ((int)rd == vm->base_reg) vm->mode = 0;
                return 0;
            }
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
            c_clr(ck, rd);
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
            c_clr(ck, rd);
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
                c_clr(ck, rd);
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
        c_clr(ck, rd);
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return 0;
    }
    case 0x3bU: {
        if (!rd) return 0;
        int hd = (int)hi_dead[op_idx];
        int dlo = R_A0, dhi = R_A1, dslot = -1;
        int s1lo = R_A0, s1slot = -1;
        int s2lo = R_A2, s2slot = -1;
        int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
        int dlo32 = dlo, dslot32 = dslot, dl32 = dl;
        if (!dl32) dl32 = jit_reg_live32(rc, (int)rd, &dlo32, &dslot32);
        int is_s32 = (!dl && dl32 && dslot32 >= 0 && rc->mode[dslot32] == RC_S32);
        int out_lo = (dl || is_s32 || (hd && dl32)) ? dlo32 : R_A0;
        if (!jit_reg_live32(rc, (int)rs1, &s1lo, &s1slot)) {
            if (rs1 == 0U) s1lo = R_ZERO;
            else jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
        }
        if (!jit_reg_live32(rc, (int)rs2, &s2lo, &s2slot)) {
            if (rs2 == 0U) s2lo = R_ZERO;
            else jit_e_lw(e, R_A2, R_S0, (int)rs2 * 8);
        }
        if (f7 == 1U) {
            if (f3 == 0U) jit_e_mul(e, out_lo, s1lo, s2lo);
            else if (f3 == 4U) jit_e_div(e, out_lo, s1lo, s2lo);
            else if (f3 == 5U) jit_e_divu(e, out_lo, s1lo, s2lo);
            else if (f3 == 6U) jit_e_rem(e, out_lo, s1lo, s2lo);
            else if (f3 == 7U) jit_e_remu(e, out_lo, s1lo, s2lo);
            else return -1;
        } else if (f3 == 0U) {
            if (f7 & 0x20U) jit_e_sub(e, out_lo, s1lo, s2lo);
            else jit_e_add(e, out_lo, s1lo, s2lo);
        } else if (f3 == 1U) jit_e_sll(e, out_lo, s1lo, s2lo);
        else if (f3 == 5U) {
            if (f7 & 0x20U) jit_e_sra(e, out_lo, s1lo, s2lo);
            else jit_e_srl(e, out_lo, s1lo, s2lo);
        } else return -1;
        if (hd || is_s32) {
            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else if (dl32) { if (dslot32 >= 0) rc->dirty[dslot32] = 1; }
            else jit_e_store_x32(e, rc, (int)rd, out_lo);
            hi_k[rd] = hd ? 0U : HI_S;
        } else {
            jit_e_srai(e, dhi, out_lo, 31U);
            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else jit_e_store_x64(e, rc, (int)rd, out_lo, dhi);
            hi_k[rd] = HI_S;
        }
        c_clr(ck, rd);
        if ((int)rd == vm->base_reg) vm->mode = 0;
        return 0;
    }
    case 0x03U: {
        int32_t imm = (int32_t)ir >> 20;
        uint32_t sz = 1U << (f3 & 3U);
        uint32_t need_al = (sz >= 4U) ? 4U : sz;
        int use_ua = (is_user && sz > 1U && rs1 != 2U);
        int ptr_reg = R_A5;
        int32_t ptr_off = 0;
        int32_t delta = imm - vm->base_imm;
        int memo_ok = (vm->mode != 0 && vm->base_reg == (int)rs1 && delta >= -255 && delta <= 255);
        if (memo_ok && use_ua && sz >= 4U && ((delta & 3) == 0))
            use_ua = 0;
        int in_chk = (delta >= vm->checked_lo && delta + (int32_t)sz <= (int32_t)vm->checked_hi);
        int can_rebase = (!in_chk && (!rc->self_loop || rs1 == 2U) &&
            (use_ua || sz == 1U || ((delta & (int32_t)(need_al - 1U)) == 0)) &&
            ((delta > 0 && (uint32_t)delta + sz <= 256U) ||
            (delta < 0 && delta >= -255 && delta + (int32_t)sz <= (int32_t)vm->checked_hi)));
        if (memo_ok && use_ua && sz != 2U && !can_rebase &&
            (delta < 0 || delta > 120 || (delta & 3) != 0))
            memo_ok = 0;
        if (memo_ok) {
            if (in_chk) {
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= need_al && ((delta & (int32_t)(need_al - 1U)) == 0))) {
                    if ((delta & (int32_t)(need_al - 1U)) == 0) {
                        jit_e_andi(e, R_A0, R_A4, (int32_t)(need_al - 1U));
                        vm->aligned_sz = need_al;
                    } else {
                        jit_e_addi(e, R_A7, R_A4, delta);
                        jit_e_andi(e, R_A0, R_A7, (int32_t)(need_al - 1U));
                    }
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
                ptr_off = delta;
            } else if (can_rebase) {
                if (!use_ua && sz > 1U && vm->aligned_sz < need_al) {
                    jit_e_andi(e, R_A0, R_A4, (int32_t)(need_al - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                    vm->aligned_sz = need_al;
                }
                emit_vl_rebase(js, e, rc, vm, MVPU64_JIT_VL_DR_ADDR, sz, rs1, imm, delta, use_ua, ck, cv, cur_pc, done_so_far);
                ptr_off = 0;
            } else if (delta > 0 && (uint32_t)delta + sz <= 256U) {
                uint32_t end = vl_lookahead_max(irs, nops, op_idx, 0, (int)rs1, vm->base_imm, (uint32_t)delta + sz);
                jit_e_sltiu(e, R_A0, R_A4, (int32_t)(257U - end));
                jit_e_c_bnez6(e, R_A0);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                vm->checked_hi = end;
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= need_al && ((delta & (int32_t)(need_al - 1U)) == 0))) {
                    if ((delta & (int32_t)(need_al - 1U)) == 0) {
                        jit_e_andi(e, R_A0, R_A4, (int32_t)(need_al - 1U));
                        vm->aligned_sz = need_al;
                    } else {
                        jit_e_addi(e, R_A7, R_A4, delta);
                        jit_e_andi(e, R_A0, R_A7, (int32_t)(need_al - 1U));
                    }
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
                ptr_off = delta;
            } else if (delta < 0 && delta >= -255 && delta + (int32_t)sz <= (int32_t)vm->checked_hi) {
                int32_t lo_d = vl_lookahead_min(irs, nops, op_idx, 0, (int)rs1, vm->base_imm, delta, vm->checked_hi);
                jit_e_sltiu(e, R_A0, R_A4, -lo_d);
                jit_e_c_beqz6(e, R_A0);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                vm->checked_lo = lo_d;
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= need_al && ((delta & (int32_t)(need_al - 1U)) == 0))) {
                    if ((delta & (int32_t)(need_al - 1U)) == 0) {
                        jit_e_andi(e, R_A0, R_A4, (int32_t)(need_al - 1U));
                        vm->aligned_sz = need_al;
                    } else {
                        jit_e_addi(e, R_A7, R_A4, delta);
                        jit_e_andi(e, R_A0, R_A7, (int32_t)(need_al - 1U));
                    }
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
                ptr_off = delta;
            } else {
                jit_e_addi(e, R_A7, R_A4, delta);
                jit_e_sltiu(e, R_A0, R_A7, (int32_t)(257U - sz));
                jit_e_c_bnez6(e, R_A0);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= need_al && ((delta & (int32_t)(need_al - 1U)) == 0))) {
                    jit_e_andi(e, R_A0, R_A7, (int32_t)(need_al - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
                ptr_off = delta;
            }
            if (use_ua) {
                uint32_t amask = (sz == 2U) ? 1U : 3U;
                if (((uint32_t)ptr_off & amask) == 0U) {
                    jit_e_andi(e, R_A0, R_A4, (int32_t)amask);
                } else {
                    jit_e_addi(e, R_A0, R_A4, ptr_off);
                    jit_e_andi(e, R_A0, R_A0, (int32_t)amask);
                }
                jit_e_c_beqz(e, R_A0, (ptr_off == 0) ? 8 : 10);
                if (ptr_off == 0) jit_e_mv(e, R_A6, R_A5);
                else jit_e_addi(e, R_A6, R_A5, ptr_off);
                uint32_t ua_off = (sz == 8U) ? MVPU64_JIT_UA_RD_D_OFF :
                    (sz == 4U) ? MVPU64_JIT_UA_RD_W_OFF :
                    (f3 == 1U) ? MVPU64_JIT_UA_RD_H_OFF : MVPU64_JIT_UA_RD_HU_OFF;
                jit_emit_jal_off(e, R_A2, ua_off);
            }
        } else {
            int slo, shi, sslot;
            if (!((*ck >> rs1) & 1U) && imm != 0 && rs1 != 0U &&
                !jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                uint32_t ua_code = use_ua ? ((sz == 8U) ? 4U : (sz == 4U) ? 3U :
                    (f3 == 1U) ? 2U : 1U) : 0U;
                emit_vl_xcheck(js, e, rc, MVPU64_JIT_VL_DR_ADDR, rs1, imm, ua_code, sz, cur_pc, done_so_far);
                vm->mode = 1;
                vm->base_reg = (int)rs1;
                vm->base_imm = imm;
                vm->aligned_sz = use_ua ? 1U : sz;
                vm->checked_hi = sz;
                vm->checked_lo = 0;
            } else {
                if ((*ck >> rs1) & 1U) {
                    uint64_t va = cv[rs1] + (uint64_t)(int64_t)imm;
                    jit_e_li32(e, R_T0, (uint32_t)va);
                    jit_e_li32(e, R_T1, (uint32_t)(va >> 32));
                } else if (imm != 0 && jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                    jit_e_addi(e, R_T0, slo, imm);
                    jit_e_sltu(e, R_A0, R_T0, slo);
                    if (imm > 0) jit_e_add(e, R_T1, shi, R_A0);
                    else { jit_e_addi(e, R_T1, shi, -1); jit_e_add(e, R_T1, R_T1, R_A0); }
                } else {
                    jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                    if (imm != 0) {
                        jit_e_addi(e, R_T0, R_ZERO, imm);
                        if (imm >= 0) jit_e_mv(e, R_T1, R_ZERO);
                        else jit_e_addi(e, R_T1, R_ZERO, -1);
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
                    vm->checked_lo = 0;
                } else {
                    emit_vl_check(js, e, rc, MVPU64_JIT_VL_DR_ADDR, sz, cur_pc, done_so_far);
                    vm->mode = 1;
                    vm->base_reg = (int)rs1;
                    vm->base_imm = imm;
                    vm->aligned_sz = sz;
                    vm->checked_hi = sz;
                    vm->checked_lo = 0;
                }
            }
        }
        int hd = (int)hi_dead[op_idx];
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
                int dlo32 = dlo, dslot32 = dslot, dl32 = dl;
                if (!dl32) dl32 = jit_reg_live32(rc, (int)rd, &dlo32, &dslot32);
                int is_s32 = (!dl && dl32 && dslot32 >= 0 && rc->mode[dslot32] == RC_S32);
                if (hd || is_s32) {
                    if (dl) {
                        jit_e_mv(e, dlo, R_A0);
                        if (dslot >= 0) rc->dirty[dslot] = 1;
                    } else if (dl32) {
                        jit_e_mv(e, dlo32, R_A0);
                        if (dslot32 >= 0) rc->dirty[dslot32] = 1;
                    } else {
                        jit_e_store_x32(e, rc, (int)rd, R_A0);
                    }
                    if (hd) hi_k[rd] = 0U;
                    else if (f3 == 1U || f3 == 2U) hi_k[rd] = HI_S;
                    else if (f3 == 5U) hi_k[rd] = HI_Z | HI_S;
                    else hi_k[rd] = HI_Z;
                } else {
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
                }
                c_clr(ck, rd);
                if ((int)rd == vm->base_reg) vm->mode = 0;
            }
            return 0;
        }
        if (rd) {
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            int dlo32 = dlo, dslot32 = dslot, dl32 = dl;
            if (!dl32) dl32 = jit_reg_live32(rc, (int)rd, &dlo32, &dslot32);
            int is_s32 = (!dl && dl32 && dslot32 >= 0 && rc->mode[dslot32] == RC_S32);
            if (hd || is_s32) {
                int dst = (dl || dl32) ? dlo32 : R_A0;
                if (sz == 8U || sz == 4U) jit_e_lw(e, dst, ptr_reg, ptr_off);
                else if (sz == 2U) {
                    if (f3 == 1U) jit_e_lh(e, dst, ptr_reg, ptr_off);
                    else jit_e_lhu(e, dst, ptr_reg, ptr_off);
                } else {
                    if (f3 == 0U) jit_e_lb(e, dst, ptr_reg, ptr_off);
                    else jit_e_lbu(e, dst, ptr_reg, ptr_off);
                }
                if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
                else if (dl32) { if (dslot32 >= 0) rc->dirty[dslot32] = 1; }
                else jit_e_store_x32(e, rc, (int)rd, dst);
                if (hd) hi_k[rd] = 0U;
                else if (f3 <= 2U) hi_k[rd] = HI_S;
                else hi_k[rd] = HI_Z | HI_S;
            } else {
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
            }
            c_clr(ck, rd);
            if ((int)rd == vm->base_reg) vm->mode = 0;
        }
        return 0;
    }
    case 0x23U: {
        int32_t imm = (int32_t)(((ir >> 7) & 0x1fU) | ((ir & 0xfe000000U) >> 20));
        if (imm & 0x800) imm |= (int32_t)0xfffff000U;
        uint32_t sz = 1U << (f3 & 3U);
        uint32_t need_al = (sz >= 4U) ? 4U : sz;
        int use_ua = (is_user && sz > 1U && rs1 != 2U);
        int ptr_reg = R_A5;
        int32_t ptr_off = 0;
        int32_t delta = imm - vm->base_imm;
        int memo_ok = (vm->mode == 2 && vm->base_reg == (int)rs1 && delta >= -255 && delta <= 255);
        if (memo_ok && use_ua && sz >= 4U && ((delta & 3) == 0))
            use_ua = 0;
        int in_chk = (delta >= vm->checked_lo && delta + (int32_t)sz <= (int32_t)vm->checked_hi);
        int can_rebase = (!in_chk && (!rc->self_loop || rs1 == 2U) &&
            (use_ua || sz == 1U || ((delta & (int32_t)(need_al - 1U)) == 0)) &&
            ((delta > 0 && (uint32_t)delta + sz <= 256U) ||
            (delta < 0 && delta >= -255 && delta + (int32_t)sz <= (int32_t)vm->checked_hi)));
        if (memo_ok && use_ua && sz != 2U && !can_rebase &&
            (delta < 0 || delta > 120 || (delta & 3) != 0))
            memo_ok = 0;
        if (memo_ok) {
            if (in_chk) {
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= need_al && ((delta & (int32_t)(need_al - 1U)) == 0))) {
                    if ((delta & (int32_t)(need_al - 1U)) == 0) {
                        jit_e_andi(e, R_A0, R_A4, (int32_t)(need_al - 1U));
                        vm->aligned_sz = need_al;
                    } else {
                        jit_e_addi(e, R_A7, R_A4, delta);
                        jit_e_andi(e, R_A0, R_A7, (int32_t)(need_al - 1U));
                    }
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
                ptr_off = delta;
            } else if (can_rebase) {
                if (!use_ua && sz > 1U && vm->aligned_sz < need_al) {
                    jit_e_andi(e, R_A0, R_A4, (int32_t)(need_al - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                    vm->aligned_sz = need_al;
                }
                emit_vl_rebase(js, e, rc, vm, MVPU64_JIT_VL_DW_ADDR, sz, rs1, imm, delta, use_ua, ck, cv, cur_pc, done_so_far);
                ptr_off = 0;
            } else if (delta > 0 && (uint32_t)delta + sz <= 256U) {
                uint32_t end = vl_lookahead_max(irs, nops, op_idx, 1, (int)rs1, vm->base_imm, (uint32_t)delta + sz);
                jit_e_sltiu(e, R_A0, R_A4, (int32_t)(257U - end));
                jit_e_c_bnez6(e, R_A0);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                vm->checked_hi = end;
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= need_al && ((delta & (int32_t)(need_al - 1U)) == 0))) {
                    if ((delta & (int32_t)(need_al - 1U)) == 0) {
                        jit_e_andi(e, R_A0, R_A4, (int32_t)(need_al - 1U));
                        vm->aligned_sz = need_al;
                    } else {
                        jit_e_addi(e, R_A7, R_A4, delta);
                        jit_e_andi(e, R_A0, R_A7, (int32_t)(need_al - 1U));
                    }
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
                ptr_off = delta;
            } else if (delta < 0 && delta >= -255 && delta + (int32_t)sz <= (int32_t)vm->checked_hi) {
                int32_t lo_d = vl_lookahead_min(irs, nops, op_idx, 1, (int)rs1, vm->base_imm, delta, vm->checked_hi);
                jit_e_sltiu(e, R_A0, R_A4, -lo_d);
                jit_e_c_beqz6(e, R_A0);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                vm->checked_lo = lo_d;
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= need_al && ((delta & (int32_t)(need_al - 1U)) == 0))) {
                    if ((delta & (int32_t)(need_al - 1U)) == 0) {
                        jit_e_andi(e, R_A0, R_A4, (int32_t)(need_al - 1U));
                        vm->aligned_sz = need_al;
                    } else {
                        jit_e_addi(e, R_A7, R_A4, delta);
                        jit_e_andi(e, R_A0, R_A7, (int32_t)(need_al - 1U));
                    }
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
                ptr_off = delta;
            } else {
                jit_e_addi(e, R_A7, R_A4, delta);
                jit_e_sltiu(e, R_A0, R_A7, (int32_t)(257U - sz));
                jit_e_c_bnez6(e, R_A0);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                if (!use_ua && sz > 1U && !(vm->aligned_sz >= need_al && ((delta & (int32_t)(need_al - 1U)) == 0))) {
                    jit_e_andi(e, R_A0, R_A7, (int32_t)(need_al - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
                ptr_off = delta;
            }
            if (use_ua) {
                if (sz == 8U) jit_e_load_x64(e, rc, (int)rs2, R_A1, R_T2);
                else jit_e_load_x32(e, rc, (int)rs2, R_A1);
                uint32_t amask = (sz == 2U) ? 1U : 3U;
                if (((uint32_t)ptr_off & amask) == 0U) {
                    jit_e_andi(e, R_A0, R_A4, (int32_t)amask);
                } else {
                    jit_e_addi(e, R_A0, R_A4, ptr_off);
                    jit_e_andi(e, R_A0, R_A0, (int32_t)amask);
                }
                jit_e_c_beqz(e, R_A0, (ptr_off == 0) ? 8 : 10);
                if (ptr_off == 0) jit_e_mv(e, R_A6, R_A5);
                else jit_e_addi(e, R_A6, R_A5, ptr_off);
                uint32_t ua_off = (sz == 8U) ? MVPU64_JIT_UA_WR_D_OFF :
                    (sz == 4U) ? MVPU64_JIT_UA_WR_W_OFF : MVPU64_JIT_UA_WR_H_OFF;
                jit_emit_jal_off(e, R_A2, ua_off);
            }
        } else {
            int slo, shi, sslot;
            if (!((*ck >> rs1) & 1U) && imm != 0 && rs1 != 0U &&
                !jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                if (use_ua) {
                    if (sz == 8U) jit_e_load_x64(e, rc, (int)rs2, R_A1, R_T2);
                    else jit_e_load_x32(e, rc, (int)rs2, R_A1);
                }
                uint32_t ua_code = use_ua ? ((sz == 8U) ? 7U : (sz == 4U) ? 6U : 5U) : 0U;
                emit_vl_xcheck(js, e, rc, MVPU64_JIT_VL_DW_ADDR, rs1, imm, ua_code, sz, cur_pc, done_so_far);
                vm->mode = 2;
                vm->base_reg = (int)rs1;
                vm->base_imm = imm;
                vm->aligned_sz = use_ua ? 1U : sz;
                vm->checked_hi = sz;
                vm->checked_lo = 0;
            } else {
                if ((*ck >> rs1) & 1U) {
                    uint64_t va = cv[rs1] + (uint64_t)(int64_t)imm;
                    jit_e_li32(e, R_T0, (uint32_t)va);
                    jit_e_li32(e, R_T1, (uint32_t)(va >> 32));
                } else if (imm != 0 && jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                    jit_e_addi(e, R_T0, slo, imm);
                    jit_e_sltu(e, R_A0, R_T0, slo);
                    if (imm > 0) jit_e_add(e, R_T1, shi, R_A0);
                    else { jit_e_addi(e, R_T1, shi, -1); jit_e_add(e, R_T1, R_T1, R_A0); }
                } else {
                    jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                    if (imm != 0) {
                        jit_e_addi(e, R_T0, R_ZERO, imm);
                        if (imm >= 0) jit_e_mv(e, R_T1, R_ZERO);
                        else jit_e_addi(e, R_T1, R_ZERO, -1);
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
                    vm->checked_lo = 0;
                } else {
                    emit_vl_check(js, e, rc, MVPU64_JIT_VL_DW_ADDR, sz, cur_pc, done_so_far);
                    vm->mode = 2;
                    vm->base_reg = (int)rs1;
                    vm->base_imm = imm;
                    vm->aligned_sz = sz;
                    vm->checked_hi = sz;
                    vm->checked_lo = 0;
                }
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
        if (rs2 == 0U || (((*ck >> rs2) & 1U) && cv[rs2] == 0ULL)) {
            if (sz == 8U) {
                jit_e_sw(e, ptr_reg, R_ZERO, ptr_off);
                jit_e_sw(e, ptr_reg, R_ZERO, ptr_off + 4);
            } else if (sz == 4U) jit_e_sw(e, ptr_reg, R_ZERO, ptr_off);
            else if (sz == 2U) jit_e_sh(e, ptr_reg, R_ZERO, ptr_off);
            else jit_e_sb(e, ptr_reg, R_ZERO, ptr_off);
        } else {
            int slo = R_A0, shi = R_A1, sslot = -1;
            if (sz == 8U) {
                if (!jit_reg_live(rc, (int)rs2, &slo, &shi, &sslot))
                    jit_e_load_x64(e, rc, (int)rs2, R_A0, R_A1);
                jit_e_sw(e, ptr_reg, slo, ptr_off);
                jit_e_sw(e, ptr_reg, shi, ptr_off + 4);
            } else {
                if (!jit_reg_live32(rc, (int)rs2, &slo, &sslot)) {
                    if ((*ck >> rs2) & 1U) {
                        uint32_t v = (uint32_t)cv[rs2];
                        if (sz == 1U) v &= 0xffU;
                        else if (sz == 2U) v &= 0xffffU;
                        if (v == 0U) slo = R_ZERO;
                        else { jit_e_li32(e, R_A0, v); slo = R_A0; }
                    } else {
                        jit_e_load_x32(e, rc, (int)rs2, R_A0);
                        slo = R_A0;
                    }
                }
                if (sz == 4U) jit_e_sw(e, ptr_reg, slo, ptr_off);
                else if (sz == 2U) jit_e_sh(e, ptr_reg, slo, ptr_off);
                else jit_e_sb(e, ptr_reg, slo, ptr_off);
            }
        }
        return 0;
    }
    case 0x07U: {
        int32_t imm = (int32_t)ir >> 20;
        uint32_t sz = (f3 == 2U) ? 4U : 8U;
        emit_fp_fs_check(js, e, rc, fs_state, cur_pc, done_so_far);
        int use_ua = (is_user && rs1 != 2U);
        int ptr_reg = R_A5;
        int32_t ptr_off = 0;
        int32_t delta = imm - vm->base_imm;
        int memo_ok = (vm->mode != 0 && vm->base_reg == (int)rs1 && delta >= -255 && delta <= 255);
        if (memo_ok && use_ua && (delta < 0 || delta > 120 || (delta & 3) != 0))
            memo_ok = 0;
        if (memo_ok) {
            if (delta >= vm->checked_lo && delta + (int32_t)sz <= (int32_t)vm->checked_hi) {
                if (!use_ua && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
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
                if (!use_ua && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
                    jit_e_addi(e, R_A7, R_A4, delta);
                    jit_e_andi(e, R_A0, R_A7, (int32_t)(sz - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
            } else if (delta < 0 && delta >= -255 && delta + (int32_t)sz <= (int32_t)vm->checked_hi) {
                int32_t lo_d = vl_lookahead_min(irs, nops, op_idx, 0, (int)rs1, vm->base_imm, delta, vm->checked_hi);
                jit_e_sltiu(e, R_A0, R_A4, -lo_d);
                jit_e_c_beqz6(e, R_A0);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                vm->checked_lo = lo_d;
                if (!use_ua && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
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
                if (!use_ua && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
                    jit_e_andi(e, R_A0, R_A7, (int32_t)(sz - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
            }
            ptr_off = delta;
            if (use_ua) {
                jit_e_andi(e, R_A0, R_A4, 3);
                jit_e_c_beqz(e, R_A0, (delta == 0) ? 8 : 10);
                if (delta == 0) jit_e_mv(e, R_A6, R_A5);
                else jit_e_addi(e, R_A6, R_A5, delta);
                jit_emit_jal_off(e, R_A2, (sz == 8U) ? MVPU64_JIT_UA_RD_D_OFF : MVPU64_JIT_UA_RD_W_OFF);
            }
        } else {
            int slo, shi, sslot;
            if (!((*ck >> rs1) & 1U) && imm != 0 && rs1 != 0U &&
                !jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                uint32_t ua_code = use_ua ? ((sz == 8U) ? 4U : 3U) : 0U;
                emit_vl_xcheck(js, e, rc, MVPU64_JIT_VL_DR_ADDR, rs1, imm, ua_code, sz, cur_pc, done_so_far);
                vm->mode = 1;
                vm->base_reg = (int)rs1;
                vm->base_imm = imm;
                vm->aligned_sz = use_ua ? 1U : sz;
                vm->checked_hi = sz;
                vm->checked_lo = 0;
            } else {
                if ((*ck >> rs1) & 1U) {
                    uint64_t va = cv[rs1] + (uint64_t)(int64_t)imm;
                    jit_e_li32(e, R_T0, (uint32_t)va);
                    jit_e_li32(e, R_T1, (uint32_t)(va >> 32));
                } else if (imm != 0 && jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                    jit_e_addi(e, R_T0, slo, imm);
                    jit_e_sltu(e, R_A0, R_T0, slo);
                    if (imm > 0) jit_e_add(e, R_T1, shi, R_A0);
                    else { jit_e_addi(e, R_T1, shi, -1); jit_e_add(e, R_T1, R_T1, R_A0); }
                } else {
                    jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                    if (imm != 0) {
                        jit_e_addi(e, R_T0, R_ZERO, imm);
                        if (imm >= 0) jit_e_mv(e, R_T1, R_ZERO);
                        else jit_e_addi(e, R_T1, R_ZERO, -1);
                    }
                }
                if (use_ua) {
                    jit_emit_jal_off(e, R_A2, (sz == 8U) ? MVPU64_JIT_VL_LD_D_OFF : MVPU64_JIT_VL_LD_W_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                    vm->mode = 1;
                    vm->base_reg = (int)rs1;
                    vm->base_imm = imm;
                    vm->aligned_sz = 1U;
                    vm->checked_hi = sz;
                    vm->checked_lo = 0;
                } else {
                    emit_vl_check(js, e, rc, MVPU64_JIT_VL_DR_ADDR, sz, cur_pc, done_so_far);
                    vm->mode = 1;
                    vm->base_reg = (int)rs1;
                    vm->base_imm = imm;
                    vm->aligned_sz = sz;
                    vm->checked_hi = sz;
                    vm->checked_lo = 0;
                }
            }
        }
        int32_t foff = 0x100 + (int32_t)rd * 8;
        if (sz == 8U) {
            jit_e_lw(e, R_A0, ptr_reg, ptr_off);
            jit_e_lw(e, R_A1, ptr_reg, ptr_off + 4);
            jit_e_sw(e, R_S0, R_A0, foff);
            jit_e_sw(e, R_S0, R_A1, foff + 4);
        } else {
            jit_e_lw(e, R_A0, ptr_reg, ptr_off);
            jit_e_addi(e, R_A1, R_ZERO, -1);
            jit_e_sw(e, R_S0, R_A0, foff);
            jit_e_sw(e, R_S0, R_A1, foff + 4);
        }
        emit_fp_fs_dirty(e, fs_state);
        return 0;
    }
    case 0x27U: {
        int32_t imm = (int32_t)(((ir >> 7) & 0x1fU) | ((ir & 0xfe000000U) >> 20));
        if (imm & 0x800) imm |= (int32_t)0xfffff000U;
        uint32_t sz = (f3 == 2U) ? 4U : 8U;
        emit_fp_fs_check(js, e, rc, fs_state, cur_pc, done_so_far);
        int32_t foff = 0x100 + (int32_t)rs2 * 8;
        int use_ua = (is_user && rs1 != 2U);
        int ptr_reg = R_A5;
        int32_t ptr_off = 0;
        int32_t delta = imm - vm->base_imm;
        int memo_ok = (vm->mode == 2 && vm->base_reg == (int)rs1 && delta >= -255 && delta <= 255);
        if (memo_ok && use_ua && (delta < 0 || delta > 120 || (delta & 3) != 0))
            memo_ok = 0;
        if (memo_ok) {
            if (delta >= vm->checked_lo && delta + (int32_t)sz <= (int32_t)vm->checked_hi) {
                if (!use_ua && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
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
                if (!use_ua && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
                    jit_e_addi(e, R_A7, R_A4, delta);
                    jit_e_andi(e, R_A0, R_A7, (int32_t)(sz - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
            } else if (delta < 0 && delta >= -255 && delta + (int32_t)sz <= (int32_t)vm->checked_hi) {
                int32_t lo_d = vl_lookahead_min(irs, nops, op_idx, 1, (int)rs1, vm->base_imm, delta, vm->checked_hi);
                jit_e_sltiu(e, R_A0, R_A4, -lo_d);
                jit_e_c_beqz6(e, R_A0);
                jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                jit_record_miss(js, e, rc, cur_pc, done_so_far);
                vm->checked_lo = lo_d;
                if (!use_ua && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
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
                if (!use_ua && !(vm->aligned_sz >= sz && ((delta & (int32_t)(sz - 1U)) == 0))) {
                    jit_e_andi(e, R_A0, R_A7, (int32_t)(sz - 1U));
                    jit_e_c_beqz6(e, R_A0);
                    jit_emit_jal_off(e, R_A2, MVPU64_JIT_MISS_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                }
            }
            ptr_off = delta;
            if (use_ua) {
                jit_e_lw(e, R_A1, R_S0, foff);
                if (sz == 8U) jit_e_lw(e, R_T2, R_S0, foff + 4);
                jit_e_andi(e, R_A0, R_A4, 3);
                jit_e_c_beqz(e, R_A0, (delta == 0) ? 8 : 10);
                if (delta == 0) jit_e_mv(e, R_A6, R_A5);
                else jit_e_addi(e, R_A6, R_A5, delta);
                jit_emit_jal_off(e, R_A2, (sz == 8U) ? MVPU64_JIT_UA_WR_D_OFF : MVPU64_JIT_UA_WR_W_OFF);
            }
        } else {
            int slo, shi, sslot;
            if (!((*ck >> rs1) & 1U) && imm != 0 && rs1 != 0U &&
                !jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                if (use_ua) {
                    jit_e_lw(e, R_A1, R_S0, foff);
                    if (sz == 8U) jit_e_lw(e, R_T2, R_S0, foff + 4);
                }
                uint32_t ua_code = use_ua ? ((sz == 8U) ? 7U : 6U) : 0U;
                emit_vl_xcheck(js, e, rc, MVPU64_JIT_VL_DW_ADDR, rs1, imm, ua_code, sz, cur_pc, done_so_far);
                vm->mode = 2;
                vm->base_reg = (int)rs1;
                vm->base_imm = imm;
                vm->aligned_sz = use_ua ? 1U : sz;
                vm->checked_hi = sz;
                vm->checked_lo = 0;
            } else {
                if ((*ck >> rs1) & 1U) {
                    uint64_t va = cv[rs1] + (uint64_t)(int64_t)imm;
                    jit_e_li32(e, R_T0, (uint32_t)va);
                    jit_e_li32(e, R_T1, (uint32_t)(va >> 32));
                } else if (imm != 0 && jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                    jit_e_addi(e, R_T0, slo, imm);
                    jit_e_sltu(e, R_A0, R_T0, slo);
                    if (imm > 0) jit_e_add(e, R_T1, shi, R_A0);
                    else { jit_e_addi(e, R_T1, shi, -1); jit_e_add(e, R_T1, R_T1, R_A0); }
                } else {
                    jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                    if (imm != 0) {
                        jit_e_addi(e, R_T0, R_ZERO, imm);
                        if (imm >= 0) jit_e_mv(e, R_T1, R_ZERO);
                        else jit_e_addi(e, R_T1, R_ZERO, -1);
                    }
                }
                if (use_ua) {
                    jit_e_lw(e, R_A1, R_S0, foff);
                    if (sz == 8U) jit_e_lw(e, R_T2, R_S0, foff + 4);
                    jit_emit_jal_off(e, R_A2, (sz == 8U) ? MVPU64_JIT_VL_ST_D_OFF : MVPU64_JIT_VL_ST_W_OFF);
                    jit_record_miss(js, e, rc, cur_pc, done_so_far);
                    vm->mode = 2;
                    vm->base_reg = (int)rs1;
                    vm->base_imm = imm;
                    vm->aligned_sz = 1U;
                    vm->checked_hi = sz;
                    vm->checked_lo = 0;
                } else {
                    emit_vl_check(js, e, rc, MVPU64_JIT_VL_DW_ADDR, sz, cur_pc, done_so_far);
                    vm->mode = 2;
                    vm->base_reg = (int)rs1;
                    vm->base_imm = imm;
                    vm->aligned_sz = sz;
                    vm->checked_hi = sz;
                    vm->checked_lo = 0;
                }
            }
        }
        if (use_ua) {
            if (sz == 8U) {
                jit_e_sw(e, ptr_reg, R_A1, ptr_off);
                jit_e_sw(e, ptr_reg, R_T2, ptr_off + 4);
            } else {
                jit_e_sw(e, ptr_reg, R_A1, ptr_off);
            }
            return 0;
        }
        jit_e_lw(e, R_A0, R_S0, foff);
        jit_e_sw(e, ptr_reg, R_A0, ptr_off);
        if (sz == 8U) {
            jit_e_lw(e, R_A1, R_S0, foff + 4);
            jit_e_sw(e, ptr_reg, R_A1, ptr_off + 4);
        }
        return 0;
    }
    case 0x63U: {
        int32_t imm = (int32_t)(((ir & 0xf00U) >> 7) | ((ir & 0x7e000000U) >> 20) |
            ((ir & 0x80U) << 4) | ((ir >> 31) << 12));
        if (imm & 0x1000) imm |= (int32_t)0xffffe000U;
        uint32_t tgt_pc = cur_pc + (uint32_t)imm;
        int ck1 = ((*ck >> rs1) & 1U) != 0U;
        int ck2 = ((*ck >> rs2) & 1U) != 0U;
        if (ck1 && ck2) {
            uint64_t a = cv[rs1], b = cv[rs2];
            int taken = 0;
            if (f3 == 0U) taken = (a == b);
            else if (f3 == 1U) taken = (a != b);
            else if (f3 == 4U) taken = ((int64_t)a < (int64_t)b);
            else if (f3 == 5U) taken = ((int64_t)a >= (int64_t)b);
            else if (f3 == 6U) taken = (a < b);
            else if (f3 == 7U) taken = (a >= b);
            else return -1;
            if (as_side) {
                if (!taken)
                    return 0;
                struct side_exit *se = &sides[(*nsides)++];
                se->nbr = 1U;
                se->br_at[0] = jit_e_br_ph(e);
                se->br_f3[0] = 0U;
                se->br_r1[0] = R_ZERO;
                se->br_r2[0] = R_ZERO;
                se->tgt_pc = tgt_pc;
                se->done = done_so_far + 1U;
                uint16_t dm = 0U;
                for (int k = 0; k < rc->n; k++) {
                    if (rc->self_loop ? rc->any_dirty[k] : rc->dirty[k])
                        dm |= (uint16_t)(1U << k);
                }
                se->dirty_mask = dm;
                return 0;
            }
            uint32_t dest_pc = taken ? tgt_pc : next_pc;
            jit_e_chain_const(js, e, rc, 0, is_user, start_pc, dest_pc, done_so_far + 1U);
            *is_term = 1;
            return 0;
        }
        if (ck1 && cv[rs1] == 0ULL) rs1 = 0U;
        if (ck2 && cv[rs2] == 0ULL) rs2 = 0U;
        uint8_t hk = hi_k[rs1] & hi_k[rs2];
        int lo_only = 0;
        if (f3 == 0U || f3 == 1U) lo_only = (hk != 0U);
        else if (f3 == 4U || f3 == 5U) lo_only = ((hk & (HI_S | HI_Z)) != 0U);
        else if (f3 == 6U || f3 == 7U) lo_only = (hk != 0U);
        else return -1;
        int sign_only = (!lo_only && rs2 == 0U && (f3 == 4U || f3 == 5U));

        int s1lo = R_A0, s1hi = R_A1, s1slot = -1;
        if (rs1 == 0U) {
            s1lo = R_ZERO;
            s1hi = R_ZERO;
        } else if (jit_reg_live(rc, (int)rs1, &s1lo, &s1hi, &s1slot)) {
            if (ck1 && (uint32_t)(cv[rs1] >> 32) == 0U) s1hi = R_ZERO;
        } else if (ck1) {
            uint32_t vlo = (uint32_t)cv[rs1], vhi = (uint32_t)(cv[rs1] >> 32);
            if (!sign_only) {
                if (vlo == 0U) s1lo = R_ZERO;
                else jit_e_li32(e, R_A0, vlo);
            }
            if (!lo_only) {
                if (vhi == 0U) s1hi = R_ZERO;
                else if (vhi == 0xffffffffU) jit_e_addi(e, R_A1, R_ZERO, -1);
                else jit_e_li32(e, R_A1, vhi);
            }
        } else {
            if (sign_only) jit_e_lw(e, R_A1, R_S0, (int)rs1 * 8 + 4);
            else if (lo_only) jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
            else jit_e_load_x64(e, rc, (int)rs1, R_A0, R_A1);
        }
        int s2lo = R_A2, s2hi = R_T2, s2slot = -1;
        if (rs2 == 0U) {
            s2lo = R_ZERO;
            s2hi = R_ZERO;
        } else if (!sign_only) {
            if (jit_reg_live(rc, (int)rs2, &s2lo, &s2hi, &s2slot)) {
                if (ck2 && (uint32_t)(cv[rs2] >> 32) == 0U) s2hi = R_ZERO;
            } else if (ck2) {
                uint32_t vlo = (uint32_t)cv[rs2], vhi = (uint32_t)(cv[rs2] >> 32);
                if (vlo == 0U) s2lo = R_ZERO;
                else jit_e_li32(e, R_A2, vlo);
                if (!lo_only) {
                    if (vhi == 0U) s2hi = R_ZERO;
                    else if (vhi == 0xffffffffU) jit_e_addi(e, R_T2, R_ZERO, -1);
                    else jit_e_li32(e, R_T2, vhi);
                }
            } else {
                if (lo_only) jit_e_lw(e, R_A2, R_S0, (int)rs2 * 8);
                else jit_e_load_x64(e, rc, (int)rs2, R_A2, R_T2);
            }
        }

        int is_self = (!as_side && tgt_pc == start_pc);
        if (!as_side && !is_self) {
            jit_e_flush_rc(e, rc, 0);
            uint32_t blen = done_so_far + 1U;
            jit_e_addi(e, R_S5, R_S5, (int32_t)blen);
            jit_e_addi(e, R_S4, R_S4, -(int32_t)blen);
        }

        uint32_t ef3 = f3 ^ (uint32_t)(!as_side);
        uint32_t br_at[2] = { 0U, 0U };
        uint32_t br_f3[2] = { 0U, 0U };
        uint8_t br_r1[2] = { 0U, 0U };
        uint8_t br_r2[2] = { 0U, 0U };
        uint8_t br_cb[2] = { 0U, 0U };
        uint8_t nbr = 0U;
        int allow_cb = (!as_side && !rc->borrow_desc);

        if (sign_only) {
            br_at[0] = jit_e_br_ph(e);
            br_f3[0] = ef3;
            br_r1[0] = (uint8_t)s1hi;
            br_r2[0] = R_ZERO;
            nbr = 1U;
        } else if (lo_only) {
            uint32_t bf3 = ef3;
            if ((ef3 == 4U || ef3 == 5U) && !(hk & HI_S))
                bf3 = ef3 + 2U;
            if (allow_cb && (bf3 == 0U || bf3 == 1U) && s2lo == R_ZERO && s1lo >= 8 && s1lo <= 15) {
                br_at[0] = jit_e_cj_ph(e);
                br_f3[0] = bf3;
                br_r1[0] = (uint8_t)s1lo;
                br_cb[0] = 1U;
            } else if (allow_cb && (bf3 == 0U || bf3 == 1U) && s1lo == R_ZERO && s2lo >= 8 && s2lo <= 15) {
                br_at[0] = jit_e_cj_ph(e);
                br_f3[0] = bf3;
                br_r1[0] = (uint8_t)s2lo;
                br_cb[0] = 1U;
            } else {
                br_at[0] = jit_e_br_ph(e);
                br_f3[0] = bf3;
                br_r1[0] = (uint8_t)s1lo;
                br_r2[0] = (uint8_t)s2lo;
            }
            nbr = 1U;
        } else if (ef3 == 0U || ef3 == 1U) {
            if (rs2 == 0U) {
                jit_e_or(e, R_A0, s1lo, s1hi);
                if (allow_cb) {
                    br_at[0] = jit_e_cj_ph(e);
                    br_cb[0] = 1U;
                } else {
                    br_at[0] = jit_e_br_ph(e);
                }
                br_f3[0] = ef3;
                br_r1[0] = R_A0;
                br_r2[0] = R_ZERO;
                nbr = 1U;
            } else if (rs1 == 0U) {
                jit_e_or(e, R_A2, s2lo, s2hi);
                if (allow_cb) {
                    br_at[0] = jit_e_cj_ph(e);
                    br_cb[0] = 1U;
                } else {
                    br_at[0] = jit_e_br_ph(e);
                }
                br_f3[0] = ef3;
                br_r1[0] = R_A2;
                br_r2[0] = R_ZERO;
                nbr = 1U;
            } else if (ef3 == 0U) {
                uint32_t b_neq = jit_e_br_ph(e);
                br_at[0] = jit_e_br_ph(e);
                br_f3[0] = 0U;
                br_r1[0] = (uint8_t)s1hi;
                br_r2[0] = (uint8_t)s2hi;
                nbr = 1U;
                jit_patch_b(e, b_neq, 1U, s1lo, s2lo, e->off);
            } else {
                br_at[0] = jit_e_br_ph(e);
                br_f3[0] = 1U;
                br_r1[0] = (uint8_t)s1lo;
                br_r2[0] = (uint8_t)s2lo;
                br_at[1] = jit_e_br_ph(e);
                br_f3[1] = 1U;
                br_r1[1] = (uint8_t)s1hi;
                br_r2[1] = (uint8_t)s2hi;
                nbr = 2U;
            }
        } else if (ef3 == 6U && (s2hi == R_ZERO || s1hi == R_ZERO)) {
            if (s2hi == R_ZERO) {
                uint32_t b_nz = jit_e_br_ph(e);
                br_at[0] = jit_e_br_ph(e);
                br_f3[0] = 6U;
                br_r1[0] = (uint8_t)s1lo;
                br_r2[0] = (uint8_t)s2lo;
                nbr = 1U;
                jit_patch_b(e, b_nz, 1U, s1hi, R_ZERO, e->off);
            } else {
                br_at[0] = jit_e_br_ph(e);
                br_f3[0] = 1U;
                br_r1[0] = (uint8_t)s2hi;
                br_r2[0] = R_ZERO;
                br_at[1] = jit_e_br_ph(e);
                br_f3[1] = 6U;
                br_r1[1] = (uint8_t)s1lo;
                br_r2[1] = (uint8_t)s2lo;
                nbr = 2U;
            }
        } else if (ef3 == 7U && (s2hi == R_ZERO || s1hi == R_ZERO)) {
            if (s2hi == R_ZERO) {
                br_at[0] = jit_e_br_ph(e);
                br_f3[0] = 1U;
                br_r1[0] = (uint8_t)s1hi;
                br_r2[0] = R_ZERO;
                br_at[1] = jit_e_br_ph(e);
                br_f3[1] = 7U;
                br_r1[1] = (uint8_t)s1lo;
                br_r2[1] = (uint8_t)s2lo;
                nbr = 2U;
            } else {
                uint32_t b_nz = jit_e_br_ph(e);
                br_at[0] = jit_e_br_ph(e);
                br_f3[0] = 7U;
                br_r1[0] = (uint8_t)s1lo;
                br_r2[0] = (uint8_t)s2lo;
                nbr = 1U;
                jit_patch_b(e, b_nz, 1U, s2hi, R_ZERO, e->off);
            }
        } else {
            uint32_t lt_f3 = (ef3 == 4U || ef3 == 5U) ? 4U : 6U;
            if (ef3 == 4U || ef3 == 6U) {
                br_at[0] = jit_e_br_ph(e);
                br_f3[0] = lt_f3;
                br_r1[0] = (uint8_t)s1hi;
                br_r2[0] = (uint8_t)s2hi;
                uint32_t b_gt = jit_e_br_ph(e);
                br_at[1] = jit_e_br_ph(e);
                br_f3[1] = 6U;
                br_r1[1] = (uint8_t)s1lo;
                br_r2[1] = (uint8_t)s2lo;
                nbr = 2U;
                jit_patch_b(e, b_gt, 1U, s1hi, s2hi, e->off);
            } else {
                uint32_t b_lt = jit_e_br_ph(e);
                br_at[0] = jit_e_br_ph(e);
                br_f3[0] = 1U;
                br_r1[0] = (uint8_t)s1hi;
                br_r2[0] = (uint8_t)s2hi;
                br_at[1] = jit_e_br_ph(e);
                br_f3[1] = 7U;
                br_r1[1] = (uint8_t)s1lo;
                br_r2[1] = (uint8_t)s2lo;
                nbr = 2U;
                jit_patch_b(e, b_lt, lt_f3, s1hi, s2hi, e->off);
            }
        }

        if (as_side) {
            struct side_exit *se = &sides[(*nsides)++];
            se->nbr = nbr;
            for (uint8_t b = 0; b < nbr; b++) {
                se->br_at[b] = br_at[b];
                se->br_f3[b] = br_f3[b];
                se->br_r1[b] = br_r1[b];
                se->br_r2[b] = br_r2[b];
            }
            se->tgt_pc = tgt_pc;
            se->done = done_so_far + 1U;
            uint16_t dm = 0U;
            for (int k = 0; k < rc->n; k++) {
                if (rc->self_loop ? rc->any_dirty[k] : rc->dirty[k])
                    dm |= (uint16_t)(1U << k);
            }
            se->dirty_mask = dm;
            return 0;
        }
        if (is_self) {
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
            jit_emit_j_imem(e, e->imem_base + loop_off);
            jit_patch_b(e, b_exit, 4, R_S4, R_T0, e->off);
            int n_flush = 0;
            for (int k = 0; k < rc->n; k++) {
                if (rc->any_dirty[k] && rc->mode[k] != RC_RO32)
                    n_flush++;
            }
            if (n_flush >= 2 || rc->borrow_desc) {
                jit_e_addi(e, R_A1, R_ZERO, 1);
                uint32_t j_flush = jit_e_cj_ph(e);
                for (uint8_t b = 0; b < nbr; b++) {
                    if (br_cb[b]) jit_patch_cb(e, br_at[b], (int)br_f3[b], br_r1[b], e->off);
                    else jit_patch_b(e, br_at[b], br_f3[b], br_r1[b], br_r2[b], e->off);
                }
                jit_e_mv(e, R_A1, R_ZERO);
                jit_patch_cj(e, j_flush, e->off);
                jit_e_flush_rc(e, rc, 1);
                uint32_t b_done = jit_e_cj_ph(e);
                if (is_user) {
                    jit_e_mv(e, R_S4, R_ZERO);
                    jit_e_li32(e, R_T0, tgt_pc - (start_pc & ~0xfffU));
                    jit_emit_jal_off(e, R_ZERO, MVPU64_JIT_UEXIT_OFF);
                } else {
                    jit_e_li32(e, R_T0, tgt_pc);
                    jit_emit_jal_off(e, R_ZERO, MVPU64_JIT_EXIT_OFF);
                }
                jit_patch_cb(e, b_done, 0, R_A1, e->off);
                jit_e_addi(e, R_S5, R_S5, (int32_t)blen);
                jit_e_addi(e, R_S4, R_S4, -(int32_t)blen);
                jit_e_chain_edge(js, e, is_user, start_pc, next_pc);
            } else {
                jit_e_exit_const(e, rc, 1, is_user, start_pc, tgt_pc, 0U);
                for (uint8_t b = 0; b < nbr; b++) {
                    if (br_cb[b]) jit_patch_cb(e, br_at[b], (int)br_f3[b], br_r1[b], e->off);
                    else jit_patch_b(e, br_at[b], br_f3[b], br_r1[b], br_r2[b], e->off);
                }
                jit_e_chain_const(js, e, rc, 0, is_user, start_pc, next_pc, blen);
            }
        } else {
            jit_e_chain_edge(js, e, is_user, start_pc, tgt_pc);
            for (uint8_t b = 0; b < nbr; b++) {
                if (br_cb[b]) jit_patch_cb(e, br_at[b], (int)br_f3[b], br_r1[b], e->off);
                else jit_patch_b(e, br_at[b], br_f3[b], br_r1[b], br_r2[b], e->off);
            }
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
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            if (is_user) {
                jit_e_u_pc_add(e, (int32_t)(next_pc - (start_pc & ~0xfffU)), dlo, dhi);
                if (rd == 1U && ((next_pc ^ start_pc) & ~0xfffU) == 0U)
                    js->last_ret_pc = next_pc;
            } else {
                jit_e_li32(e, dlo, next_pc);
                jit_e_addi(e, dhi, R_ZERO, -1);
                if (rd == 1U)
                    js->last_ret_pc = next_pc;
            }
            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
        }
        jit_e_chain_const(js, e, rc, 0, is_user, start_pc, tgt_pc, done_so_far + 1U);
        *is_term = 1;
        return 0;
    }
    case 0x67U: {
        int32_t imm = (int32_t)ir >> 20;
        int slo, shi, sslot;
        int kconst = 0;
        uint32_t ktgt = 0U;
        if ((*ck >> rs1) & 1U) {
            uint64_t va = (cv[rs1] + (uint64_t)(int64_t)imm) & ~1ULL;
            if (!is_user && (va >> 32) == 0xffffffffULL) {
                kconst = 1;
                ktgt = (uint32_t)va;
            } else {
                jit_e_li32(e, R_T0, (uint32_t)va);
                jit_e_li32(e, R_T1, (uint32_t)(va >> 32));
            }
        } else {
            if (imm != 0 && jit_reg_live(rc, (int)rs1, &slo, &shi, &sslot)) {
                jit_e_addi(e, R_T0, slo, imm);
                jit_e_sltu(e, R_A0, R_T0, slo);
                if (imm > 0) jit_e_add(e, R_T1, shi, R_A0);
                else { jit_e_addi(e, R_T1, shi, -1); jit_e_add(e, R_T1, R_T1, R_A0); }
            } else if (imm != 0 && rs1 != 0U) {
                jit_e_lw(e, R_A0, R_S0, (int)rs1 * 8);
                jit_e_lw(e, R_T1, R_S0, (int)rs1 * 8 + 4);
                jit_e_addi(e, R_T0, R_A0, imm);
                jit_e_sltu(e, R_A0, R_T0, R_A0);
                if (imm > 0) jit_e_add(e, R_T1, R_T1, R_A0);
                else { jit_e_addi(e, R_T1, R_T1, -1); jit_e_add(e, R_T1, R_T1, R_A0); }
            } else {
                jit_e_load_x64(e, rc, (int)rs1, R_T0, R_T1);
                if (imm != 0) {
                    jit_e_addi(e, R_T0, R_ZERO, imm);
                    if (imm >= 0) jit_e_mv(e, R_T1, R_ZERO);
                    else jit_e_addi(e, R_T1, R_ZERO, -1);
                }
            }
            jit_e_andi(e, R_T0, R_T0, ~1);
        }
        if (rd) {
            int dlo = R_A0, dhi = R_A1, dslot = -1;
            int dl = jit_reg_live(rc, (int)rd, &dlo, &dhi, &dslot);
            if (is_user) {
                jit_e_u_pc_add(e, (int32_t)(next_pc - (start_pc & ~0xfffU)), dlo, dhi);
                if (rd == 1U && ((next_pc ^ start_pc) & ~0xfffU) == 0U)
                    js->last_ret_pc = next_pc;
            } else {
                jit_e_li32(e, dlo, next_pc);
                jit_e_addi(e, dhi, R_ZERO, -1);
                if (rd == 1U)
                    js->last_ret_pc = next_pc;
            }
            if (dl) { if (dslot >= 0) rc->dirty[dslot] = 1; }
            else jit_e_store_x64(e, rc, (int)rd, dlo, dhi);
        }
        if (kconst)
            jit_e_chain_const(js, e, rc, 0, 0, start_pc, ktgt, done_so_far + 1U);
        else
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

static void select_rcache(const uint32_t *irs, const uint32_t *pcs, const uint8_t *hi_dead,
    uint32_t nops, int ended_term, uint32_t pc_lo, int no_fence_nop, struct rcache *rc, uint8_t *rbw)
{
    uint32_t uses[32], writes[32];
    uint8_t reads_hi[32], all_s32[32];
    int first_write[32];
    memset(uses, 0, sizeof(uses));
    memset(writes, 0, sizeof(writes));
    memset(rbw, 0, 32);
    memset(reads_hi, 0, sizeof(reads_hi));
    memset(all_s32, 1, sizeof(all_s32));
    for (int r = 0; r < 32; r++)
        first_write[r] = (int)nops;
    memset(rc, 0, sizeof(*rc));
    int last_miss_idx = -1;
    int first_side_idx = (int)nops;
    for (uint32_t i = 0; i < nops; i++) {
        uint32_t ir = irs[i];
        uint32_t op = ir & 0x7fU;
        uint32_t rd = (ir >> 7) & 0x1fU;
        uint32_t f3 = (ir >> 12) & 7U;
        uint32_t rs1 = (ir >> 15) & 0x1fU;
        uint32_t rs2 = (ir >> 20) & 0x1fU;
        uint32_t f7 = ir >> 25;
        tally_reg_use(ir, uses, writes, rbw);
        if (op == 0x03U || op == 0x07U || op == 0x2fU) rc->has_load = 1;
        if (op == 0x23U || op == 0x27U || op == 0x2fU) rc->has_store = 1;
        if (op == 0x63U && i + 1U < nops && (int)i < first_side_idx)
            first_side_idx = (int)i;
        int can_miss = (op == 0x03U || op == 0x23U || op == 0x07U || op == 0x27U || op == 0x2fU ||
            (op == 0x0fU && no_fence_nop) ||
            (op == 0x73U && (ir == 0x10200073U || ((ir >> 20) == 0x100U && (f3 == 1U || f3 == 2U || f3 == 3U || f3 == 6U)))) ||
            (op == 0x33U && f7 == 1U && f3 >= 4U));
        if (can_miss)
            last_miss_idx = (int)i;
        int hd = (int)hi_dead[i];
        switch (op) {
        case 0x37U:
            if (rd && first_write[rd] > (int)i) first_write[rd] = (int)i;
            break;
        case 0x17U:
        case 0x6fU:
            if (rd) {
                if (first_write[rd] > (int)i) first_write[rd] = (int)i;
                if (!hd) all_s32[rd] = 0U;
            }
            break;
        case 0x1bU:
            if (rd && first_write[rd] > (int)i) first_write[rd] = (int)i;
            break;
        case 0x3bU:
            if (rd && first_write[rd] > (int)i) first_write[rd] = (int)i;
            break;
        case 0x13U: {
            int32_t imm = (int32_t)ir >> 20;
            int lo_read = hd && (f3 == 0U || f3 == 4U || f3 == 6U || f3 == 7U || f3 == 1U);
            if (f3 == 7U && imm >= 0) lo_read = 1;
            if (f3 == 6U && imm < 0) lo_read = 1;
            if (f3 == 1U && (((uint32_t)imm & 0x3fU) >= 32U)) lo_read = 1;
            if (rs1 && !lo_read) reads_hi[rs1] = 1U;
            if (rd) {
                if (first_write[rd] > (int)i) first_write[rd] = (int)i;
                int s32_ok = (hd || (f3 == 0U && rs1 == 0U));
                if (!s32_ok) all_s32[rd] = 0U;
            }
            break;
        }
        case 0x33U: {
            int lo_r1 = hd && ((f7 != 1U && (f3 == 0U || f3 == 4U || f3 == 6U || f3 == 7U)) || (f7 == 1U && f3 == 0U));
            int lo_r2 = lo_r1 || (f7 != 1U && (f3 == 1U || f3 == 5U));
            if (rs1 && !lo_r1) reads_hi[rs1] = 1U;
            if (rs2 && !lo_r2) reads_hi[rs2] = 1U;
            if (rd) {
                if (first_write[rd] > (int)i) first_write[rd] = (int)i;
                if (!hd) all_s32[rd] = 0U;
            }
            break;
        }
        case 0x03U:
            if (rs1) reads_hi[rs1] = 1U;
            if (rd) {
                if (first_write[rd] > (int)i) first_write[rd] = (int)i;
                if (!hd && (f3 == 3U || f3 == 6U)) all_s32[rd] = 0U;
            }
            break;
        case 0x23U:
            if (rs1) reads_hi[rs1] = 1U;
            if (rs2 && f3 == 3U) reads_hi[rs2] = 1U;
            break;
        case 0x07U:
        case 0x27U:
            if (rs1) reads_hi[rs1] = 1U;
            break;
        case 0x67U:
            if (rs1) reads_hi[rs1] = 1U;
            if (rd) {
                if (first_write[rd] > (int)i) first_write[rd] = (int)i;
                all_s32[rd] = 0U;
            }
            break;
        case 0x63U:
            if (rs1) reads_hi[rs1] = 1U;
            if (rs2) reads_hi[rs2] = 1U;
            break;
        case 0x2fU:
            if (rs1) reads_hi[rs1] = 1U;
            if (rs2) reads_hi[rs2] = 1U;
            if (rd) {
                if (first_write[rd] > (int)i) first_write[rd] = (int)i;
                all_s32[rd] = 0U;
            }
            break;
        case 0x73U:
            if (rs1 && (f3 == 1U || f3 == 2U || f3 == 3U)) reads_hi[rs1] = 1U;
            if (rd) {
                if (first_write[rd] > (int)i) first_write[rd] = (int)i;
                all_s32[rd] = 0U;
            }
            break;
        }
    }
    if (ended_term && nops > 0U) {
        uint32_t last_ir = irs[nops - 1U];
        if ((last_ir & 0x7fU) == 0x63U) {
            int32_t bimm = (int32_t)(((last_ir & 0xf00U) >> 7) | ((last_ir & 0x7e000000U) >> 20) |
                ((last_ir & 0x80U) << 4) | ((last_ir >> 31) << 12));
            if (bimm & 0x1000) bimm |= (int32_t)0xffffe000U;
            if (pcs[nops - 1U] + (uint32_t)bimm == pc_lo)
                rc->self_loop = 1;
        }
    }
    uint8_t mode32[32];
    memset(mode32, 0, sizeof(mode32));
    for (int r = 1; r < 32; r++) {
        int plo, phi;
        if (pin_find(r, &plo, &phi) || reads_hi[r])
            continue;
        if (!writes[r]) {
            mode32[r] = RC_RO32;
        } else if (all_s32[r]) {
            if (rc->self_loop) {
                if (last_miss_idx < 0 && first_write[r] < first_side_idx)
                    mode32[r] = RC_S32;
            } else if (first_write[r] > last_miss_idx) {
                mode32[r] = RC_S32;
            }
        }
    }
    uint32_t min_use = rc->self_loop ? 1U : 2U;
    uint32_t min_use32 = rc->self_loop ? 0U : 1U;
    for (int k = 0; k < 3; k++) {
        int best64 = -1;
        uint32_t best64_u = min_use;
        int b32a = -1, b32b = -1;
        uint32_t u32a = min_use32, u32b = min_use32;
        for (int r = 1; r < 32; r++) {
            int plo, phi;
            if (pin_find(r, &plo, &phi) || !uses[r])
                continue;
            if (uses[r] > best64_u) {
                best64_u = uses[r];
                best64 = r;
            }
            if (mode32[r] && uses[r] > u32a) {
                b32b = b32a; u32b = u32a;
                b32a = r; u32a = uses[r];
            } else if (mode32[r] && uses[r] > u32b) {
                b32b = r; u32b = uses[r];
            }
        }
        int use_split = 0;
        if (best64 >= 0 && mode32[best64]) {
            use_split = 1;
        } else if (b32a >= 0 && b32b >= 0 && (uses[b32a] + uses[b32b]) > (best64 >= 0 ? uses[best64] : min_use)) {
            use_split = 1;
        } else if (best64 < 0 && b32a >= 0) {
            use_split = 1;
        }
        if (use_split) {
            int idx = rc->n++;
            rc->guest[idx] = b32a;
            rc->lo[idx] = g_rc_lo[k];
            rc->hi[idx] = -1;
            rc->mode[idx] = mode32[b32a];
            rc->any_dirty[idx] = (mode32[b32a] == RC_S32) ? (int)writes[b32a] : 0;
            uses[b32a] = 0U;
            if (b32b >= 0) {
                int idx2 = rc->n++;
                rc->guest[idx2] = b32b;
                rc->lo[idx2] = g_rc_hi[k];
                rc->hi[idx2] = -1;
                rc->mode[idx2] = mode32[b32b];
                rc->any_dirty[idx2] = (mode32[b32b] == RC_S32) ? (int)writes[b32b] : 0;
                uses[b32b] = 0U;
            }
        } else if (best64 >= 0) {
            int idx = rc->n++;
            rc->guest[idx] = best64;
            rc->lo[idx] = g_rc_lo[k];
            rc->hi[idx] = g_rc_hi[k];
            rc->mode[idx] = RC_64;
            rc->any_dirty[idx] = (int)writes[best64];
            uses[best64] = 0U;
        } else {
            break;
        }
    }
    if (rc->self_loop) {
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
            int idx = rc->n++;
            rc->guest[idx] = best;
            rc->lo[idx] = g_pin_lo[p];
            rc->hi[idx] = g_pin_hi[p];
            rc->mode[idx] = RC_64;
            rc->any_dirty[idx] = (int)writes[best];
            rc->borrow_desc |= ((uint32_t)best << (p * 5));
            uses[best] = 0U;
        }
    }
}

static uint32_t find_warm_page(const struct mvpu_jit_state *js, uint32_t min_need, uint32_t skip_page)
{
    uint32_t min_p = (js->cur_warm_page > MVPU64_JIT_HOT_SLOTS + 128U) ?
        (js->cur_warm_page - 128U) : (MVPU64_JIT_HOT_SLOTS + 1U);
    uint32_t best_p = 0U, best_rem = 0xffffffffU;
    for (uint32_t p = min_p; p <= js->cur_warm_page && p < MVPU64_JIT_MAX_PAGES; p++) {
        if (p == skip_page)
            continue;
        uint32_t po = (js->warm_off[p] + 3U) & ~3U;
        if (po > 0U && po + min_need <= MVPU64_JIT_PAGE_SIZE) {
            uint32_t rem = MVPU64_JIT_PAGE_SIZE - po;
            if (rem < best_rem) {
                best_rem = rem;
                best_p = p;
            }
        }
    }
    return best_p;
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

    uint32_t orig_nops = nops;
    uint32_t orig_end_pc = cur_pc;
    int orig_ended_term = ended_term;

    int use_hot = want_hot && (((js->cur_hot_off + 3U) & ~3U) + 96U <= MVPU64_JIT_HOT_SIZE);
    uint32_t page = 1U, start_off = 0U;
    int pack_tries = 0;
    if (use_hot) {
        start_off = (js->cur_hot_off + 3U) & ~3U;
    } else {
        if (promoting)
            return 0;
        uint32_t need = 36U + nops * 16U;
        if (need > 320U) need = 320U;
        uint32_t best_p = find_warm_page(js, need, 0U);
        if (best_p) {
            page = best_p;
            start_off = (js->warm_off[best_p] + 3U) & ~3U;
            pack_tries = 1;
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
    int fitting = 0;
    uint32_t fit_lo = 0U, fit_hi = orig_nops;
    uint32_t try_nops = orig_nops;
    uint32_t rc_cached_nops = 0U;
    struct rcache rc;
    uint8_t rbw[32];
    uint8_t hi_dead[MVPU64_JIT_MAX_OPS];

    for (int attempt = 0; attempt < 16; attempt++) {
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

        int try_ended = (try_nops == orig_nops) ? orig_ended_term : (is_side[try_nops - 1U] ? 1 : 0);
        uint32_t try_end_pc = (try_nops == orig_nops) ? orig_end_pc : pcs[try_nops];
        if (rc_cached_nops != try_nops) {
            compute_hi_dead(irs, try_nops, hi_dead);
            select_rcache(irs, pcs, hi_dead, try_nops, try_ended, pc_lo, (int)js->no_fence_nop, &rc, rbw);
            rc_cached_nops = try_nops;
        }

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
                if (rc_try.mode[i] == RC_64)
                    jit_e_lw(&eb, rc_try.hi[i], R_S0, g * 8 + 4);
            }
        }
        if (rc_try.borrow_desc) {
            jit_e_lui(&eb, R_A0, 0x1964fU);
            jit_e_li32(&eb, R_A1, rc_try.borrow_desc);
            jit_e_sw(&eb, R_A0, R_A1, -0x360);
        }
        uint32_t loop_off = eb.off;

        struct vl_memo vm = { 0, -1, 0, 0U, 0U, 0 };
        uint8_t hi_k[32];
        memset(hi_k, 0, sizeof(hi_k));
        hi_k[0] = HI_Z | HI_S;
        uint32_t c_known = 1U;
        uint64_t c_val[32];
        c_val[0] = 0ULL;
        uint8_t fs_state = 0U;
        struct side_exit sides[4];
        int nsides = 0;
        int bad_op = 0;
        uint16_t op_off[MVPU64_JIT_MAX_OPS];
        uint32_t fail_i = try_nops;

        for (uint32_t i = 0; i < try_nops; i++) {
            int is_term = 0;
            int op_side = (i + 1U < try_nops) ? (int)is_side[i] : 0;
            int er = emit_one_op(js, &eb, &rc_try, &vm, hi_k, hi_dead, &c_known, c_val, &fs_state,
                sides, &nsides, op_side,
                irs, ilens, pcs, try_nops, i, pc_lo, loop_off, pcs[i], irs[i], ilens[i], i, &is_term);
            if (er < 0) {
                bad_op = 1;
                break;
            }
            if (eb.overflow) {
                fail_i = i;
                break;
            }
            op_off[i] = (uint16_t)eb.off;
            if (er > 0) {
                for (int k = 1; k <= er && i + (uint32_t)k < try_nops; k++)
                    op_off[i + (uint32_t)k] = (uint16_t)eb.off;
                i += (uint32_t)er;
            }
        }
        if (bad_op) {
            js->npatches = saved_npatches;
            js->nmisses = saved_nmisses;
            return -1;
        }
        if (!eb.overflow && !try_ended)
            jit_e_chain_const(js, &eb, &rc_try, 0, is_user, pc_lo, try_end_pc, try_nops);
        for (int i = 0; !eb.overflow && i < nsides; i++) {
            for (uint8_t b = 0; b < sides[i].nbr; b++)
                jit_patch_b(&eb, sides[i].br_at[b], sides[i].br_f3[b],
                    sides[i].br_r1[b], sides[i].br_r2[b], eb.off);
            jit_e_flush_rc_mask(&eb, &rc_try, sides[i].dirty_mask);
            jit_e_addi(&eb, R_S5, R_S5, (int32_t)sides[i].done);
            jit_e_addi(&eb, R_S4, R_S4, -(int32_t)sides[i].done);
            jit_e_chain_edge(js, &eb, is_user, pc_lo, sides[i].tgt_pc);
        }
        if (!eb.overflow) {
            nops = try_nops;
            cur_pc = try_end_pc;
            ended_term = try_ended;
            if (!fitting || try_nops >= fit_hi || MVPU64_JIT_PAGE_SIZE - eb.off <= 32U)
                break;
            fit_lo = try_nops;
            try_nops = (fit_lo + fit_hi + 1U) >> 1;
            continue;
        }
        js->npatches = saved_npatches;
        js->nmisses = saved_nmisses;
        if (js->nmisses >= MVPU64_JIT_MAX_MISSES)
            return -2;
        if (use_hot) {
            if (promoting)
                return 0;
            use_hot = 0;
            uint32_t need = 36U + orig_nops * 16U;
            if (need > 320U) need = 320U;
            uint32_t best_p = find_warm_page(js, need, 0U);
            if (best_p) {
                page = best_p;
                start_off = (js->warm_off[best_p] + 3U) & ~3U;
                pack_tries = 1;
            } else {
                page = js->cur_warm_page;
                start_off = (js->cur_warm_off + 3U) & ~3U;
                if (start_off + 96U > MVPU64_JIT_PAGE_SIZE) {
                    page++;
                    start_off = 0U;
                }
            }
            continue;
        }
        if (pack_tries > 0) {
            uint32_t old_rem = MVPU64_JIT_PAGE_SIZE - start_off;
            if (pack_tries == 1 && old_rem + 48U < MVPU64_JIT_PAGE_SIZE) {
                uint32_t alt_p = find_warm_page(js, old_rem + 48U, page);
                if (alt_p) {
                    page = alt_p;
                    start_off = (js->warm_off[alt_p] + 3U) & ~3U;
                    pack_tries = 2;
                    continue;
                }
            }
            pack_tries = 0;
            page = js->cur_warm_page;
            start_off = (js->cur_warm_off + 3U) & ~3U;
            if (start_off + 96U > MVPU64_JIT_PAGE_SIZE ||
                (MVPU64_JIT_PAGE_SIZE - start_off) <= old_rem) {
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
        fitting = 1;
        uint32_t new_hi = (fail_i < try_nops) ? fail_i : (try_nops - 1U);
        if (new_hi < fit_hi)
            fit_hi = new_hi;
        if (fit_lo > 0U) {
            if (fit_lo >= fit_hi) {
                try_nops = fit_lo;
                fit_hi = fit_lo;
            } else {
                try_nops = (fit_lo + fit_hi + 1U) >> 1;
            }
            continue;
        }
        if (fit_hi < 2U)
            return -1;
        uint32_t next_try = 0U;
        for (uint32_t k = fit_hi; k >= 2U; k--) {
            if (k <= fail_i && (uint32_t)op_off[k - 1U] + 44U <= MVPU64_JIT_PAGE_SIZE) {
                next_try = k;
                break;
            }
        }
        if (!next_try || next_try >= try_nops)
            next_try = (fit_hi + 2U) >> 1;
        if (next_try < 2U) next_try = 2U;
        if (next_try >= try_nops) next_try = try_nops - 1U;
        try_nops = next_try;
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
            } else if (page <= MVPU64_JIT_HOT_SLOTS) {
                uint32_t hi = (imem_entry + 0x800U) >> 12;
                int32_t lo = (int32_t)(imem_entry - (hi << 12));
                jit_e_lui(&pb, R_A2, hi);
                jit_e_jalr(&pb, R_ZERO, R_A2, lo);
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

