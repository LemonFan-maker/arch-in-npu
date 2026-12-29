#include "mvpu_jit_internal.h"

void jit_emit16(struct emit_buf *e, uint16_t h)
{
    if (e->off + 2U > e->cap) {
        e->overflow = 1;
        return;
    }
    e->base[e->off + 0] = (uint8_t)(h & 0xffU);
    e->base[e->off + 1] = (uint8_t)((h >> 8) & 0xffU);
    e->off += 2U;
}

void jit_emit32(struct emit_buf *e, uint32_t w)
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

void jit_emit_jal_off(struct emit_buf *e, int rd, uint32_t target)
{
    if (e->page_id > MVPU64_JIT_HOT_SLOTS) {
        int32_t off = (int32_t)target - 0x200;
        jit_emit32(e, 0x67U | ((uint32_t)rd << 7) | ((uint32_t)R_TP << 15) |
            (((uint32_t)off & 0xfffU) << 20));
        return;
    }
    uint32_t cur_pc = e->imem_base + e->off;
    uint32_t tgt_pc = MVPU64_JIT_BASE + target;
    int32_t imm = (int32_t)(tgt_pc - cur_pc);
    uint32_t u = (uint32_t)imm;
    jit_emit32(e, 0x6fU | ((uint32_t)rd << 7) | (((u >> 20) & 1U) << 31) |
        (((u >> 1) & 0x3ffU) << 21) | (((u >> 11) & 1U) << 20) | (((u >> 12) & 0xffU) << 12));
}

void jit_emit_j_imem(struct emit_buf *e, uint32_t target_imem)
{
    int32_t imm = (int32_t)(target_imem - (e->imem_base + e->off));
    uint32_t u = (uint32_t)imm;
    if (imm >= -2048 && imm <= 2046 && !(imm & 1)) {
        jit_emit16(e, (uint16_t)(0xa001U | (((u >> 11) & 1U) << 12) | (((u >> 4) & 1U) << 11) |
            (((u >> 8) & 3U) << 9) | (((u >> 10) & 1U) << 8) | (((u >> 6) & 1U) << 7) |
            (((u >> 7) & 1U) << 6) | (((u >> 1) & 7U) << 3) | (((u >> 5) & 1U) << 2)));
        return;
    }
    jit_emit32(e, 0x6fU | (((u >> 20) & 1U) << 31) | (((u >> 1) & 0x3ffU) << 21) |
        (((u >> 11) & 1U) << 20) | (((u >> 12) & 0xffU) << 12));
}

void jit_patch_j_imem(struct emit_buf *e, uint32_t at, uint32_t target_imem)
{
    if (at + 4U > e->cap) {
        e->overflow = 1;
        return;
    }
    int32_t imm = (int32_t)(target_imem - (e->imem_base + at));
    uint32_t u = (uint32_t)imm;
    uint32_t w = 0x6fU | (((u >> 20) & 1U) << 31) | (((u >> 1) & 0x3ffU) << 21) |
        (((u >> 11) & 1U) << 20) | (((u >> 12) & 0xffU) << 12);
    e->base[at + 0] = (uint8_t)(w & 0xffU);
    e->base[at + 1] = (uint8_t)((w >> 8) & 0xffU);
    e->base[at + 2] = (uint8_t)((w >> 16) & 0xffU);
    e->base[at + 3] = (uint8_t)((w >> 24) & 0xffU);
}

void jit_patch_j(struct emit_buf *e, uint32_t at, uint32_t target)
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

void jit_patch_cj(struct emit_buf *e, uint32_t at, uint32_t target)
{
    if (at + 2U > e->cap) {
        e->overflow = 1;
        return;
    }
    int32_t imm = (int32_t)(target - at);
    if (imm < -2048 || imm > 2046 || (imm & 1)) {
        e->overflow = 1;
        return;
    }
    uint32_t u = (uint32_t)imm;
    uint16_t h = (uint16_t)(0xa001U | (((u >> 11) & 1U) << 12) | (((u >> 4) & 1U) << 11) |
        (((u >> 8) & 3U) << 9) | (((u >> 10) & 1U) << 8) | (((u >> 6) & 1U) << 7) |
        (((u >> 7) & 1U) << 6) | (((u >> 1) & 7U) << 3) | (((u >> 5) & 1U) << 2));
    e->base[at + 0] = (uint8_t)(h & 0xffU);
    e->base[at + 1] = (uint8_t)((h >> 8) & 0xffU);
}

void jit_patch_cb(struct emit_buf *e, uint32_t at, int is_nz, int rs1, uint32_t target)
{
    if (at + 2U > e->cap || rs1 < 8 || rs1 > 15) {
        e->overflow = 1;
        return;
    }
    int32_t imm = (int32_t)(target - at);
    if (imm < -256 || imm > 254 || (imm & 1)) {
        e->overflow = 1;
        return;
    }
    uint32_t u = (uint32_t)imm;
    uint16_t h = (uint16_t)((is_nz ? 0xe001U : 0xc001U) |
        (((u >> 8) & 1U) << 12) | (((u >> 3) & 3U) << 10) |
        ((uint32_t)(rs1 - 8) << 7) | (((u >> 6) & 3U) << 5) |
        (((u >> 1) & 3U) << 3) | (((u >> 5) & 1U) << 2));
    e->base[at + 0] = (uint8_t)(h & 0xffU);
    e->base[at + 1] = (uint8_t)((h >> 8) & 0xffU);
}

void jit_patch_b(struct emit_buf *e, uint32_t at, uint32_t f3, int rs1, int rs2, uint32_t target)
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

