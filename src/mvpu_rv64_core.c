#include "mvpu_rv64_abi.h"
#include "softfp.h"

#include <stddef.h>
#include <stdint.h>

// sram layout
#define SRAM_SIMD_ARGS 0x19645000U
#define SRAM_STATE_BASE 0x19645400U
#define SRAM_CACHE_TAGS 0x19646000U
#define SRAM_CACHE_LRU 0x19647000U
#define SRAM_TLB_BASE 0x19647800U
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

#define TLB_SIZE 64U
#define TLB_MASK (TLB_SIZE - 1U)

struct sv39_tlb_entry {
    uint64_t vpn;
    uint32_t pa_base;
    uint32_t flags; // VRWXUAD bits
};

#ifndef HOST_SIM
typedef void (*simd_copy256_fn)(uint32_t dst, uint32_t src);
#define mvpu_simd_copy256 ((simd_copy256_fn)0x00004040U)
#else
#include <string.h>
static uint32_t g_host_tags[CACHE_NUM_SETS * 2U];
static uint8_t g_host_lru[CACHE_NUM_SETS];
static uint8_t g_host_data[CACHE_NUM_SETS * 2U * CACHE_LINE_SIZE];
static struct sv39_tlb_entry g_host_tlb[TLB_SIZE];
static struct {
    struct mvpu_rv64_cpu cpu;
    struct mvpu_plic_state plic;
    struct mvpu_uart_state uart;
    struct mvpu_virtio_blk_state vblk;
    struct mvpu_virtio_net_state vnet;
    struct mvpu_mdla_mmio_state mdla;
} g_host_sram_state;
static void mvpu_simd_copy256(uint8_t *dst, const uint8_t *src)
{
    memcpy(dst, src, CACHE_LINE_SIZE);
}
#endif

struct sram_state_blk {
    struct mvpu_rv64_cpu cpu;
    struct mvpu_plic_state plic;
    struct mvpu_uart_state uart;
    struct mvpu_virtio_blk_state vblk;
    struct mvpu_virtio_net_state vnet;
    struct mvpu_mdla_mmio_state mdla;
};

struct vm64_ctx {
    struct mvpu_rv64_ctrl *ctrl;
    struct sram_state_blk *s;
    uint32_t *tags;
    uint8_t *lru;
    uint8_t *cdata;
    struct sv39_tlb_entry *tlb;
    uint8_t *ram;
    uint32_t ram_iova;
    uint32_t ram_size;
    uint32_t use_cache;
    uint32_t hits;
    uint32_t misses;
    uint32_t wbs;
    uint32_t tlb_hits;
    uint32_t tlb_misses;
    uint32_t tx_head;
    uint32_t tx_tail;
    uint32_t rx_head;
    uint32_t rx_tail;
    uint32_t exit_code;
    uint64_t l0_pc_base;
    const uint8_t *l0_pc_ptr;
};

static inline void tlb_flush(struct vm64_ctx *v)
{
    for (uint32_t i = 0; i < TLB_SIZE; i++)
        v->tlb[i].flags = 0U;
    v->l0_pc_base = ~0ULL;
    v->l0_pc_ptr = NULL;
}

