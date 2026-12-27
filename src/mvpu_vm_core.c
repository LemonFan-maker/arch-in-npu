#include "mvpu_vm_abi.h"

#include <stddef.h>
#include <stdint.h>

// sram layout
#define SRAM_SIMD_ARGS 0x19645000U
#define SRAM_STATE_BASE 0x19645400U
#define SRAM_CACHE_TAGS 0x19646000U
#define SRAM_CACHE_LRU 0x19647000U
#define SRAM_CACHE_DATA 0x19650000U

// 128KB 2-way cache
#define CACHE_LINE_SHIFT 8U
#define CACHE_LINE_SIZE (1U << CACHE_LINE_SHIFT)
#define CACHE_LINE_MASK (CACHE_LINE_SIZE - 1U)
#define CACHE_NUM_SETS 256U
#define CACHE_SET_MASK (CACHE_NUM_SETS - 1U)
#define CACHE_TAG_SHIFT (CACHE_LINE_SHIFT + 8U)
#define CACHE_TAG_VALID (1U << 31)
#define CACHE_TAG_DIRTY (1U << 30)
#define CACHE_TAG_MASK 0x3fffffffU

#ifndef HOST_SIM
typedef void (*simd_copy256_fn)(uint32_t dst, uint32_t src);
#define mvpu_simd_copy256 ((simd_copy256_fn)0x00004040U)
#else
#include <string.h>
static uint32_t g_host_tags[CACHE_NUM_SETS * 2U];
static uint8_t g_host_lru[CACHE_NUM_SETS];
static uint8_t g_host_data[CACHE_NUM_SETS * 2U * CACHE_LINE_SIZE];
static struct mvpu_rv32_state g_host_cpu;
static void mvpu_simd_copy256(uint8_t *dst, const uint8_t *src)
{
    memcpy(dst, src, CACHE_LINE_SIZE);
}
#endif

struct vm_ctx {
    struct mvpu_vm_ctrl *ctrl;
    struct mvpu_rv32_state *cpu;
    uint32_t *tags;
    uint8_t *lru;
    uint8_t *cdata;
    uint8_t *ram;
    uint32_t ram_iova;
    uint32_t ram_size;
    uint32_t use_cache;
    uint32_t hits;
    uint32_t misses;
    uint32_t wbs;
    uint32_t tx_head;
    uint32_t tx_tail;
    uint32_t rx_head;
    uint32_t rx_tail;
    uint32_t exit_code;
};

static inline uint32_t mulh_s(uint32_t a, uint32_t b)
{
#ifndef HOST_SIM
    uint32_t r;
    __asm__("mulh %0, %1, %2" : "=r"(r) : "r"(a), "r"(b));
    return r;
#else
    return (uint32_t)(((int64_t)(int32_t)a * (int64_t)(int32_t)b) >> 32);
#endif
}

static inline uint32_t mulhsu_s(uint32_t a, uint32_t b)
{
#ifndef HOST_SIM
    uint32_t r;
    __asm__("mulhsu %0, %1, %2" : "=r"(r) : "r"(a), "r"(b));
    return r;
#else
    return (uint32_t)(((int64_t)(int32_t)a * (uint64_t)b) >> 32);
#endif
}

static inline uint32_t mulhu_s(uint32_t a, uint32_t b)
{
#ifndef HOST_SIM
    uint32_t r;
    __asm__("mulhu %0, %1, %2" : "=r"(r) : "r"(a), "r"(b));
    return r;
#else
    return (uint32_t)(((uint64_t)a * (uint64_t)b) >> 32);
#endif
}