void jit_e_addi(struct emit_buf *e, int rd, int rs1, int32_t imm)
{
    if (rs1 == R_ZERO && rd != R_ZERO && imm >= -32 && imm <= 31) {
        uint32_t u = (uint32_t)imm;
        jit_emit16(e, (uint16_t)(0x4001U | (((u >> 5) & 1U) << 12) | ((uint32_t)rd << 7) | ((u & 31U) << 2)));
        return;
    }
    if (rd == rs1 && rd != R_ZERO && imm != 0 && imm >= -32 && imm <= 31) {
        uint32_t u = (uint32_t)imm;
        jit_emit16(e, (uint16_t)(0x0001U | (((u >> 5) & 1U) << 12) | ((uint32_t)rd << 7) | ((u & 31U) << 2)));
        return;
    }
    if (rd == R_SP && rs1 == R_SP && imm != 0 && (imm & 15) == 0 && imm >= -512 && imm <= 496) {
        uint32_t u = (uint32_t)imm;
        jit_emit16(e, (uint16_t)(0x6101U | (((u >> 9) & 1U) << 12) | (((u >> 4) & 1U) << 6) |
            (((u >> 6) & 1U) << 5) | (((u >> 7) & 3U) << 3) | (((u >> 5) & 1U) << 2)));
        return;
    }
    if (imm == 0 && rd != R_ZERO && rs1 != R_ZERO) {
        if (rd != rs1)
            jit_emit16(e, (uint16_t)(0x8002U | ((uint32_t)rd << 7) | ((uint32_t)rs1 << 2)));
        return;
    }
    jit_emit32(e, emit_i(0x13U, 0, rd, rs1, imm));
}
void jit_e_slti(struct emit_buf *e, int rd, int rs1, int32_t imm) { jit_emit32(e, emit_i(0x13U, 2, rd, rs1, imm)); }
void jit_e_sltiu(struct emit_buf *e, int rd, int rs1, int32_t imm) { jit_emit32(e, emit_i(0x13U, 3, rd, rs1, imm)); }
void jit_e_xori(struct emit_buf *e, int rd, int rs1, int32_t imm) { jit_emit32(e, emit_i(0x13U, 4, rd, rs1, imm)); }
void jit_e_ori(struct emit_buf *e, int rd, int rs1, int32_t imm) { jit_emit32(e, emit_i(0x13U, 6, rd, rs1, imm)); }
void jit_e_andi(struct emit_buf *e, int rd, int rs1, int32_t imm)
{
    if (rd == rs1 && rd >= 8 && rd <= 15 && imm >= -32 && imm <= 31) {
        uint32_t u = (uint32_t)imm;
        jit_emit16(e, (uint16_t)(0x8801U | (((u >> 5) & 1U) << 12) | ((uint32_t)(rd - 8) << 7) | ((u & 31U) << 2)));
        return;
    }
    jit_emit32(e, emit_i(0x13U, 7, rd, rs1, imm));
}
void jit_e_slli(struct emit_buf *e, int rd, int rs1, uint32_t sh)
{
    uint32_t s = sh & 31U;
    if (rd == rs1 && rd != R_ZERO && s != 0U) {
        jit_emit16(e, (uint16_t)(0x0002U | ((uint32_t)rd << 7) | (s << 2)));
        return;
    }
    jit_emit32(e, emit_i(0x13U, 1, rd, rs1, (int32_t)s));
}
void jit_e_srli(struct emit_buf *e, int rd, int rs1, uint32_t sh)
{
    uint32_t s = sh & 31U;
    if (rd == rs1 && rd >= 8 && rd <= 15 && s != 0U) {
        jit_emit16(e, (uint16_t)(0x8001U | ((uint32_t)(rd - 8) << 7) | (s << 2)));
        return;
    }
    jit_emit32(e, emit_i(0x13U, 5, rd, rs1, (int32_t)s));
}
void jit_e_srai(struct emit_buf *e, int rd, int rs1, uint32_t sh)
{
    uint32_t s = sh & 31U;
    if (rd == rs1 && rd >= 8 && rd <= 15 && s != 0U) {
        jit_emit16(e, (uint16_t)(0x8401U | ((uint32_t)(rd - 8) << 7) | (s << 2)));
        return;
    }
    jit_emit32(e, emit_i(0x13U, 5, rd, rs1, (int32_t)(0x400U | s)));
}
void jit_e_lui(struct emit_buf *e, int rd, uint32_t imm20)
{
    uint32_t u = imm20 & 0xfffffU;
    if (rd != R_ZERO && rd != R_SP && u != 0U && (u <= 31U || u >= 0xfffe0U)) {
        jit_emit16(e, (uint16_t)(0x6001U | (((u >> 5) & 1U) << 12) | ((uint32_t)rd << 7) | ((u & 31U) << 2)));
        return;
    }
    jit_emit32(e, 0x37U | ((uint32_t)rd << 7) | (u << 12));
}
void jit_e_add(struct emit_buf *e, int rd, int rs1, int rs2)
{
    if (rd != R_ZERO && rd == rs1 && rs2 != R_ZERO) {
        jit_emit16(e, (uint16_t)(0x9002U | ((uint32_t)rd << 7) | ((uint32_t)rs2 << 2)));
        return;
    }
    if (rd != R_ZERO && rd == rs2 && rs1 != R_ZERO) {
        jit_emit16(e, (uint16_t)(0x9002U | ((uint32_t)rd << 7) | ((uint32_t)rs1 << 2)));
        return;
    }
    jit_emit32(e, emit_r(0x33U, 0, 0x00, rd, rs1, rs2));
}
void jit_e_sub(struct emit_buf *e, int rd, int rs1, int rs2)
{
    if (rd == rs1 && rd >= 8 && rd <= 15 && rs2 >= 8 && rs2 <= 15) {
        jit_emit16(e, (uint16_t)(0x8c01U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs2 - 8) << 2)));
        return;
    }
    jit_emit32(e, emit_r(0x33U, 0, 0x20, rd, rs1, rs2));
}
void jit_e_mul(struct emit_buf *e, int rd, int rs1, int rs2) { jit_emit32(e, emit_r(0x33U, 0, 0x01, rd, rs1, rs2)); }
void jit_e_mulhu(struct emit_buf *e, int rd, int rs1, int rs2) { jit_emit32(e, emit_r(0x33U, 3, 0x01, rd, rs1, rs2)); }
void jit_e_div(struct emit_buf *e, int rd, int rs1, int rs2) { jit_emit32(e, emit_r(0x33U, 4, 0x01, rd, rs1, rs2)); }
void jit_e_divu(struct emit_buf *e, int rd, int rs1, int rs2) { jit_emit32(e, emit_r(0x33U, 5, 0x01, rd, rs1, rs2)); }
void jit_e_rem(struct emit_buf *e, int rd, int rs1, int rs2) { jit_emit32(e, emit_r(0x33U, 6, 0x01, rd, rs1, rs2)); }
void jit_e_remu(struct emit_buf *e, int rd, int rs1, int rs2) { jit_emit32(e, emit_r(0x33U, 7, 0x01, rd, rs1, rs2)); }
void jit_e_sll(struct emit_buf *e, int rd, int rs1, int rs2) { jit_emit32(e, emit_r(0x33U, 1, 0x00, rd, rs1, rs2)); }
void jit_e_slt(struct emit_buf *e, int rd, int rs1, int rs2) { jit_emit32(e, emit_r(0x33U, 2, 0x00, rd, rs1, rs2)); }
void jit_e_sltu(struct emit_buf *e, int rd, int rs1, int rs2) { jit_emit32(e, emit_r(0x33U, 3, 0x00, rd, rs1, rs2)); }
void jit_e_xor(struct emit_buf *e, int rd, int rs1, int rs2)
{
    if (rd >= 8 && rd <= 15) {
        if (rd == rs1 && rs2 >= 8 && rs2 <= 15) {
            jit_emit16(e, (uint16_t)(0x8c21U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs2 - 8) << 2)));
            return;
        }
        if (rd == rs2 && rs1 >= 8 && rs1 <= 15) {
            jit_emit16(e, (uint16_t)(0x8c21U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs1 - 8) << 2)));
            return;
        }
    }
    jit_emit32(e, emit_r(0x33U, 4, 0x00, rd, rs1, rs2));
}
void jit_e_srl(struct emit_buf *e, int rd, int rs1, int rs2) { jit_emit32(e, emit_r(0x33U, 5, 0x00, rd, rs1, rs2)); }
void jit_e_sra(struct emit_buf *e, int rd, int rs1, int rs2) { jit_emit32(e, emit_r(0x33U, 5, 0x20, rd, rs1, rs2)); }
void jit_e_or(struct emit_buf *e, int rd, int rs1, int rs2)
{
    if (rd >= 8 && rd <= 15) {
        if (rd == rs1 && rs2 >= 8 && rs2 <= 15) {
            jit_emit16(e, (uint16_t)(0x8c41U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs2 - 8) << 2)));
            return;
        }
        if (rd == rs2 && rs1 >= 8 && rs1 <= 15) {
            jit_emit16(e, (uint16_t)(0x8c41U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs1 - 8) << 2)));
            return;
        }
    }
    jit_emit32(e, emit_r(0x33U, 6, 0x00, rd, rs1, rs2));
}
void jit_e_and(struct emit_buf *e, int rd, int rs1, int rs2)
{
    if (rd >= 8 && rd <= 15) {
        if (rd == rs1 && rs2 >= 8 && rs2 <= 15) {
            jit_emit16(e, (uint16_t)(0x8c61U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs2 - 8) << 2)));
            return;
        }
        if (rd == rs2 && rs1 >= 8 && rs1 <= 15) {
            jit_emit16(e, (uint16_t)(0x8c61U | ((uint32_t)(rd - 8) << 7) | ((uint32_t)(rs1 - 8) << 2)));
            return;
        }
    }
    jit_emit32(e, emit_r(0x33U, 7, 0x00, rd, rs1, rs2));
}
void jit_e_lb(struct emit_buf *e, int rd, int rs1, int32_t imm) { jit_emit32(e, emit_i(0x03U, 0, rd, rs1, imm)); }
void jit_e_lh(struct emit_buf *e, int rd, int rs1, int32_t imm) { jit_emit32(e, emit_i(0x03U, 1, rd, rs1, imm)); }
void jit_e_lw(struct emit_buf *e, int rd, int rs1, int32_t imm)
{
    if (rs1 == R_SP && rd != R_ZERO && imm >= 0 && imm <= 252 && (imm & 3) == 0) {
        uint32_t u = (uint32_t)imm;
        jit_emit16(e, (uint16_t)(0x4002U | (((u >> 5) & 1U) << 12) | ((uint32_t)rd << 7) |
            (((u >> 2) & 7U) << 4) | (((u >> 6) & 3U) << 2)));
        return;
    }
    if (rs1 >= 8 && rs1 <= 15 && rd >= 8 && rd <= 15 && imm >= 0 && imm <= 124 && (imm & 3) == 0) {
        uint32_t u = (uint32_t)imm;
        jit_emit16(e, (uint16_t)(0x4000U | (((u >> 3) & 7U) << 10) | ((uint32_t)(rs1 - 8) << 7) |
            (((u >> 2) & 1U) << 6) | (((u >> 6) & 1U) << 5) | ((uint32_t)(rd - 8) << 2)));
        return;
    }
    jit_emit32(e, emit_i(0x03U, 2, rd, rs1, imm));
}
void jit_e_lbu(struct emit_buf *e, int rd, int rs1, int32_t imm) { jit_emit32(e, emit_i(0x03U, 4, rd, rs1, imm)); }
void jit_e_lhu(struct emit_buf *e, int rd, int rs1, int32_t imm) { jit_emit32(e, emit_i(0x03U, 5, rd, rs1, imm)); }
void jit_e_sb(struct emit_buf *e, int rs1, int rs2, int32_t imm) { jit_emit32(e, emit_s(0x23U, 0, rs1, rs2, imm)); }
void jit_e_sh(struct emit_buf *e, int rs1, int rs2, int32_t imm) { jit_emit32(e, emit_s(0x23U, 1, rs1, rs2, imm)); }
void jit_e_sw(struct emit_buf *e, int rs1, int rs2, int32_t imm)
{
    if (rs1 == R_SP && imm >= 0 && imm <= 252 && (imm & 3) == 0) {
        uint32_t u = (uint32_t)imm;
        jit_emit16(e, (uint16_t)(0xc002U | (((u >> 2) & 0xfU) << 9) | (((u >> 6) & 3U) << 7) | ((uint32_t)rs2 << 2)));
        return;
    }
    if (rs1 >= 8 && rs1 <= 15 && rs2 >= 8 && rs2 <= 15 && imm >= 0 && imm <= 124 && (imm & 3) == 0) {
        uint32_t u = (uint32_t)imm;
        jit_emit16(e, (uint16_t)(0xc000U | (((u >> 3) & 7U) << 10) | ((uint32_t)(rs1 - 8) << 7) |
            (((u >> 2) & 1U) << 6) | (((u >> 6) & 1U) << 5) | ((uint32_t)(rs2 - 8) << 2)));
        return;
    }
    jit_emit32(e, emit_s(0x23U, 2, rs1, rs2, imm));
}
void jit_e_jalr(struct emit_buf *e, int rd, int rs1, int32_t imm)
{
    if (imm == 0 && rs1 != R_ZERO) {
        if (rd == R_ZERO) {
            jit_emit16(e, (uint16_t)(0x8002U | ((uint32_t)rs1 << 7)));
            return;
        }
        if (rd == R_RA) {
            jit_emit16(e, (uint16_t)(0x9002U | ((uint32_t)rs1 << 7)));
            return;
        }
    }
    jit_emit32(e, emit_i(0x67U, 0, rd, rs1, imm));
}
void jit_e_c_beqz(struct emit_buf *e, int rs1, int32_t imm)
{
    uint32_t u = (uint32_t)imm;
    jit_emit16(e, (uint16_t)(0xc001U | (((u >> 8) & 1U) << 12) | (((u >> 3) & 3U) << 10) |
        ((uint32_t)(rs1 - 8) << 7) | (((u >> 6) & 3U) << 5) |
        (((u >> 1) & 3U) << 3) | (((u >> 5) & 1U) << 2)));
}
void jit_e_c_bnez(struct emit_buf *e, int rs1, int32_t imm)
{
    uint32_t u = (uint32_t)imm;
    jit_emit16(e, (uint16_t)(0xe001U | (((u >> 8) & 1U) << 12) | (((u >> 3) & 3U) << 10) |
        ((uint32_t)(rs1 - 8) << 7) | (((u >> 6) & 3U) << 5) |
        (((u >> 1) & 3U) << 3) | (((u >> 5) & 1U) << 2)));
}
void jit_e_c_beqz6(struct emit_buf *e, int rs1)
{
    jit_e_c_beqz(e, rs1, 6);
}
void jit_e_c_bnez6(struct emit_buf *e, int rs1)
{
    jit_e_c_bnez(e, rs1, 6);
}
void jit_e_mv(struct emit_buf *e, int rd, int rs1)
{
    if (rd == rs1) return;
    if (rd != R_ZERO && rs1 != R_ZERO) {
        jit_emit16(e, (uint16_t)(0x8002U | ((uint32_t)rd << 7) | ((uint32_t)rs1 << 2)));
        return;
    }
    jit_e_addi(e, rd, rs1, 0);
}
void jit_e_ret(struct emit_buf *e) { jit_emit16(e, 0x8082U); }

void jit_e_li32(struct emit_buf *e, int rd, uint32_t val)
{
    int32_t s = (int32_t)val;
    if (s >= -2048 && s <= 2047) {
        jit_e_addi(e, rd, R_ZERO, s);
        return;
    }
    uint32_t hi = (val + 0x800U) >> 12;
    int32_t lo = (int32_t)(val - (hi << 12));
    jit_e_lui(e, rd, hi);
    if (lo)
        jit_e_addi(e, rd, rd, lo);
}