__attribute__((noinline))
static uint8_t *cache_miss(struct vm64_ctx *v, uint32_t ofs, uint32_t set, uint32_t tag, int is_write)
{
    uint32_t way = v->lru[set] & 1U;
    uint32_t slot = (set << 1) | way;
    uint32_t cur = v->tags[slot];
    uint8_t *line = v->cdata + (slot << CACHE_LINE_SHIFT);

    v->misses++;
    if (line == v->l0_pc_ptr) {
        v->l0_pc_base = ~0ULL;
        v->l0_pc_ptr = NULL;
    }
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

static inline uint8_t *cache_lookup(struct vm64_ctx *v, uint32_t ofs, int is_write)
{
    uint32_t set = (ofs >> CACHE_LINE_SHIFT) & CACHE_SET_MASK;
    uint32_t tag = (ofs >> CACHE_TAG_SHIFT) & CACHE_TAG_MASK;
    uint32_t want = CACHE_TAG_VALID | tag;
    uint32_t s0 = set << 1;
    uint32_t *tp = v->tags + s0;

    uint32_t t0 = tp[0];
    if ((t0 & (CACHE_TAG_VALID | CACHE_TAG_MASK)) == want) {
        v->hits++;
        if (is_write && !(t0 & CACHE_TAG_DIRTY))
            tp[0] = t0 | CACHE_TAG_DIRTY;
        v->lru[set] = 1U;
        return v->cdata + (s0 << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK);
    }
    uint32_t t1 = tp[1];
    if ((t1 & (CACHE_TAG_VALID | CACHE_TAG_MASK)) == want) {
        v->hits++;
        if (is_write && !(t1 & CACHE_TAG_DIRTY))
            tp[1] = t1 | CACHE_TAG_DIRTY;
        v->lru[set] = 0U;
        return v->cdata + ((s0 + 1U) << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK);
    }
    return cache_miss(v, ofs, set, tag, is_write) + (ofs & CACHE_LINE_MASK);
}

static void cache_flush_all(struct vm64_ctx *v)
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

static inline uint8_t ram_ld1(struct vm64_ctx *v, uint32_t ofs)
{
    return v->use_cache ? *cache_lookup(v, ofs, 0) : v->ram[ofs];
}

static inline uint16_t ram_ld2(struct vm64_ctx *v, uint32_t ofs)
{
    if (!v->use_cache) {
        if ((ofs & 1U) == 0) return *(const uint16_t *)(v->ram + ofs);
        return (uint16_t)v->ram[ofs] | ((uint16_t)v->ram[ofs + 1U] << 8);
    }
    if ((ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - 2U) {
        uint8_t *p = cache_lookup(v, ofs, 0);
        if ((ofs & 1U) == 0) return *(const uint16_t *)p;
        return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
    }
    return (uint16_t)ram_ld1(v, ofs) | ((uint16_t)ram_ld1(v, ofs + 1U) << 8);
}

static inline uint32_t ram_ld4(struct vm64_ctx *v, uint32_t ofs)
{
    if (!v->use_cache) {
        if ((ofs & 3U) == 0) return *(const uint32_t *)(v->ram + ofs);
        return (uint32_t)v->ram[ofs] | ((uint32_t)v->ram[ofs + 1U] << 8) |
            ((uint32_t)v->ram[ofs + 2U] << 16) | ((uint32_t)v->ram[ofs + 3U] << 24);
    }
    if ((ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - 4U) {
        uint8_t *p = cache_lookup(v, ofs, 0);
        if ((ofs & 3U) == 0) return *(const uint32_t *)p;
        return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
            ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    }
    return (uint32_t)ram_ld1(v, ofs) | ((uint32_t)ram_ld1(v, ofs + 1U) << 8) |
        ((uint32_t)ram_ld1(v, ofs + 2U) << 16) | ((uint32_t)ram_ld1(v, ofs + 3U) << 24);
}

static inline uint64_t ram_ld8(struct vm64_ctx *v, uint32_t ofs)
{
    uint32_t lo = ram_ld4(v, ofs);
    uint32_t hi = ram_ld4(v, ofs + 4U);
    return (uint64_t)lo | ((uint64_t)hi << 32);
}

static inline void ram_st1(struct vm64_ctx *v, uint32_t ofs, uint8_t val)
{
    if (v->use_cache) *cache_lookup(v, ofs, 1) = val;
    else v->ram[ofs] = val;
}

static inline void ram_st2(struct vm64_ctx *v, uint32_t ofs, uint16_t val)
{
    if (!v->use_cache) {
        if ((ofs & 1U) == 0) { *(uint16_t *)(v->ram + ofs) = val; return; }
        v->ram[ofs] = (uint8_t)val;
        v->ram[ofs + 1U] = (uint8_t)(val >> 8);
        return;
    }
    if ((ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - 2U) {
        uint8_t *p = cache_lookup(v, ofs, 1);
        if ((ofs & 1U) == 0) { *(uint16_t *)p = val; return; }
        p[0] = (uint8_t)val;
        p[1] = (uint8_t)(val >> 8);
        return;
    }
    ram_st1(v, ofs, (uint8_t)val);
    ram_st1(v, ofs + 1U, (uint8_t)(val >> 8));
}

static inline void ram_st4(struct vm64_ctx *v, uint32_t ofs, uint32_t val)
{
    if (!v->use_cache) {
        if ((ofs & 3U) == 0) { *(uint32_t *)(v->ram + ofs) = val; return; }
        v->ram[ofs] = (uint8_t)val;
        v->ram[ofs + 1U] = (uint8_t)(val >> 8);
        v->ram[ofs + 2U] = (uint8_t)(val >> 16);
        v->ram[ofs + 3U] = (uint8_t)(val >> 24);
        return;
    }
    if ((ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - 4U) {
        uint8_t *p = cache_lookup(v, ofs, 1);
        if ((ofs & 3U) == 0) { *(uint32_t *)p = val; return; }
        p[0] = (uint8_t)val;
        p[1] = (uint8_t)(val >> 8);
        p[2] = (uint8_t)(val >> 16);
        p[3] = (uint8_t)(val >> 24);
        return;
    }
    ram_st1(v, ofs, (uint8_t)val);
    ram_st1(v, ofs + 1U, (uint8_t)(val >> 8));
    ram_st1(v, ofs + 2U, (uint8_t)(val >> 16));
    ram_st1(v, ofs + 3U, (uint8_t)(val >> 24));
}

static inline void ram_st8(struct vm64_ctx *v, uint32_t ofs, uint64_t val)
{
    ram_st4(v, ofs, (uint32_t)val);
    ram_st4(v, ofs + 4U, (uint32_t)(val >> 32));
}

static inline void uart_putc(struct vm64_ctx *v, uint8_t ch)
{
    uint32_t next = (v->tx_head + 1U) & MVPU64_TX_MASK;
    if (next == v->tx_tail) {
        v->exit_code = MVPU64_EXIT_TXFULL;
        return;
    }
    v->ctrl->tx_buf[v->tx_head] = ch;
    v->tx_head = next;
    if (((v->tx_head - v->tx_tail) & MVPU64_TX_MASK) >= MVPU64_TX_SIZE - 16U)
        v->exit_code = MVPU64_EXIT_TXFULL;
}

static inline void plic_update_seip(struct vm64_ctx *v)
{
    struct mvpu_plic_state *pl = &v->s->plic;
    int uart_irq = ((v->rx_head != v->rx_tail) && (v->s->uart.ier & 1U)) ||
        ((v->s->uart.ier & 2U) != 0U);
    if (uart_irq)
        pl->pending |= (1U << 10);
    else
        pl->pending &= ~(1U << 10);

    uint32_t active = pl->pending & pl->enable & ~pl->claimed;
    int fire = 0;
    if (active) {
        for (uint32_t irq = 1; irq < 32; irq++) {
            if ((active & (1U << irq)) && pl->prio[irq] > pl->threshold) {
                fire = 1;
                break;
            }
        }
    }
    if (fire) {
        v->s->cpu.sip |= (1ULL << 9);
        v->s->cpu.wfi = 0U;
    } else {
        v->s->cpu.sip &= ~(1ULL << 9);
    }
}

__attribute__((noinline))
static uint64_t mmio_read(struct vm64_ctx *v, uint64_t addr, uint32_t size)
{
    (void)size;
    // plic
    if (addr >= 0x0c000000ULL && addr < 0x10000000ULL) {
        struct mvpu_plic_state *pl = &v->s->plic;
        uint32_t off = (uint32_t)(addr - 0x0c000000ULL);
        if (off < 0x80U) return pl->prio[off >> 2];
        if (off == 0x1000U) return pl->pending;
        if (off == 0x2080U) return pl->enable; // s-mode ctx1
        if (off == 0x201000U) return pl->threshold;
        if (off == 0x201004U) {
            uint32_t active = pl->pending & pl->enable & ~pl->claimed;
            uint32_t best_irq = 0U, best_prio = pl->threshold;
            for (uint32_t irq = 1; irq < 32; irq++) {
                if ((active & (1U << irq)) && pl->prio[irq] > best_prio) {
                    best_prio = pl->prio[irq];
                    best_irq = irq;
                }
            }
            if (best_irq) {
                pl->pending &= ~(1U << best_irq);
                pl->claimed |= (1U << best_irq);
                plic_update_seip(v);
            }
            return best_irq;
        }
        return 0ULL;
    }

    // uart0
    if (addr >= 0x10000000ULL && addr < 0x10000100ULL) {
        struct mvpu_uart_state *u = &v->s->uart;
        uint32_t reg = (uint32_t)(addr & 7U);
        if (u->lcr & 0x80U) {
            if (reg == 0U) return u->dll;
            if (reg == 1U) return u->dlm;
        }
        switch (reg) {
        case 0:
            if (v->rx_head != v->rx_tail) {
                uint8_t ch = v->ctrl->rx_buf[v->rx_tail];
                v->rx_tail = (v->rx_tail + 1U) & MVPU64_RX_MASK;
                plic_update_seip(v);
                return ch;
            }
            return 0ULL;
        case 1: return u->ier;
        case 2:
            if (v->rx_head != v->rx_tail && (u->ier & 1U)) return 0x04ULL;
            if (u->ier & 2U) return 0x02ULL;
            return 0x01ULL;
        case 3: return u->lcr;
        case 4: return u->mcr;
        case 5: return 0x60ULL | ((v->rx_head != v->rx_tail) ? 1ULL : 0ULL);
        case 6: return 0xb0ULL;
        case 7: return u->scr;
        }
        return 0ULL;
    }

    // virtio-blk
    if (addr >= 0x10001000ULL && addr < 0x10002000ULL) {
        struct mvpu_virtio_blk_state *b = &v->s->vblk;
        uint32_t off = (uint32_t)(addr - 0x10001000ULL);
        switch (off) {
        case 0x000: return 0x74726976ULL; // "virt"
        case 0x004: return 2ULL; // version 2
        case 0x008: return 2ULL; // block device
        case 0x00c: return 0x4d565055ULL; // "MVPU"
        case 0x010: return (b->device_features_sel == 1U) ? 1ULL : 0ULL; // VIRTIO_F_VERSION_1
        case 0x034: return (b->queue_sel == 0U) ? 128ULL : 0ULL;
        case 0x044: return (b->queue_sel == 0U) ? b->queue_ready : 0ULL;
        case 0x060: return b->interrupt_status;
        case 0x070: return b->status;
        case 0x0fc: return 0ULL;
        default:
            if (off >= 0x100U && off < 0x108U)
                return b->disk_sectors >> ((off - 0x100U) * 8U);
            return 0ULL;
        }
    }

    // virtio-net
    if (addr >= 0x10002000ULL && addr < 0x10003000ULL) {
        struct mvpu_virtio_net_state *n = &v->s->vnet;
        uint32_t off = (uint32_t)(addr - 0x10002000ULL);
        switch (off) {
        case 0x000: return 0x74726976ULL;
        case 0x004: return 2ULL;
        case 0x008: return 1ULL; // net device
        case 0x00c: return 0x4d565055ULL;
        case 0x010:
            if (n->device_features_sel == 0U) return 0x00010020ULL; // MAC | STATUS
            if (n->device_features_sel == 1U) return 1ULL; // VERSION_1
            return 0ULL;
        case 0x034: return (n->queue_sel < 2U) ? 64ULL : 0ULL;
        case 0x044: return (n->queue_sel < 2U) ? n->q[n->queue_sel].ready : 0ULL;
        case 0x060: return n->interrupt_status;
        case 0x070: return n->status;
        case 0x0fc: return 0ULL;
        default:
            if (off >= 0x100U && off < 0x108U) {
                uint64_t cfg = ((uint64_t)n->mac[0]) | ((uint64_t)n->mac[1] << 8) |
                    ((uint64_t)n->mac[2] << 16) | ((uint64_t)n->mac[3] << 24) |
                    ((uint64_t)n->mac[4] << 32) | ((uint64_t)n->mac[5] << 40) |
                    ((uint64_t)n->link_status << 48);
                return cfg >> ((off - 0x100U) * 8U);
            }
            return 0ULL;
        }
    }

    // mdla5 mmio
    if (addr >= 0x10020000ULL && addr < 0x10021000ULL) {
        struct mvpu_mdla_mmio_state *m = &v->s->mdla;
        uint32_t off = (uint32_t)(addr - 0x10020000ULL);
        switch (off) {
        case 0x00: return 0x4d444c41ULL; // "MDLA"
        case 0x04: return 0x00050001ULL; // MDLA 5.1
        case 0x08: return v->ram_iova;
        case 0x0c: return m->status;
        case 0x10: return m->ip_us;
        case 0x14: return m->cores;
        case 0x18: return m->op;
        case 0x20: return (size == 8U) ? m->src_gpa : (uint32_t)m->src_gpa;
        case 0x24: return (uint32_t)(m->src_gpa >> 32);
        case 0x28: return (size == 8U) ? m->wt_gpa : (uint32_t)m->wt_gpa;
        case 0x2c: return (uint32_t)(m->wt_gpa >> 32);
        case 0x30: return (size == 8U) ? m->dst_gpa : (uint32_t)m->dst_gpa;
        case 0x34: return (uint32_t)(m->dst_gpa >> 32);
        case 0x38: return m->dim_m;
        case 0x3c: return m->dim_k;
        case 0x40: return m->dim_n;
        case 0x44: return m->shift;
        case 0x48: return m->mult;
        default: return 0ULL;
        }
    }
    return 0ULL;
}

__attribute__((noinline))
static void mmio_write(struct vm64_ctx *v, uint64_t addr, uint64_t val, uint32_t size)
{
    // PLIC
    if (addr >= 0x0c000000ULL && addr < 0x10000000ULL) {
        struct mvpu_plic_state *pl = &v->s->plic;
        uint32_t off = (uint32_t)(addr - 0x0c000000ULL);
        if (off < 0x80U) pl->prio[off >> 2] = (uint32_t)val & 7U;
        else if (off == 0x2080U) pl->enable = (uint32_t)val;
        else if (off == 0x201000U) pl->threshold = (uint32_t)val & 7U;
        else if (off == 0x201004U) {
            uint32_t irq = (uint32_t)val;
            if (irq < 32U) pl->claimed &= ~(1U << irq);
        }
        plic_update_seip(v);
        return;
    }

    // NS16550A UART0
    if (addr >= 0x10000000ULL && addr < 0x10000100ULL) {
        struct mvpu_uart_state *u = &v->s->uart;
        uint32_t reg = (uint32_t)(addr & 7U);
        if (u->lcr & 0x80U) {
            if (reg == 0U) { u->dll = (uint8_t)val; return; }
            if (reg == 1U) { u->dlm = (uint8_t)val; return; }
        }
        switch (reg) {
        case 0: uart_putc(v, (uint8_t)val); break;
        case 1: u->ier = (uint8_t)val; plic_update_seip(v); break;
        case 3: u->lcr = (uint8_t)val; break;
        case 4: u->mcr = (uint8_t)val; break;
        case 7: u->scr = (uint8_t)val; break;
        }
        return;
    }

    // virtio-blk
    if (addr >= 0x10001000ULL && addr < 0x10002000ULL) {
        struct mvpu_virtio_blk_state *b = &v->s->vblk;
        uint32_t off = (uint32_t)(addr - 0x10001000ULL);
        switch (off) {
        case 0x014: b->device_features_sel = (uint32_t)val; break;
        case 0x020:
            if (b->driver_features_sel < 2U)
                b->driver_features[b->driver_features_sel] = (uint32_t)val;
            break;
        case 0x024: b->driver_features_sel = (uint32_t)val; break;
        case 0x030: b->queue_sel = (uint32_t)val; break;
        case 0x038: if (b->queue_sel == 0U) b->queue_num = (uint32_t)val; break;
        case 0x044: if (b->queue_sel == 0U) b->queue_ready = (uint32_t)val; break;
        case 0x050:
            b->notify_pending = 1U;
            v->exit_code = MVPU64_EXIT_VIRTIO_BLK;
            break;
        case 0x064:
            b->interrupt_status &= ~(uint32_t)val;
            if (!b->interrupt_status) {
                v->s->plic.pending &= ~(1U << 1);
                plic_update_seip(v);
            }
            break;
        case 0x070:
            b->status = (uint32_t)val;
            if (val == 0ULL) {
                b->queue_ready = 0U;
                b->interrupt_status = 0U;
                b->last_avail_idx = 0U;
                v->s->plic.pending &= ~(1U << 1);
                plic_update_seip(v);
            }
            break;
        case 0x080: b->queue_desc_lo = (uint32_t)val; break;
        case 0x084: b->queue_desc_hi = (uint32_t)val; break;
        case 0x090: b->queue_avail_lo = (uint32_t)val; break;
        case 0x094: b->queue_avail_hi = (uint32_t)val; break;
        case 0x0a0: b->queue_used_lo = (uint32_t)val; break;
        case 0x0a4: b->queue_used_hi = (uint32_t)val; break;
        }
        return;
    }

    // virtio-net
    if (addr >= 0x10002000ULL && addr < 0x10003000ULL) {
        struct mvpu_virtio_net_state *n = &v->s->vnet;
        uint32_t off = (uint32_t)(addr - 0x10002000ULL);
        uint32_t qs = n->queue_sel;
        switch (off) {
        case 0x014: n->device_features_sel = (uint32_t)val; break;
        case 0x020:
            if (n->driver_features_sel < 2U)
                n->driver_features[n->driver_features_sel] = (uint32_t)val;
            break;
        case 0x024: n->driver_features_sel = (uint32_t)val; break;
        case 0x030: n->queue_sel = (uint32_t)val; break;
        case 0x038: if (qs < 2U) n->q[qs].num = (uint32_t)val; break;
        case 0x044: if (qs < 2U) n->q[qs].ready = (uint32_t)val; break;
        case 0x050:
            if ((uint32_t)val < 2U) {
                n->notify_mask |= (1U << (uint32_t)val);
                if ((uint32_t)val == 1U)
                    v->exit_code = MVPU64_EXIT_VIRTIO_NET;
            }
            break;
        case 0x064:
            n->interrupt_status &= ~(uint32_t)val;
            if (!n->interrupt_status) {
                v->s->plic.pending &= ~(1U << 2);
                plic_update_seip(v);
            }
            break;
        case 0x070:
            n->status = (uint32_t)val;
            if (val == 0ULL) {
                n->q[0].ready = 0U;
                n->q[1].ready = 0U;
                n->q[0].last_avail_idx = 0U;
                n->q[1].last_avail_idx = 0U;
                n->interrupt_status = 0U;
                n->notify_mask = 0U;
                v->s->plic.pending &= ~(1U << 2);
                plic_update_seip(v);
            }
            break;
        case 0x080: if (qs < 2U) n->q[qs].desc_lo = (uint32_t)val; break;
        case 0x084: if (qs < 2U) n->q[qs].desc_hi = (uint32_t)val; break;
        case 0x090: if (qs < 2U) n->q[qs].avail_lo = (uint32_t)val; break;
        case 0x094: if (qs < 2U) n->q[qs].avail_hi = (uint32_t)val; break;
        case 0x0a0: if (qs < 2U) n->q[qs].used_lo = (uint32_t)val; break;
        case 0x0a4: if (qs < 2U) n->q[qs].used_hi = (uint32_t)val; break;
        }
        return;
    }

    // mdla5 mmio
    if (addr >= 0x10020000ULL && addr < 0x10021000ULL) {
        struct mvpu_mdla_mmio_state *m = &v->s->mdla;
        uint32_t off = (uint32_t)(addr - 0x10020000ULL);
        switch (off) {
        case 0x18: m->op = (uint32_t)val; break;
        case 0x20:
            if (size == 8U) m->src_gpa = val;
            else m->src_gpa = (m->src_gpa & 0xffffffff00000000ULL) | (uint32_t)val;
            break;
        case 0x24: m->src_gpa = (m->src_gpa & 0xffffffffULL) | (val << 32); break;
        case 0x28:
            if (size == 8U) m->wt_gpa = val;
            else m->wt_gpa = (m->wt_gpa & 0xffffffff00000000ULL) | (uint32_t)val;
            break;
        case 0x2c: m->wt_gpa = (m->wt_gpa & 0xffffffffULL) | (val << 32); break;
        case 0x30:
            if (size == 8U) m->dst_gpa = val;
            else m->dst_gpa = (m->dst_gpa & 0xffffffff00000000ULL) | (uint32_t)val;
            break;
        case 0x34: m->dst_gpa = (m->dst_gpa & 0xffffffffULL) | (val << 32); break;
        case 0x38: m->dim_m = (uint32_t)val; break;
        case 0x3c: m->dim_k = (uint32_t)val; break;
        case 0x40: m->dim_n = (uint32_t)val; break;
        case 0x44: m->shift = (uint32_t)val; break;
        case 0x48: m->mult = (uint32_t)val; break;
        case 0x4c:
            m->doorbell = (uint32_t)val;
            v->exit_code = MVPU64_EXIT_MDLA;
            break;
        }
    }
}

// 0=exec 1=load 2=store
static int sv39_translate(struct vm64_ctx *v, uint64_t va, int access, uint64_t *pa_out)
{
    struct mvpu_rv64_cpu *c = &v->s->cpu;
    uint32_t mode = (uint32_t)(c->satp >> 60);
    if (mode == 0U) {
        *pa_out = va;
        return 0;
    }
    // Sv39 canonical check
    if (((int64_t)(va << 25) >> 25) != (int64_t)va)
        return (access == 0) ? 12 : (access == 1 ? 13 : 15);

    uint64_t vpn = va >> 12;
    uint32_t tidx = (uint32_t)vpn & TLB_MASK;
    struct sv39_tlb_entry *te = &v->tlb[tidx];
    uint32_t priv = c->priv;
    uint32_t sum = (uint32_t)((c->sstatus >> 18) & 1ULL);
    uint32_t mxr = (uint32_t)((c->sstatus >> 19) & 1ULL);

    if ((te->flags & 1U) && te->vpn == vpn) {
        uint32_t fl = te->flags;
        int ok = 1;
        if (priv == 0U && !(fl & 0x10U)) ok = 0;
        if (priv == 1U && (fl & 0x10U) && (access == 0 || !sum)) ok = 0;
        if (access == 0 && !(fl & 0x08U)) ok = 0;
        if (access == 1 && !((fl & 0x02U) || (mxr && (fl & 0x08U)))) ok = 0;
        if (access == 2 && !((fl & 0x04U) && (fl & 0x80U))) ok = 0;
        if (ok) {
            v->tlb_hits++;
            *pa_out = ((uint64_t)te->pa_base) | (va & 0xfffULL);
            return 0;
        }
    }

    v->tlb_misses++;
    uint64_t ppn = c->satp & ((1ULL << 44) - 1ULL);
    for (int lvl = 2; lvl >= 0; lvl--) {
        uint64_t idx = (va >> (12 + 9 * lvl)) & 0x1ffULL;
        uint64_t pte_pa = (ppn << 12) + (idx << 3);
        if (pte_pa < MVPU64_RAM_BASE || pte_pa - MVPU64_RAM_BASE >= (uint64_t)v->ram_size - 7ULL)
            return (access == 0) ? 1 : (access == 1 ? 5 : 7);
        uint32_t pte_ofs = (uint32_t)(pte_pa - MVPU64_RAM_BASE);
        uint64_t pte = ram_ld8(v, pte_ofs);
        if (!(pte & 1ULL) || (!(pte & 2ULL) && (pte & 4ULL)))
            return (access == 0) ? 12 : (access == 1 ? 13 : 15);
        if (pte & 0xeULL) {
            // leaf PTE
            uint64_t leaf_ppn = (pte >> 10) & ((1ULL << 44) - 1ULL);
            if (lvl > 0 && (leaf_ppn & ((1ULL << (9 * lvl)) - 1ULL)))
                return (access == 0) ? 12 : (access == 1 ? 13 : 15);
            uint32_t fl = (uint32_t)(pte & 0xffULL);
            if (priv == 0U && !(fl & 0x10U))
                return (access == 0) ? 12 : (access == 1 ? 13 : 15);
            if (priv == 1U && (fl & 0x10U) && (access == 0 || !sum))
                return (access == 0) ? 12 : (access == 1 ? 13 : 15);
            if (access == 0 && !(fl & 0x08U)) return 12;
            if (access == 1 && !((fl & 0x02U) || (mxr && (fl & 0x08U)))) return 13;
            if (access == 2 && !(fl & 0x04U)) return 15;

            uint64_t new_pte = pte | 0x40ULL | ((access == 2) ? 0x80ULL : 0ULL);
            if (new_pte != pte) {
                ram_st8(v, pte_ofs, new_pte);
                fl = (uint32_t)(new_pte & 0xffULL);
            }
            uint64_t mask = (1ULL << (12 + 9 * lvl)) - 1ULL;
            uint64_t pa = ((leaf_ppn << 12) & ~mask) | (va & mask);
            *pa_out = pa;
            if ((pa >> 32) == 0ULL) {
                te->vpn = vpn;
                te->pa_base = (uint32_t)(pa & ~0xfffULL);
                te->flags = fl;
            }
            return 0;
        }
        ppn = (pte >> 10) & ((1ULL << 44) - 1ULL);
    }
    return (access == 0) ? 12 : (access == 1 ? 13 : 15);
}

static int vmem_read(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t *out)
{
    // page-cross fallback
    if (((va & 0xfffULL) + size) > 0x1000ULL) {
        uint64_t acc = 0ULL;
        for (uint32_t i = 0; i < size; i++) {
            uint64_t b = 0ULL;
            int err = vmem_read(v, va + i, 1U, &b);
            if (err) return err;
            acc |= (b << (i * 8U));
        }
        *out = acc;
        return 0;
    }
    uint64_t pa = 0ULL;
    int err = sv39_translate(v, va, 1, &pa);
    if (err) return err;
    if (pa >= MVPU64_RAM_BASE && pa - MVPU64_RAM_BASE <= (uint64_t)v->ram_size - size) {
        uint32_t ofs = (uint32_t)(pa - MVPU64_RAM_BASE);
        if (size == 1U) *out = ram_ld1(v, ofs);
        else if (size == 2U) *out = ram_ld2(v, ofs);
        else if (size == 4U) *out = ram_ld4(v, ofs);
        else *out = ram_ld8(v, ofs);
        return 0;
    }
    if (pa < MVPU64_RAM_BASE) {
        *out = mmio_read(v, pa, size);
        return 0;
    }
    return 5;
}

static int vmem_write(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t val)
{
    if (((va & 0xfffULL) + size) > 0x1000ULL) {
        for (uint32_t i = 0; i < size; i++) {
            int err = vmem_write(v, va + i, 1U, (val >> (i * 8U)) & 0xffULL);
            if (err) return err;
        }
        return 0;
    }
    uint64_t pa = 0ULL;
    int err = sv39_translate(v, va, 2, &pa);
    if (err) return err;
    if (pa >= MVPU64_RAM_BASE && pa - MVPU64_RAM_BASE <= (uint64_t)v->ram_size - size) {
        uint32_t ofs = (uint32_t)(pa - MVPU64_RAM_BASE);
        if (size == 1U) ram_st1(v, ofs, (uint8_t)val);
        else if (size == 2U) ram_st2(v, ofs, (uint16_t)val);
        else if (size == 4U) ram_st4(v, ofs, (uint32_t)val);
        else ram_st8(v, ofs, val);
        return 0;
    }
    if (pa < MVPU64_RAM_BASE) {
        mmio_write(v, pa, val, size);
        return 0;
    }
    return 7;
}

static int fetch_inst_slow(struct vm64_ctx *v, uint64_t pc, uint32_t *ir_out, uint32_t *ilen_out)
{
    uint64_t pa0 = 0ULL;
    int err = sv39_translate(v, pc, 0, &pa0);
    if (err) return err;
    if (pa0 < MVPU64_RAM_BASE || pa0 - MVPU64_RAM_BASE > (uint64_t)v->ram_size - 2U)
        return 1;
    uint32_t ofs0 = (uint32_t)(pa0 - MVPU64_RAM_BASE);
    uint16_t h0;
    if (v->use_cache) {
        uint8_t *p = cache_lookup(v, ofs0, 0);
        uint32_t line_ofs = ofs0 & CACHE_LINE_MASK;
        v->l0_pc_base = pc & ~0xffULL;
        v->l0_pc_ptr = p - line_ofs;
        h0 = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
    } else {
        h0 = ram_ld2(v, ofs0);
    }
    if ((h0 & 3U) != 3U) {
        *ir_out = h0;
        *ilen_out = 2U;
        return 0;
    }
    uint16_t h1;
    if ((pc & 0xfffULL) <= 0xffcULL) {
        h1 = ram_ld2(v, ofs0 + 2U);
    } else {
        uint64_t pa1 = 0ULL;
        err = sv39_translate(v, pc + 2ULL, 0, &pa1);
        if (err) return err;
        if (pa1 < MVPU64_RAM_BASE || pa1 - MVPU64_RAM_BASE > (uint64_t)v->ram_size - 2U)
            return 1;
        h1 = ram_ld2(v, (uint32_t)(pa1 - MVPU64_RAM_BASE));
    }
    *ir_out = (uint32_t)h0 | ((uint32_t)h1 << 16);
    *ilen_out = 4U;
    return 0;
}

// rv64c expand
static uint32_t expand_rvc(uint16_t c)
{
    uint32_t q = c & 3U;
    uint32_t f3 = (c >> 13) & 7U;
    uint32_t rd_p = 8U + ((c >> 2) & 7U);
    uint32_t rs1_p = 8U + ((c >> 7) & 7U);

    if (q == 0U) {
        if (f3 == 0U) { // c.addi4spn
            uint32_t imm = (((c >> 6) & 1U) << 2) | (((c >> 5) & 1U) << 3) |
                (((c >> 11) & 3U) << 4) | (((c >> 7) & 0xfU) << 6);
            if (imm == 0U) return 0U;
            return 0x13U | (rd_p << 7) | (2U << 15) | (imm << 20);
        }
        if (f3 == 1U || f3 == 3U || f3 == 5U || f3 == 7U) { // c.fld/c.ld/c.fsd/c.sd
            uint32_t imm = (((c >> 10) & 7U) << 3) | (((c >> 5) & 3U) << 6);
            if (f3 == 1U) return 0x07U | (rd_p << 7) | (3U << 12) | (rs1_p << 15) | (imm << 20);
            if (f3 == 3U) return 0x03U | (rd_p << 7) | (3U << 12) | (rs1_p << 15) | (imm << 20);
            uint32_t op = (f3 == 5U) ? 0x27U : 0x23U;
            return op | ((imm & 0x1fU) << 7) | (3U << 12) | (rs1_p << 15) | (rd_p << 20) | ((imm >> 5) << 25);
        }
        if (f3 == 2U || f3 == 6U) { // c.lw / c.sw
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
        if (f3 == 0U) return 0x13U | (rd << 7) | (rd << 15) | ((simm6 & 0xfffU) << 20); // c.addi / c.nop
        if (f3 == 1U) return 0x1bU | (rd << 7) | (rd << 15) | ((simm6 & 0xfffU) << 20); // c.addiw
        if (f3 == 2U) return 0x13U | (rd << 7) | ((simm6 & 0xfffU) << 20); // c.li
        if (f3 == 3U) {
            if (rd == 2U) { // c.addi16sp
                uint32_t imm = (((c >> 6) & 1U) << 4) | (((c >> 2) & 1U) << 5) |
                    (((c >> 5) & 1U) << 6) | (((c >> 3) & 3U) << 7) | (((c >> 12) & 1U) << 9);
                if (imm == 0U) return 0U;
                if (imm & 0x200U) imm |= 0xfffffc00U;
                return 0x13U | (2U << 7) | (2U << 15) | ((imm & 0xfffU) << 20);
            }
            if (imm6 == 0U) return 0U;
            return 0x37U | (rd << 7) | (simm6 << 12); // c.lui
        }
        if (f3 == 4U) {
            uint32_t sub = (c >> 10) & 3U;
            if (sub == 0U) return 0x13U | (rs1_p << 7) | (5U << 12) | (rs1_p << 15) | (imm6 << 20); // c.srli
            if (sub == 1U) return 0x13U | (rs1_p << 7) | (5U << 12) | (rs1_p << 15) | (imm6 << 20) | (0x20U << 25); // c.srai
            if (sub == 2U) return 0x13U | (rs1_p << 7) | (7U << 12) | (rs1_p << 15) | ((simm6 & 0xfffU) << 20); // c.andi
            uint32_t b12 = (c >> 12) & 1U;
            uint32_t op2 = (c >> 5) & 3U;
            if (!b12) {
                if (op2 == 0U) return 0x33U | (rs1_p << 7) | (rs1_p << 15) | (rd_p << 20) | (0x20U << 25); // c.sub
                if (op2 == 1U) return 0x33U | (rs1_p << 7) | (4U << 12) | (rs1_p << 15) | (rd_p << 20); // c.xor
                if (op2 == 2U) return 0x33U | (rs1_p << 7) | (6U << 12) | (rs1_p << 15) | (rd_p << 20); // c.or
                return 0x33U | (rs1_p << 7) | (7U << 12) | (rs1_p << 15) | (rd_p << 20); // c.and
            } else {
                if (op2 == 0U) return 0x3bU | (rs1_p << 7) | (rs1_p << 15) | (rd_p << 20) | (0x20U << 25); // c.subw
                if (op2 == 1U) return 0x3bU | (rs1_p << 7) | (rs1_p << 15) | (rd_p << 20); // c.addw
                return 0U;
            }
        }
        if (f3 == 5U) { // c.j
            uint32_t imm = (((c >> 3) & 7U) << 1) | (((c >> 11) & 1U) << 4) |
                (((c >> 2) & 1U) << 5) | (((c >> 7) & 1U) << 6) | (((c >> 6) & 1U) << 7) |
                (((c >> 9) & 3U) << 8) | (((c >> 8) & 1U) << 10) | (((c >> 12) & 1U) << 11);
            if (imm & 0x800U) imm |= 0xfffff000U;
            return 0x6fU | (((imm >> 1) & 0x3ffU) << 21) | (((imm >> 11) & 1U) << 20) |
                (((imm >> 12) & 0xffU) << 12) | (((imm >> 20) & 1U) << 31);
        }
        if (f3 == 6U || f3 == 7U) { // c.beqz / c.bnez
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
        if (f3 == 0U) return 0x13U | (rd << 7) | (1U << 12) | (rd << 15) | (sh << 20); // c.slli
        if (f3 == 1U || f3 == 3U) { // c.fldsp / c.ldsp
            uint32_t imm = (((c >> 5) & 3U) << 3) | (((c >> 12) & 1U) << 5) | (((c >> 2) & 7U) << 6);
            return ((f3 == 1U) ? 0x07U : 0x03U) | (rd << 7) | (3U << 12) | (2U << 15) | (imm << 20);
        }
        if (f3 == 2U) { // c.lwsp
            uint32_t imm = (((c >> 4) & 7U) << 2) | (((c >> 12) & 1U) << 5) | (((c >> 2) & 3U) << 6);
            return 0x03U | (rd << 7) | (2U << 12) | (2U << 15) | (imm << 20);
        }
        if (f3 == 4U) {
            uint32_t b12 = (c >> 12) & 1U;
            if (!b12) {
                if (rs2 == 0U) return rd ? (0x67U | (rd << 15)) : 0U; // c.jr
                return 0x33U | (rd << 7) | (rs2 << 20); // c.mv
            } else {
                if (rs2 == 0U && rd == 0U) return 0x00100073U; // c.ebreak
                if (rs2 == 0U) return 0x67U | (1U << 7) | (rd << 15); // c.jalr
                return 0x33U | (rd << 7) | (rd << 15) | (rs2 << 20); // c.add
            }
        }
        if (f3 == 5U || f3 == 7U) { // c.fsdsp / c.sdsp
            uint32_t imm = (((c >> 10) & 7U) << 3) | (((c >> 7) & 7U) << 6);
            uint32_t op = (f3 == 5U) ? 0x27U : 0x23U;
            return op | ((imm & 0x1fU) << 7) | (3U << 12) | (2U << 15) | (rs2 << 20) | ((imm >> 5) << 25);
        }
        if (f3 == 6U) { // c.swsp
            uint32_t imm = (((c >> 9) & 0xfU) << 2) | (((c >> 7) & 3U) << 6);
            return 0x23U | ((imm & 0x1fU) << 7) | (2U << 12) | (2U << 15) | (rs2 << 20) | ((imm >> 5) << 25);
        }
    }
    return 0U;
}

__attribute__((noinline))
static void handle_sbi(struct vm64_ctx *v)
{
    struct mvpu_rv64_cpu *c = &v->s->cpu;
    uint64_t eid = c->x[17]; // a7
    uint64_t fid = c->x[16]; // a6
    uint64_t a0 = c->x[10];

    if (eid == 0x00ULL) { // legacy set_timer
        c->stimecmp = a0;
        c->sip &= ~(1ULL << 5);
        c->x[10] = 0ULL;
        return;
    }
    if (eid == 0x01ULL) { // legacy console_putchar
        uart_putc(v, (uint8_t)a0);
        c->x[10] = 0ULL;
        return;
    }
    if (eid == 0x02ULL) { // legacy console_getchar
        if (v->rx_head != v->rx_tail) {
            c->x[10] = v->ctrl->rx_buf[v->rx_tail];
            v->rx_tail = (v->rx_tail + 1U) & MVPU64_RX_MASK;
        } else {
            c->x[10] = ~0ULL;
        }
        return;
    }
    if (eid == 0x08ULL) { // legacy shutdown
        v->exit_code = MVPU64_EXIT_POWEROFF;
        return;
    }
    if (eid >= 0x03ULL && eid <= 0x07ULL) {
        tlb_flush(v);
        c->x[10] = 0ULL;
        return;
    }
    if (eid == 0x10ULL) { // SBI_EXT_BASE
        c->x[10] = 0ULL;
        if (fid == 0ULL) c->x[11] = 0x00000002ULL; // v0.2
        else if (fid == 1ULL) c->x[11] = 0x4d565055ULL;
        else if (fid == 2ULL) c->x[11] = 1ULL;
        else if (fid == 3ULL) {
            if (a0 == 0x10ULL || a0 == 0x54494d45ULL || a0 == 0x53525354ULL ||
                a0 == 0x52464e43ULL || a0 <= 0x08ULL)
                c->x[11] = 1ULL;
            else
                c->x[11] = 0ULL;
        } else {
            c->x[11] = 0ULL;
        }
        return;
    }
    if (eid == 0x54494d45ULL) { // SBI_EXT_TIME
        c->stimecmp = a0;
        c->sip &= ~(1ULL << 5);
        c->x[10] = 0ULL;
        c->x[11] = 0ULL;
        return;
    }
    if (eid == 0x53525354ULL) { // SBI_EXT_SRST
        v->exit_code = (a0 == 0ULL) ? MVPU64_EXIT_POWEROFF : MVPU64_EXIT_REBOOT;
        c->x[10] = 0ULL;
        c->x[11] = 0ULL;
        return;
    }
    if (eid == 0x52464e43ULL) { // SBI_EXT_RFENCE
        tlb_flush(v);
        c->x[10] = 0ULL;
        c->x[11] = 0ULL;
        return;
    }
    c->x[10] = (uint64_t)-2LL; // SBI_ERR_NOT_SUPPORTED
    c->x[11] = 0ULL;
}

__attribute__((noinline))
static void raise_s_trap(struct vm64_ctx *v, uint64_t cause, uint64_t tval)
{
    struct mvpu_rv64_cpu *c = &v->s->cpu;
    c->sepc = c->pc;
    c->scause = cause;
    c->stval = tval;
    uint64_t sie = (c->sstatus >> 1) & 1ULL;
    c->sstatus = (c->sstatus & ~0x122ULL) | (sie << 5) | ((uint64_t)(c->priv & 1U) << 8);
    c->priv = 1U;
    c->wfi = 0U;
    c->pc = c->stvec & ~3ULL;
    v->l0_pc_base = ~0ULL;
}

__attribute__((noinline))
static int exec_fp_op(struct vm64_ctx *v, uint32_t ir)
{
    struct mvpu_rv64_cpu *c = &v->s->cpu;
    uint32_t op = ir & 0x7fU;
    uint32_t rd = (ir >> 7) & 0x1fU;
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint32_t rs2 = (ir >> 20) & 0x1fU;
    uint32_t rs3 = (ir >> 27) & 0x1fU;
    uint32_t fmt = (ir >> 25) & 3U; // 0=S, 1=D

    // fma ops
    if (op == 0x43U || op == 0x47U || op == 0x4bU || op == 0x4fU) {
        uint64_t a = fmt ? c->f[rs1] : f32_to_f64(F32_UNBOX(c->f[rs1]));
        uint64_t b = fmt ? c->f[rs2] : f32_to_f64(F32_UNBOX(c->f[rs2]));
        uint64_t d = fmt ? c->f[rs3] : f32_to_f64(F32_UNBOX(c->f[rs3]));
        uint64_t p = f64_mul(a, b);
        if (op == 0x4bU || op == 0x4fU) p ^= (1ULL << 63);
        if (op == 0x47U || op == 0x4bU) d ^= (1ULL << 63);
        uint64_t r = f64_add(p, d);
        c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r));
        return 0;
    }

    // OP-FP (0x53)
    uint32_t f7 = ir >> 25;
    uint32_t f5 = f7 >> 2;
    uint64_t a = fmt ? c->f[rs1] : f32_to_f64(F32_UNBOX(c->f[rs1]));
    uint64_t b = fmt ? c->f[rs2] : f32_to_f64(F32_UNBOX(c->f[rs2]));

    switch (f5) {
    case 0x00: { uint64_t r = f64_add(a, b); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x01: { uint64_t r = f64_sub(a, b); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x02: { uint64_t r = f64_mul(a, b); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x03: { uint64_t r = f64_div(a, b); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x0b: { uint64_t r = f64_sqrt(a); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x04: // FSGNJ
        if (fmt == 0U) {
            uint32_t u1 = F32_UNBOX(c->f[rs1]), u2 = F32_UNBOX(c->f[rs2]);
            uint32_t s = (f3 == 0U) ? (u2 & 0x80000000U) : ((f3 == 1U) ? ((~u2) & 0x80000000U) : ((u1 ^ u2) & 0x80000000U));
            c->f[rd] = F32_BOX((u1 & 0x7fffffffU) | s);
        } else {
            uint64_t u1 = c->f[rs1], u2 = c->f[rs2];
            uint64_t s = (f3 == 0U) ? (u2 & (1ULL << 63)) : ((f3 == 1U) ? ((~u2) & (1ULL << 63)) : ((u1 ^ u2) & (1ULL << 63)));
            c->f[rd] = (u1 & 0x7fffffffffffffffULL) | s;
        }
        break;
    case 0x05: { // FMIN / FMAX
        int an = f64_is_nan(a), bn = f64_is_nan(b);
        uint64_t r;
        if (an && bn) r = F64_QNAN;
        else if (an) r = b;
        else if (bn) r = a;
        else if (f64_cmp_eq(a, b)) r = (f3 == 0U) ? (a | b) : (a & b);
        else r = (f3 == 0U) ? (f64_cmp_lt(a, b) ? a : b) : (f64_cmp_lt(b, a) ? a : b);
        c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r));
        break;
    }
    case 0x08: // FCVT.S.D / FCVT.D.S
        if (fmt == 0U) c->f[rd] = F32_BOX(f64_to_f32(c->f[rs1]));
        else c->f[rd] = f32_to_f64(F32_UNBOX(c->f[rs1]));
        break;
    case 0x14: { // FEQ / FLT / FLE
        uint64_t r = 0ULL;
        if (f3 == 2U) r = f64_cmp_eq(a, b) ? 1ULL : 0ULL;
        else if (f3 == 1U) r = f64_cmp_lt(a, b) ? 1ULL : 0ULL;
        else if (f3 == 0U) r = (f64_cmp_lt(a, b) || f64_cmp_eq(a, b)) ? 1ULL : 0ULL;
        if (rd) c->x[rd] = r;
        break;
    }
    case 0x18: { // FCVT.W/WU/L/LU.{S,D}
        int is_u = (rs2 & 1U) != 0U;
        int is_32 = (rs2 < 2U);
        int64_t r = f64_to_i64(a, is_u, is_32);
        if (rd) c->x[rd] = (uint64_t)r;
        break;
    }
    case 0x1a: { // FCVT.{S,D}.W/WU/L/LU
        uint64_t r;
        if (rs2 == 0U) r = i64_to_f64((int64_t)(int32_t)c->x[rs1]);
        else if (rs2 == 1U) r = u64_to_f64((uint64_t)(uint32_t)c->x[rs1]);
        else if (rs2 == 2U) r = i64_to_f64((int64_t)c->x[rs1]);
        else r = u64_to_f64(c->x[rs1]);
        c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r));
        break;
    }
    case 0x1c: // FMV.X.W / FMV.X.D / FCLASS
        if (f3 == 0U) {
            if (rd) c->x[rd] = fmt ? c->f[rs1] : (uint64_t)(int64_t)(int32_t)c->f[rs1];
        } else if (f3 == 1U) {
            if (rd) c->x[rd] = f64_class(a);
        }
        break;
    case 0x1e: // FMV.W.X / FMV.D.X
        c->f[rd] = fmt ? c->x[rs1] : F32_BOX((uint32_t)c->x[rs1]);
        break;
    default:
        return 2; // illegal
    }
    return 0;
}

static uint32_t rv64_step_batch(struct vm64_ctx *v, uint32_t elapsed_us, uint32_t count)
{
    struct mvpu_rv64_cpu *c = &v->s->cpu;
    uint64_t *x = c->x;

    c->timer += elapsed_us;
    if (c->stimecmp && c->timer >= c->stimecmp) {
        c->sip |= (1ULL << 5);
        c->wfi = 0U;
    } else {
        c->sip &= ~(1ULL << 5);
    }

    plic_update_seip(v);

    // s-mode irqs
    uint64_t pending = c->sip & c->sie;
    if (pending) {
        c->wfi = 0U;
        int irq_en = (c->priv == 0U) || ((c->sstatus & 2ULL) != 0ULL);
        if (irq_en) {
            uint64_t irq = 0ULL;
            if (pending & (1ULL << 9)) irq = 9ULL;
            else if (pending & (1ULL << 5)) irq = 5ULL;
            else if (pending & (1ULL << 1)) irq = 1ULL;
            if (irq) {
                raise_s_trap(v, (1ULL << 63) | irq, 0ULL);
                return 0U;
            }
        }
    }

    if (c->wfi) {
        v->exit_code = MVPU64_EXIT_WFI;
        return 0U;
    }

    uint32_t done = 0U;
    for (; done < count; done++) {
        uint32_t ir = 0U, ilen = 4U;
        uint64_t pc = c->pc;
        c->cycle++;
        if (((pc ^ v->l0_pc_base) & ~0xffULL) == 0ULL && ((uint32_t)pc & 0xffU) <= 0xfcU) {
            const uint8_t *p = v->l0_pc_ptr + ((uint32_t)pc & 0xffU);
            uint16_t h0 = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
            if ((h0 & 3U) != 3U) {
                ir = h0;
                ilen = 2U;
            } else {
                uint16_t h1 = (uint16_t)p[2] | ((uint16_t)p[3] << 8);
                ir = (uint32_t)h0 | ((uint32_t)h1 << 16);
                ilen = 4U;
            }
            v->hits++;
            v->tlb_hits++;
        } else {
            int ferr = fetch_inst_slow(v, pc, &ir, &ilen);
            if (ferr) {
                raise_s_trap(v, (uint64_t)ferr, pc);
                continue;
            }
        }
        if (ilen == 2U) {
            uint32_t exp = expand_rvc((uint16_t)ir);
            if (!exp) {
                raise_s_trap(v, 2ULL, ir);
                continue;
            }
            ir = exp;
        }

        uint64_t next_pc = c->pc + ilen;
        uint32_t op = ir & 0x7fU;
        uint32_t rd = (ir >> 7) & 0x1fU;
        uint32_t f3 = (ir >> 12) & 7U;
        uint32_t rs1 = (ir >> 15) & 0x1fU;
        uint32_t rs2 = (ir >> 20) & 0x1fU;
        uint32_t f7 = ir >> 25;

        switch (op) {
        case 0x37U: // LUI
            if (rd) x[rd] = (uint64_t)(int64_t)(int32_t)(ir & 0xfffff000U);
            break;
        case 0x17U: // AUIPC
            if (rd) x[rd] = c->pc + (uint64_t)(int64_t)(int32_t)(ir & 0xfffff000U);
            break;
        case 0x6fU: { // JAL
            int32_t rel = (int32_t)(((ir & 0x80000000U) >> 11) |
                ((ir & 0x7fe00000U) >> 20) | ((ir & 0x00100000U) >> 9) | (ir & 0x000ff000U));
            if (rel & 0x00100000) rel |= (int32_t)0xffe00000U;
            if (rd) x[rd] = next_pc;
            next_pc = c->pc + (uint64_t)(int64_t)rel;
            break;
        }
        case 0x67U: { // JALR
            int64_t imm = (int64_t)((int32_t)ir >> 20);
            uint64_t tgt = (x[rs1] + (uint64_t)imm) & ~1ULL;
            if (rd) x[rd] = next_pc;
            next_pc = tgt;
            break;
        }
        case 0x63U: { // BRANCH
            int32_t imm = (int32_t)(((ir & 0xf00U) >> 7) | ((ir & 0x7e000000U) >> 20) |
                ((ir & 0x80U) << 4) | ((ir >> 31) << 12));
            if (imm & 0x1000) imm |= (int32_t)0xffffe000U;
            uint64_t a = x[rs1], b = x[rs2];
            int take = 0;
            switch (f3) {
            case 0: take = (a == b); break;
            case 1: take = (a != b); break;
            case 4: take = ((int64_t)a < (int64_t)b); break;
            case 5: take = ((int64_t)a >= (int64_t)b); break;
            case 6: take = (a < b); break;
            case 7: take = (a >= b); break;
            default: raise_s_trap(v, 2ULL, ir); continue;
            }
            if (take) next_pc = c->pc + (uint64_t)(int64_t)imm;
            break;
        }
        case 0x03U: { // LOAD
            uint64_t va = x[rs1] + (uint64_t)(int64_t)((int32_t)ir >> 20);
            uint32_t sz = 1U << (f3 & 3U);
            uint64_t val = 0ULL;
            int err = vmem_read(v, va, sz, &val);
            if (err) { raise_s_trap(v, (uint64_t)err, va); continue; }
            if (f3 == 0U) val = (uint64_t)(int64_t)(int8_t)val;
            else if (f3 == 1U) val = (uint64_t)(int64_t)(int16_t)val;
            else if (f3 == 2U) val = (uint64_t)(int64_t)(int32_t)val;
            if (rd) x[rd] = val;
            break;
        }
        case 0x07U: { // LOAD-FP (FLW / FLD)
            uint64_t va = x[rs1] + (uint64_t)(int64_t)((int32_t)ir >> 20);
            uint32_t sz = (f3 == 2U) ? 4U : 8U;
            uint64_t val = 0ULL;
            int err = vmem_read(v, va, sz, &val);
            if (err) { raise_s_trap(v, (uint64_t)err, va); continue; }
            c->f[rd] = (sz == 4U) ? F32_BOX((uint32_t)val) : val;
            break;
        }
        case 0x23U: { // STORE
            int32_t imm = (int32_t)(((ir >> 7) & 0x1fU) | ((ir & 0xfe000000U) >> 20));
            if (imm & 0x800) imm |= (int32_t)0xfffff000U;
            uint64_t va = x[rs1] + (uint64_t)(int64_t)imm;
            uint32_t sz = 1U << (f3 & 3U);
            int err = vmem_write(v, va, sz, x[rs2]);
            if (err) { raise_s_trap(v, (uint64_t)err, va); continue; }
            break;
        }
        case 0x27U: { // STORE-FP (FSW / FSD)
            int32_t imm = (int32_t)(((ir >> 7) & 0x1fU) | ((ir & 0xfe000000U) >> 20));
            if (imm & 0x800) imm |= (int32_t)0xfffff000U;
            uint64_t va = x[rs1] + (uint64_t)(int64_t)imm;
            uint32_t sz = (f3 == 2U) ? 4U : 8U;
            int err = vmem_write(v, va, sz, c->f[rs2]);
            if (err) { raise_s_trap(v, (uint64_t)err, va); continue; }
            break;
        }
        case 0x13U: { // OP-IMM
            uint64_t a = x[rs1];
            uint64_t imm = (uint64_t)(int64_t)((int32_t)ir >> 20);
            uint64_t r = 0ULL;
            switch (f3) {
            case 0: r = a + imm; break;
            case 1: r = a << (imm & 0x3fU); break;
            case 2: r = ((int64_t)a < (int64_t)imm) ? 1ULL : 0ULL; break;
            case 3: r = (a < imm) ? 1ULL : 0ULL; break;
            case 4: r = a ^ imm; break;
            case 5: r = (ir & 0x40000000U) ? (uint64_t)((int64_t)a >> (imm & 0x3fU)) : (a >> (imm & 0x3fU)); break;
            case 6: r = a | imm; break;
            case 7: r = a & imm; break;
            }
            if (rd) x[rd] = r;
            break;
        }
        case 0x1bU: { // OP-IMM-32
            uint32_t a = (uint32_t)x[rs1];
            uint32_t imm = (uint32_t)((int32_t)ir >> 20);
            uint32_t r = 0U;
            switch (f3) {
            case 0: r = a + imm; break;
            case 1: r = a << (imm & 0x1fU); break;
            case 5: r = (ir & 0x40000000U) ? (uint32_t)((int32_t)a >> (imm & 0x1fU)) : (a >> (imm & 0x1fU)); break;
            default: raise_s_trap(v, 2ULL, ir); continue;
            }
            if (rd) x[rd] = (uint64_t)(int64_t)(int32_t)r;
            break;
        }
        case 0x33U: { // OP (RV64I + RV64M)
            uint64_t a = x[rs1], b = x[rs2], r = 0ULL;
            if (f7 == 1U) {
                uint64_t rem = 0ULL;
                switch (f3) {
                case 0: r = a * b; break;
                case 1: r = (uint64_t)mulh64((int64_t)a, (int64_t)b); break;
                case 2: r = (uint64_t)mulhsu64((int64_t)a, b); break;
                case 3: r = mulhu64(a, b); break;
                case 4: r = (uint64_t)sdiv64((int64_t)a, (int64_t)b); break;
                case 5: r = udivmod64(a, b, 0); break;
                case 6: r = (uint64_t)srem64((int64_t)a, (int64_t)b); break;
                case 7: udivmod64(a, b, &rem); r = rem; break;
                }
            } else {
                switch (f3) {
                case 0: r = (f7 & 0x20U) ? (a - b) : (a + b); break;
                case 1: r = a << (b & 0x3fU); break;
                case 2: r = ((int64_t)a < (int64_t)b) ? 1ULL : 0ULL; break;
                case 3: r = (a < b) ? 1ULL : 0ULL; break;
                case 4: r = a ^ b; break;
                case 5: r = (f7 & 0x20U) ? (uint64_t)((int64_t)a >> (b & 0x3fU)) : (a >> (b & 0x3fU)); break;
                case 6: r = a | b; break;
                case 7: r = a & b; break;
                }
            }
            if (rd) x[rd] = r;
            break;
        }
        case 0x3bU: { // OP-32 (RV64I + RV64M)
            uint32_t a = (uint32_t)x[rs1], b = (uint32_t)x[rs2], r = 0U;
            if (f7 == 1U) {
                switch (f3) {
                case 0: r = a * b; break;
                case 4:
                    if (b == 0U) r = 0xffffffffU;
                    else if (a == 0x80000000U && b == 0xffffffffU) r = a;
                    else r = (uint32_t)((int32_t)a / (int32_t)b);
                    break;
                case 5: r = (b == 0U) ? 0xffffffffU : (a / b); break;
                case 6:
                    if (b == 0U) r = a;
                    else if (a == 0x80000000U && b == 0xffffffffU) r = 0U;
                    else r = (uint32_t)((int32_t)a % (int32_t)b);
                    break;
                case 7: r = (b == 0U) ? a : (a % b); break;
                default: raise_s_trap(v, 2ULL, ir); continue;
                }
            } else {
                switch (f3) {
                case 0: r = (f7 & 0x20U) ? (a - b) : (a + b); break;
                case 1: r = a << (b & 0x1fU); break;
                case 5: r = (f7 & 0x20U) ? (uint32_t)((int32_t)a >> (b & 0x1fU)) : (a >> (b & 0x1fU)); break;
                default: raise_s_trap(v, 2ULL, ir); continue;
                }
            }
            if (rd) x[rd] = (uint64_t)(int64_t)(int32_t)r;
            break;
        }
        case 0x0fU: // FENCE / FENCE.I
            break;
        case 0x2fU: { // AMO (RV64A: .W and .D)
            uint64_t va = x[rs1];
            uint32_t sz = (f3 == 2U) ? 4U : 8U;
            uint32_t amo = ir >> 27;
            if (amo == 2U) { // LR
                uint64_t val = 0ULL;
                int err = vmem_read(v, va, sz, &val);
                if (err) { raise_s_trap(v, (uint64_t)err, va); continue; }
                c->lr_addr = va;
                c->lr_valid = 1U;
                if (rd) x[rd] = (sz == 4U) ? (uint64_t)(int64_t)(int32_t)val : val;
                break;
            }
            if (amo == 3U) { // SC
                if (c->lr_valid && c->lr_addr == va) {
                    int err = vmem_write(v, va, sz, x[rs2]);
                    if (err) { raise_s_trap(v, (uint64_t)err, va); continue; }
                    c->lr_valid = 0U;
                    if (rd) x[rd] = 0ULL;
                } else {
                    c->lr_valid = 0U;
                    if (rd) x[rd] = 1ULL;
                }
                break;
            }
            uint64_t oldv = 0ULL;
            int err = vmem_read(v, va, sz, &oldv);
            if (err) { raise_s_trap(v, (uint64_t)err, va); continue; }
            uint64_t src = x[rs2];
            uint64_t newv = src;
            if (sz == 4U) {
                uint32_t o32 = (uint32_t)oldv, s32 = (uint32_t)src;
                switch (amo) {
                case 1: newv = s32; break;
                case 0: newv = o32 + s32; break;
                case 4: newv = o32 ^ s32; break;
                case 12: newv = o32 & s32; break;
                case 8: newv = o32 | s32; break;
                case 16: newv = ((int32_t)o32 < (int32_t)s32) ? o32 : s32; break;
                case 20: newv = ((int32_t)o32 > (int32_t)s32) ? o32 : s32; break;
                case 24: newv = (o32 < s32) ? o32 : s32; break;
                case 28: newv = (o32 > s32) ? o32 : s32; break;
                default: raise_s_trap(v, 2ULL, ir); continue;
                }
                err = vmem_write(v, va, 4U, newv);
                if (err) { raise_s_trap(v, (uint64_t)err, va); continue; }
                if (rd) x[rd] = (uint64_t)(int64_t)(int32_t)o32;
            } else {
                switch (amo) {
                case 1: newv = src; break;
                case 0: newv = oldv + src; break;
                case 4: newv = oldv ^ src; break;
                case 12: newv = oldv & src; break;
                case 8: newv = oldv | src; break;
                case 16: newv = ((int64_t)oldv < (int64_t)src) ? oldv : src; break;
                case 20: newv = ((int64_t)oldv > (int64_t)src) ? oldv : src; break;
                case 24: newv = (oldv < src) ? oldv : src; break;
                case 28: newv = (oldv > src) ? oldv : src; break;
                default: raise_s_trap(v, 2ULL, ir); continue;
                }
                err = vmem_write(v, va, 8U, newv);
                if (err) { raise_s_trap(v, (uint64_t)err, va); continue; }
                if (rd) x[rd] = oldv;
            }
            break;
        }
        case 0x43U:
        case 0x47U:
        case 0x4bU:
        case 0x4fU:
        case 0x53U: {
            int ferr2 = exec_fp_op(v, ir);
            if (ferr2) { raise_s_trap(v, (uint64_t)ferr2, ir); continue; }
            break;
        }
        case 0x73U: { // SYSTEM / CSR / SBI
            uint32_t csr = ir >> 20;
            if (f3 == 0U) {
                if (csr == 0x000U) { // ECALL
                    if (c->priv == 1U) {
                        handle_sbi(v);
                        c->pc = next_pc;
                        if (v->exit_code != MVPU64_EXIT_BUDGET)
                            return done + 1U;
                        continue;
                    }
                    raise_s_trap(v, 8ULL, 0ULL);
                    continue;
                }
                if (csr == 0x001U) { // EBREAK
                    raise_s_trap(v, 3ULL, c->pc);
                    continue;
                }
                if (csr == 0x102U) { // SRET
                    if (c->priv < 1U) { raise_s_trap(v, 2ULL, ir); continue; }
                    uint64_t spie = (c->sstatus >> 5) & 1ULL;
                    uint64_t spp = (c->sstatus >> 8) & 1ULL;
                    c->sstatus = (c->sstatus & ~0x122ULL) | (spie << 1) | (1ULL << 5);
                    c->priv = (uint32_t)spp;
                    c->pc = c->sepc;
                    v->l0_pc_base = ~0ULL;
                    if ((c->sip & c->sie) && (c->priv == 0U || (c->sstatus & 2ULL)))
                        return done + 1U;
                    continue;
                }
                if (csr == 0x105U) { // WFI
                    c->pc = next_pc;
                    if (c->sip & c->sie)
                        continue;
                    c->wfi = 1U;
                    v->exit_code = MVPU64_EXIT_WFI;
                    return done + 1U;
                }
                if (f7 == 0x09U) { // SFENCE.VMA
                    tlb_flush(v);
                    break;
                }
                raise_s_trap(v, 2ULL, ir);
                continue;
            }
            // CSR ops
            uint64_t old = 0ULL;
            switch (csr) {
            case 0x001U: old = c->fcsr & 0x1fU; break;
            case 0x002U: old = (c->fcsr >> 5) & 7U; break;
            case 0x003U: old = c->fcsr & 0xffU; break;
            case 0x100U: old = c->sstatus; break;
            case 0x104U: old = c->sie; break;
            case 0x105U: old = c->stvec; break;
            case 0x106U: old = c->scounteren; break;
            case 0x140U: old = c->sscratch; break;
            case 0x141U: old = c->sepc; break;
            case 0x142U: old = c->scause; break;
            case 0x143U: old = c->stval; break;
            case 0x144U: old = c->sip; break;
            case 0x14dU: old = c->stimecmp; break;
            case 0x180U: old = c->satp; break;
            case 0xc00U: old = c->cycle; break;
            case 0xc01U: old = c->timer; break;
            case 0xc02U: old = c->cycle; break;
            default: old = 0ULL; break;
            }
            uint64_t src = (f3 & 4U) ? (uint64_t)rs1 : x[rs1];
            uint64_t nv = old;
            uint32_t op2 = f3 & 3U;
            int do_wr = (op2 == 1U) || (rs1 != 0U);
            if (op2 == 1U) nv = src;
            else if (op2 == 2U) nv = old | src;
            else if (op2 == 3U) nv = old & ~src;
            if (rd) x[rd] = old;
            if (do_wr) {
                switch (csr) {
                case 0x001U: c->fcsr = (c->fcsr & ~0x1fU) | ((uint32_t)nv & 0x1fU); break;
                case 0x002U: c->fcsr = (c->fcsr & ~0xe0U) | (((uint32_t)nv & 7U) << 5); break;
                case 0x003U: c->fcsr = (uint32_t)nv & 0xffU; break;
                case 0x100U:
                    c->sstatus = (nv & 0x000de762ULL) | (2ULL << 32) | (3ULL << 13);
                    if ((c->sip & c->sie) && (c->sstatus & 2ULL)) {
                        c->pc = next_pc;
                        return done + 1U;
                    }
                    break;
                case 0x104U:
                    c->sie = nv & 0x222ULL;
                    if ((c->sip & c->sie) && (c->sstatus & 2ULL)) {
                        c->pc = next_pc;
                        return done + 1U;
                    }
                    break;
                case 0x105U: c->stvec = nv; break;
                case 0x106U: c->scounteren = nv; break;
                case 0x140U: c->sscratch = nv; break;
                case 0x141U: c->sepc = nv; break;
                case 0x142U: c->scause = nv; break;
                case 0x143U: c->stval = nv; break;
                case 0x144U: c->sip = (c->sip & ~2ULL) | (nv & 2ULL); break;
                case 0x14dU: c->stimecmp = nv; c->sip &= ~(1ULL << 5); break;
                case 0x180U:
                    if ((nv >> 60) == 0ULL || (nv >> 60) == 8ULL) {
                        c->satp = nv;
                        tlb_flush(v);
                    }
                    break;
                default: break;
                }
            }
            break;
        }
        default:
            raise_s_trap(v, 2ULL, ir);
            continue;
        }

        c->pc = next_pc;
        if (v->exit_code != MVPU64_EXIT_BUDGET)
            return done + 1U;
    }
    return done;
}

#ifdef HOST_SIM
void mvpu_rv64_run_slice_host(struct mvpu_rv64_ctrl *ctrl, uint8_t *ram_ptr)
#else
__attribute__((section(".text.entry"), noinline))
void mvpu_vm_main(uint32_t ctrl_iova)
#endif
{
    struct vm64_ctx v;
#ifdef HOST_SIM
    v.ctrl = ctrl;
    v.s = (struct sram_state_blk *)&g_host_sram_state;
    v.tags = g_host_tags;
    v.lru = g_host_lru;
    v.cdata = g_host_data;
    v.tlb = g_host_tlb;
    v.ram = ram_ptr;
    v.ram_iova = ctrl->ram_iova;
#else
    struct mvpu_rv64_ctrl *ctrl = (struct mvpu_rv64_ctrl *)(uintptr_t)ctrl_iova;
    v.ctrl = ctrl;
    v.s = (struct sram_state_blk *)(uintptr_t)SRAM_STATE_BASE;
    v.tags = (uint32_t *)(uintptr_t)SRAM_CACHE_TAGS;
    v.lru = (uint8_t *)(uintptr_t)SRAM_CACHE_LRU;
    v.tlb = (struct sv39_tlb_entry *)(uintptr_t)SRAM_TLB_BASE;
    v.cdata = (uint8_t *)(uintptr_t)SRAM_CACHE_DATA;
    v.ram_iova = ctrl->ram_iova;
    v.ram = (uint8_t *)(uintptr_t)v.ram_iova;
#endif
    v.ram_size = ctrl->ram_size;
    v.use_cache = ctrl->use_cache;
    v.hits = 0U;
    v.misses = 0U;
    v.wbs = 0U;
    v.tlb_hits = 0U;
    v.tlb_misses = 0U;
    v.tx_head = ctrl->tx_head;
    v.tx_tail = ctrl->tx_tail;
    v.rx_head = ctrl->rx_head;
    v.rx_tail = ctrl->rx_tail;
    v.exit_code = MVPU64_EXIT_BUDGET;

#ifndef HOST_SIM
    volatile uint32_t *sargs = (volatile uint32_t *)(uintptr_t)SRAM_SIMD_ARGS;
    for (uint32_t i = 0; i < 128U; i++)
        sargs[i] = 0U;
#endif

    // load sram state
    const uint32_t *sc = (const uint32_t *)&ctrl->cpu;
    uint32_t *dc = (uint32_t *)&v.s->cpu;
    for (uint32_t i = 0; i < sizeof(struct sram_state_blk) / 4U; i++)
        dc[i] = sc[i];

    tlb_flush(&v);
    if (v.use_cache) {
        for (uint32_t i = 0; i < CACHE_NUM_SETS * 2U; i++) v.tags[i] = 0U;
        for (uint32_t i = 0; i < CACHE_NUM_SETS; i++) v.lru[i] = 0U;
    }

    uint32_t budget = ctrl->step_budget;
    uint32_t batch = ctrl->batch_size ? ctrl->batch_size : 4096U;
    uint32_t total_elapsed = ctrl->elapsed_us;
    uint32_t nbatches = (budget + batch - 1U) / batch;
    if (nbatches == 0U) nbatches = 1U;
    uint32_t us_per_batch = total_elapsed / nbatches;
    uint32_t us_rem = total_elapsed - us_per_batch * nbatches;

    uint32_t done = 0U;
    uint32_t bidx = 0U;
    while (done < budget && v.exit_code == MVPU64_EXIT_BUDGET) {
        uint32_t step = budget - done;
        if (step > batch) step = batch;
        uint32_t dt = (bidx == 0U) ? (us_per_batch + us_rem) : us_per_batch;
        bidx++;
        done += rv64_step_batch(&v, dt, step);
        if (v.exit_code == MVPU64_EXIT_WFI) {
            if (bidx < nbatches) {
                uint32_t rem_us = (nbatches - bidx) * us_per_batch;
                if (rem_us) {
                    v.exit_code = MVPU64_EXIT_BUDGET;
                    bidx = nbatches;
                    done += rv64_step_batch(&v, rem_us, step);
                }
            }
            break;
        }
    }

    if (v.use_cache)
        cache_flush_all(&v);

    const uint32_t *so = (const uint32_t *)&v.s->cpu;
    uint32_t *do_ = (uint32_t *)&ctrl->cpu;
    for (uint32_t i = 0; i < sizeof(struct sram_state_blk) / 4U; i++)
        do_[i] = so[i];

    ctrl->tx_head = v.tx_head;
    ctrl->rx_tail = v.rx_tail;
    ctrl->exit_code = v.exit_code;
    ctrl->instrs_done = done;
    ctrl->cache_hits = v.hits;
    ctrl->cache_misses = v.misses;
    ctrl->cache_writebacks = v.wbs;
    ctrl->tlb_hits = v.tlb_hits;
    ctrl->tlb_misses = v.tlb_misses;
}