__attribute__((noinline))
static uint8_t *cache_miss(struct vm_ctx *v, uint32_t ofs, uint32_t set, uint32_t tag, int is_write)
{
    uint32_t way = v->lru[set] & 1U;
    uint32_t slot = (set << 1) | way;
    uint32_t cur = v->tags[slot];
    uint8_t *line = v->cdata + (slot << CACHE_LINE_SHIFT);

    v->misses++;
    if ((cur & (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) == (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) {
        uint32_t old_ofs = ((cur & CACHE_TAG_MASK) << CACHE_TAG_SHIFT) | (set << CACHE_LINE_SHIFT);
        v->wbs++;
#ifndef HOST_SIM
        mvpu_simd_copy256(v->ram_iova + old_ofs, (uint32_t)(uintptr_t)line);
#else
        mvpu_simd_copy256(v->ram + old_ofs, line);
#endif
    }

    uint32_t new_ofs = ofs & ~CACHE_LINE_MASK;
#ifndef HOST_SIM
    mvpu_simd_copy256((uint32_t)(uintptr_t)line, v->ram_iova + new_ofs);
#else
    mvpu_simd_copy256(line, v->ram + new_ofs);
#endif
    v->tags[slot] = tag | CACHE_TAG_VALID | (is_write ? CACHE_TAG_DIRTY : 0U);
    v->lru[set] = (uint8_t)(way ^ 1U);
    return line;
}

static inline uint8_t *cache_lookup(struct vm_ctx *v, uint32_t ofs, int is_write)
{
    uint32_t set = (ofs >> CACHE_LINE_SHIFT) & CACHE_SET_MASK;
    uint32_t tag = (ofs >> CACHE_TAG_SHIFT) & CACHE_TAG_MASK;
    uint32_t want = CACHE_TAG_VALID | tag;
    uint32_t s0 = set << 1;
    uint32_t *tp = v->tags + s0;

    uint32_t t0 = tp[0];
    if ((t0 & (CACHE_TAG_VALID | CACHE_TAG_MASK)) == want) {
        if (is_write && !(t0 & CACHE_TAG_DIRTY))
            tp[0] = t0 | CACHE_TAG_DIRTY;
        v->lru[set] = 1U;
        return v->cdata + (s0 << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK);
    }
    uint32_t t1 = tp[1];
    if ((t1 & (CACHE_TAG_VALID | CACHE_TAG_MASK)) == want) {
        if (is_write && !(t1 & CACHE_TAG_DIRTY))
            tp[1] = t1 | CACHE_TAG_DIRTY;
        v->lru[set] = 0U;
        return v->cdata + ((s0 + 1U) << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK);
    }
    return cache_miss(v, ofs, set, tag, is_write) + (ofs & CACHE_LINE_MASK);
}

static void cache_flush_all(struct vm_ctx *v)
{
    for (uint32_t slot = 0; slot < CACHE_NUM_SETS * 2U; slot++) {
        uint32_t cur = v->tags[slot];
        if ((cur & (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) == (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) {
            uint32_t set = slot >> 1;
            uint32_t old_ofs = ((cur & CACHE_TAG_MASK) << CACHE_TAG_SHIFT) | (set << CACHE_LINE_SHIFT);
            uint8_t *line = v->cdata + (slot << CACHE_LINE_SHIFT);
            v->wbs++;
#ifndef HOST_SIM
            mvpu_simd_copy256(v->ram_iova + old_ofs, (uint32_t)(uintptr_t)line);
#else
            mvpu_simd_copy256(v->ram + old_ofs, line);
#endif
        }
        v->tags[slot] = 0U;
    }
}

static inline uint8_t mem_ld1(struct vm_ctx *v, uint32_t ofs)
{
    if (!v->use_cache)
        return v->ram[ofs];
    return *cache_lookup(v, ofs, 0);
}

static inline uint16_t mem_ld2(struct vm_ctx *v, uint32_t ofs)
{
    if (!v->use_cache) {
        if ((ofs & 1U) == 0)
            return *(const uint16_t *)(v->ram + ofs);
        return (uint16_t)v->ram[ofs] | ((uint16_t)v->ram[ofs + 1U] << 8);
    }
    if ((ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - 2U) {
        uint8_t *p = cache_lookup(v, ofs, 0);
        if ((ofs & 1U) == 0)
            return *(const uint16_t *)p;
        return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
    }
    return (uint16_t)mem_ld1(v, ofs) | ((uint16_t)mem_ld1(v, ofs + 1U) << 8);
}

static inline uint32_t mem_ld4(struct vm_ctx *v, uint32_t ofs)
{
    if (!v->use_cache) {
        if ((ofs & 3U) == 0)
            return *(const uint32_t *)(v->ram + ofs);
        return (uint32_t)v->ram[ofs] | ((uint32_t)v->ram[ofs + 1U] << 8) |
            ((uint32_t)v->ram[ofs + 2U] << 16) | ((uint32_t)v->ram[ofs + 3U] << 24);
    }
    if ((ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - 4U) {
        uint8_t *p = cache_lookup(v, ofs, 0);
        if ((ofs & 3U) == 0)
            return *(const uint32_t *)p;
        return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
            ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    }
    return (uint32_t)mem_ld1(v, ofs) | ((uint32_t)mem_ld1(v, ofs + 1U) << 8) |
        ((uint32_t)mem_ld1(v, ofs + 2U) << 16) | ((uint32_t)mem_ld1(v, ofs + 3U) << 24);
}

static inline void mem_st1(struct vm_ctx *v, uint32_t ofs, uint8_t val)
{
    if (!v->use_cache) {
        v->ram[ofs] = val;
        return;
    }
    *cache_lookup(v, ofs, 1) = val;
}

static inline void mem_st2(struct vm_ctx *v, uint32_t ofs, uint16_t val)
{
    if (!v->use_cache) {
        if ((ofs & 1U) == 0) {
            *(uint16_t *)(v->ram + ofs) = val;
        } else {
            v->ram[ofs] = (uint8_t)(val & 0xffU);
            v->ram[ofs + 1U] = (uint8_t)(val >> 8);
        }
        return;
    }
    if ((ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - 2U) {
        uint8_t *p = cache_lookup(v, ofs, 1);
        if ((ofs & 1U) == 0) {
            *(uint16_t *)p = val;
        } else {
            p[0] = (uint8_t)(val & 0xffU);
            p[1] = (uint8_t)(val >> 8);
        }
        return;
    }
    mem_st1(v, ofs, (uint8_t)(val & 0xffU));
    mem_st1(v, ofs + 1U, (uint8_t)(val >> 8));
}

static inline void mem_st4(struct vm_ctx *v, uint32_t ofs, uint32_t val)
{
    if (!v->use_cache) {
        if ((ofs & 3U) == 0) {
            *(uint32_t *)(v->ram + ofs) = val;
        } else {
            v->ram[ofs] = (uint8_t)(val & 0xffU);
            v->ram[ofs + 1U] = (uint8_t)((val >> 8) & 0xffU);
            v->ram[ofs + 2U] = (uint8_t)((val >> 16) & 0xffU);
            v->ram[ofs + 3U] = (uint8_t)(val >> 24);
        }
        return;
    }
    if ((ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - 4U) {
        uint8_t *p = cache_lookup(v, ofs, 1);
        if ((ofs & 3U) == 0) {
            *(uint32_t *)p = val;
        } else {
            p[0] = (uint8_t)(val & 0xffU);
            p[1] = (uint8_t)((val >> 8) & 0xffU);
            p[2] = (uint8_t)((val >> 16) & 0xffU);
            p[3] = (uint8_t)(val >> 24);
        }
        return;
    }
    mem_st1(v, ofs, (uint8_t)(val & 0xffU));
    mem_st1(v, ofs + 1U, (uint8_t)((val >> 8) & 0xffU));
    mem_st1(v, ofs + 2U, (uint8_t)((val >> 16) & 0xffU));
    mem_st1(v, ofs + 3U, (uint8_t)(val >> 24));
}

static inline void uart_putc(struct vm_ctx *v, uint8_t ch)
{
    uint32_t next = (v->tx_head + 1U) & MVPU_VM_TX_MASK;
    if (next == v->tx_tail) {
        v->exit_code = MVPU_VM_EXIT_TXFULL;
        return;
    }
    v->ctrl->tx_buf[v->tx_head] = ch;
    v->tx_head = next;
    if (((v->tx_head - v->tx_tail) & MVPU_VM_TX_MASK) >= MVPU_VM_TX_SIZE - 16U)
        v->exit_code = MVPU_VM_EXIT_TXFULL;
}

static inline uint32_t mmio_load(struct vm_ctx *v, uint32_t addr)
{
    if (addr == 0x10000005U)
        return 0x60U | (v->rx_head != v->rx_tail ? 1U : 0U);
    if (addr == 0x10000000U) {
        if (v->rx_head != v->rx_tail) {
            uint8_t ch = v->ctrl->rx_buf[v->rx_tail];
            v->rx_tail = (v->rx_tail + 1U) & MVPU_VM_RX_MASK;
            return ch;
        }
        return 0U;
    }
    if (addr == 0x1100bff8U)
        return v->cpu->timerl;
    if (addr == 0x1100bffcU)
        return v->cpu->timerh;
    return 0U;
}

static inline uint32_t mmio_store(struct vm_ctx *v, uint32_t addr, uint32_t val)
{
    if (addr == 0x10000000U) {
        uart_putc(v, (uint8_t)(val & 0xffU));
    } else if (addr == 0x11004000U) {
        v->cpu->timermatchl = val;
    } else if (addr == 0x11004004U) {
        v->cpu->timermatchh = val;
    } else if (addr == 0x11100000U) {
        v->exit_code = val;
        return val;
    }
    return 0U;
}

static uint32_t rv32_step_batch(struct vm_ctx *v, uint32_t elapsed_us, uint32_t count)
{
    struct mvpu_rv32_state *st = v->cpu;
    uint32_t *regs = st->regs;
    uint32_t ram_size = v->ram_size;

    uint32_t new_timer = st->timerl + elapsed_us;
    if (new_timer < st->timerl)
        st->timerh++;
    st->timerl = new_timer;

    if ((st->timerh > st->timermatchh ||
        (st->timerh == st->timermatchh && st->timerl > st->timermatchl)) &&
        (st->timermatchh || st->timermatchl)) {
        st->extraflags &= ~4U;
        st->mip |= (1U << 7);
    } else {
        st->mip &= ~(1U << 7);
    }

    if (st->extraflags & 4U) {
        v->exit_code = MVPU_VM_EXIT_WFI;
        return 0U;
    }

    uint32_t trap = 0U;
    uint32_t rval = 0U;
    uint32_t pc = st->pc;
    uint32_t cycle = st->cyclel;
    uint32_t done = 0U;
    uint32_t use_cache = v->use_cache;
    uint32_t last_pc_line = 0xffffffffU;
    const uint8_t *last_pc_ptr = NULL;
    uint32_t local_accesses = 0U;

    if ((st->mip & (1U << 7)) && (st->mie & (1U << 7)) && (st->mstatus & 0x8U)) {
        trap = 0x80000007U;
        pc -= 4U;
    } else {
        for (; done < count; done++) {
            uint32_t ofs_pc = pc - MVPU_VM_RAM_BASE;
            cycle++;

            if (ofs_pc >= ram_size) {
                trap = 2U;
                break;
            }
            if (ofs_pc & 3U) {
                trap = 1U;
                break;
            }

            uint32_t ir;
            if (use_cache) {
                local_accesses++;
                uint32_t pc_line = ofs_pc & ~CACHE_LINE_MASK;
                if (pc_line == last_pc_line) {
                    ir = *(const uint32_t *)(last_pc_ptr + (ofs_pc & CACHE_LINE_MASK));
                } else {
                    uint8_t *p = cache_lookup(v, pc_line, 0);
                    last_pc_line = pc_line;
                    last_pc_ptr = p;
                    ir = *(const uint32_t *)(p + (ofs_pc & CACHE_LINE_MASK));
                }
            } else {
                ir = *(const uint32_t *)(v->ram + ofs_pc);
            }
            uint32_t rdid = (ir >> 7) & 0x1fU;
            rval = 0U;

            switch (ir & 0x7fU) {
            case 0x37U:
                rval = ir & 0xfffff000U;
                break;
            case 0x17U:
                rval = pc + (ir & 0xfffff000U);
                break;
            case 0x6fU: {
                int32_t rel = (int32_t)(((ir & 0x80000000U) >> 11) |
                    ((ir & 0x7fe00000U) >> 20) |
                    ((ir & 0x00100000U) >> 9) |
                    (ir & 0x000ff000U));
                if (rel & 0x00100000)
                    rel |= (int32_t)0xffe00000U;
                rval = pc + 4U;
                pc = pc + (uint32_t)rel - 4U;
                break;
            }
            case 0x67U: {
                int32_t imm = (int32_t)ir >> 20;
                rval = pc + 4U;
                pc = ((regs[(ir >> 15) & 0x1fU] + (uint32_t)imm) & ~1U) - 4U;
                break;
            }
            case 0x63U: {
                uint32_t imm = ((ir & 0xf00U) >> 7) | ((ir & 0x7e000000U) >> 20) |
                    ((ir & 0x80U) << 4) | ((ir >> 31) << 12);
                if (imm & 0x1000U)
                    imm |= 0xffffe000U;
                int32_t rs1 = (int32_t)regs[(ir >> 15) & 0x1fU];
                int32_t rs2 = (int32_t)regs[(ir >> 20) & 0x1fU];
                uint32_t tgt = pc + imm - 4U;
                rdid = 0U;
                switch ((ir >> 12) & 7U) {
                case 0: if (rs1 == rs2) pc = tgt; break;
                case 1: if (rs1 != rs2) pc = tgt; break;
                case 4: if (rs1 < rs2) pc = tgt; break;
                case 5: if (rs1 >= rs2) pc = tgt; break;
                case 6: if ((uint32_t)rs1 < (uint32_t)rs2) pc = tgt; break;
                case 7: if ((uint32_t)rs1 >= (uint32_t)rs2) pc = tgt; break;
                default: trap = 3U; break;
                }
                break;
            }
            case 0x03U: {
                uint32_t rs1 = regs[(ir >> 15) & 0x1fU];
                int32_t imm = (int32_t)ir >> 20;
                uint32_t addr = rs1 + (uint32_t)imm;
                uint32_t ofs = addr - MVPU_VM_RAM_BASE;
                if (ofs >= ram_size - 3U) {
                    if (addr >= 0x10000000U && addr < 0x12000000U) {
                        rval = mmio_load(v, addr);
                    } else {
                        trap = 6U;
                        rval = addr;
                    }
                } else {
                    uint32_t prev_m = v->misses;
                    if (use_cache)
                        local_accesses++;
                    switch ((ir >> 12) & 7U) {
                    case 0: rval = (uint32_t)(int32_t)(int8_t)mem_ld1(v, ofs); break;
                    case 1: rval = (uint32_t)(int32_t)(int16_t)mem_ld2(v, ofs); break;
                    case 2: rval = mem_ld4(v, ofs); break;
                    case 4: rval = mem_ld1(v, ofs); break;
                    case 5: rval = mem_ld2(v, ofs); break;
                    default: trap = 3U; break;
                    }
                    if (v->misses != prev_m)
                        last_pc_line = 0xffffffffU;
                }
                break;
            }
            case 0x23U: {
                uint32_t rs1 = regs[(ir >> 15) & 0x1fU];
                uint32_t rs2 = regs[(ir >> 20) & 0x1fU];
                uint32_t imm = ((ir >> 7) & 0x1fU) | ((ir & 0xfe000000U) >> 20);
                if (imm & 0x800U)
                    imm |= 0xfffff000U;
                uint32_t addr = rs1 + imm;
                uint32_t ofs = addr - MVPU_VM_RAM_BASE;
                rdid = 0U;
                if (ofs >= ram_size - 3U) {
                    if (addr >= 0x10000000U && addr < 0x12000000U) {
                        if (mmio_store(v, addr, rs2) != 0U) {
                            st->pc = pc + 4U;
                            if (st->cyclel > cycle) st->cycleh++;
                            st->cyclel = cycle;
                            v->hits += local_accesses;
                            return done + 1U;
                        }
                    } else {
                        trap = 8U;
                        rval = addr;
                    }
                } else {
                    uint32_t prev_m = v->misses;
                    if (use_cache)
                        local_accesses++;
                    switch ((ir >> 12) & 7U) {
                    case 0: mem_st1(v, ofs, (uint8_t)rs2); break;
                    case 1: mem_st2(v, ofs, (uint16_t)rs2); break;
                    case 2: mem_st4(v, ofs, rs2); break;
                    default: trap = 3U; break;
                    }
                    if (v->misses != prev_m)
                        last_pc_line = 0xffffffffU;
                }
                break;
            }
            case 0x13U:
            case 0x33U: {
                int32_t imm = (int32_t)ir >> 20;
                uint32_t rs1 = regs[(ir >> 15) & 0x1fU];
                uint32_t is_reg = (ir >> 5) & 1U;
                uint32_t rs2 = is_reg ? regs[(ir >> 20) & 0x1fU] : (uint32_t)imm;
                uint32_t f3 = (ir >> 12) & 7U;
                if (is_reg && (ir & 0x02000000U)) {
                    switch (f3) {
                    case 0: rval = rs1 * rs2; break;
                    case 1: rval = mulh_s(rs1, rs2); break;
                    case 2: rval = mulhsu_s(rs1, rs2); break;
                    case 3: rval = mulhu_s(rs1, rs2); break;
                    case 4:
                        if (rs2 == 0U) rval = 0xffffffffU;
                        else if (rs1 == 0x80000000U && rs2 == 0xffffffffU) rval = rs1;
                        else rval = (uint32_t)((int32_t)rs1 / (int32_t)rs2);
                        break;
                    case 5:
                        rval = (rs2 == 0U) ? 0xffffffffU : (rs1 / rs2);
                        break;
                    case 6:
                        if (rs2 == 0U) rval = rs1;
                        else if (rs1 == 0x80000000U && rs2 == 0xffffffffU) rval = 0U;
                        else rval = (uint32_t)((int32_t)rs1 % (int32_t)rs2);
                        break;
                    case 7:
                        rval = (rs2 == 0U) ? rs1 : (rs1 % rs2);
                        break;
                    }
                } else {
                    switch (f3) {
                    case 0: rval = (is_reg && (ir & 0x40000000U)) ? (rs1 - rs2) : (rs1 + rs2); break;
                    case 1: rval = rs1 << (rs2 & 0x1fU); break;
                    case 2: rval = ((int32_t)rs1 < (int32_t)rs2) ? 1U : 0U; break;
                    case 3: rval = (rs1 < rs2) ? 1U : 0U; break;
                    case 4: rval = rs1 ^ rs2; break;
                    case 5: rval = (ir & 0x40000000U) ? (uint32_t)((int32_t)rs1 >> (rs2 & 0x1fU)) : (rs1 >> (rs2 & 0x1fU)); break;
                    case 6: rval = rs1 | rs2; break;
                    case 7: rval = rs1 & rs2; break;
                    }
                }
                break;
            }
            case 0x0fU:
                rdid = 0U;
                break;
            case 0x73U: {
                uint32_t csrno = ir >> 20;
                uint32_t uop = (ir >> 12) & 7U;
                if (uop & 3U) {
                    uint32_t rs1imm = (ir >> 15) & 0x1fU;
                    uint32_t rs1 = regs[rs1imm];
                    uint32_t wval = rs1;
                    switch (csrno) {
                    case 0x340U: rval = st->mscratch; break;
                    case 0x305U: rval = st->mtvec; break;
                    case 0x304U: rval = st->mie; break;
                    case 0xc00U: rval = cycle; break;
                    case 0x344U: rval = st->mip; break;
                    case 0x341U: rval = st->mepc; break;
                    case 0x300U: rval = st->mstatus; break;
                    case 0x342U: rval = st->mcause; break;
                    case 0x343U: rval = st->mtval; break;
                    case 0xf11U: rval = 0xff0ff0ffU; break;
                    case 0x301U: rval = 0x40401101U; break;
                    case 0x140U:
                        if (v->rx_head != v->rx_tail) {
                            rval = v->ctrl->rx_buf[v->rx_tail];
                            v->rx_tail = (v->rx_tail + 1U) & MVPU_VM_RX_MASK;
                        } else {
                            rval = 0xffffffffU;
                        }
                        break;
                    default: rval = 0U; break;
                    }
                    switch (uop) {
                    case 1: wval = rs1; break;
                    case 2: wval = rval | rs1; break;
                    case 3: wval = rval & ~rs1; break;
                    case 5: wval = rs1imm; break;
                    case 6: wval = rval | rs1imm; break;
                    case 7: wval = rval & ~rs1imm; break;
                    }
                    switch (csrno) {
                    case 0x340U: st->mscratch = wval; break;
                    case 0x305U: st->mtvec = wval; break;
                    case 0x304U: st->mie = wval; break;
                    case 0x344U: st->mip = wval; break;
                    case 0x341U: st->mepc = wval; break;
                    case 0x300U: st->mstatus = wval; break;
                    case 0x342U: st->mcause = wval; break;
                    case 0x343U: st->mtval = wval; break;
                    case 0x139U: uart_putc(v, (uint8_t)(wval & 0xffU)); break;
                    default: break;
                    }
                } else if (uop == 0U) {
                    rdid = 0U;
                    if ((csrno & 0xffU) == 0x02U) {
                        uint32_t sm = st->mstatus;
                        uint32_t sf = st->extraflags;
                        st->mstatus = ((sm & 0x80U) >> 4) | ((sf & 3U) << 11) | 0x80U;
                        st->extraflags = (sf & ~3U) | ((sm >> 11) & 3U);
                        pc = st->mepc - 4U;
                    } else if (csrno == 0U) {
                        trap = (st->extraflags & 3U) ? 12U : 9U;
                    } else if (csrno == 1U) {
                        trap = 4U;
                    } else if (csrno == 0x105U) {
                        st->mstatus |= 8U;
                        st->extraflags |= 4U;
                        if (st->cyclel > cycle) st->cycleh++;
                        st->cyclel = cycle;
                        st->pc = pc + 4U;
                        v->hits += local_accesses;
                        v->exit_code = MVPU_VM_EXIT_WFI;
                        return done + 1U;
                    } else {
                        trap = 3U;
                    }
                } else {
                    trap = 3U;
                }
                break;
            }
            case 0x2fU: {
                uint32_t rs1 = regs[(ir >> 15) & 0x1fU] - MVPU_VM_RAM_BASE;
                uint32_t rs2 = regs[(ir >> 20) & 0x1fU];
                uint32_t amo = (ir >> 27) & 0x1fU;
                if (rs1 >= ram_size - 3U) {
                    trap = 8U;
                    rval = rs1 + MVPU_VM_RAM_BASE;
                } else {
                    uint32_t prev_m = v->misses;
                    if (use_cache)
                        local_accesses += 2U;
                    rval = mem_ld4(v, rs1);
                    uint32_t dowrite = 1U;
                    switch (amo) {
                    case 2:
                        dowrite = 0U;
                        st->extraflags = (st->extraflags & 7U) | (rs1 << 3);
                        break;
                    case 3:
                        rval = ((st->extraflags >> 3) != (rs1 & 0x1fffffffU)) ? 1U : 0U;
                        dowrite = !rval;
                        break;
                    case 1: break;
                    case 0: rs2 += rval; break;
                    case 4: rs2 ^= rval; break;
                    case 12: rs2 &= rval; break;
                    case 8: rs2 |= rval; break;
                    case 16: rs2 = ((int32_t)rs2 < (int32_t)rval) ? rs2 : rval; break;
                    case 20: rs2 = ((int32_t)rs2 > (int32_t)rval) ? rs2 : rval; break;
                    case 24: rs2 = (rs2 < rval) ? rs2 : rval; break;
                    case 28: rs2 = (rs2 > rval) ? rs2 : rval; break;
                    default: trap = 3U; dowrite = 0U; break;
                    }
                    if (dowrite)
                        mem_st4(v, rs1, rs2);
                    if (v->misses != prev_m)
                        last_pc_line = 0xffffffffU;
                }
                break;
            }
            default:
                trap = 3U;
                break;
            }

            if (trap) {
                st->pc = pc;
                break;
            }
            if (rdid)
                regs[rdid] = rval;
            pc += 4U;

            if (v->exit_code != MVPU_VM_EXIT_BUDGET) {
                if (st->cyclel > cycle) st->cycleh++;
                st->cyclel = cycle;
                st->pc = pc;
                v->hits += local_accesses;
                return done + 1U;
            }
        }
    }

    if (trap) {
        if (trap & 0x80000000U) {
            st->mcause = trap;
            st->mtval = 0U;
            pc += 4U;
        } else {
            st->mcause = trap - 1U;
            st->mtval = (trap > 5U && trap <= 8U) ? rval : pc;
        }
        st->mepc = pc;
        st->mstatus = ((st->mstatus & 0x08U) << 4) | ((st->extraflags & 3U) << 11);
        pc = st->mtvec;
        st->extraflags |= 3U;
    }

    if (st->cyclel > cycle)
        st->cycleh++;
    st->cyclel = cycle;
    st->pc = pc;
    v->hits += local_accesses;
    return done;
}

#ifdef HOST_SIM
void mvpu_vm_run_slice_host(struct mvpu_vm_ctrl *ctrl, uint8_t *ram_ptr)
#else
__attribute__((section(".text.entry"), noinline))
void mvpu_vm_main(uint32_t ctrl_iova)
#endif
{
    struct vm_ctx v;
#ifdef HOST_SIM
    v.ctrl = ctrl;
    v.cpu = &g_host_cpu;
    v.tags = g_host_tags;
    v.lru = g_host_lru;
    v.cdata = g_host_data;
    v.ram = ram_ptr;
    v.ram_iova = ctrl->ram_iova;
#else
    struct mvpu_vm_ctrl *ctrl = (struct mvpu_vm_ctrl *)(uintptr_t)ctrl_iova;
    v.ctrl = ctrl;
    v.cpu = (struct mvpu_rv32_state *)(uintptr_t)SRAM_STATE_BASE;
    v.tags = (uint32_t *)(uintptr_t)SRAM_CACHE_TAGS;
    v.lru = (uint8_t *)(uintptr_t)SRAM_CACHE_LRU;
    v.cdata = (uint8_t *)(uintptr_t)SRAM_CACHE_DATA;
    v.ram_iova = ctrl->ram_iova;
    v.ram = (uint8_t *)(uintptr_t)v.ram_iova;
#endif
    v.ram_size = ctrl->ram_size;
    v.use_cache = ctrl->use_cache;
    v.hits = 0U;
    v.misses = 0U;
    v.wbs = 0U;
    v.tx_head = ctrl->tx_head;
    v.tx_tail = ctrl->tx_tail;
    v.rx_head = ctrl->rx_head;
    v.rx_tail = ctrl->rx_tail;
    v.exit_code = MVPU_VM_EXIT_BUDGET;

#ifndef HOST_SIM
    volatile uint32_t *sargs = (volatile uint32_t *)(uintptr_t)SRAM_SIMD_ARGS;
    for (uint32_t i = 0; i < 128U; i++)
        sargs[i] = 0U;
#endif

    if (ctrl->simd_selftest) {
#ifndef HOST_SIM
        mvpu_simd_copy256(SRAM_CACHE_DATA, v.ram_iova);
        volatile uint32_t *sram = (volatile uint32_t *)(uintptr_t)SRAM_CACHE_DATA;
        sram[0] ^= 0x5a5a5a5aU;
        mvpu_simd_copy256(v.ram_iova + 256U, SRAM_CACHE_DATA);
        ctrl->simd_selftest = sram[0];
#else
        ctrl->simd_selftest = 0x12345678U;
#endif
        ctrl->exit_code = MVPU_VM_EXIT_BUDGET;
        return;
    }

    const uint32_t *src_cpu = (const uint32_t *)&ctrl->cpu;
    uint32_t *dst_cpu = (uint32_t *)v.cpu;
    for (uint32_t i = 0; i < sizeof(struct mvpu_rv32_state) / 4U; i++)
        dst_cpu[i] = src_cpu[i];

    if (v.use_cache) {
        for (uint32_t i = 0; i < CACHE_NUM_SETS * 2U; i++)
            v.tags[i] = 0U;
        for (uint32_t i = 0; i < CACHE_NUM_SETS; i++)
            v.lru[i] = 0U;
    }

    uint32_t budget = ctrl->step_budget;
    uint32_t batch = ctrl->batch_size ? ctrl->batch_size : 4096U;
    uint32_t total_elapsed = ctrl->elapsed_us;
    uint32_t nbatches = (budget + batch - 1U) / batch;
    if (nbatches == 0U)
        nbatches = 1U;
    uint32_t us_per_batch = total_elapsed / nbatches;
    uint32_t us_rem = total_elapsed - us_per_batch * nbatches;

    uint32_t done = 0U;
    uint32_t bidx = 0U;
    while (done < budget && v.exit_code == MVPU_VM_EXIT_BUDGET) {
        uint32_t step = budget - done;
        if (step > batch)
            step = batch;
        uint32_t dt = (bidx == 0U) ? (us_per_batch + us_rem) : us_per_batch;
        bidx++;
        done += rv32_step_batch(&v, dt, step);
        if (v.exit_code == MVPU_VM_EXIT_WFI) {
            if (bidx < nbatches) {
                uint32_t rem_us = (nbatches - bidx) * us_per_batch;
                if (rem_us) {
                    v.exit_code = MVPU_VM_EXIT_BUDGET;
                    bidx = nbatches;
                    done += rv32_step_batch(&v, rem_us, step);
                }
            }
            break;
        }
    }

    if (v.use_cache)
        cache_flush_all(&v);

    const uint32_t *s_out = (const uint32_t *)v.cpu;
    uint32_t *d_out = (uint32_t *)&ctrl->cpu;
    for (uint32_t i = 0; i < sizeof(struct mvpu_rv32_state) / 4U; i++)
        d_out[i] = s_out[i];

    ctrl->tx_head = v.tx_head;
    ctrl->rx_tail = v.rx_tail;
    ctrl->exit_code = v.exit_code;
    ctrl->instrs_done = done;
    ctrl->cache_hits = (v.hits >= v.misses) ? (v.hits - v.misses) : 0U;
    ctrl->cache_misses = v.misses;
    ctrl->cache_writebacks = v.wbs;
}