void jit_e_li32_fixed(struct emit_buf *e, int rd, uint32_t val)
{
    uint32_t hi = (val + 0x800U) >> 12;
    int32_t lo = (int32_t)(val - (hi << 12));
    jit_emit32(e, 0x37U | ((uint32_t)rd << 7) | ((hi & 0xfffffU) << 12));
    jit_emit32(e, emit_i(0x13U, 0, rd, rd, lo));
}

uint32_t jit_e_br_ph(struct emit_buf *e)
{
    uint32_t at = e->off;
    jit_emit32(e, 0);
    return at;
}

uint32_t jit_e_cj_ph(struct emit_buf *e)
{
    uint32_t at = e->off;
    jit_emit16(e, 0);
    return at;
}

int jit_rc_find(const struct rcache *rc, int reg)
{
    for (int i = 0; i < rc->n; i++) {
        if (rc->guest[i] == reg)
            return i;
    }
    return -1;
}

static void jit_e_restore_borrowed(struct emit_buf *e, const struct rcache *rc)
{
    if (!rc->borrow_desc)
        return;
    jit_e_lui(e, R_A0, 0x1964fU);
    jit_e_sw(e, R_A0, R_ZERO, -0x360);
    for (int p = 0; p < 3; p++) {
        if ((rc->borrow_desc >> (p * 5)) & 31U) {
            jit_e_lw(e, g_pin_lo[p], R_S0, g_pin_guest[p] * 8);
            jit_e_lw(e, g_pin_hi[p], R_S0, g_pin_guest[p] * 8 + 4);
        }
    }
}

static void jit_e_flush_one(struct emit_buf *e, const struct rcache *rc, int i)
{
    int g = rc->guest[i];
    if (rc->mode[i] == RC_RO32)
        return;
    jit_e_sw(e, R_S0, rc->lo[i], g * 8);
    if (rc->mode[i] == RC_S32) {
        jit_e_srai(e, R_T3, rc->lo[i], 31U);
        jit_e_sw(e, R_S0, R_T3, g * 8 + 4);
    } else {
        jit_e_sw(e, R_S0, rc->hi[i], g * 8 + 4);
    }
}

void jit_e_flush_rc(struct emit_buf *e, const struct rcache *rc, int use_any)
{
    int all = use_any || rc->self_loop;
    for (int i = 0; i < rc->n; i++) {
        if (all ? rc->any_dirty[i] : rc->dirty[i])
            jit_e_flush_one(e, rc, i);
    }
    jit_e_restore_borrowed(e, rc);
}

void jit_e_flush_rc_mask(struct emit_buf *e, const struct rcache *rc, uint16_t mask)
{
    for (int i = 0; i < rc->n; i++) {
        if (mask & (1U << i))
            jit_e_flush_one(e, rc, i);
    }
    jit_e_restore_borrowed(e, rc);
}

void jit_e_load_x64(struct emit_buf *e, const struct rcache *rc, int reg, int lo, int hi)
{
    if (reg == 0) {
        jit_e_mv(e, lo, R_ZERO);
        jit_e_mv(e, hi, R_ZERO);
        return;
    }
    int slot = jit_rc_find(rc, reg);
    if (slot >= 0) {
        jit_e_mv(e, lo, rc->lo[slot]);
        if (rc->mode[slot] == RC_64)
            jit_e_mv(e, hi, rc->hi[slot]);
        else if (rc->mode[slot] == RC_S32)
            jit_e_srai(e, hi, rc->lo[slot], 31U);
        else
            jit_e_lw(e, hi, R_S0, reg * 8 + 4);
        return;
    }
    int plo, phi;
    if (pin_find(reg, &plo, &phi)) {
        jit_e_mv(e, lo, plo);
        jit_e_mv(e, hi, phi);
        return;
    }
    jit_e_lw(e, lo, R_S0, reg * 8);
    jit_e_lw(e, hi, R_S0, reg * 8 + 4);
}

void jit_e_store_x64(struct emit_buf *e, struct rcache *rc, int reg, int lo, int hi)
{
    if (reg == 0)
        return;
    int slot = jit_rc_find(rc, reg);
    if (slot >= 0) {
        jit_e_mv(e, rc->lo[slot], lo);
        if (rc->mode[slot] == RC_64)
            jit_e_mv(e, rc->hi[slot], hi);
        rc->dirty[slot] = 1;
        return;
    }
    int plo, phi;
    if (pin_find(reg, &plo, &phi)) {
        jit_e_mv(e, plo, lo);
        jit_e_mv(e, phi, hi);
        return;
    }
    jit_e_sw(e, R_S0, lo, reg * 8);
    jit_e_sw(e, R_S0, hi, reg * 8 + 4);
}

void jit_e_store_x32(struct emit_buf *e, struct rcache *rc, int reg, int lo)
{
    if (reg == 0)
        return;
    int slot = jit_rc_find(rc, reg);
    if (slot >= 0) {
        jit_e_mv(e, rc->lo[slot], lo);
        rc->dirty[slot] = 1;
        return;
    }
    int plo, phi;
    if (pin_find(reg, &plo, &phi)) {
        jit_e_mv(e, plo, lo);
        return;
    }
    jit_e_sw(e, R_S0, lo, reg * 8);
}

void jit_e_load_x32(struct emit_buf *e, const struct rcache *rc, int reg, int lo)
{
    if (reg == 0) {
        jit_e_mv(e, lo, R_ZERO);
        return;
    }
    int slot = jit_rc_find(rc, reg);
    if (slot >= 0) {
        jit_e_mv(e, lo, rc->lo[slot]);
        return;
    }
    int plo, phi;
    if (pin_find(reg, &plo, &phi)) {
        jit_e_mv(e, lo, plo);
        return;
    }
    jit_e_lw(e, lo, R_S0, reg * 8);
}

void jit_e_u_pc_add_lo(struct emit_buf *e, int32_t delta, int dst_lo)
{
    jit_e_lw(e, R_A2, R_S0, 0x200);
    jit_e_srli(e, R_A2, R_A2, 12);
    jit_e_slli(e, R_A2, R_A2, 12);
    if (delta == 0) {
        jit_e_mv(e, dst_lo, R_A2);
    } else if (delta >= -2048 && delta <= 2047) {
        jit_e_addi(e, dst_lo, R_A2, delta);
    } else if (delta > 2047 && delta < 4096) {
        jit_e_addi(e, R_A2, R_A2, 2047);
        jit_e_addi(e, dst_lo, R_A2, delta - 2047);
    } else {
        jit_e_li32(e, R_A0, (uint32_t)delta);
        jit_e_add(e, dst_lo, R_A2, R_A0);
    }
}

void jit_e_u_pc_add(struct emit_buf *e, int32_t delta, int dst_lo, int dst_hi)
{
    if (delta >= 0 && delta < 4096) {
        jit_e_u_pc_add_lo(e, delta, dst_lo);
        jit_e_lw(e, dst_hi, R_S0, 0x204);
        return;
    }
    jit_e_lw(e, R_A2, R_S0, 0x200);
    jit_e_srli(e, R_A2, R_A2, 12);
    jit_e_slli(e, R_A2, R_A2, 12);
    jit_e_li32(e, R_A0, (uint32_t)delta);
    int tlo = (dst_lo != R_A2) ? dst_lo : R_A0;
    jit_e_add(e, tlo, R_A2, R_A0);
    jit_e_sltu(e, R_A1, tlo, R_A2);
    if (tlo != dst_lo)
        jit_e_mv(e, dst_lo, tlo);
    if (delta < 0)
        jit_e_addi(e, R_A1, R_A1, -1);
    jit_e_lw(e, R_A2, R_S0, 0x204);
    jit_e_add(e, dst_hi, R_A2, R_A1);
}

void jit_e_chain_edge(struct mvpu_jit_state *js, struct emit_buf *e,
    int is_user, uint32_t start_pc, uint32_t pc_lo)
{
    int can_chain = 0;
    if (is_user)
        can_chain = (((pc_lo ^ start_pc) & ~0xfffU) == 0U && !(pc_lo & 1U));
    else
        can_chain = (pc_lo >= js->text_lo && pc_lo < js->text_hi && !(pc_lo & 1U));
    if (can_chain) {
        int slot = jit_table_find(js, pc_lo);
        uint32_t packed = (slot >= 0) ? js->table[slot].entry : 0U;
        if (packed || js->npatches < MVPU64_JIT_MAX_PATCHES) {
            int is_fwd = (pc_lo > start_pc);
            uint32_t b_exit = 0U;
            if (!is_fwd) {
                jit_e_addi(e, R_A1, R_ZERO, 48);
                b_exit = jit_e_br_ph(e);
            }
            if (packed) {
                uint32_t tpage = packed >> 17;
                uint32_t timem = packed & 0x1ffffU;
                if ((e->page_id <= MVPU64_JIT_HOT_SLOTS && tpage <= MVPU64_JIT_HOT_SLOTS) ||
                    tpage == e->page_id) {
                    jit_emit_j_imem(e, timem);
                    if (is_fwd)
                        return;
                } else if (tpage <= MVPU64_JIT_HOT_SLOTS) {
                    uint32_t hi = (timem + 0x800U) >> 12;
                    int32_t lo = (int32_t)(timem - (hi << 12));
                    jit_e_lui(e, R_A2, hi);
                    jit_e_jalr(e, R_ZERO, R_A2, lo);
                    if (is_fwd)
                        return;
                } else {
                    jit_e_li32(e, R_A2, packed);
                    jit_emit_jal_off(e, R_A1, MVPU64_JIT_DISPATCH_OFF);
                }
            } else {
                uint32_t site = e->off;
                uint32_t j_skip = jit_e_br_ph(e);
                jit_emit32(e, 0x00000013U);
                jit_emit32(e, 0x00000013U);
                jit_patch_j(e, j_skip, e->off);
                js->patches[js->npatches].page_id = (uint16_t)e->page_id;
                js->patches[js->npatches].site_off = (uint16_t)site;
                js->patches[js->npatches].tgt_pc = pc_lo;
                js->npatches++;
            }
            if (!is_fwd)
                jit_patch_b(e, b_exit, 4, R_S4, R_A1, e->off);
        }
    }
    if (is_user) {
        jit_e_li32(e, R_T0, pc_lo - (start_pc & ~0xfffU));
        jit_emit_jal_off(e, R_ZERO, MVPU64_JIT_UEXIT_OFF);
    } else {
        jit_e_li32(e, R_T0, pc_lo);
        jit_emit_jal_off(e, R_ZERO, MVPU64_JIT_EXIT_OFF);
    }
}

void jit_e_chain_const(struct mvpu_jit_state *js, struct emit_buf *e, const struct rcache *rc,
    int use_any, int is_user, uint32_t start_pc, uint32_t pc_lo, uint32_t add_done)
{
    jit_e_flush_rc(e, rc, use_any);
    jit_e_addi(e, R_S5, R_S5, (int32_t)add_done);
    jit_e_addi(e, R_S4, R_S4, -(int32_t)add_done);
    jit_e_chain_edge(js, e, is_user, start_pc, pc_lo);
}

void jit_e_chain_reg(struct emit_buf *e, const struct rcache *rc,
    int lo, int hi, uint32_t add_done)
{
    jit_e_flush_rc(e, rc, 0);
    jit_e_mv(e, R_T0, lo);
    jit_e_mv(e, R_T1, hi);
    jit_e_addi(e, R_A0, R_ZERO, (int32_t)add_done);
    jit_emit_jal_off(e, R_ZERO, MVPU64_JIT_CHAIN_OFF);
}

void jit_e_exit_const(struct emit_buf *e, const struct rcache *rc, int use_any,
    int is_user, uint32_t start_pc, uint32_t pc_lo, uint32_t add_done)
{
    jit_e_flush_rc(e, rc, use_any);
    if (add_done)
        jit_e_addi(e, R_S5, R_S5, (int32_t)add_done);
    if (is_user) {
        jit_e_mv(e, R_S4, R_ZERO);
        jit_e_li32(e, R_T0, pc_lo - (start_pc & ~0xfffU));
        jit_emit_jal_off(e, R_ZERO, MVPU64_JIT_UEXIT_OFF);
    } else {
        jit_e_li32(e, R_T0, pc_lo);
        jit_emit_jal_off(e, R_ZERO, MVPU64_JIT_EXIT_OFF);
    }
}

void jit_e_cmp_lt64(struct emit_buf *e, int is_signed, int dst, int lo1, int hi1, int lo2, int hi2)
{
    if (is_signed) jit_e_slt(e, R_A0, hi1, hi2);
    else jit_e_sltu(e, R_A0, hi1, hi2);
    jit_e_xor(e, R_A1, hi1, hi2);
    jit_e_sltiu(e, R_A1, R_A1, 1);
    jit_e_sltu(e, R_A2, lo1, lo2);
    jit_e_and(e, R_A1, R_A1, R_A2);
    jit_e_or(e, dst, R_A0, R_A1);
}

static void jit_tramp_seek(struct emit_buf *e, uint32_t off)
{
    if (e->off > off || off > e->cap)
        e->overflow = 1;
    e->off = off;
}

void jit_build_trampoline(struct emit_buf *e, uint32_t text_lo, uint32_t text_hi)
{
    jit_e_addi(e, R_SP, R_SP, -64);
    jit_e_sw(e, R_SP, R_RA, 60);
    jit_e_sw(e, R_SP, R_S0, 56);
    jit_e_sw(e, R_SP, R_S1, 52);
    jit_e_sw(e, R_SP, R_S2, 48);
    jit_e_sw(e, R_SP, R_S3, 44);
    jit_e_sw(e, R_SP, R_S4, 40);
    jit_e_sw(e, R_SP, R_S5, 36);
    jit_e_sw(e, R_SP, R_S6, 32);
    jit_e_sw(e, R_SP, R_S7, 28);
    jit_e_sw(e, R_SP, R_S8, 24);
    jit_e_sw(e, R_SP, R_S9, 20);
    jit_e_sw(e, R_SP, R_TP, 16);
    jit_e_sw(e, R_SP, R_S10, 12);
    jit_e_sw(e, R_SP, R_S11, 8);
    jit_e_li32(e, R_TP, MVPU64_JIT_BASE + 0x200U);
    jit_e_li32(e, R_S0, MVPU64_JIT_X_ADDR);
    jit_e_mv(e, R_S3, R_A0);
    jit_e_mv(e, R_S4, R_A1);
    jit_e_mv(e, R_S5, R_ZERO);
    jit_e_lw(e, R_S1, R_S0, 16);
    jit_e_lw(e, R_S2, R_S0, 20);
    jit_e_lw(e, R_S6, R_S0, 80);
    jit_e_lw(e, R_S7, R_S0, 84);
    jit_e_lw(e, R_S8, R_S0, 88);
    jit_e_lw(e, R_S9, R_S0, 92);
    jit_emit_jal_off(e, R_RA, MVPU64_JIT_DISPATCH_CALL_OFF);
    jit_e_sw(e, R_S0, R_S1, 16);
    jit_e_sw(e, R_S0, R_S2, 20);
    jit_e_sw(e, R_S0, R_S6, 80);
    jit_e_sw(e, R_S0, R_S7, 84);
    jit_e_sw(e, R_S0, R_S8, 88);
    jit_e_sw(e, R_S0, R_S9, 92);
    jit_e_slli(e, R_A0, R_S5, 1U);
    jit_e_srli(e, R_A0, R_A0, 1U);
    jit_e_lw(e, R_RA, R_SP, 60);
    jit_e_lw(e, R_S0, R_SP, 56);
    jit_e_lw(e, R_S1, R_SP, 52);
    jit_e_lw(e, R_S2, R_SP, 48);
    jit_e_lw(e, R_S3, R_SP, 44);
    jit_e_lw(e, R_S4, R_SP, 40);
    jit_e_lw(e, R_S5, R_SP, 36);
    jit_e_lw(e, R_S6, R_SP, 32);
    jit_e_lw(e, R_S7, R_SP, 28);
    jit_e_lw(e, R_S8, R_SP, 24);
    jit_e_lw(e, R_S9, R_SP, 20);
    jit_e_lw(e, R_TP, R_SP, 16);
    jit_e_lw(e, R_S10, R_SP, 12);
    jit_e_lw(e, R_S11, R_SP, 8);
    jit_e_addi(e, R_SP, R_SP, 64);
    jit_e_ret(e);

    jit_tramp_seek(e, MVPU64_JIT_VL_LD_W_OFF);
    jit_e_addi(e, R_A0, R_ZERO, 0x303);
    uint32_t j_ldw = jit_e_cj_ph(e);
    jit_tramp_seek(e, MVPU64_JIT_VL_LD_H_OFF);
    jit_e_addi(e, R_A0, R_ZERO, 0x201);
    uint32_t j_ldh = jit_e_cj_ph(e);
    jit_tramp_seek(e, MVPU64_JIT_VL_LD_HU_OFF);
    jit_e_addi(e, R_A0, R_ZERO, 0x101);
    uint32_t j_ldhu = jit_e_cj_ph(e);
    jit_tramp_seek(e, MVPU64_JIT_VL_LD_D_OFF);
    jit_e_addi(e, R_A0, R_ZERO, 0x407);
    uint32_t dr_tail = e->off;
    jit_patch_cj(e, j_ldw, dr_tail);
    jit_patch_cj(e, j_ldh, dr_tail);
    jit_patch_cj(e, j_ldhu, dr_tail);
    jit_e_lui(e, R_A7, MVPU64_JIT_VL_DR_ADDR >> 12);
    uint32_t j_ld_c = jit_e_cj_ph(e);

    jit_tramp_seek(e, MVPU64_JIT_VL_ST_W_OFF);
    jit_e_addi(e, R_A0, R_ZERO, 0x603);
    uint32_t j_stw = jit_e_cj_ph(e);
    jit_tramp_seek(e, MVPU64_JIT_VL_ST_H_OFF);
    jit_e_addi(e, R_A0, R_ZERO, 0x501);
    uint32_t j_sth = jit_e_cj_ph(e);
    jit_tramp_seek(e, MVPU64_JIT_VL_ST_D_OFF);
    jit_e_addi(e, R_A0, R_ZERO, 0x707);
    uint32_t dw_tail = e->off;
    jit_patch_cj(e, j_stw, dw_tail);
    jit_patch_cj(e, j_sth, dw_tail);
    jit_e_lui(e, R_A7, MVPU64_JIT_VL_DW_ADDR >> 12);
    uint32_t j_st_c = jit_e_cj_ph(e);

    jit_tramp_seek(e, MVPU64_JIT_UA_WR_W_OFF);
    jit_e_mv(e, R_A0, R_A1);
    jit_e_addi(e, R_A7, R_ZERO, 0);
    uint32_t j_wrw = jit_e_cj_ph(e);
    uint32_t ua_wr_d_b = e->off;
    jit_e_mv(e, R_A0, R_A1);
    jit_e_addi(e, R_A7, R_ZERO, 2);
    uint32_t ua_wr4 = e->off;
    jit_patch_cj(e, j_wrw, ua_wr4);
    jit_e_sb(e, R_A6, R_A0, 0);
    jit_e_srli(e, R_A0, R_A0, 8);
    jit_e_sb(e, R_A6, R_A0, 1);
    jit_e_srli(e, R_A0, R_A0, 8);
    jit_e_sb(e, R_A6, R_A0, 2);
    jit_e_srli(e, R_A0, R_A0, 8);
    jit_e_sb(e, R_A6, R_A0, 3);
    uint32_t b_wrw_ret = jit_e_br_ph(e);
    jit_e_addi(e, R_A7, R_A7, -1);
    uint32_t b_wrd_ret = jit_e_br_ph(e);
    jit_e_mv(e, R_A0, R_T2);
    jit_e_addi(e, R_A6, R_A6, 4);
    uint32_t j_wr4_loop = jit_e_cj_ph(e);
    jit_patch_cj(e, j_wr4_loop, ua_wr4);
    jit_patch_b(e, b_wrd_ret, 0, R_A7, R_ZERO, e->off);
    jit_e_jalr(e, R_ZERO, R_A2, 6);
    jit_patch_b(e, b_wrw_ret, 0, R_A7, R_ZERO, e->off);
    jit_e_jalr(e, R_ZERO, R_A2, 2);

    jit_tramp_seek(e, MVPU64_JIT_CHAIN_OFF);
    jit_e_add(e, R_S5, R_S5, R_A0);
    jit_e_addi(e, R_A1, R_ZERO, 48);
    uint32_t b1 = jit_e_br_ph(e);
    jit_e_addi(e, R_A1, R_ZERO, -1);
    uint32_t b_user = jit_e_br_ph(e);
    jit_e_li32(e, R_A1, text_lo);
    uint32_t b3 = jit_e_br_ph(e);
    jit_e_li32(e, R_A1, text_hi);
    uint32_t b4 = jit_e_br_ph(e);
    jit_e_mv(e, R_A6, R_T0);
    uint32_t j_lookup = jit_e_br_ph(e);

    uint32_t user_path = e->off;
    jit_e_lw(e, R_A1, R_S0, 0x27c);
    uint32_t bu0 = jit_e_br_ph(e);
    jit_e_addi(e, R_A6, R_T1, 0x40);
    jit_e_srli(e, R_A2, R_A6, 7);
    uint32_t bu2 = jit_e_br_ph(e);
    jit_e_srli(e, R_A1, R_T0, 8);
    jit_e_andi(e, R_A1, R_A1, MVPU64_VL_MASK_JIT);
    jit_e_slli(e, R_A1, R_A1, 4);
    jit_e_lui(e, R_A2, MVPU64_JIT_VL_PC_ADDR >> 12);
    jit_e_add(e, R_A1, R_A1, R_A2);
    jit_e_srli(e, R_A2, R_T0, 17);
    jit_e_slli(e, R_A2, R_A2, 17);
    jit_e_slli(e, R_A6, R_A6, 10);
    jit_e_or(e, R_A6, R_A6, R_A2);
    jit_e_or(e, R_A6, R_A6, R_S3);
    jit_e_lw(e, R_A2, R_A1, 0);
    uint32_t bu1 = jit_e_br_ph(e);
    jit_e_lw(e, R_A2, R_A1, 12);
    jit_e_andi(e, R_A6, R_T0, 0xff);
    jit_e_or(e, R_A6, R_A2, R_A6);
    uint32_t bu3 = jit_e_br_ph(e);

    uint32_t do_lookup = e->off;
    jit_patch_j(e, j_lookup, do_lookup);
    jit_e_srli(e, R_A1, R_A6, 1);
    jit_e_srli(e, R_A2, R_A6, 12);
    jit_e_xor(e, R_A1, R_A1, R_A2);
    jit_e_slli(e, R_A1, R_A1, 21);
    jit_e_srli(e, R_A1, R_A1, 17);
    jit_e_lui(e, R_A2, MVPU64_JIT_TBL_ADDR >> 12);
    jit_e_add(e, R_A1, R_A1, R_A2);
    jit_e_lw(e, R_A2, R_A1, 0);
    uint32_t b_w0 = jit_e_br_ph(e);
    jit_e_lw(e, R_A2, R_A1, 4);
    uint32_t j_w0 = jit_e_br_ph(e);
    uint32_t try_w1 = e->off;
    jit_patch_b(e, b_w0, 1, R_A2, R_A6, try_w1);
    jit_e_lw(e, R_A2, R_A1, 8);
    uint32_t b5 = jit_e_br_ph(e);
    jit_e_lw(e, R_A2, R_A1, 12);
    uint32_t have_ent = e->off;
    jit_patch_j(e, j_w0, have_ent);
    uint32_t b6 = jit_e_br_ph(e);
    uint32_t b_kern = jit_e_br_ph(e);
    jit_e_sw(e, R_S0, R_T0, 0x200);
    jit_e_sw(e, R_S0, R_T1, 0x204);
    uint32_t go_target = e->off;
    jit_patch_b(e, b_kern, 4, R_A6, R_ZERO, go_target);
    jit_e_sub(e, R_S4, R_S4, R_A0);
    jit_emit_jal_off(e, R_A1, MVPU64_JIT_DISPATCH_OFF);

    uint32_t no_chain = e->off;
    jit_patch_b(e, b_user, 1, R_T1, R_A1, user_path);
    jit_patch_b(e, b1, 4, R_S4, R_A1, no_chain);
    jit_patch_b(e, b3, 6, R_T0, R_A1, no_chain);
    jit_patch_b(e, b4, 7, R_T0, R_A1, no_chain);
    jit_patch_b(e, bu0, 1, R_A1, R_ZERO, no_chain);
    jit_patch_b(e, bu1, 1, R_A2, R_A6, no_chain);
    jit_patch_b(e, bu2, 1, R_A2, R_ZERO, no_chain);
    jit_patch_b(e, bu3, 0, R_A6, R_ZERO, no_chain);
    jit_patch_b(e, b5, 1, R_A2, R_A6, no_chain);
    jit_patch_b(e, b6, 0, R_A2, R_ZERO, no_chain);
    jit_e_sw(e, R_S0, R_T0, 0x200);
    jit_e_sw(e, R_S0, R_T1, 0x204);
    jit_e_ret(e);

    jit_tramp_seek(e, MVPU64_JIT_UA_RD_D_OFF);
    jit_e_andi(e, R_A7, R_A6, 3);
    uint32_t b_rdd_sh = jit_e_br_ph(e);
    jit_e_lw(e, R_A0, R_A6, 0);
    jit_e_lw(e, R_A1, R_A6, 4);
    jit_e_jalr(e, R_ZERO, R_A2, 4);
    jit_patch_b(e, b_rdd_sh, 1, R_A7, R_ZERO, e->off);
    jit_e_slli(e, R_A7, R_A7, 3);
    jit_e_andi(e, R_A6, R_A6, -4);
    jit_e_lw(e, R_A0, R_A6, 0);
    jit_e_lw(e, R_A1, R_A6, 4);
    jit_e_lw(e, R_T3, R_A6, 8);
    jit_e_srl(e, R_A0, R_A0, R_A7);
    jit_e_sub(e, R_A6, R_ZERO, R_A7);
    jit_e_sll(e, R_T3, R_T3, R_A6);
    jit_e_srl(e, R_A7, R_A1, R_A7);
    jit_e_sll(e, R_A1, R_A1, R_A6);
    jit_e_or(e, R_A0, R_A0, R_A1);
    jit_e_or(e, R_A1, R_A7, R_T3);
    jit_e_jalr(e, R_ZERO, R_A2, 4);

    jit_tramp_seek(e, MVPU64_JIT_UA_RD_HU_OFF);
    jit_e_lbu(e, R_A0, R_A6, 0);
    jit_e_lbu(e, R_A7, R_A6, 1);
    uint32_t j_rdh_join = jit_e_cj_ph(e);
    jit_tramp_seek(e, MVPU64_JIT_UA_RD_H_OFF);
    jit_e_lbu(e, R_A0, R_A6, 0);
    jit_e_lb(e, R_A7, R_A6, 1);
    jit_patch_cj(e, j_rdh_join, e->off);
    jit_e_slli(e, R_A7, R_A7, 8);
    jit_e_or(e, R_A0, R_A0, R_A7);
    jit_e_jalr(e, R_ZERO, R_A2, 4);

    jit_tramp_seek(e, MVPU64_JIT_EXIT_OFF);
    jit_e_sw(e, R_S0, R_T0, 0x200);
    jit_e_addi(e, R_T1, R_ZERO, -1);
    jit_e_sw(e, R_S0, R_T1, 0x204);
    jit_e_ret(e);

    jit_tramp_seek(e, MVPU64_JIT_UA_WR_H_OFF);
    jit_e_sb(e, R_A6, R_A1, 0);
    jit_e_srli(e, R_A7, R_A1, 8);
    jit_e_sb(e, R_A6, R_A7, 1);
    jit_e_jalr(e, R_ZERO, R_A2, 4);

    jit_tramp_seek(e, MVPU64_JIT_UEXIT_OFF);
    jit_e_lw(e, R_T2, R_S0, 0x200);
    jit_e_srli(e, R_T2, R_T2, 12);
    jit_e_slli(e, R_T2, R_T2, 12);
    jit_e_add(e, R_T3, R_T2, R_T0);
    jit_e_sltu(e, R_A0, R_T3, R_T2);
    jit_e_srai(e, R_A1, R_T0, 31);
    jit_e_add(e, R_A0, R_A0, R_A1);
    jit_e_lw(e, R_T1, R_S0, 0x204);
    jit_e_add(e, R_T1, R_T1, R_A0);
    jit_e_mv(e, R_T0, R_T3);
    jit_e_mv(e, R_A0, R_ZERO);
    jit_emit_j_imem(e, MVPU64_JIT_BASE + MVPU64_JIT_CHAIN_OFF);

    jit_tramp_seek(e, MVPU64_JIT_UA_WR_D_OFF);
    jit_e_andi(e, R_A7, R_A6, 3);
    uint32_t b_wrd_b = jit_e_br_ph(e);
    jit_patch_b(e, b_wrd_b, 1, R_A7, R_ZERO, ua_wr_d_b);
    jit_e_sw(e, R_A6, R_A1, 0);
    jit_e_sw(e, R_A6, R_T2, 4);
    jit_e_jalr(e, R_ZERO, R_A2, 6);

    jit_tramp_seek(e, MVPU64_JIT_VL_DR_OFF);
    jit_e_lui(e, R_A7, MVPU64_JIT_VL_DR_ADDR >> 12);
    uint32_t j_vl1 = jit_e_br_ph(e);
    jit_tramp_seek(e, MVPU64_JIT_VL_DW_OFF);
    jit_e_lui(e, R_A7, MVPU64_JIT_VL_DW_ADDR >> 12);
    uint32_t j_vl2 = jit_e_br_ph(e);
    jit_tramp_seek(e, MVPU64_JIT_VL_DR8_OFF);
    jit_e_addi(e, R_A0, R_ZERO, 7);
    jit_e_lui(e, R_A7, MVPU64_JIT_VL_DR_ADDR >> 12);
    uint32_t j_vl3 = jit_e_cj_ph(e);
    jit_tramp_seek(e, MVPU64_JIT_VL_DW8_OFF);
    jit_e_addi(e, R_A0, R_ZERO, 7);
    jit_e_lui(e, R_A7, MVPU64_JIT_VL_DW_ADDR >> 12);
    uint32_t vl_common = e->off;
    jit_patch_j(e, j_vl1, vl_common);
    jit_patch_j(e, j_vl2, vl_common);
    jit_patch_cj(e, j_vl3, vl_common);
    jit_patch_cj(e, j_ld_c, vl_common);
    jit_patch_cj(e, j_st_c, vl_common);
    jit_e_addi(e, R_A4, R_T1, 0x40);
    jit_e_srli(e, R_A6, R_A4, 7);
    uint32_t b_m2 = jit_e_br_ph(e);
    jit_e_srli(e, R_A6, R_T0, 8);
    jit_e_andi(e, R_A6, R_A6, MVPU64_VL_MASK_JIT);
    jit_e_slli(e, R_A6, R_A6, 4);
    jit_e_add(e, R_A6, R_A6, R_A7);
    jit_e_srli(e, R_A5, R_T0, 17);
    jit_e_slli(e, R_A5, R_A5, 17);
    jit_e_slli(e, R_A4, R_A4, 10);
    jit_e_or(e, R_A4, R_A4, R_A5);
    jit_e_or(e, R_A4, R_A4, R_S3);
    jit_e_lw(e, R_A7, R_A6, 0);
    uint32_t b_m1 = jit_e_br_ph(e);
    jit_e_andi(e, R_A4, R_T0, 0xff);
    jit_e_and(e, R_A7, R_A4, R_A0);
    uint32_t b_m3 = jit_e_br_ph(e);
    jit_e_lw(e, R_A5, R_A6, 8);
    jit_e_add(e, R_A5, R_A5, R_A4);
    jit_e_jalr(e, R_ZERO, R_A2, 0);

    uint32_t vl_ua_hit = e->off;
    jit_patch_b(e, b_m3, 1, R_A7, R_ZERO, vl_ua_hit);
    jit_e_srli(e, R_A5, R_A0, 8);
    uint32_t b_ua0 = jit_e_cj_ph(e);
    jit_e_andi(e, R_A5, R_A0, 7);
    jit_e_add(e, R_A5, R_A5, R_A4);
    jit_e_srli(e, R_A5, R_A5, 8);
    uint32_t b_ua1 = jit_e_cj_ph(e);
    jit_e_lw(e, R_A5, R_A6, 8);
    jit_e_add(e, R_A5, R_A5, R_A4);
    uint32_t j_ua_hit = jit_e_cj_ph(e);

    jit_tramp_seek(e, MVPU64_JIT_MISS_OFF);
    uint32_t vl_miss = e->off;
    jit_patch_b(e, b_m2, 1, R_A6, R_ZERO, vl_miss);
    jit_patch_cb(e, b_ua0, 0, R_A5, vl_miss);
    jit_patch_cb(e, b_ua1, 1, R_A5, vl_miss);
    jit_e_lui(e, R_A5, 0x1964fU);
    jit_e_addi(e, R_A5, R_A5, -0x380);
    jit_e_sw(e, R_A5, R_T4, 0);
    jit_e_sw(e, R_A5, R_T5, 4);
    jit_e_sw(e, R_A5, R_T6, 8);
    jit_e_sw(e, R_A5, R_A3, 12);
    jit_e_sw(e, R_A5, R_A2, 16);
    jit_e_sw(e, R_A5, R_S10, 20);
    jit_e_sw(e, R_A5, R_S11, 24);
    jit_e_lw(e, R_A7, R_A5, 32);
    uint32_t b_brest = jit_e_br_ph(e);
    uint32_t miss_ret = e->off;
    jit_e_lui(e, R_A7, 0x80000U);
    jit_e_or(e, R_S5, R_S5, R_A7);
    jit_e_ret(e);

    jit_tramp_seek(e, MVPU64_JIT_DISPATCH_CALL_OFF);
    jit_e_mv(e, R_A1, R_RA);
    if (e->off < MVPU64_JIT_DISPATCH_OFF)
        jit_emit16(e, 0x0001U);

    // Hot eDMA zone (pg<=HOT_SLOTS) direct jump; warm O(1) bump cache
    jit_tramp_seek(e, MVPU64_JIT_DISPATCH_OFF);
    jit_e_srli(e, R_A6, R_A2, 17U);
    jit_e_addi(e, R_A5, R_A6, -1);
    uint32_t b_warm = jit_e_br_ph(e);
    jit_e_slli(e, R_A7, R_A2, 15U);
    jit_e_srli(e, R_A7, R_A7, 15U);
    jit_e_jalr(e, R_ZERO, R_A7, 0);

    jit_patch_b(e, b_warm, 1, R_A5, R_ZERO, e->off);
    jit_e_andi(e, R_A7, R_A2, 511);
    jit_e_lui(e, R_A0, 0x1964fU);
    jit_e_addi(e, R_A0, R_A0, 0x200);
    jit_e_add(e, R_A0, R_A0, R_A6);
    jit_e_lbu(e, R_A5, R_A0, 0);
    uint32_t b_miss = jit_e_br_ph(e);
    jit_e_addi(e, R_A5, R_A5, -1);
    jit_e_slli(e, R_A5, R_A5, MVPU64_JIT_PAGE_SHIFT);
    jit_e_lui(e, R_A4, MVPU64_JIT_WARM_BASE >> 12);
    jit_e_add(e, R_A5, R_A5, R_A4);
    jit_e_add(e, R_A7, R_A7, R_A5);
    jit_e_jalr(e, R_ZERO, R_A7, 0);

    jit_patch_b(e, b_miss, 0, R_A5, R_ZERO, e->off);
    jit_e_lui(e, R_A4, 0x19650U);
    jit_e_addi(e, R_A4, R_A4, -0xe0);
    jit_e_lw(e, R_A5, R_A4, 0);
    jit_e_addi(e, R_T2, R_ZERO, (int32_t)MVPU64_JIT_WARM_SLOTS);
    uint32_t b_full = jit_e_br_ph(e);
    jit_e_addi(e, R_T2, R_A5, 1);
    jit_e_sw(e, R_A4, R_T2, 0);
    jit_e_sb(e, R_A0, R_T2, 0);
    jit_e_lui(e, R_T2, 0x19650U);
    jit_e_addi(e, R_T2, R_T2, -0x200);
    jit_e_slli(e, R_T3, R_A5, 1U);
    jit_e_add(e, R_T2, R_T2, R_T3);
    jit_e_sh(e, R_T2, R_A6, 0);
    jit_e_mv(e, R_T2, R_RA);
    jit_e_slli(e, R_A0, R_A5, MVPU64_JIT_PAGE_SHIFT);
    jit_e_lui(e, R_T0, MVPU64_JIT_WARM_BASE >> 12);
    jit_e_add(e, R_T3, R_A0, R_T0);
    jit_e_add(e, R_T3, R_T3, R_A7);
    jit_e_lui(e, R_T0, (0x19600000U + MVPU64_JIT_WARM_BASE) >> 12);
    jit_e_add(e, R_T4, R_A0, R_T0);
    jit_e_slli(e, R_A1, R_A6, MVPU64_JIT_PAGE_SHIFT);
    jit_e_lui(e, R_T0, 0x1964fU);
    jit_e_addi(e, R_T0, R_T0, -0x400);
    jit_e_lw(e, R_A0, R_T0, 104);
    jit_e_add(e, R_T5, R_A0, R_A1);
    jit_e_addi(e, R_T6, R_ZERO, (int32_t)(MVPU64_JIT_PAGE_SIZE / 256U));
    uint32_t cp_loop = e->off;
    jit_e_mv(e, R_A0, R_T4);
    jit_e_mv(e, R_A1, R_T5);
    {
        int32_t simd_rel = (int32_t)(0x00004040U - (e->imem_base + e->off));
        uint32_t u = (uint32_t)simd_rel;
        jit_emit32(e, 0x6fU | ((uint32_t)R_RA << 7) | (((u >> 20) & 1U) << 31) |
            (((u >> 1) & 0x3ffU) << 21) | (((u >> 11) & 1U) << 20) | (((u >> 12) & 0xffU) << 12));
    }
    jit_e_addi(e, R_T4, R_T4, 256);
    jit_e_addi(e, R_T5, R_T5, 256);
    jit_e_addi(e, R_T6, R_T6, -1);
    uint32_t b_cp = jit_e_br_ph(e);
    jit_patch_b(e, b_cp, 1, R_T6, R_ZERO, cp_loop);
    jit_e_mv(e, R_RA, R_T2);
    jit_e_jalr(e, R_ZERO, R_T3, 0);

    jit_patch_b(e, b_full, 7, R_A5, R_T2, e->off);
    jit_e_lw(e, R_T2, R_A4, 4);
    jit_e_addi(e, R_T2, R_T2, 1);
    jit_e_sw(e, R_A4, R_T2, 4);
    jit_e_mv(e, R_S4, R_ZERO);
    jit_e_jalr(e, R_ZERO, R_A1, 0);

    // inline L1 VL_DR/VL_DW refill
    uint32_t vl_l1 = e->off;
    jit_patch_b(e, b_m1, 1, R_A7, R_A4, vl_l1);
    jit_e_lui(e, R_A5, 0x1964fU);
    jit_e_addi(e, R_A5, R_A5, -0x400);
    jit_e_srli(e, R_A7, R_A0, 8);
    uint32_t r_ua_chk = jit_e_br_ph(e);
    jit_e_sw(e, R_A5, R_ZERO, 164);
    jit_e_and(e, R_A7, R_T0, R_A0);
    uint32_t r_m0 = jit_e_br_ph(e);
    uint32_t r_jchk = jit_e_cj_ph(e);
    jit_patch_b(e, r_ua_chk, 1, R_A7, R_ZERO, e->off);
    jit_e_andi(e, R_A4, R_T0, 0xff);
    jit_e_andi(e, R_A7, R_A0, 7);
    jit_e_add(e, R_A4, R_A4, R_A7);
    jit_e_srli(e, R_A4, R_A4, 8);
    uint32_t r_m0b = jit_e_br_ph(e);
    jit_e_sw(e, R_A5, R_A0, 164);
    jit_e_sw(e, R_A5, R_A1, 168);
    jit_e_sw(e, R_A5, R_T2, 172);
    jit_patch_cj(e, r_jchk, e->off);
    jit_e_mv(e, R_T2, R_A5);
    jit_e_lw(e, R_A7, R_S0, 0x254);
    jit_e_srli(e, R_A7, R_A7, 28);
    jit_e_addi(e, R_A7, R_A7, -8);
    uint32_t r_m1 = jit_e_br_ph(e);
    jit_e_srli(e, R_A0, R_T0, 12);
    jit_e_slli(e, R_A1, R_T1, 20);
    jit_e_or(e, R_A0, R_A0, R_A1);
    jit_e_srli(e, R_A1, R_T1, 12);
    jit_e_srli(e, R_A5, R_A0, 9);
    jit_e_xor(e, R_A5, R_A0, R_A5);
    jit_e_srli(e, R_A7, R_A0, 18);
    jit_e_xor(e, R_A5, R_A5, R_A7);
    jit_e_slli(e, R_A5, R_A5, 23);
    jit_e_srli(e, R_A5, R_A5, 19);
    jit_e_lui(e, R_A7, 0x19679U);
    jit_e_add(e, R_A5, R_A5, R_A7);
    jit_e_lw(e, R_T3, R_A5, 12);
    jit_e_andi(e, R_A7, R_T3, -256);
    jit_e_lw(e, R_A4, R_T2, 60);
    uint32_t r_m2 = jit_e_br_ph(e);
    jit_e_srli(e, R_A4, R_A6, 13);
    jit_e_andi(e, R_A4, R_A4, 1);
    uint32_t r_cw = jit_e_br_ph(e);
    jit_e_andi(e, R_A7, R_T3, 3);
    jit_e_addi(e, R_A7, R_A7, -3);
    uint32_t r_m3 = jit_e_br_ph(e);
    uint32_t r_jcu = jit_e_br_ph(e);
    jit_patch_b(e, r_cw, 1, R_A4, R_ZERO, e->off);
    jit_e_andi(e, R_A7, R_T3, 0x85);
    jit_e_addi(e, R_A7, R_A7, -0x85);
    uint32_t r_m4 = jit_e_br_ph(e);
    jit_patch_j(e, r_jcu, e->off);
    jit_e_lw(e, R_A7, R_S0, 0x27c);
    jit_e_andi(e, R_T3, R_T3, 0x10);
    uint32_t r_um = jit_e_br_ph(e);
    uint32_t r_m5 = jit_e_br_ph(e);
    uint32_t r_jvp = jit_e_br_ph(e);
    jit_patch_b(e, r_um, 0, R_A7, R_ZERO, e->off);
    uint32_t r_m6 = jit_e_br_ph(e);
    jit_patch_j(e, r_jvp, e->off);
    jit_e_lw(e, R_A7, R_A5, 0);
    uint32_t r_m7 = jit_e_br_ph(e);
    jit_e_lw(e, R_A7, R_A5, 4);
    uint32_t r_m8 = jit_e_br_ph(e);
    jit_e_lw(e, R_A0, R_A5, 8);
    jit_e_srli(e, R_A7, R_T0, 8);
    jit_e_andi(e, R_A7, R_A7, 15);
    jit_e_slli(e, R_A7, R_A7, 8);
    jit_e_or(e, R_A0, R_A0, R_A7);
    jit_e_lui(e, R_A7, 0x80000U);
    jit_e_sub(e, R_A0, R_A0, R_A7);
    jit_e_lw(e, R_A7, R_T2, 64);
    uint32_t r_m9 = jit_e_br_ph(e);
    jit_e_lw(e, R_T3, R_T2, 40);
    uint32_t r_smp = jit_e_br_ph(e);

    // UP L1 lookup
    jit_e_srli(e, R_A1, R_A0, 8);
    jit_e_lw(e, R_A5, R_T2, 68);
    jit_e_and(e, R_A5, R_A1, R_A5);
    jit_e_slli(e, R_A7, R_A5, 3);
    jit_e_lui(e, R_T3, 0x19646U);
    jit_e_add(e, R_A7, R_A7, R_T3);
    jit_e_lui(e, R_T3, 0x80000U);
    jit_e_or(e, R_A1, R_A1, R_T3);
    jit_e_lui(e, R_T3, 0xc0000U);
    jit_e_addi(e, R_T3, R_T3, -1);
    jit_e_lw(e, R_A0, R_A7, 0);
    jit_e_and(e, R_A0, R_A0, R_T3);
    uint32_t r_uw0 = jit_e_br_ph(e);
    jit_e_lw(e, R_A0, R_A7, 4);
    jit_e_and(e, R_A0, R_A0, R_T3);
    uint32_t r_m10 = jit_e_br_ph(e);
    uint32_t r_uw1_c = jit_e_br_ph(e);
    jit_e_lw(e, R_A0, R_A7, 4);
    jit_e_lui(e, R_T3, 0x40000U);
    jit_e_or(e, R_A0, R_A0, R_T3);
    jit_e_sw(e, R_A7, R_A0, 4);
    jit_patch_b(e, r_uw1_c, 0, R_A4, R_ZERO, e->off);
    jit_e_slli(e, R_A1, R_A5, 1);
    jit_e_ori(e, R_A1, R_A1, 1);
    jit_e_mv(e, R_T3, R_ZERO);
    uint32_t r_juh = jit_e_br_ph(e);
    jit_patch_b(e, r_uw0, 0, R_A0, R_A1, e->off);
    uint32_t r_uw0_c = jit_e_br_ph(e);
    jit_e_lw(e, R_A0, R_A7, 0);
    jit_e_lui(e, R_T3, 0x40000U);
    jit_e_or(e, R_A0, R_A0, R_T3);
    jit_e_sw(e, R_A7, R_A0, 0);
    jit_patch_b(e, r_uw0_c, 0, R_A4, R_ZERO, e->off);
    jit_e_slli(e, R_A1, R_A5, 1);
    jit_e_addi(e, R_T3, R_ZERO, 1);
    jit_patch_j(e, r_juh, e->off);
    jit_e_lui(e, R_A7, 0x19647U);
    jit_e_add(e, R_A5, R_A5, R_A7);
    jit_e_sb(e, R_A5, R_T3, 0);
    jit_e_slli(e, R_A5, R_A1, 8);
    jit_e_lui(e, R_A7, 0x19650U);
    jit_e_add(e, R_A5, R_A5, R_A7);
    jit_e_lui(e, R_A7, 0x1964eU);
    uint32_t r_urd = jit_e_br_ph(e);
    jit_e_addi(e, R_A7, R_A7, 0x400);
    jit_patch_b(e, r_urd, 0, R_A4, R_ZERO, e->off);
    uint32_t r_jrf = jit_e_br_ph(e);

    // SMP L1 DCache lookup
    jit_patch_b(e, r_smp, 1, R_T3, R_ZERO, e->off);
    jit_e_srli(e, R_A5, R_A0, 8);
    jit_e_andi(e, R_A5, R_A5, 127);
    jit_e_slli(e, R_A7, R_A5, 3);
    jit_e_lui(e, R_T3, 0x19678U);
    jit_e_add(e, R_A7, R_A7, R_T3);
    jit_e_lw(e, R_A1, R_T2, 72);
    jit_e_or(e, R_A1, R_A0, R_A1);
    jit_e_or(e, R_A1, R_A1, R_A4);
    jit_e_lw(e, R_T3, R_A7, 0);
    uint32_t r_sw0_w = jit_e_br_ph(e);
    jit_e_andi(e, R_T3, R_T3, -2);
    jit_patch_b(e, r_sw0_w, 1, R_A4, R_ZERO, e->off);
    uint32_t r_sw0 = jit_e_br_ph(e);
    jit_e_lw(e, R_T3, R_A7, 4);
    uint32_t r_sw1_w = jit_e_br_ph(e);
    jit_e_andi(e, R_T3, R_T3, -2);
    jit_patch_b(e, r_sw1_w, 1, R_A4, R_ZERO, e->off);
    uint32_t r_m11 = jit_e_br_ph(e);
    jit_e_slli(e, R_A1, R_A5, 1);
    jit_e_ori(e, R_A1, R_A1, 1);
    jit_e_mv(e, R_T3, R_ZERO);
    uint32_t r_jsh = jit_e_br_ph(e);
    jit_patch_b(e, r_sw0, 0, R_T3, R_A1, e->off);
    jit_e_slli(e, R_A1, R_A5, 1);
    jit_e_addi(e, R_T3, R_ZERO, 1);
    jit_patch_j(e, r_jsh, e->off);
    jit_e_lui(e, R_A7, 0x19679U);
    jit_e_addi(e, R_A7, R_A7, -0x800);
    jit_e_add(e, R_A5, R_A5, R_A7);
    jit_e_sb(e, R_A5, R_T3, 0);
    jit_e_slli(e, R_A5, R_A1, 8);
    jit_e_lui(e, R_A7, 0x19660U);
    jit_e_add(e, R_A5, R_A5, R_A7);
    jit_e_lui(e, R_A7, 0x19678U);
    jit_e_addi(e, R_A7, R_A7, 0x400);
    uint32_t r_srd = jit_e_br_ph(e);
    jit_e_addi(e, R_A7, R_A7, 0x200);
    jit_patch_b(e, r_srd, 0, R_A4, R_ZERO, e->off);

    // rev + VL update
    jit_patch_j(e, r_jrf, e->off);
    jit_e_slli(e, R_A1, R_A1, 1);
    jit_e_add(e, R_A7, R_A7, R_A1);
    jit_e_lhu(e, R_A0, R_A7, 0);
    jit_e_slli(e, R_A1, R_T0, 15);
    jit_e_srli(e, R_A1, R_A1, 23);
    jit_e_addi(e, R_T3, R_ZERO, 512);
    uint32_t r_sk1 = jit_e_br_ph(e);
    uint32_t r_sk2 = jit_e_br_ph(e);
    jit_e_slli(e, R_A0, R_A0, 4);
    jit_e_srli(e, R_T3, R_A6, 13);
    jit_e_slli(e, R_T3, R_T3, 13);
    jit_e_add(e, R_A0, R_A0, R_T3);
    jit_e_lw(e, R_T3, R_A0, 8);
    uint32_t r_sk3 = jit_e_br_ph(e);
    jit_e_sw(e, R_A0, R_ZERO, 0);
    uint32_t r_skd = e->off;
    jit_patch_b(e, r_sk1, 7, R_A0, R_T3, r_skd);
    jit_patch_b(e, r_sk2, 0, R_A0, R_A1, r_skd);
    jit_patch_b(e, r_sk3, 1, R_T3, R_A5, r_skd);
    jit_e_sh(e, R_A7, R_A1, 0);
    jit_e_srli(e, R_A0, R_T0, 17);
    jit_e_slli(e, R_A0, R_A0, 17);
    jit_e_addi(e, R_T3, R_T1, 0x40);
    jit_e_slli(e, R_T3, R_T3, 10);
    jit_e_or(e, R_A0, R_A0, R_T3);
    jit_e_or(e, R_A0, R_A0, R_S3);
    jit_e_sw(e, R_A6, R_A0, 0);
    jit_e_sw(e, R_A6, R_A5, 8);
    jit_e_lw(e, R_T3, R_T2, 76);
    jit_e_addi(e, R_T3, R_T3, 1);
    jit_e_sw(e, R_T2, R_T3, 76);
    jit_e_andi(e, R_A4, R_T0, 0xff);
    jit_e_add(e, R_A5, R_A5, R_A4);
    uint32_t j_l1_ret = jit_e_cj_ph(e);

    uint32_t vl_c_refill = e->off;
    jit_e_srli(e, R_A7, R_A6, 13);
    jit_e_andi(e, R_A7, R_A7, 1);
    uint32_t vl_c_common = e->off;
    jit_e_addi(e, R_SP, R_SP, -48);
    jit_e_sw(e, R_SP, R_RA, 44);
    jit_e_sw(e, R_SP, R_TP, 40);
    jit_e_sw(e, R_SP, R_GP, 36);
    jit_e_sw(e, R_SP, R_T0, 32);
    jit_e_sw(e, R_SP, R_T1, 28);
    jit_e_sw(e, R_SP, R_T4, 24);
    jit_e_sw(e, R_SP, R_T5, 20);
    jit_e_sw(e, R_SP, R_T6, 16);
    jit_e_sw(e, R_SP, R_A2, 12);
    jit_e_sw(e, R_SP, R_A3, 8);
    jit_e_lw(e, R_A0, R_T2, 116);
    jit_e_mv(e, R_A1, R_T0);
    jit_e_mv(e, R_A2, R_T1);
    jit_e_mv(e, R_A3, R_A7);
    jit_e_lw(e, R_T3, R_T2, 120);
    jit_e_jalr(e, R_RA, R_T3, 0);
    jit_e_mv(e, R_A5, R_A0);
    jit_e_lw(e, R_RA, R_SP, 44);
    jit_e_lw(e, R_TP, R_SP, 40);
    jit_e_lw(e, R_GP, R_SP, 36);
    jit_e_lw(e, R_T0, R_SP, 32);
    jit_e_lw(e, R_T1, R_SP, 28);
    jit_e_lw(e, R_T4, R_SP, 24);
    jit_e_lw(e, R_T5, R_SP, 20);
    jit_e_lw(e, R_T6, R_SP, 16);
    jit_e_lw(e, R_A2, R_SP, 12);
    jit_e_lw(e, R_A3, R_SP, 8);
    jit_e_addi(e, R_SP, R_SP, 48);
    jit_e_lui(e, R_T2, 0x1964fU);
    jit_e_addi(e, R_T2, R_T2, -0x400);
    jit_e_lw(e, R_S3, R_T2, 124);
    uint32_t r_cfail = jit_e_br_ph(e);
    jit_e_andi(e, R_A4, R_T0, 0xff);
    uint32_t vl_refill_ret = e->off;
    jit_patch_cj(e, j_l1_ret, vl_refill_ret);
    jit_e_lw(e, R_A0, R_T2, 164);
    uint32_t b_rf_ua = jit_e_br_ph(e);
    jit_e_jalr(e, R_ZERO, R_A2, 0);
    jit_patch_b(e, b_rf_ua, 1, R_A0, R_ZERO, e->off);
    jit_e_lw(e, R_A1, R_T2, 168);
    jit_e_lw(e, R_T2, R_T2, 172);
    jit_e_and(e, R_A7, R_A4, R_A0);
    uint32_t r_rf_ua = jit_e_br_ph(e);
    jit_e_jalr(e, R_ZERO, R_A2, 0);
    jit_patch_b(e, r_cfail, 0, R_A5, R_ZERO, vl_miss);

    jit_patch_b(e, r_m0, 1, R_A7, R_ZERO, vl_miss);
    jit_patch_b(e, r_m0b, 1, R_A4, R_ZERO, vl_miss);
    jit_patch_b(e, r_m1, 1, R_A7, R_ZERO, vl_miss);
    jit_patch_b(e, r_m2, 1, R_A7, R_A4, vl_c_refill);
    jit_patch_b(e, r_m3, 1, R_A7, R_ZERO, vl_c_refill);
    jit_patch_b(e, r_m4, 1, R_A7, R_ZERO, vl_c_refill);
    jit_patch_b(e, r_m5, 1, R_T3, R_ZERO, vl_c_refill);
    jit_patch_b(e, r_m6, 0, R_T3, R_ZERO, vl_miss);
    jit_patch_b(e, r_m7, 1, R_A7, R_A0, vl_c_refill);
    jit_patch_b(e, r_m8, 1, R_A7, R_A1, vl_c_refill);
    jit_patch_b(e, r_m9, 7, R_A0, R_A7, vl_miss);
    jit_patch_b(e, r_m10, 1, R_A0, R_A1, vl_c_refill);
    jit_patch_b(e, r_m11, 1, R_T3, R_A1, vl_c_refill);

    uint32_t borrow_restore = e->off;
    jit_patch_b(e, b_brest, 1, R_A7, R_ZERO, borrow_restore);
    jit_e_sw(e, R_A5, R_ZERO, 32);
    for (int p = 0; p < 3; p++) {
        if (p > 0)
            jit_e_srli(e, R_A7, R_A7, 5);
        jit_e_andi(e, R_A4, R_A7, 31);
        uint32_t b_skip = jit_e_br_ph(e);
        jit_e_slli(e, R_A4, R_A4, 3);
        jit_e_add(e, R_A4, R_A4, R_S0);
        jit_e_sw(e, R_A4, g_pin_lo[p], 0);
        jit_e_sw(e, R_A4, g_pin_hi[p], 4);
        jit_e_lw(e, g_pin_lo[p], R_S0, g_pin_guest[p] * 8);
        jit_e_lw(e, g_pin_hi[p], R_S0, g_pin_guest[p] * 8 + 4);
        jit_patch_b(e, b_skip, 0, R_A4, R_ZERO, e->off);
    }
    jit_emit_j_imem(e, MVPU64_JIT_BASE + miss_ret);

    jit_tramp_seek(e, MVPU64_JIT_UA_RD_W_OFF);
    jit_e_andi(e, R_A7, R_A6, 3);
    jit_e_slli(e, R_A7, R_A7, 3);
    jit_e_andi(e, R_A6, R_A6, -4);
    jit_e_lw(e, R_A0, R_A6, 0);
    jit_e_lw(e, R_A1, R_A6, 4);
    jit_e_srl(e, R_A0, R_A0, R_A7);
    jit_e_sub(e, R_A7, R_ZERO, R_A7);
    jit_e_sll(e, R_A1, R_A1, R_A7);
    jit_e_or(e, R_A0, R_A0, R_A1);
    jit_e_jalr(e, R_ZERO, R_A2, 2);

    jit_tramp_seek(e, MVPU64_JIT_VL_XDR_OFF);
    jit_e_lui(e, R_A7, MVPU64_JIT_VL_DR_ADDR >> 12);
    uint32_t j_xva = jit_e_cj_ph(e);
    jit_tramp_seek(e, MVPU64_JIT_VL_XDW_OFF);
    jit_e_lui(e, R_A7, MVPU64_JIT_VL_DW_ADDR >> 12);
    jit_patch_cj(e, j_xva, e->off);
    jit_e_andi(e, R_A4, R_A0, 0xf8);
    jit_e_xor(e, R_A0, R_A0, R_A4);
    jit_e_add(e, R_A4, R_A4, R_S0);
    jit_e_lw(e, R_T1, R_A4, 4);
    jit_e_lw(e, R_A4, R_A4, 0);
    jit_e_srai(e, R_A5, R_T0, 31U);
    jit_e_add(e, R_T0, R_T0, R_A4);
    jit_e_sltu(e, R_A4, R_T0, R_A4);
    jit_e_add(e, R_T1, R_T1, R_A5);
    jit_e_add(e, R_T1, R_T1, R_A4);
    jit_emit_j_imem(e, MVPU64_JIT_BASE + vl_common);

    // SMP acquire/fence coherence check
    jit_tramp_seek(e, MVPU64_JIT_SMP_CHK_OFF);
    jit_e_lui(e, R_A0, 0x1964fU);
    jit_e_addi(e, R_A0, R_A0, -0x400);
    jit_e_lw(e, R_A1, R_A0, 40);
    uint32_t s_done = jit_e_br_ph(e);
    jit_e_lw(e, R_A1, R_A0, 84);
    uint32_t s_m0 = jit_e_br_ph(e);
    jit_e_lw(e, R_T2, R_A1, 0);
    uint32_t s_m1 = jit_e_br_ph(e);
    jit_e_lw(e, R_A1, R_A0, 88);
    jit_e_lw(e, R_T2, R_A1, 0);
    jit_e_lw(e, R_T3, R_A0, 92);
    uint32_t s_m2 = jit_e_br_ph(e);
    jit_e_lw(e, R_A1, R_A0, 100);
    jit_e_lw(e, R_T2, R_A1, 0);
    jit_e_lw(e, R_T3, R_A0, 96);
    uint32_t s_m3 = jit_e_br_ph(e);
    jit_emit32(e, 0x0330000fU); // fence rw, rw
    jit_patch_b(e, s_done, 0, R_A1, R_ZERO, e->off);
    jit_e_jalr(e, R_ZERO, R_A2, 0);
    uint32_t s_bail = e->off;
    jit_patch_b(e, s_m0, 0, R_A1, R_ZERO, s_bail);
    jit_patch_b(e, s_m1, 1, R_T2, R_ZERO, s_bail);
    jit_patch_b(e, s_m2, 1, R_T2, R_T3, s_bail);
    jit_patch_b(e, s_m3, 1, R_T2, R_T3, s_bail);
    jit_e_mv(e, R_T2, R_A0);
    jit_e_sw(e, R_T2, R_ZERO, 164);
    jit_e_addi(e, R_A7, R_ZERO, 2);
    jit_emit_j_imem(e, MVPU64_JIT_BASE + vl_c_common);

    uint32_t vl_ua_dispatch = e->off;
    jit_patch_cj(e, j_ua_hit, vl_ua_dispatch);
    jit_patch_b(e, r_rf_ua, 1, R_A7, R_ZERO, vl_ua_dispatch);
    jit_e_mv(e, R_A6, R_A5);
    jit_e_srli(e, R_A7, R_A0, 8);
    jit_e_addi(e, R_A7, R_A7, -4);
    uint32_t d_rdd = jit_e_br_ph(e);
    jit_patch_b(e, d_rdd, 0, R_A7, R_ZERO, MVPU64_JIT_UA_RD_D_OFF);
    jit_e_addi(e, R_A7, R_A7, 1);
    uint32_t d_rdw = jit_e_br_ph(e);
    jit_patch_b(e, d_rdw, 0, R_A7, R_ZERO, MVPU64_JIT_UA_RD_W_OFF);
    jit_e_addi(e, R_A7, R_A7, -4);
    uint32_t d_wrd = jit_e_br_ph(e);
    jit_patch_b(e, d_wrd, 0, R_A7, R_ZERO, MVPU64_JIT_UA_WR_D_OFF);
    jit_e_addi(e, R_A7, R_A7, 1);
    uint32_t d_wrw = jit_e_br_ph(e);
    jit_patch_b(e, d_wrw, 0, R_A7, R_ZERO, MVPU64_JIT_UA_WR_W_OFF);
    jit_e_addi(e, R_A7, R_A7, 1);
    uint32_t d_wrh = jit_e_br_ph(e);
    jit_patch_b(e, d_wrh, 0, R_A7, R_ZERO, MVPU64_JIT_UA_WR_H_OFF);
    jit_e_addi(e, R_A7, R_A7, 3);
    uint32_t d_rdh = jit_e_br_ph(e);
    jit_patch_b(e, d_rdh, 0, R_A7, R_ZERO, MVPU64_JIT_UA_RD_H_OFF);
    uint32_t d_rdhu = jit_e_cj_ph(e);
    jit_patch_cj(e, d_rdhu, MVPU64_JIT_UA_RD_HU_OFF);
}

