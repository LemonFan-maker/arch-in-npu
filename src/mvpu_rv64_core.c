#include "mvpu_rv64_abi.h"
#include "softfp.h"

#include <stddef.h>
#include <stdint.h>

// sram layout
#define SRAM_SIMD_ARGS 0x19645000U
#define SRAM_STATE_BASE 0x19645400U
#define SRAM_CACHE_TAGS 0x19646000U
#define SRAM_CACHE_LRU 0x19647000U
#define SRAM_TLB_BASE 0x19679000U
#define SRAM_VL_DR 0x19648000U
#define SRAM_VL_DW 0x1964a000U
#define SRAM_VL_PC 0x1964c000U
#define SRAM_REV_DR 0x1964e000U
#define SRAM_REV_DW 0x1964e400U
#define SRAM_REV_PC 0x1964e800U
#define SRAM_JIT_CTX 0x1964ec00U
#define SRAM_JIT_HOT_CNT 0x1964ed00U
#define SRAM_CACHE_DATA 0x19650000U
#define SRAM_JIT_TABLE 0x19670000U
#define SRAM_SMP_DC_DATA 0x19660000U
#define SRAM_SMP_DC_TAGS 0x19678000U
#define SRAM_SMP_DC_REV 0x19678400U
#define SRAM_SMP_DC_REV_DW 0x19678600U
#define SRAM_SMP_DC_LRU 0x19678800U
#define SMP_DC_SETS 128U
#define SMP_DC_SET_MASK (SMP_DC_SETS - 1U)
#define SMP_DC_LINES (SMP_DC_SETS * 2U)
#define SMP_DC_DIRTY 1U
#define SMP_WB_MAX SMP_DC_LINES
#define PL2_DIRTY_MAX 1024U
_Static_assert(offsetof(struct mvpu_rv64_cpu, pc) == 0x200, "cpu.pc offset");
_Static_assert(offsetof(struct mvpu_rv64_cpu, sstatus) == 0x208, "cpu.sstatus offset");
_Static_assert(offsetof(struct mvpu_rv64_cpu, sie) == 0x210, "cpu.sie offset");
_Static_assert(offsetof(struct mvpu_rv64_cpu, sip) == 0x218, "cpu.sip offset");
_Static_assert(offsetof(struct mvpu_rv64_cpu, satp) == 0x250, "cpu.satp offset");
_Static_assert(offsetof(struct mvpu_rv64_cpu, priv) == 0x27c, "cpu.priv offset");

#define VL_SIZE 512U
#define VL_MASK (VL_SIZE - 1U)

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

#define TLB_SIZE 512U
#define TLB_MASK (TLB_SIZE - 1U)
static inline uint32_t tlb_idx(uint64_t vpn)
{
    return ((uint32_t)vpn ^ ((uint32_t)vpn >> 9)) & TLB_MASK;
}

struct vl_entry {
    uint32_t tag0;
    uint32_t va_hi;
    uint8_t *ptr;
    uint32_t pad;
};

#ifndef HOST_SIM
#define VL_DR_TBL(v) ((struct vl_entry *)(uintptr_t)SRAM_VL_DR)
#define VL_DW_TBL(v) ((struct vl_entry *)(uintptr_t)SRAM_VL_DW)
#define VL_PC_TBL(v) ((struct vl_entry *)(uintptr_t)SRAM_VL_PC)
#define SRAM_S(v) ((struct sram_state_blk *)(uintptr_t)SRAM_STATE_BASE)
#define SRAM_CPU(v) ((struct mvpu_rv64_cpu *)(uintptr_t)SRAM_STATE_BASE)
#else
#define VL_DR_TBL(v) ((v)->vl_dr)
#define VL_DW_TBL(v) ((v)->vl_dw)
#define VL_PC_TBL(v) ((v)->vl_pc)
#define SRAM_S(v) ((v)->s)
#define SRAM_CPU(v) (&(v)->s->cpu)
#endif

struct sv39_tlb_entry {
    uint64_t vpn;
    uint32_t pa_base;
    uint32_t flags; // VRWXUAD bits
};

#define L2_LINES 16384U
#define L2_MASK (L2_LINES - 1U)
#define L2_TAG_SHIFT (CACHE_LINE_SHIFT + 14U)
#define L2_DATA_OFF 0x10000U

#define SMP_PL2_LINES 4096U
#define SMP_PL2_MASK (SMP_PL2_LINES - 1U)
#define SMP_PL2_TAG_SHIFT (CACHE_LINE_SHIFT + 12U)
#define SMP_PL2_H0_TAGS 0x02010000U
#define SMP_PL2_H0_DATA 0x02020000U
#define SMP_PL2_H1_TAGS 0x02120000U
#define SMP_PL2_H1_DATA 0x02130000U

#ifndef HOST_SIM
typedef uint32_t (*jit_tramp_fn)(uint32_t cur_gen, uint32_t rem, uint32_t entry);
#define mvpu_jit_tramp ((jit_tramp_fn)MVPU64_JIT_BASE)
typedef void (*simd_copy256_fn)(uint32_t dst, uint32_t src);
#define mvpu_simd_copy256 ((simd_copy256_fn)0x00004040U)
extern uint32_t mvpu_fast_interp(uint32_t vl_gen, uint32_t rem,
    const uint8_t *l0_pc_ptr, uint32_t l0_pc_lo, uint32_t l0_pc_hi,
    uint32_t jit_en);
static inline void smp_amo_lock(struct mvpu_smp_vlm_locks *s, uint32_t me)
{
    uint32_t other = me ^ 1U;
    s->flag[me] = 1U;
    __asm__ volatile("fence rw,rw" ::: "memory");
    s->turn = other;
    __asm__ volatile("fence rw,rw" ::: "memory");
    while (s->flag[other] && s->turn == other)
        ;
}
static inline void smp_amo_unlock(struct mvpu_smp_vlm_locks *s, uint32_t me)
{
    __asm__ volatile("fence rw,rw" ::: "memory");
    s->flag[me] = 0U;
}
static inline void smp_dev_lock(struct mvpu_smp_vlm_locks *s, uint32_t me)
{
    uint32_t other = me ^ 1U;
    s->dev_flag[me] = 1U;
    __asm__ volatile("fence rw,rw" ::: "memory");
    s->dev_turn = other;
    __asm__ volatile("fence rw,rw" ::: "memory");
    while (s->dev_flag[other] && s->dev_turn == other)
        ;
}
static inline void smp_dev_unlock(struct mvpu_smp_vlm_locks *s, uint32_t me)
{
    __asm__ volatile("fence rw,rw" ::: "memory");
    s->dev_flag[me] = 0U;
}
#else
#include <pthread.h>
#include <sched.h>
#include <string.h>
#ifdef HOST_JIT_SIM
#include "mvpu_jit.h"
extern struct mvpu_jit_state g_host_jit;
uint32_t mvpu_jit_sim_exec(struct mvpu_jit_state *js, struct mvpu_rv64_cpu *cpu,
    void *vl_dr, void *vl_dw, void *vl_pc, uint32_t vl_stride, uint32_t vl_ptr_off,
    uint8_t *cdata, uint32_t cdata_size, uint8_t *smp_dc_data, uint32_t smp_dc_size,
    uint32_t smp_mode, uint32_t cur_gen, uint32_t rem, uint32_t entry);
uint32_t mvpu_fast_sim_exec(struct mvpu_jit_state *js, struct mvpu_rv64_cpu *cpu,
    void *vl_dr, void *vl_dw, void *vl_pc, uint32_t vl_stride, uint32_t vl_ptr_off,
    uint8_t *cdata, uint32_t cdata_size, uint8_t *smp_dc_data, uint32_t smp_dc_size,
    uint32_t smp_mode, uint32_t vl_gen, uint32_t rem,
    const uint8_t **l0_pc_ptr_io, uint32_t *l0_pc_lo_io, uint32_t *l0_pc_hi_io,
    uint32_t fmem_min, uint32_t fmem_max, uint32_t jit_text_hi, uint32_t smode_fast,
    uint32_t jit_en, uint32_t *jit_hot_buf, uint32_t *jit_hot_idx_io,
    uint32_t *jit_hits_out, uint32_t *jit_instrs_out,
    void *tlb, uint32_t *tags, uint8_t *lru, uint16_t *rev_dr, uint16_t *rev_dw, uint16_t *rev_pc,
    uint32_t *smp_dc_tags, uint16_t *smp_dc_rev, uint16_t *smp_dc_rev_dw, uint8_t *smp_dc_lru,
    uint32_t tlb_gen, uint32_t ram_size, uint32_t cache_set_mask, uint32_t dc_gen,
    uint32_t *l1_hits_out);
static uint32_t g_host_jit_hot[MVPU64_MAX_HARTS][MVPU64_JIT_HOT_N];
#endif

static uint32_t g_host_tags[MVPU64_MAX_HARTS][CACHE_NUM_SETS * 2U];
static uint8_t g_host_lru[MVPU64_MAX_HARTS][CACHE_NUM_SETS];
static uint8_t g_host_data[MVPU64_MAX_HARTS][CACHE_NUM_SETS * 2U * CACHE_LINE_SIZE];
static struct sv39_tlb_entry g_host_tlb[MVPU64_MAX_HARTS][TLB_SIZE];
static struct vl_entry g_host_vl_dr[MVPU64_MAX_HARTS][VL_SIZE];
static struct vl_entry g_host_vl_dw[MVPU64_MAX_HARTS][VL_SIZE];
static struct vl_entry g_host_vl_pc[MVPU64_MAX_HARTS][VL_SIZE];
static uint16_t g_host_rev_dr[MVPU64_MAX_HARTS][CACHE_NUM_SETS * 2U];
static uint16_t g_host_rev_dw[MVPU64_MAX_HARTS][CACHE_NUM_SETS * 2U];
static uint16_t g_host_rev_pc[MVPU64_MAX_HARTS][CACHE_NUM_SETS * 2U];
static struct {
    struct mvpu_rv64_cpu cpu;
    struct mvpu_plic_state plic;
    struct mvpu_uart_state uart;
    struct mvpu_virtio_blk_state vblk;
    struct mvpu_virtio_net_state vnet;
    struct mvpu_mdla_mmio_state mdla;
} g_host_sram_state[MVPU64_MAX_HARTS];
static uint32_t g_host_l2_tags[L2_LINES];
static uint8_t g_host_l2_data[L2_LINES * CACHE_LINE_SIZE];
static uint32_t g_host_pl2_tags[MVPU64_MAX_HARTS][SMP_PL2_LINES];
static uint8_t g_host_pl2_data[MVPU64_MAX_HARTS][SMP_PL2_LINES * CACHE_LINE_SIZE];
static uint32_t g_host_smp_dc_tags[MVPU64_MAX_HARTS][SMP_DC_LINES];
static uint16_t g_host_smp_dc_rev[MVPU64_MAX_HARTS][SMP_DC_LINES];
static uint16_t g_host_smp_dc_rev_dw[MVPU64_MAX_HARTS][SMP_DC_LINES];
static uint8_t g_host_smp_dc_lru[MVPU64_MAX_HARTS][SMP_DC_SETS];
static uint8_t g_host_smp_dc_data[MVPU64_MAX_HARTS][SMP_DC_LINES * CACHE_LINE_SIZE];
static pthread_mutex_t g_host_amo_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_host_dev_mtx = PTHREAD_MUTEX_INITIALIZER;
void mvpu_rv64_host_dev_lock(void) { pthread_mutex_lock(&g_host_dev_mtx); }
void mvpu_rv64_host_dev_unlock(void) { pthread_mutex_unlock(&g_host_dev_mtx); }
static void mvpu_simd_copy256(uint8_t *dst, const uint8_t *src)
{
    memcpy(dst, src, CACHE_LINE_SIZE);
}
static inline void smp_amo_lock(struct mvpu_smp_vlm_locks *s, uint32_t me)
{
    (void)s; (void)me;
    pthread_mutex_lock(&g_host_amo_mtx);
}
static inline void smp_amo_unlock(struct mvpu_smp_vlm_locks *s, uint32_t me)
{
    (void)s; (void)me;
    pthread_mutex_unlock(&g_host_amo_mtx);
}
static inline void smp_dev_lock(struct mvpu_smp_vlm_locks *s, uint32_t me)
{
    (void)s; (void)me;
    pthread_mutex_lock(&g_host_dev_mtx);
}
static inline void smp_dev_unlock(struct mvpu_smp_vlm_locks *s, uint32_t me)
{
    (void)s; (void)me;
    pthread_mutex_unlock(&g_host_dev_mtx);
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
    struct vl_entry *vl_dr;
    struct vl_entry *vl_dw;
    struct vl_entry *vl_pc;
    uint16_t *rev_dr;
    uint16_t *rev_dw;
    uint16_t *rev_pc;
    uint32_t vl_gen;
    uint32_t dc_gen;
    uint32_t vl_pc_gen;
    uint32_t vl_cur_gen;
    uint32_t vl_cur_pc_gen;
    uint32_t smode_fast;
    uint32_t fmem_min;
    uint32_t fmem_max;
    uint32_t jit_enable;
    uint32_t jit_text_lo;
    uint32_t jit_text_hi;
    uint32_t memset_pc;
    uint32_t memcpy_pc;
    uint32_t strlen_pc;
    uint32_t memmove_pc;
    uint32_t copy_user_pc;
    uint32_t clear_user_pc;
    uint32_t strcmp_pc;
    uint32_t fast_mem_calls;
    uint32_t hart_id;
    uint32_t smp_mode;
    uint32_t smp_guest;
    uint32_t hsm_state;
    struct mvpu_smp_shared *amo_lock;
    struct mvpu_smp_vlm_locks *vlm_locks;
    struct mvpu_plic_state *plic;
    struct mvpu_uart_state *uart;
    struct mvpu_virtio_blk_state *vblk;
    struct mvpu_virtio_net_state *vnet;
    struct mvpu_mdla_mmio_state *mdla;
    uint32_t vlm_l2_base;
    uint32_t *l2_tags;
    uint8_t *l2_data;
    uint32_t *pl2_tags;
    uint8_t *pl2_data;
    uint32_t l2_hits;
    uint32_t l2_misses;
    uint32_t *smp_dc_tags;
    uint16_t *smp_dc_rev;
    uint16_t *smp_dc_rev_dw;
    uint8_t *smp_dc_lru;
    uint8_t *smp_dc_data;
    uint32_t ndirty;
    uint32_t npl2_dirty;
    uint32_t m_bm_any;
    uint32_t i_page_bm0;
    uint32_t i_page_bm1;
    uint32_t hold_amo_lock;
    uint32_t cache_set_mask;
    uint32_t peer_inv_tail;
    uint32_t my_inv_head;
    uint32_t last_inv_line;
    uint32_t last_inv_dirty;
    uint32_t jit_hits;
    uint32_t jit_instrs;
    uint32_t jit_hot_idx;
    uint32_t pc_slow;
    uint32_t jit_sample_cnt;
    uint32_t tlb_gen;
    uint16_t dirty_slots[SMP_WB_MAX];
    uint16_t pl2_dirty_slots[PL2_DIRTY_MAX];
    uint32_t my_m_bm[MVPU64_MBM_WORDS];
};

#ifndef HOST_SIM
#define COLD_FN __attribute__((noinline, minsize))
#else
#define COLD_FN __attribute__((noinline))
#endif

#define L0_INVALID_BASE 0x0000dead00000000ULL

static inline void l0_clear_all(struct vm64_ctx *v)
{
    v->l0_pc_base = L0_INVALID_BASE;
    v->l0_pc_ptr = NULL;
}

static inline void vl_sync_gen(struct vm64_ctx *v)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint32_t p = c->priv & 1U;
    v->vl_cur_gen = v->vl_gen | p;
    v->vl_cur_pc_gen = v->vl_pc_gen | p;
    v->smode_fast = (p == 1U && (c->satp >> 60) == 8ULL && v->use_cache) ? 1U : 0U;
}

__attribute__((noinline))
static void vl_bump_data_pc(struct vm64_ctx *v, int do_data)
{
    if (do_data) {
        v->vl_gen += 2U;
        if (v->vl_gen >= 254U) {
            v->vl_gen = 2U;
            for (uint32_t i = 0; i < VL_SIZE; i++) {
                VL_DR_TBL(v)[i].tag0 = 0U;
                VL_DW_TBL(v)[i].tag0 = 0U;
            }
        }
    }
    v->vl_pc_gen += 2U;
    if (v->vl_pc_gen >= 254U) {
        v->vl_pc_gen = 2U;
        for (uint32_t i = 0; i < VL_SIZE; i++) {
            VL_PC_TBL(v)[i].tag0 = 0U;
            if (v->smp_mode)
                VL_DW_TBL(v)[i].tag0 = 0U;
        }
    }
    vl_sync_gen(v);
}

static inline void smp_amo_acquire(struct vm64_ctx *v)
{
    if (v->vlm_locks && !v->hold_amo_lock) {
        smp_amo_lock(v->vlm_locks, v->hart_id);
        v->hold_amo_lock = 1U;
    }
}

static inline void smp_amo_release(struct vm64_ctx *v)
{
    if (v->hold_amo_lock) {
        smp_amo_unlock(v->vlm_locks, v->hart_id);
        v->hold_amo_lock = 0U;
    }
}

static inline void smp_amo_yield(struct vm64_ctx *v)
{
#ifdef HOST_SIM
    smp_amo_release(v);
#else
    if (v->hold_amo_lock && v->vlm_locks->flag[v->hart_id ^ 1U]) {
        smp_amo_unlock(v->vlm_locks, v->hart_id);
        v->hold_amo_lock = 0U;
    }
#endif
}

__attribute__((noinline))
static void smp_pub_push(struct vm64_ctx *v, uint32_t line_ofs)
{
    if (!v->vlm_locks) return;
    uint32_t h = v->my_inv_head;
    v->vlm_locks->inv_ring[v->hart_id][h & MVPU64_INV_RING_MASK] = line_ofs;
#ifndef HOST_SIM
    __asm__ volatile("fence rw,rw" ::: "memory");
#else
    __sync_synchronize();
#endif
    h++;
    v->my_inv_head = h;
    v->vlm_locks->inv_head[v->hart_id] = h;
}

static inline void smp_pub_line(struct vm64_ctx *v, uint32_t line_ofs)
{
    if (line_ofs == v->last_inv_line) {
        v->last_inv_dirty = 1U;
        return;
    }
    if (v->last_inv_dirty) {
        smp_pub_push(v, v->last_inv_line);
        v->last_inv_dirty = 0U;
    }
    smp_pub_push(v, line_ofs);
    v->last_inv_line = line_ofs;
}

__attribute__((noinline))
static void smp_pub_flush(struct vm64_ctx *v)
{
    if (v->last_inv_dirty) {
        smp_pub_push(v, v->last_inv_line);
        v->last_inv_dirty = 0U;
    }
    v->last_inv_line = 0xffffffffU;
}

static inline uint32_t vl_pack_tag(uint64_t va, uint32_t gen)
{
    return ((uint32_t)va & 0xfffe0000U) | ((((uint32_t)(va >> 32) + 0x40U) & 0x7fU) << 10) | gen;
}

static inline int vl_tag_match(uint32_t tag0, uint64_t va, uint32_t gen)
{
    uint32_t vh = (uint32_t)(va >> 32) + 0x40U;
    return vh < 0x80U && tag0 == (((uint32_t)va & 0xfffe0000U) | (vh << 10) | gen);
}

static inline void vl_insert(struct vl_entry *tbl, uint16_t *rev, uint32_t slot,
    uint8_t *line_base, uint64_t va, uint32_t gen)
{
    uint32_t idx = ((uint32_t)va >> 8) & VL_MASK;
    uint16_t old = rev[slot];
    if (old < VL_SIZE && old != idx && tbl[old].ptr == line_base)
        tbl[old].tag0 = 0U;
    rev[slot] = (uint16_t)idx;
    tbl[idx].tag0 = vl_pack_tag(va, gen);
    tbl[idx].va_hi = (uint32_t)(va >> 32);
    tbl[idx].ptr = line_base;
}

static void smp_wb_flush_all(struct vm64_ctx *v);

static inline void tlb_flush(struct vm64_ctx *v)
{
    v->tlb_gen += 0x100U;
    if (v->tlb_gen == 0U) {
        for (uint32_t i = 0; i < TLB_SIZE; i++)
            v->tlb[i].flags = 0U;
        v->tlb_gen = 0x100U;
    }
    vl_bump_data_pc(v, 1);
    l0_clear_all(v);
}

static inline void l2_store_victim(struct vm64_ctx *v, uint32_t old_ofs, uint8_t *line)
{
    uint32_t idx = (old_ofs >> CACHE_LINE_SHIFT) & L2_MASK;
    uint32_t tag = old_ofs >> L2_TAG_SHIFT;
    uint32_t cur = v->l2_tags[idx];
    uint8_t *l2_line = v->l2_data + (idx << CACHE_LINE_SHIFT);
    if ((cur & (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) == (CACHE_TAG_VALID | CACHE_TAG_DIRTY) &&
        (cur & CACHE_TAG_MASK) != tag) {
        uint32_t ev_ofs = ((cur & CACHE_TAG_MASK) << L2_TAG_SHIFT) | (idx << CACHE_LINE_SHIFT);
        v->wbs++;
#ifndef HOST_SIM
        mvpu_simd_copy256(v->ram_iova + ev_ofs, (uint32_t)(uintptr_t)l2_line);
#else
        mvpu_simd_copy256(v->ram + ev_ofs, l2_line);
#endif
    }
#ifndef HOST_SIM
    mvpu_simd_copy256((uint32_t)(uintptr_t)l2_line, (uint32_t)(uintptr_t)line);
#else
    mvpu_simd_copy256(l2_line, line);
#endif
    v->l2_tags[idx] = tag | CACHE_TAG_VALID | CACHE_TAG_DIRTY;
}

static inline int l2_fetch_line(struct vm64_ctx *v, uint32_t new_ofs, uint8_t *line)
{
    uint32_t idx = (new_ofs >> CACHE_LINE_SHIFT) & L2_MASK;
    uint32_t tag = new_ofs >> L2_TAG_SHIFT;
    uint32_t cur = v->l2_tags[idx];
    if ((cur & (CACHE_TAG_VALID | CACHE_TAG_MASK)) == (CACHE_TAG_VALID | tag)) {
        uint8_t *l2_line = v->l2_data + (idx << CACHE_LINE_SHIFT);
        v->l2_hits++;
#ifndef HOST_SIM
        mvpu_simd_copy256((uint32_t)(uintptr_t)line, (uint32_t)(uintptr_t)l2_line);
#else
        mvpu_simd_copy256(line, l2_line);
#endif
        v->l2_tags[idx] = 0U; // victim move
        return (cur & CACHE_TAG_DIRTY) ? 2 : 1;
    }
    v->l2_misses++;
    return 0;
}

static inline void l2_store_clean(struct vm64_ctx *v, uint32_t old_ofs, uint8_t *line)
{
    uint32_t idx = (old_ofs >> CACHE_LINE_SHIFT) & L2_MASK;
    uint32_t cur = v->l2_tags[idx];
    if ((cur & (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) == (CACHE_TAG_VALID | CACHE_TAG_DIRTY))
        return;
    uint8_t *l2_line = v->l2_data + (idx << CACHE_LINE_SHIFT);
#ifndef HOST_SIM
    mvpu_simd_copy256((uint32_t)(uintptr_t)l2_line, (uint32_t)(uintptr_t)line);
#else
    mvpu_simd_copy256(l2_line, line);
#endif
    v->l2_tags[idx] = (old_ofs >> L2_TAG_SHIFT) | CACHE_TAG_VALID;
}

static inline void l2_inv(struct vm64_ctx *v, uint32_t line_ofs)
{
    uint32_t idx = (line_ofs >> CACHE_LINE_SHIFT) & L2_MASK;
    uint32_t tag = line_ofs >> L2_TAG_SHIFT;
    if ((v->l2_tags[idx] & (CACHE_TAG_VALID | CACHE_TAG_MASK)) == (CACHE_TAG_VALID | tag))
        v->l2_tags[idx] = 0U;
}

static void l2_writeback_dirty(struct vm64_ctx *v)
{
    for (uint32_t idx = 0; idx < L2_LINES; idx++) {
        uint32_t cur = v->l2_tags[idx];
        if ((cur & (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) == (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) {
            uint32_t ev_ofs = ((cur & CACHE_TAG_MASK) << L2_TAG_SHIFT) | (idx << CACHE_LINE_SHIFT);
            uint8_t *l2_line = v->l2_data + (idx << CACHE_LINE_SHIFT);
            v->wbs++;
#ifndef HOST_SIM
            mvpu_simd_copy256(v->ram_iova + ev_ofs, (uint32_t)(uintptr_t)l2_line);
#else
            mvpu_simd_copy256(v->ram + ev_ofs, l2_line);
#endif
            v->l2_tags[idx] = cur & ~CACHE_TAG_DIRTY;
        }
    }
}

static void l2_flush_all(struct vm64_ctx *v)
{
    for (uint32_t idx = 0; idx < L2_LINES; idx++) {
        uint32_t cur = v->l2_tags[idx];
        if ((cur & (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) == (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) {
            uint32_t ev_ofs = ((cur & CACHE_TAG_MASK) << L2_TAG_SHIFT) | (idx << CACHE_LINE_SHIFT);
            uint8_t *l2_line = v->l2_data + (idx << CACHE_LINE_SHIFT);
            v->wbs++;
#ifndef HOST_SIM
            mvpu_simd_copy256(v->ram_iova + ev_ofs, (uint32_t)(uintptr_t)l2_line);
#else
            mvpu_simd_copy256(v->ram + ev_ofs, l2_line);
#endif
        }
        v->l2_tags[idx] = 0U;
    }
}

#ifdef HOST_SIM
void mvpu_rv64_host_smp_l2_flush(uint8_t *ram_ptr)
{
    (void)ram_ptr;
}
#endif

static inline void pl2_inv(struct vm64_ctx *v, uint32_t line_ofs)
{
    if (!v->pl2_tags)
        return;
    uint32_t idx = (line_ofs >> CACHE_LINE_SHIFT) & SMP_PL2_MASK;
    uint32_t tag = (line_ofs >> SMP_PL2_TAG_SHIFT) | CACHE_TAG_VALID;
    if (v->pl2_tags[idx] == tag)
        v->pl2_tags[idx] = 0U;
}

static inline void pl2_flush_all(struct vm64_ctx *v)
{
    if (!v->pl2_tags)
        return;
    for (uint32_t i = 0; i < SMP_PL2_LINES; i++) {
        if (!(v->pl2_tags[i] & CACHE_TAG_DIRTY))
            v->pl2_tags[i] = 0U;
    }
}

static inline void pl2_store_clean(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *src)
{
    if (!v->pl2_tags)
        return;
    uint32_t idx = (line_ofs >> CACHE_LINE_SHIFT) & SMP_PL2_MASK;
    if (v->pl2_tags[idx] & CACHE_TAG_DIRTY)
        return;
    uint32_t tag = (line_ofs >> SMP_PL2_TAG_SHIFT) | CACHE_TAG_VALID;
    uint8_t *dst = v->pl2_data + (idx << CACHE_LINE_SHIFT);
#ifndef HOST_SIM
    mvpu_simd_copy256((uint32_t)(uintptr_t)dst, (uint32_t)(uintptr_t)src);
#else
    mvpu_simd_copy256(dst, src);
#endif
    v->pl2_tags[idx] = tag;
}

static inline int pl2_lookup_solo(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *dst)
{
    if (!v->pl2_tags)
        return 0;
    uint32_t idx = (line_ofs >> CACHE_LINE_SHIFT) & SMP_PL2_MASK;
    uint32_t tag = (line_ofs >> SMP_PL2_TAG_SHIFT) | CACHE_TAG_VALID;
    uint32_t cur = v->pl2_tags[idx];
    if ((cur & ~CACHE_TAG_DIRTY) == tag) {
        uint8_t *src = v->pl2_data + (idx << CACHE_LINE_SHIFT);
#ifndef HOST_SIM
        mvpu_simd_copy256((uint32_t)(uintptr_t)dst, (uint32_t)(uintptr_t)src);
#else
        mvpu_simd_copy256(dst, src);
#endif
        v->pl2_tags[idx] = 0U;
        v->l2_hits++;
        return (cur & CACHE_TAG_DIRTY) ? 2 : 1;
    }
    v->l2_misses++;
    return 0;
}

static inline int pl2_lookup(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *dst)
{
    if (!v->pl2_tags)
        return 0;
    uint32_t idx = (line_ofs >> CACHE_LINE_SHIFT) & SMP_PL2_MASK;
    uint32_t tag = (line_ofs >> SMP_PL2_TAG_SHIFT) | CACHE_TAG_VALID;
    if (v->pl2_tags[idx] == tag) {
        uint8_t *src = v->pl2_data + (idx << CACHE_LINE_SHIFT);
#ifndef HOST_SIM
        mvpu_simd_copy256((uint32_t)(uintptr_t)dst, (uint32_t)(uintptr_t)src);
#else
        mvpu_simd_copy256(dst, src);
#endif
        v->pl2_tags[idx] = 0U;
        v->l2_hits++;
        return 1;
    }
    v->l2_misses++;
    return 0;
}

static inline void pl2_store_clean_smp(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *src)
{
    if (!v->pl2_tags || !v->vlm_locks)
        return;
    uint32_t other = v->hart_id ^ 1U;
    uint32_t h0 = v->vlm_locks->inv_head[other];
    if ((h0 - v->peer_inv_tail) > MVPU64_INV_RING_SIZE)
        return;
    for (uint32_t t = v->peer_inv_tail; t != h0; t++) {
        if (v->vlm_locks->inv_ring[other][t & MVPU64_INV_RING_MASK] == line_ofs)
            return;
    }
    pl2_store_clean(v, line_ofs, src);
}

static inline int pl2_lookup_smp(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *dst)
{
    if (!v->pl2_tags || !v->vlm_locks)
        return 0;
    uint32_t other = v->hart_id ^ 1U;
    uint32_t h0 = v->vlm_locks->inv_head[other];
    if ((h0 - v->peer_inv_tail) > MVPU64_INV_RING_SIZE)
        return 0;
    for (uint32_t t = v->peer_inv_tail; t != h0; t++) {
        if (v->vlm_locks->inv_ring[other][t & MVPU64_INV_RING_MASK] == line_ofs) {
            pl2_inv(v, line_ofs);
            return 0;
        }
    }
    if (!pl2_lookup(v, line_ofs, dst))
        return 0;
#ifndef HOST_SIM
    __asm__ volatile("fence rw,rw" ::: "memory");
#else
    __sync_synchronize();
#endif
    uint32_t h1 = v->vlm_locks->inv_head[other];
    if ((h1 - v->peer_inv_tail) > MVPU64_INV_RING_SIZE)
        return 0;
    for (uint32_t t = h0; t != h1; t++) {
        if (v->vlm_locks->inv_ring[other][t & MVPU64_INV_RING_MASK] == line_ofs)
            return 0;
    }
    return 1;
}

static inline int smp_dc_find(struct vm64_ctx *v, uint32_t line_ofs)
{
    uint32_t s0 = ((line_ofs >> CACHE_LINE_SHIFT) & SMP_DC_SET_MASK) << 1;
    uint32_t want = line_ofs | v->dc_gen;
    if ((v->smp_dc_tags[s0] & ~SMP_DC_DIRTY) == want)
        return (int)s0;
    if ((v->smp_dc_tags[s0 + 1U] & ~SMP_DC_DIRTY) == want)
        return (int)(s0 + 1U);
    return -1;
}

static inline uint32_t smp_dc_pick_victim(struct vm64_ctx *v, uint32_t set)
{
    uint32_t s0 = set << 1;
    uint32_t t0 = v->smp_dc_tags[s0];
    uint32_t t1 = v->smp_dc_tags[s0 + 1U];
    if ((t0 & 0xfeU) != v->dc_gen) return s0;
    if ((t1 & 0xfeU) != v->dc_gen) return s0 + 1U;
    if ((t0 & SMP_DC_DIRTY) && !(t1 & SMP_DC_DIRTY)) return s0 + 1U;
    if ((t1 & SMP_DC_DIRTY) && !(t0 & SMP_DC_DIRTY)) return s0;
    return s0 | (v->smp_dc_lru[set] & 1U);
}

__attribute__((noinline))
static void smp_inv_l1(struct vm64_ctx *v)
{
    if (v->smp_mode && v->ndirty)
        smp_wb_flush_all(v);
    for (uint32_t i = 0; i < CACHE_NUM_SETS * 2U; i++) {
        v->tags[i] = 0U;
        v->rev_dr[i] = 0xffffU;
        v->rev_dw[i] = 0xffffU;
        v->rev_pc[i] = 0xffffU;
    }
    for (uint32_t i = 0; i < SMP_DC_LINES; i++) {
        v->smp_dc_tags[i] = 0U;
        v->smp_dc_rev[i] = 0xffffU;
        v->smp_dc_rev_dw[i] = 0xffffU;
    }
    v->i_page_bm0 = 0U;
    v->i_page_bm1 = 0U;
    pl2_flush_all(v);
    vl_bump_data_pc(v, 1);
    l0_clear_all(v);
}

__attribute__((noinline))
static void smp_inv_dr(struct vm64_ctx *v)
{
    if (v->smp_mode && v->ndirty)
        smp_wb_flush_all(v);
    pl2_flush_all(v);
    vl_bump_data_pc(v, 1);
    l0_clear_all(v);
    v->dc_gen += 2U;
    if (v->dc_gen >= 254U) {
        v->dc_gen = 2U;
        for (uint32_t i = 0; i < SMP_DC_LINES; i++) {
            v->smp_dc_tags[i] = 0U;
            v->smp_dc_rev[i] = 0xffffU;
            v->smp_dc_rev_dw[i] = 0xffffU;
        }
    }
}

__attribute__((noinline))
static void smp_inv_i_line(struct vm64_ctx *v, uint32_t ofs)
{
    if (v->pl2_tags) {
        uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
        uint32_t pidx = (line_ofs >> CACHE_LINE_SHIFT) & SMP_PL2_MASK;
        uint32_t ptag = (line_ofs >> SMP_PL2_TAG_SHIFT) | CACHE_TAG_VALID;
        if ((v->pl2_tags[pidx] & ~CACHE_TAG_DIRTY) == ptag)
            v->pl2_tags[pidx] = 0U;
    }
    uint32_t pb = (ofs >> 12) & 63U;
    if (pb < 32U) {
        if (!(v->i_page_bm0 & (1U << pb))) return;
    } else {
        if (!(v->i_page_bm1 & (1U << (pb - 32U)))) return;
    }
    uint32_t set = (ofs >> CACHE_LINE_SHIFT) & v->cache_set_mask;
    uint32_t tag = (ofs >> CACHE_LINE_SHIFT) & CACHE_TAG_MASK;
    uint32_t want = CACHE_TAG_VALID | tag;
    uint32_t s0 = set << 1;
    for (uint32_t w = 0; w < 2U; w++) {
        uint32_t slot = s0 + w;
        if ((v->tags[slot] & (CACHE_TAG_VALID | CACHE_TAG_MASK)) == want) {
            uint8_t *line = v->cdata + (slot << CACHE_LINE_SHIFT);
            uint16_t r;
            v->tags[slot] = 0U;
            if (line == v->l0_pc_ptr) l0_clear_all(v);
            r = v->rev_pc[slot];
            if (r < VL_SIZE) { if (VL_PC_TBL(v)[r].ptr == line) VL_PC_TBL(v)[r].tag0 = 0U; v->rev_pc[slot] = 0xffffU; }
            r = v->rev_dr[slot];
            if (r < VL_SIZE) { if (VL_DR_TBL(v)[r].ptr == line) VL_DR_TBL(v)[r].tag0 = 0U; v->rev_dr[slot] = 0xffffU; }
            r = v->rev_dw[slot];
            if (r < VL_SIZE) { if (VL_DW_TBL(v)[r].ptr == line) VL_DW_TBL(v)[r].tag0 = 0U; v->rev_dw[slot] = 0xffffU; }
        }
    }
}

__attribute__((noinline))
static void smp_wb_flush_one(struct vm64_ctx *v, uint32_t didx)
{
    uint32_t tag = v->smp_dc_tags[didx];
    if (!(tag & SMP_DC_DIRTY))
        return;
    uint32_t line_ofs = tag & ~0xffU;
    uint8_t *base = v->smp_dc_data + (didx << CACHE_LINE_SHIFT);
    v->wbs++;
#ifndef HOST_SIM
    mvpu_simd_copy256(v->ram_iova + line_ofs, (uint32_t)(uintptr_t)base);
#else
    mvpu_simd_copy256(v->ram + line_ofs, base);
#endif
    pl2_store_clean_smp(v, line_ofs, base);
    v->smp_dc_tags[didx] = tag & ~SMP_DC_DIRTY;
    uint16_t dw = v->smp_dc_rev_dw[didx];
    if (dw < VL_SIZE) {
        if (VL_DW_TBL(v)[dw].ptr == base)
            VL_DW_TBL(v)[dw].tag0 = 0U;
        v->smp_dc_rev_dw[didx] = 0xffffU;
    }
    for (uint32_t i = 0; i < v->ndirty; i++) {
        if (v->dirty_slots[i] == (uint16_t)didx) {
            v->dirty_slots[i] = v->dirty_slots[--v->ndirty];
            break;
        }
    }
    smp_pub_push(v, line_ofs);
    smp_pub_flush(v);
    smp_inv_i_line(v, line_ofs);
#ifndef HOST_SIM
    __asm__ volatile("fence rw,rw" ::: "memory");
#else
    __sync_synchronize();
#endif
    uint32_t bit = (line_ofs >> CACHE_LINE_SHIFT) & MVPU64_MBM_MASK;
    int still_dirty = 0;
    for (uint32_t i = 0; i < v->ndirty; i++) {
        if (((v->smp_dc_tags[v->dirty_slots[i]] >> CACHE_LINE_SHIFT) & MVPU64_MBM_MASK) == bit) {
            still_dirty = 1;
            break;
        }
    }
    if (!still_dirty && v->pl2_tags) {
        uint32_t pidx = bit & SMP_PL2_MASK;
        uint32_t ptag = v->pl2_tags[pidx];
        if (ptag & CACHE_TAG_DIRTY) {
            uint32_t pofs = ((ptag & 0x3fffffffU) << SMP_PL2_TAG_SHIFT) | (pidx << CACHE_LINE_SHIFT);
            if (((pofs >> CACHE_LINE_SHIFT) & MVPU64_MBM_MASK) == bit)
                still_dirty = 1;
        }
    }
    if (!still_dirty) {
        uint32_t w = bit >> 5;
        uint32_t m = 1U << (bit & 31U);
        if (v->my_m_bm[w] & m) {
            v->my_m_bm[w] &= ~m;
            if (v->vlm_locks) v->vlm_locks->m_bm[v->hart_id][w] = v->my_m_bm[w];
        }
    }
    if (v->ndirty == 0U && v->npl2_dirty == 0U)
        v->m_bm_any = 0U;
}

__attribute__((noinline))
static void pl2_flush_one(struct vm64_ctx *v, uint32_t idx)
{
    if (!v->pl2_tags)
        return;
    uint32_t ptag = v->pl2_tags[idx];
    if (!(ptag & CACHE_TAG_DIRTY))
        return;
    uint32_t line_ofs = ((ptag & 0x3fffffffU) << SMP_PL2_TAG_SHIFT) | (idx << CACHE_LINE_SHIFT);
    uint8_t *src = v->pl2_data + (idx << CACHE_LINE_SHIFT);
    v->wbs++;
#ifndef HOST_SIM
    mvpu_simd_copy256(v->ram_iova + line_ofs, (uint32_t)(uintptr_t)src);
#else
    mvpu_simd_copy256(v->ram + line_ofs, src);
#endif
    v->pl2_tags[idx] = ptag & ~CACHE_TAG_DIRTY;
    if (v->smp_mode) {
        smp_pub_push(v, line_ofs);
        smp_pub_flush(v);
        smp_inv_i_line(v, line_ofs);
#ifndef HOST_SIM
        __asm__ volatile("fence rw,rw" ::: "memory");
#else
        __sync_synchronize();
#endif
        uint32_t bit = (line_ofs >> CACHE_LINE_SHIFT) & MVPU64_MBM_MASK;
        int still_dirty = 0;
        for (uint32_t i = 0; i < v->ndirty; i++) {
            if (((v->smp_dc_tags[v->dirty_slots[i]] >> CACHE_LINE_SHIFT) & MVPU64_MBM_MASK) == bit) {
                still_dirty = 1;
                break;
            }
        }
        if (!still_dirty) {
            uint32_t w = bit >> 5;
            uint32_t m = 1U << (bit & 31U);
            if (v->my_m_bm[w] & m) {
                v->my_m_bm[w] &= ~m;
                if (v->vlm_locks) v->vlm_locks->m_bm[v->hart_id][w] = v->my_m_bm[w];
            }
        }
    } else if (v->smp_guest && v->vlm_locks) {
        v->vlm_locks->inv_ring[v->hart_id][v->my_inv_head & MVPU64_INV_RING_MASK] = line_ofs;
        v->my_inv_head++;
    }
}

static inline void pl2_make_room(struct vm64_ctx *v)
{
    uint32_t nw = 0U;
    for (uint32_t i = 0; i < v->npl2_dirty; i++) {
        uint16_t s = v->pl2_dirty_slots[i];
        if (v->pl2_tags[s] & CACHE_TAG_DIRTY)
            v->pl2_dirty_slots[nw++] = s;
    }
    if (nw >= PL2_DIRTY_MAX - 128U) {
        uint32_t fl = 256U;
        if (fl > nw) fl = nw;
        for (uint32_t i = 0; i < fl; i++)
            pl2_flush_one(v, v->pl2_dirty_slots[i]);
        uint32_t rem = nw - fl;
        for (uint32_t i = 0; i < rem; i++)
            v->pl2_dirty_slots[i] = v->pl2_dirty_slots[i + fl];
        nw = rem;
    }
    v->npl2_dirty = nw;
}

__attribute__((noinline))
static void smp_wb_evict_to_pl2(struct vm64_ctx *v, uint32_t didx)
{
    uint32_t tag = v->smp_dc_tags[didx];
    if (!(tag & SMP_DC_DIRTY))
        return;
    if (!v->pl2_tags) {
        smp_wb_flush_one(v, didx);
        return;
    }
    if (v->npl2_dirty >= PL2_DIRTY_MAX)
        pl2_make_room(v);
    uint32_t line_ofs = tag & ~0xffU;
    uint8_t *base = v->smp_dc_data + (didx << CACHE_LINE_SHIFT);
    uint32_t idx = (line_ofs >> CACHE_LINE_SHIFT) & SMP_PL2_MASK;
    if (v->pl2_tags[idx] & CACHE_TAG_DIRTY)
        pl2_flush_one(v, idx);
    uint8_t *dst = v->pl2_data + (idx << CACHE_LINE_SHIFT);
#ifndef HOST_SIM
    mvpu_simd_copy256((uint32_t)(uintptr_t)dst, (uint32_t)(uintptr_t)base);
#else
    mvpu_simd_copy256(dst, base);
#endif
    v->pl2_tags[idx] = (line_ofs >> SMP_PL2_TAG_SHIFT) | CACHE_TAG_VALID | CACHE_TAG_DIRTY;
    v->pl2_dirty_slots[v->npl2_dirty++] = (uint16_t)idx;
    v->smp_dc_tags[didx] = 0U;
    uint16_t dr = v->smp_dc_rev[didx];
    if (dr < VL_SIZE) {
        if (VL_DR_TBL(v)[dr].ptr == base)
            VL_DR_TBL(v)[dr].tag0 = 0U;
        v->smp_dc_rev[didx] = 0xffffU;
    }
    uint16_t dw = v->smp_dc_rev_dw[didx];
    if (dw < VL_SIZE) {
        if (VL_DW_TBL(v)[dw].ptr == base)
            VL_DW_TBL(v)[dw].tag0 = 0U;
        v->smp_dc_rev_dw[didx] = 0xffffU;
    }
    for (uint32_t i = 0; i < v->ndirty; i++) {
        if (v->dirty_slots[i] == (uint16_t)didx) {
            v->dirty_slots[i] = v->dirty_slots[--v->ndirty];
            break;
        }
    }
}

__attribute__((noinline))
static void smp_wb_flush_all(struct vm64_ctx *v)
{
    if (!v->vlm_locks) {
        v->ndirty = 0U;
        v->npl2_dirty = 0U;
        return;
    }
    uint32_t me = v->hart_id;
    if (v->ndirty == 0U && v->npl2_dirty == 0U) {
        if (v->m_bm_any || v->vlm_locks->wb_req[me]) {
            smp_pub_flush(v);
#ifndef HOST_SIM
            __asm__ volatile("fence rw,rw" ::: "memory");
#else
            __sync_synchronize();
#endif
            if (v->m_bm_any) {
                for (uint32_t i = 0; i < MVPU64_MBM_WORDS; i++) {
                    if (v->my_m_bm[i]) {
                        v->my_m_bm[i] = 0U;
                        v->vlm_locks->m_bm[me][i] = 0U;
                    }
                }
                v->m_bm_any = 0U;
            }
#ifndef HOST_SIM
            __asm__ volatile("fence rw,rw" ::: "memory");
#else
            __sync_synchronize();
#endif
            v->vlm_locks->wb_req[me] = 0U;
        }
        return;
    }
    for (uint32_t i = 0; i < v->ndirty; i++) {
        uint32_t didx = v->dirty_slots[i];
        uint32_t tag = v->smp_dc_tags[didx];
        if (tag & SMP_DC_DIRTY) {
            uint32_t line_ofs = tag & ~0xffU;
            uint8_t *base = v->smp_dc_data + (didx << CACHE_LINE_SHIFT);
            v->wbs++;
#ifndef HOST_SIM
            mvpu_simd_copy256(v->ram_iova + line_ofs, (uint32_t)(uintptr_t)base);
#else
            mvpu_simd_copy256(v->ram + line_ofs, base);
#endif
            pl2_store_clean_smp(v, line_ofs, base);
            v->smp_dc_tags[didx] = tag & ~SMP_DC_DIRTY;
            uint16_t dw = v->smp_dc_rev_dw[didx];
            if (dw < VL_SIZE) {
                if (VL_DW_TBL(v)[dw].ptr == base)
                    VL_DW_TBL(v)[dw].tag0 = 0U;
                v->smp_dc_rev_dw[didx] = 0xffffU;
            }
            smp_pub_push(v, line_ofs);
            smp_inv_i_line(v, line_ofs);
        }
    }
    v->ndirty = 0U;
    if (v->pl2_tags && v->npl2_dirty) {
        for (uint32_t i = 0; i < v->npl2_dirty; i++) {
            uint32_t idx = v->pl2_dirty_slots[i];
            uint32_t ptag = v->pl2_tags[idx];
            if (ptag & CACHE_TAG_DIRTY) {
                uint32_t line_ofs = ((ptag & 0x3fffffffU) << SMP_PL2_TAG_SHIFT) | (idx << CACHE_LINE_SHIFT);
                uint8_t *src = v->pl2_data + (idx << CACHE_LINE_SHIFT);
                v->wbs++;
#ifndef HOST_SIM
                mvpu_simd_copy256(v->ram_iova + line_ofs, (uint32_t)(uintptr_t)src);
#else
                mvpu_simd_copy256(v->ram + line_ofs, src);
#endif
                v->pl2_tags[idx] = ptag & ~CACHE_TAG_DIRTY;
                smp_pub_push(v, line_ofs);
                smp_inv_i_line(v, line_ofs);
            }
        }
        v->npl2_dirty = 0U;
    }
    smp_pub_flush(v);
#ifndef HOST_SIM
    __asm__ volatile("fence rw,rw" ::: "memory");
#else
    __sync_synchronize();
#endif
    for (uint32_t i = 0; i < MVPU64_MBM_WORDS; i++) {
        if (v->my_m_bm[i]) {
            v->my_m_bm[i] = 0U;
            v->vlm_locks->m_bm[me][i] = 0U;
        }
    }
    v->m_bm_any = 0U;
#ifndef HOST_SIM
    __asm__ volatile("fence rw,rw" ::: "memory");
#else
    __sync_synchronize();
#endif
    v->vlm_locks->wb_req[me] = 0U;
}

static inline int smp_peer_has_m(struct vm64_ctx *v, uint32_t line_ofs)
{
    uint32_t other = v->hart_id ^ 1U;
    uint32_t bit = (line_ofs >> CACHE_LINE_SHIFT) & MVPU64_MBM_MASK;
    return (v->vlm_locks->m_bm[other][bit >> 5] & (1U << (bit & 31U))) != 0U;
}

__attribute__((noinline))
static void smp_wb_service_req(struct vm64_ctx *v)
{
    if (!v->vlm_locks) return;
    uint32_t me = v->hart_id;
    uint32_t req = v->vlm_locks->wb_req[me];
    if (!req) return;
    if (req == 1U) {
        smp_wb_flush_all(v);
        return;
    }
    uint32_t rline = req & ~CACHE_LINE_MASK;
    uint32_t bit = (rline >> CACHE_LINE_SHIFT) & MVPU64_MBM_MASK;
    uint32_t i = 0U;
    while (i < v->ndirty) {
        uint32_t didx = v->dirty_slots[i];
        uint32_t tag = v->smp_dc_tags[didx];
        if (((tag >> CACHE_LINE_SHIFT) & MVPU64_MBM_MASK) == bit) {
            smp_wb_flush_one(v, didx);
            continue;
        }
        i++;
    }
    if (v->pl2_tags) {
        uint32_t pidx = bit & SMP_PL2_MASK;
        uint32_t ptag = v->pl2_tags[pidx];
        if (ptag & CACHE_TAG_DIRTY) {
            uint32_t pofs = ((ptag & 0x3fffffffU) << SMP_PL2_TAG_SHIFT) | (pidx << CACHE_LINE_SHIFT);
            if (((pofs >> CACHE_LINE_SHIFT) & MVPU64_MBM_MASK) == bit)
                pl2_flush_one(v, pidx);
        }
    }
    smp_pub_flush(v);
#ifndef HOST_SIM
    __asm__ volatile("fence rw,rw" ::: "memory");
#else
    __sync_synchronize();
#endif
    uint32_t w = bit >> 5;
    uint32_t m = 1U << (bit & 31U);
    if (v->my_m_bm[w] & m) {
        v->my_m_bm[w] &= ~m;
        v->vlm_locks->m_bm[me][w] = v->my_m_bm[w];
    }
    if (v->ndirty == 0U && v->npl2_dirty == 0U)
        v->m_bm_any = 0U;
#ifndef HOST_SIM
    __asm__ volatile("fence rw,rw" ::: "memory");
#else
    __sync_synchronize();
#endif
    v->vlm_locks->wb_req[me] = 0U;
}

__attribute__((noinline))
static void smp_wb_flush_peer(struct vm64_ctx *v, uint32_t req_val)
{
    if (!v->vlm_locks) return;
    uint32_t me = v->hart_id;
    uint32_t other = me ^ 1U;
    smp_amo_release(v);
    v->vlm_locks->wb_req[other] = req_val;
#ifndef HOST_SIM
    __asm__ volatile("fence rw,rw" ::: "memory");
#else
    __sync_synchronize();
#endif
    while (v->vlm_locks->wb_req[other] && v->vlm_locks->hart_active[other]) {
        if (v->vlm_locks->wb_req[me])
            smp_wb_service_req(v);
        uint32_t rg = v->vlm_locks->rfence_gen;
        if (rg != v->ctrl->rfence_gen) {
            smp_wb_flush_all(v);
            tlb_flush(v);
            smp_inv_l1(v);
            v->ctrl->rfence_gen = rg;
            v->vlm_locks->rfence_ack[me] = rg;
            v->peer_inv_tail = v->vlm_locks->inv_head[other];
        }
    }
}

__attribute__((noinline))
static void smp_wb_wait_peer(struct vm64_ctx *v, uint32_t line_ofs)
{
    if (v->pl2_tags) {
        uint32_t pidx = (line_ofs >> CACHE_LINE_SHIFT) & SMP_PL2_MASK;
        if (v->pl2_tags[pidx] == ((line_ofs >> SMP_PL2_TAG_SHIFT) | CACHE_TAG_VALID | CACHE_TAG_DIRTY))
            pl2_flush_one(v, pidx);
    }
    if (!v->vlm_locks)
        return;
    uint32_t other = v->hart_id ^ 1U;
    while (smp_peer_has_m(v, line_ofs) && v->vlm_locks->hart_active[other])
        smp_wb_flush_peer(v, line_ofs | 2U);
}

static void smp_sync_peer(struct vm64_ctx *v);

COLD_FN
static uint8_t *smp_claim_m_line(struct vm64_ctx *v, uint32_t line_ofs, int no_read)
{
    uint32_t me = v->hart_id;
    uint32_t set = (line_ofs >> CACHE_LINE_SHIFT) & SMP_DC_SET_MASK;
    uint32_t s0 = set << 1;
    uint32_t want_m = line_ofs | v->dc_gen | SMP_DC_DIRTY;
    if (v->smp_dc_tags[s0] == want_m) {
        v->smp_dc_lru[set] = 1U;
        return v->smp_dc_data + (s0 << CACHE_LINE_SHIFT);
    }
    if (v->smp_dc_tags[s0 + 1U] == want_m) {
        v->smp_dc_lru[set] = 0U;
        return v->smp_dc_data + ((s0 + 1U) << CACHE_LINE_SHIFT);
    }
    if (v->pl2_tags) {
        uint32_t pidx = (line_ofs >> CACHE_LINE_SHIFT) & SMP_PL2_MASK;
        if (v->pl2_tags[pidx] == ((line_ofs >> SMP_PL2_TAG_SHIFT) | CACHE_TAG_VALID | CACHE_TAG_DIRTY)) {
            if (v->ndirty >= SMP_WB_MAX)
                smp_wb_flush_all(v);
            else {
                uint32_t didx = smp_dc_pick_victim(v, set);
                if (v->smp_dc_tags[didx] & SMP_DC_DIRTY)
                    smp_wb_flush_one(v, didx);
                uint8_t *base = v->smp_dc_data + (didx << CACHE_LINE_SHIFT);
                uint32_t ev_tag = v->smp_dc_tags[didx];
                if ((ev_tag & 0xfeU) == v->dc_gen && !(ev_tag & SMP_DC_DIRTY) &&
                    (ev_tag & ~0xffU) != line_ofs)
                    pl2_store_clean_smp(v, ev_tag & ~0xffU, base);
                uint16_t old_r = v->smp_dc_rev[didx];
                if (old_r < VL_SIZE) {
                    if (VL_DR_TBL(v)[old_r].ptr == base)
                        VL_DR_TBL(v)[old_r].tag0 = 0U;
                    v->smp_dc_rev[didx] = 0xffffU;
                }
                if (!no_read) {
                    uint8_t *src = v->pl2_data + (pidx << CACHE_LINE_SHIFT);
#ifndef HOST_SIM
                    mvpu_simd_copy256((uint32_t)(uintptr_t)base, (uint32_t)(uintptr_t)src);
#else
                    mvpu_simd_copy256(base, src);
#endif
                }
                v->pl2_tags[pidx] = 0U;
                v->l2_hits++;
                v->smp_dc_tags[didx] = want_m;
                v->dirty_slots[v->ndirty++] = (uint16_t)didx;
                v->smp_dc_lru[set] = (uint8_t)((didx & 1U) ^ 1U);
                return base;
            }
        }
    }
    if (v->ndirty >= SMP_WB_MAX)
        smp_wb_flush_all(v);
    uint32_t want_s = line_ofs | v->dc_gen;
    if (v->smp_dc_tags[s0] != want_s && v->smp_dc_tags[s0 + 1U] != want_s) {
        uint32_t vic = smp_dc_pick_victim(v, set);
        if (v->smp_dc_tags[vic] & SMP_DC_DIRTY)
            smp_wb_evict_to_pl2(v, vic);
    }
    for (;;) {
        smp_wb_wait_peer(v, line_ofs);
        smp_amo_acquire(v);
        if (!v->vlm_locks || !smp_peer_has_m(v, line_ofs))
            break;
        smp_amo_release(v);
    }
    smp_sync_peer(v);
    uint32_t bit = (line_ofs >> CACHE_LINE_SHIFT) & MVPU64_MBM_MASK;
    uint32_t w = bit >> 5;
    uint32_t m = 1U << (bit & 31U);
    if (!(v->my_m_bm[w] & m)) {
        v->my_m_bm[w] |= m;
        v->m_bm_any = 1U;
        if (v->vlm_locks) v->vlm_locks->m_bm[me][w] = v->my_m_bm[w];
    }
#ifndef HOST_SIM
    __asm__ volatile("fence rw,rw" ::: "memory");
#else
    __sync_synchronize();
#endif
    smp_amo_release(v);
    want_s = line_ofs | v->dc_gen;
    uint32_t didx;
    int already_clean = 0;
    if (v->smp_dc_tags[s0] == want_s) {
        didx = s0;
        already_clean = 1;
    } else if (v->smp_dc_tags[s0 + 1U] == want_s) {
        didx = s0 + 1U;
        already_clean = 1;
    } else {
        didx = smp_dc_pick_victim(v, set);
        if (v->smp_dc_tags[didx] & SMP_DC_DIRTY)
            smp_wb_flush_one(v, didx);
    }
    uint8_t *base = v->smp_dc_data + (didx << CACHE_LINE_SHIFT);
    uint32_t ev_tag = v->smp_dc_tags[didx];
    if ((ev_tag & 0xfeU) == v->dc_gen && !(ev_tag & SMP_DC_DIRTY) &&
        (ev_tag & ~0xffU) != line_ofs)
        pl2_store_clean_smp(v, ev_tag & ~0xffU, base);
    uint16_t old_r = v->smp_dc_rev[didx];
    if (old_r < VL_SIZE) {
        if (VL_DR_TBL(v)[old_r].ptr == base)
            VL_DR_TBL(v)[old_r].tag0 = 0U;
        v->smp_dc_rev[didx] = 0xffffU;
    }
    int pl2_ok = already_clean || (!no_read && pl2_lookup_smp(v, line_ofs, base));
    pl2_inv(v, line_ofs);
#ifndef HOST_SIM
    if (!no_read && !pl2_ok)
        mvpu_simd_copy256((uint32_t)(uintptr_t)base, v->ram_iova + line_ofs);
#else
    if (!no_read && !pl2_ok)
        mvpu_simd_copy256(base, v->ram + line_ofs);
#endif
    smp_pub_push(v, line_ofs);
    v->smp_dc_tags[didx] = line_ofs | v->dc_gen | SMP_DC_DIRTY;
    v->dirty_slots[v->ndirty++] = (uint16_t)didx;
    v->smp_dc_lru[set] = (uint8_t)((didx & 1U) ^ 1U);
    return base;
}

__attribute__((noinline))
static void smp_sync_peer(struct vm64_ctx *v)
{
    if (!v->vlm_locks) {
        smp_inv_dr(v);
        return;
    }
    uint32_t other = v->hart_id ^ 1U;
    uint32_t rg = v->vlm_locks->rfence_gen;
    if (rg != v->ctrl->rfence_gen) {
        smp_wb_flush_all(v);
        smp_amo_release(v);
        tlb_flush(v);
        smp_inv_l1(v);
        v->ctrl->rfence_gen = rg;
        v->vlm_locks->rfence_ack[v->hart_id] = rg;
        v->peer_inv_tail = v->vlm_locks->inv_head[other];
        return;
    }
    uint32_t head = v->vlm_locks->inv_head[other];
    uint32_t orig_tail = v->peer_inv_tail;
    if (head == orig_tail)
        return;
    if ((head - orig_tail) > MVPU64_INV_RING_SIZE) {
        v->peer_inv_tail = head;
        smp_inv_dr(v);
        pl2_flush_all(v);
        return;
    }
    uint32_t gen = v->dc_gen;
    for (uint32_t t = orig_tail; t != head; t++) {
        uint32_t line_ofs = v->vlm_locks->inv_ring[other][t & MVPU64_INV_RING_MASK];
        uint32_t s0 = ((line_ofs >> CACHE_LINE_SHIFT) & SMP_DC_SET_MASK) << 1;
        uint32_t match = line_ofs | gen;
        for (uint32_t w = 0; w < 2U; w++) {
            uint32_t didx = s0 + w;
            if (v->smp_dc_tags[didx] == match) {
                v->smp_dc_tags[didx] = 0U;
                uint16_t r = v->smp_dc_rev[didx];
                if (r < VL_SIZE) {
                    if (VL_DR_TBL(v)[r].ptr == v->smp_dc_data + (didx << CACHE_LINE_SHIFT))
                        VL_DR_TBL(v)[r].tag0 = 0U;
                    v->smp_dc_rev[didx] = 0xffffU;
                }
            }
        }
        smp_inv_i_line(v, line_ofs);
        pl2_inv(v, line_ofs);
    }
#ifndef HOST_SIM
    __asm__ volatile("fence rw,rw" ::: "memory");
#else
    __sync_synchronize();
#endif
    uint32_t head2 = v->vlm_locks->inv_head[other];
    if ((head2 - orig_tail) > MVPU64_INV_RING_SIZE) {
        v->peer_inv_tail = head2;
        smp_inv_dr(v);
        pl2_flush_all(v);
        return;
    }
    v->peer_inv_tail = head;
}

static inline void smp_inv_line(struct vm64_ctx *v, uint32_t ofs)
{
    uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
    int hit = smp_dc_find(v, line_ofs);
    if (hit >= 0) {
        uint32_t didx = (uint32_t)hit;
        if (v->smp_dc_tags[didx] & SMP_DC_DIRTY)
            smp_wb_flush_one(v, didx);
        uint16_t dr = v->smp_dc_rev[didx];
        v->smp_dc_tags[didx] = 0U;
        if (dr < VL_SIZE) {
            if (VL_DR_TBL(v)[dr].ptr == v->smp_dc_data + (didx << CACHE_LINE_SHIFT))
                VL_DR_TBL(v)[dr].tag0 = 0U;
            v->smp_dc_rev[didx] = 0xffffU;
        }
    }
    smp_inv_i_line(v, ofs);
    if (v->pl2_tags) {
        uint32_t pidx = (line_ofs >> CACHE_LINE_SHIFT) & SMP_PL2_MASK;
        if (v->pl2_tags[pidx] == ((line_ofs >> SMP_PL2_TAG_SHIFT) | CACHE_TAG_VALID | CACHE_TAG_DIRTY))
            pl2_flush_one(v, pidx);
    }
    pl2_inv(v, line_ofs);
}

COLD_FN
static uint8_t *cache_miss(struct vm64_ctx *v, uint32_t ofs, uint32_t set, uint32_t tag, int is_write)
{
    uint32_t way = v->lru[set] & 1U;
    uint32_t slot = (set << 1) | way;
    uint32_t cur = v->tags[slot];
    uint8_t *line = v->cdata + (slot << CACHE_LINE_SHIFT);
    uint16_t r;

    v->misses++;
    if (line == v->l0_pc_ptr) {
        v->l0_pc_base = L0_INVALID_BASE;
        v->l0_pc_ptr = NULL;
    }
    r = v->rev_pc[slot];
    if (r < VL_SIZE) {
        if (VL_PC_TBL(v)[r].ptr == line) VL_PC_TBL(v)[r].tag0 = 0U;
        v->rev_pc[slot] = 0xffffU;
    }
    r = v->rev_dr[slot];
    if (r < VL_SIZE) {
        if (VL_DR_TBL(v)[r].ptr == line) VL_DR_TBL(v)[r].tag0 = 0U;
        v->rev_dr[slot] = 0xffffU;
    }
    r = v->rev_dw[slot];
    if (r < VL_SIZE) {
        if (VL_DW_TBL(v)[r].ptr == line) VL_DW_TBL(v)[r].tag0 = 0U;
        v->rev_dw[slot] = 0xffffU;
    }
    if (cur & CACHE_TAG_VALID) {
        uint32_t old_ofs = (cur & CACHE_TAG_MASK) << CACHE_LINE_SHIFT;
        if (!v->smp_mode && (cur & CACHE_TAG_DIRTY)) {
            if (v->vlm_l2_base) {
                l2_store_victim(v, old_ofs, line);
            } else if (v->pl2_tags) {
                if (v->npl2_dirty >= PL2_DIRTY_MAX)
                    pl2_make_room(v);
                uint32_t idx = (old_ofs >> CACHE_LINE_SHIFT) & SMP_PL2_MASK;
                if (v->pl2_tags[idx] & CACHE_TAG_DIRTY)
                    pl2_flush_one(v, idx);
                uint8_t *dst = v->pl2_data + (idx << CACHE_LINE_SHIFT);
#ifndef HOST_SIM
                mvpu_simd_copy256((uint32_t)(uintptr_t)dst, (uint32_t)(uintptr_t)line);
#else
                mvpu_simd_copy256(dst, line);
#endif
                v->pl2_tags[idx] = (old_ofs >> SMP_PL2_TAG_SHIFT) | CACHE_TAG_VALID | CACHE_TAG_DIRTY;
                v->pl2_dirty_slots[v->npl2_dirty++] = (uint16_t)idx;
            } else {
                v->wbs++;
#ifndef HOST_SIM
                mvpu_simd_copy256(v->ram_iova + old_ofs, (uint32_t)(uintptr_t)line);
#else
                mvpu_simd_copy256(v->ram + old_ofs, line);
#endif
                pl2_store_clean(v, old_ofs, line);
                if (v->smp_guest && v->vlm_locks) {
                    v->vlm_locks->inv_ring[v->hart_id][v->my_inv_head & MVPU64_INV_RING_MASK] = old_ofs;
                    v->my_inv_head++;
                }
            }
        } else if (!v->smp_mode && v->vlm_l2_base) {
            l2_store_clean(v, old_ofs, line);
        } else if (v->pl2_tags) {
            pl2_store_clean(v, old_ofs, line);
        }
    }

    uint32_t new_ofs = ofs & ~CACHE_LINE_MASK;
    int l2_st = 0;
    if (!v->smp_mode && v->vlm_l2_base) {
        l2_st = l2_fetch_line(v, new_ofs, line);
    } else if (v->pl2_tags) {
        if (!v->smp_mode) {
            l2_st = pl2_lookup_solo(v, new_ofs, line);
        } else {
            int hit = smp_dc_find(v, new_ofs);
            int was_dirty = (hit >= 0 && (v->smp_dc_tags[hit] & SMP_DC_DIRTY));
            if (was_dirty)
                smp_wb_flush_one(v, (uint32_t)hit);
            smp_wb_wait_peer(v, new_ofs);
            if (!was_dirty)
                l2_st = pl2_lookup_smp(v, new_ofs, line);
        }
    }
    if (!l2_st) {
        if (v->smp_mode && !v->pl2_tags) {
            int hit = smp_dc_find(v, new_ofs);
            if (hit >= 0 && (v->smp_dc_tags[hit] & SMP_DC_DIRTY))
                smp_wb_flush_one(v, (uint32_t)hit);
            smp_wb_wait_peer(v, new_ofs);
        }
#ifndef HOST_SIM
        mvpu_simd_copy256((uint32_t)(uintptr_t)line, v->ram_iova + new_ofs);
#else
        mvpu_simd_copy256(line, v->ram + new_ofs);
#endif
    }
    uint32_t dirty = (is_write && !v->smp_mode) || (l2_st == 2) ? CACHE_TAG_DIRTY : 0U;
    v->tags[slot] = tag | CACHE_TAG_VALID | dirty;
    v->lru[set] = (uint8_t)(way ^ 1U);
    if (v->smp_mode) {
        uint32_t pb = (new_ofs >> 12) & 63U;
        if (pb < 32U) v->i_page_bm0 |= (1U << pb);
        else v->i_page_bm1 |= (1U << (pb - 32U));
    }
    return line;
}

static inline uint8_t *cache_lookup(struct vm64_ctx *v, uint32_t ofs, int is_write)
{
    uint32_t set = (ofs >> CACHE_LINE_SHIFT) & v->cache_set_mask;
    uint32_t tag = (ofs >> CACHE_LINE_SHIFT) & CACHE_TAG_MASK;
    uint32_t want = CACHE_TAG_VALID | tag;
    uint32_t s0 = set << 1;
    uint32_t *tp = v->tags + s0;

    uint32_t t0 = tp[0];
    if ((t0 & (CACHE_TAG_VALID | CACHE_TAG_MASK)) == want) {
        v->hits++;
        if (is_write && !(t0 & CACHE_TAG_DIRTY))
            tp[0] = t0 | CACHE_TAG_DIRTY;
        if (v->lru[set] != 1U)
            v->lru[set] = 1U;
        return v->cdata + (s0 << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK);
    }
    uint32_t t1 = tp[1];
    if ((t1 & (CACHE_TAG_VALID | CACHE_TAG_MASK)) == want) {
        v->hits++;
        if (is_write && !(t1 & CACHE_TAG_DIRTY))
            tp[1] = t1 | CACHE_TAG_DIRTY;
        if (v->lru[set] != 0U)
            v->lru[set] = 0U;
        return v->cdata + ((s0 + 1U) << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK);
    }
    return cache_miss(v, ofs, set, tag, is_write) + (ofs & CACHE_LINE_MASK);
}

static void cache_flush_all(struct vm64_ctx *v)
{
    if (v->smp_mode) {
        for (uint32_t slot = 0; slot < CACHE_NUM_SETS * 2U; slot++)
            v->tags[slot] = 0U;
        return;
    }
    if (v->pl2_tags && v->npl2_dirty) {
        for (uint32_t i = 0; i < v->npl2_dirty; i++)
            pl2_flush_one(v, v->pl2_dirty_slots[i]);
        v->npl2_dirty = 0U;
    }
    for (uint32_t slot = 0; slot < CACHE_NUM_SETS * 2U; slot++) {
        uint32_t cur = v->tags[slot];
        if ((cur & (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) == (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) {
            uint32_t old_ofs = (cur & CACHE_TAG_MASK) << CACHE_LINE_SHIFT;
            uint8_t *line = v->cdata + (slot << CACHE_LINE_SHIFT);
            if (v->vlm_l2_base) {
                l2_store_victim(v, old_ofs, line);
            } else {
                v->wbs++;
#ifndef HOST_SIM
                mvpu_simd_copy256(v->ram_iova + old_ofs, (uint32_t)(uintptr_t)line);
#else
                mvpu_simd_copy256(v->ram + old_ofs, line);
#endif
                pl2_store_clean(v, old_ofs, line);
                if (v->smp_guest && v->vlm_locks) {
                    v->vlm_locks->inv_ring[v->hart_id][v->my_inv_head & MVPU64_INV_RING_MASK] = old_ofs;
                    v->my_inv_head++;
                }
            }
        }
        v->tags[slot] = 0U;
    }
}

static inline uint8_t ram_ld1(struct vm64_ctx *v, uint32_t ofs)
{
    if (v->smp_mode) {
        uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
        int hit = smp_dc_find(v, line_ofs);
        if (hit >= 0)
            return v->smp_dc_data[((uint32_t)hit << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK)];
        smp_wb_wait_peer(v, line_ofs);
        smp_sync_peer(v);
        return v->ram[ofs];
    }
    return v->use_cache ? *cache_lookup(v, ofs, 0) : v->ram[ofs];
}

static inline uint16_t ram_ld2(struct vm64_ctx *v, uint32_t ofs)
{
    if (!v->use_cache || v->smp_mode) {
        if (v->smp_mode) {
            if ((ofs & CACHE_LINE_MASK) > CACHE_LINE_SIZE - 2U)
                return (uint16_t)ram_ld1(v, ofs) | ((uint16_t)ram_ld1(v, ofs + 1U) << 8);
            uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
            int hit = smp_dc_find(v, line_ofs);
            const uint8_t *p;
            if (hit >= 0)
                p = v->smp_dc_data + ((uint32_t)hit << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK);
            else {
                smp_wb_wait_peer(v, line_ofs);
                smp_sync_peer(v);
                p = v->ram + ofs;
            }
            return ((ofs & 1U) == 0U) ? *(const uint16_t *)p : ((uint16_t)p[0] | ((uint16_t)p[1] << 8));
        }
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

__attribute__((noinline))
static uint32_t ram_ld4(struct vm64_ctx *v, uint32_t ofs)
{
    if (!v->use_cache || v->smp_mode) {
        if (v->smp_mode) {
            if ((ofs & CACHE_LINE_MASK) > CACHE_LINE_SIZE - 4U)
                return (uint32_t)ram_ld1(v, ofs) | ((uint32_t)ram_ld1(v, ofs + 1U) << 8) |
                    ((uint32_t)ram_ld1(v, ofs + 2U) << 16) | ((uint32_t)ram_ld1(v, ofs + 3U) << 24);
            uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
            int hit = smp_dc_find(v, line_ofs);
            const uint8_t *p;
            if (hit >= 0)
                p = v->smp_dc_data + ((uint32_t)hit << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK);
            else {
                smp_wb_wait_peer(v, line_ofs);
                smp_sync_peer(v);
                p = v->ram + ofs;
            }
            if ((ofs & 3U) == 0U) return *(const uint32_t *)p;
            return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        }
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

__attribute__((noinline))
static uint64_t ram_ld8(struct vm64_ctx *v, uint32_t ofs)
{
    if (v->smp_mode && v->vlm_locks) {
        if ((ofs & CACHE_LINE_MASK) > CACHE_LINE_SIZE - 8U)
            return (uint64_t)ram_ld4(v, ofs) | ((uint64_t)ram_ld4(v, ofs + 4U) << 32);
        uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
        smp_sync_peer(v);
        int hit = smp_dc_find(v, line_ofs);
        const uint8_t *p;
        if (hit >= 0) {
            p = v->smp_dc_data + ((uint32_t)hit << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK);
        } else {
            smp_wb_wait_peer(v, line_ofs);
            smp_sync_peer(v);
            p = v->ram + ofs;
        }
        if ((ofs & 3U) == 0U) {
            const uint32_t *w = (const uint32_t *)p;
            return (uint64_t)w[0] | ((uint64_t)w[1] << 32);
        }
        uint32_t lo = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        uint32_t hi = (uint32_t)p[4] | ((uint32_t)p[5] << 8) | ((uint32_t)p[6] << 16) | ((uint32_t)p[7] << 24);
        return (uint64_t)lo | ((uint64_t)hi << 32);
    }
    if (!v->use_cache) {
        if ((ofs & 3U) == 0U) {
            const uint32_t *w = (const uint32_t *)(v->ram + ofs);
            return (uint64_t)w[0] | ((uint64_t)w[1] << 32);
        }
    } else if ((ofs & 7U) == 0U && (ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - 8U) {
        const uint32_t *w = (const uint32_t *)cache_lookup(v, ofs, 0);
        return (uint64_t)w[0] | ((uint64_t)w[1] << 32);
    }
    uint32_t lo = ram_ld4(v, ofs);
    uint32_t hi = ram_ld4(v, ofs + 4U);
    return (uint64_t)lo | ((uint64_t)hi << 32);
}

static void store_bytes(uint8_t *p, uint32_t sz, uint64_t val)
{
    if (sz == 1U) {
        p[0] = (uint8_t)val;
    } else if (sz == 2U && (((uintptr_t)p & 1U) == 0U)) {
        *(uint16_t *)p = (uint16_t)val;
    } else if (sz == 4U && (((uintptr_t)p & 3U) == 0U)) {
        *(uint32_t *)p = (uint32_t)val;
    } else if (sz == 8U && (((uintptr_t)p & 3U) == 0U)) {
        uint32_t *w = (uint32_t *)p;
        w[0] = (uint32_t)val;
        w[1] = (uint32_t)(val >> 32);
    } else {
        for (uint32_t i = 0; i < sz; i++)
            p[i] = (uint8_t)(val >> (i * 8U));
    }
}

__attribute__((noinline))
static void ram_st_n(struct vm64_ctx *v, uint32_t ofs, uint32_t sz, uint64_t val)
{
    uint32_t lo = ofs & CACHE_LINE_MASK;
    if (v->smp_mode) {
        if (lo > CACHE_LINE_SIZE - sz) {
            for (uint32_t i = 0; i < sz; i++)
                ram_st_n(v, ofs + i, 1U, (val >> (i * 8U)) & 0xffULL);
            return;
        }
        uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
        if (v->use_cache) {
            store_bytes(smp_claim_m_line(v, line_ofs, 0) + lo, sz, val);
            return;
        }
        smp_amo_acquire(v);
        store_bytes(v->ram + ofs, sz, val);
        smp_pub_push(v, line_ofs);
        smp_amo_release(v);
        smp_inv_i_line(v, ofs);
        return;
    }
    if (!v->use_cache) {
        store_bytes(v->ram + ofs, sz, val);
        return;
    }
    if (lo <= CACHE_LINE_SIZE - sz) {
        store_bytes(cache_lookup(v, ofs, 1), sz, val);
        return;
    }
    for (uint32_t i = 0; i < sz; i++)
        *cache_lookup(v, ofs + i, 1) = (uint8_t)(val >> (i * 8U));
}

static inline void ram_st1(struct vm64_ctx *v, uint32_t ofs, uint8_t val) { ram_st_n(v, ofs, 1U, val); }
static inline void ram_st2(struct vm64_ctx *v, uint32_t ofs, uint16_t val) { ram_st_n(v, ofs, 2U, val); }
static inline void ram_st4(struct vm64_ctx *v, uint32_t ofs, uint32_t val) { ram_st_n(v, ofs, 4U, val); }
static inline void ram_st8(struct vm64_ctx *v, uint32_t ofs, uint64_t val) { ram_st_n(v, ofs, 8U, val); }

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
    if (v->hart_id != 0U) {
        v->s->cpu.sip &= ~(1ULL << 9);
        return;
    }
    struct mvpu_plic_state *pl = v->plic;
    int uart_irq = ((v->rx_head != v->rx_tail) && (v->uart->ier & 1U)) ||
        ((v->uart->ier & 2U) != 0U);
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

#ifndef HOST_SIM
uint64_t __ashldi3(uint64_t a, int b)
{
    uint32_t lo = (uint32_t)a, hi = (uint32_t)(a >> 32), s = (uint32_t)b & 63U;
    if (!s) return a;
    if (s >= 32U) return (uint64_t)(lo << (s - 32U)) << 32;
    return ((uint64_t)((hi << s) | (lo >> (32U - s))) << 32) | (lo << s);
}
uint64_t __lshrdi3(uint64_t a, int b)
{
    uint32_t lo = (uint32_t)a, hi = (uint32_t)(a >> 32), s = (uint32_t)b & 63U;
    if (!s) return a;
    if (s >= 32U) return (uint64_t)(hi >> (s - 32U));
    return ((uint64_t)(hi >> s) << 32) | (lo >> s) | (hi << (32U - s));
}
uint64_t __ashrdi3(uint64_t a, int b)
{
    uint32_t lo = (uint32_t)a, hi = (uint32_t)(a >> 32), s = (uint32_t)b & 63U;
    if (!s) return a;
    if (s >= 32U) return (uint64_t)(int64_t)((int32_t)hi >> (s - 32U));
    return ((uint64_t)(uint32_t)((int32_t)hi >> s) << 32) | (lo >> s) | (hi << (32U - s));
}
#endif

COLD_FN
static uint64_t mmio_read(struct vm64_ctx *v, uint64_t addr, uint32_t size)
{
    uint64_t res = 0ULL;
    if (v->smp_mode) {
        smp_wb_flush_all(v);
#ifdef HOST_SIM
        if (addr >= 0x10001000ULL && addr < 0x10021000ULL)
            smp_wb_flush_peer(v, 1U);
#endif
        smp_pub_flush(v);
        smp_amo_release(v);
        smp_dev_lock(v->vlm_locks, v->hart_id);
    }
    // plic
    if (addr >= 0x0c000000ULL && addr < 0x10000000ULL) {
        struct mvpu_plic_state *pl = v->plic;
        uint32_t off = (uint32_t)(addr - 0x0c000000ULL);
        if (off < 0x80U) res = pl->prio[off >> 2];
        else if (off == 0x1000U) res = pl->pending;
        else if (off == 0x2080U) res = pl->enable; // s-mode ctx1
        else if (off == 0x2180U) res = pl->enable1; // s-mode ctx3
        else if (off == 0x201000U) res = pl->threshold;
        else if (off == 0x203000U) res = pl->threshold1;
        else if (off == 0x201004U) {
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
            res = best_irq;
        }
        goto out;
    }

    // uart0
    if (addr >= 0x10000000ULL && addr < 0x10000100ULL) {
        struct mvpu_uart_state *u = v->uart;
        uint32_t reg = (uint32_t)(addr & 7U);
        if (u->lcr & 0x80U) {
            if (reg == 0U) { res = u->dll; goto out; }
            if (reg == 1U) { res = u->dlm; goto out; }
        }
        switch (reg) {
        case 0:
            if (v->rx_head != v->rx_tail) {
                uint8_t ch = v->ctrl->rx_buf[v->rx_tail];
                v->rx_tail = (v->rx_tail + 1U) & MVPU64_RX_MASK;
                plic_update_seip(v);
                res = ch;
            }
            break;
        case 1: res = u->ier; break;
        case 2:
            if (v->rx_head != v->rx_tail && (u->ier & 1U)) res = 0x04ULL;
            else if (u->ier & 2U) res = 0x02ULL;
            else res = 0x01ULL;
            break;
        case 3: res = u->lcr; break;
        case 4: res = u->mcr; break;
        case 5: res = 0x60ULL | ((v->rx_head != v->rx_tail) ? 1ULL : 0ULL); break;
        case 6: res = 0xb0ULL; break;
        case 7: res = u->scr; break;
        }
        goto out;
    }

    // virtio-blk
    if (addr >= 0x10001000ULL && addr < 0x10002000ULL) {
        struct mvpu_virtio_blk_state *b = v->vblk;
        uint32_t off = (uint32_t)(addr - 0x10001000ULL);
        switch (off) {
        case 0x000: res = 0x74726976ULL; break;
        case 0x004: res = 2ULL; break;
        case 0x008: res = 2ULL; break;
        case 0x00c: res = 0x4d565055ULL; break;
        case 0x010: res = (b->device_features_sel == 1U) ? 1ULL : 0ULL; break;
        case 0x034: res = (b->queue_sel == 0U) ? 128ULL : 0ULL; break;
        case 0x044: res = (b->queue_sel == 0U) ? b->queue_ready : 0ULL; break;
        case 0x060: res = b->interrupt_status; break;
        case 0x070: res = b->status; break;
        case 0x0fc: res = 0ULL; break;
        default:
            if (off >= 0x100U && off < 0x108U)
                res = b->disk_sectors >> ((off - 0x100U) * 8U);
            break;
        }
        goto out;
    }

    // virtio-net
    if (addr >= 0x10002000ULL && addr < 0x10003000ULL) {
        struct mvpu_virtio_net_state *n = v->vnet;
        uint32_t off = (uint32_t)(addr - 0x10002000ULL);
        switch (off) {
        case 0x000: res = 0x74726976ULL; break;
        case 0x004: res = 2ULL; break;
        case 0x008: res = 1ULL; break;
        case 0x00c: res = 0x4d565055ULL; break;
        case 0x010:
            if (n->device_features_sel == 0U) res = 0x00010020ULL;
            else if (n->device_features_sel == 1U) res = 1ULL;
            break;
        case 0x034: res = (n->queue_sel < 2U) ? 64ULL : 0ULL; break;
        case 0x044: res = (n->queue_sel < 2U) ? n->q[n->queue_sel].ready : 0ULL; break;
        case 0x060: res = n->interrupt_status; break;
        case 0x070: res = n->status; break;
        case 0x0fc: res = 0ULL; break;
        default:
            if (off >= 0x100U && off < 0x108U) {
                uint64_t cfg = ((uint64_t)n->mac[0]) | ((uint64_t)n->mac[1] << 8) |
                    ((uint64_t)n->mac[2] << 16) | ((uint64_t)n->mac[3] << 24) |
                    ((uint64_t)n->mac[4] << 32) | ((uint64_t)n->mac[5] << 40) |
                    ((uint64_t)n->link_status << 48);
                res = cfg >> ((off - 0x100U) * 8U);
            }
            break;
        }
        goto out;
    }

    // mdla5 mmio
    if (addr >= 0x10020000ULL && addr < 0x10021000ULL) {
        struct mvpu_mdla_mmio_state *m = v->mdla;
        uint32_t off = (uint32_t)(addr - 0x10020000ULL);
        switch (off) {
        case 0x00: res = 0x4d444c41ULL; break;
        case 0x04: res = 0x00050001ULL; break;
        case 0x08: res = v->ram_iova; break;
        case 0x0c: res = m->status; break;
        case 0x10: res = m->ip_us; break;
        case 0x14: res = m->cores; break;
        case 0x18: res = m->op; break;
        case 0x20: res = (size == 8U) ? m->src_gpa : (uint32_t)m->src_gpa; break;
        case 0x24: res = (uint32_t)(m->src_gpa >> 32); break;
        case 0x28: res = (size == 8U) ? m->wt_gpa : (uint32_t)m->wt_gpa; break;
        case 0x2c: res = (uint32_t)(m->wt_gpa >> 32); break;
        case 0x30: res = (size == 8U) ? m->dst_gpa : (uint32_t)m->dst_gpa; break;
        case 0x34: res = (uint32_t)(m->dst_gpa >> 32); break;
        case 0x38: res = m->dim_m; break;
        case 0x3c: res = m->dim_k; break;
        case 0x40: res = m->dim_n; break;
        case 0x44: res = m->shift; break;
        case 0x48: res = m->mult; break;
        default: break;
        }
    }
out:
    if (v->smp_mode) {
        smp_dev_unlock(v->vlm_locks, v->hart_id);
        smp_sync_peer(v);
    }
    return res;
}

COLD_FN
static void mmio_write(struct vm64_ctx *v, uint64_t addr, uint64_t val, uint32_t size)
{
    if (v->smp_mode) {
        smp_wb_flush_all(v);
#ifdef HOST_SIM
        if (addr >= 0x10001000ULL && addr < 0x10021000ULL)
            smp_wb_flush_peer(v, 1U);
#endif
        smp_pub_flush(v);
        smp_amo_release(v);
        smp_dev_lock(v->vlm_locks, v->hart_id);
    }
    // PLIC
    if (addr >= 0x0c000000ULL && addr < 0x10000000ULL) {
        struct mvpu_plic_state *pl = v->plic;
        uint32_t off = (uint32_t)(addr - 0x0c000000ULL);
        if (off < 0x80U) pl->prio[off >> 2] = (uint32_t)val & 7U;
        else if (off == 0x2080U) pl->enable = (uint32_t)val;
        else if (off == 0x2180U) pl->enable1 = (uint32_t)val;
        else if (off == 0x201000U) pl->threshold = (uint32_t)val & 7U;
        else if (off == 0x203000U) pl->threshold1 = (uint32_t)val & 7U;
        else if (off == 0x201004U) {
            uint32_t irq = (uint32_t)val;
            if (irq < 32U) pl->claimed &= ~(1U << irq);
        }
        plic_update_seip(v);
        goto out;
    }

    // NS16550A UART0
    if (addr >= 0x10000000ULL && addr < 0x10000100ULL) {
        struct mvpu_uart_state *u = v->uart;
        uint32_t reg = (uint32_t)(addr & 7U);
        if (u->lcr & 0x80U) {
            if (reg == 0U) { u->dll = (uint8_t)val; goto out; }
            if (reg == 1U) { u->dlm = (uint8_t)val; goto out; }
        }
        switch (reg) {
        case 0: uart_putc(v, (uint8_t)val); break;
        case 1: u->ier = (uint8_t)val; plic_update_seip(v); break;
        case 3: u->lcr = (uint8_t)val; break;
        case 4: u->mcr = (uint8_t)val; break;
        case 7: u->scr = (uint8_t)val; break;
        }
        goto out;
    }

    // virtio-blk
    if (addr >= 0x10001000ULL && addr < 0x10002000ULL) {
        struct mvpu_virtio_blk_state *b = v->vblk;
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
                v->plic->pending &= ~(1U << 1);
                plic_update_seip(v);
            }
            break;
        case 0x070:
            b->status = (uint32_t)val;
            if (val == 0ULL) {
                b->queue_ready = 0U;
                b->interrupt_status = 0U;
                b->last_avail_idx = 0U;
                v->plic->pending &= ~(1U << 1);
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
        goto out;
    }

    // virtio-net
    if (addr >= 0x10002000ULL && addr < 0x10003000ULL) {
        struct mvpu_virtio_net_state *n = v->vnet;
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
                v->plic->pending &= ~(1U << 2);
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
                v->plic->pending &= ~(1U << 2);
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
        goto out;
    }

    // mdla5 mmio
    if (addr >= 0x10020000ULL && addr < 0x10021000ULL) {
        struct mvpu_mdla_mmio_state *m = v->mdla;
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
out:
    if (v->smp_mode) smp_dev_unlock(v->vlm_locks, v->hart_id);
}

COLD_FN
static int sv39_walk_slow(struct vm64_ctx *v, uint64_t va, int access, uint64_t *pa_out)
{
    struct mvpu_rv64_cpu *c = &v->s->cpu;
    uint32_t priv = c->priv;
    uint32_t sum = (uint32_t)((c->sstatus >> 18) & 1ULL);
    uint32_t mxr = (uint32_t)((c->sstatus >> 19) & 1ULL);
    uint64_t vpn = va >> 12;
    struct sv39_tlb_entry *te = &v->tlb[tlb_idx(vpn)];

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
                te->flags = fl | v->tlb_gen;
            }
            return 0;
        }
        ppn = (pte >> 10) & ((1ULL << 44) - 1ULL);
    }
    return (access == 0) ? 12 : (access == 1 ? 13 : 15);
}

// 0=exec 1=load 2=store
static inline int sv39_translate(struct vm64_ctx *v, uint64_t va, int access, uint64_t *pa_out)
{
    struct mvpu_rv64_cpu *c = &v->s->cpu;
    if ((c->satp >> 60) == 0ULL) {
        *pa_out = va;
        return 0;
    }
    if (((int64_t)(va << 25) >> 25) != (int64_t)va)
        return (access == 0) ? 12 : (access == 1 ? 13 : 15);

    uint64_t vpn = va >> 12;
    struct sv39_tlb_entry *te = &v->tlb[tlb_idx(vpn)];
    uint32_t fl = te->flags;
    if (((fl & ~0xffU) == v->tlb_gen) && (fl & 1U) && te->vpn == vpn) {
        uint32_t priv = c->priv;
        int ok = 1;
        if (priv == 0U && !(fl & 0x10U)) ok = 0;
        else if (priv == 1U && (fl & 0x10U) && (access == 0 || !((c->sstatus >> 18) & 1ULL))) ok = 0;
        else if (access == 0 && !(fl & 0x08U)) ok = 0;
        else if (access == 1 && !((fl & 0x02U) || (((c->sstatus >> 19) & 1ULL) && (fl & 0x08U)))) ok = 0;
        else if (access == 2 && !((fl & 0x04U) && (fl & 0x80U))) ok = 0;
        if (ok) {
            v->tlb_hits++;
            *pa_out = ((uint64_t)te->pa_base) | (va & 0xfffULL);
            return 0;
        }
    }
    return sv39_walk_slow(v, va, access, pa_out);
}

COLD_FN
static int vmem_read_slow(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t *out)
{
    if (((va & 0xfffULL) + size) > 0x1000ULL) {
        uint64_t acc = 0ULL;
        for (uint32_t i = 0; i < size; i++) {
            uint64_t b = 0ULL;
            int err = vmem_read_slow(v, va + i, 1U, &b);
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
        if (v->use_cache && v->smp_mode && (ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - size) {
            uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
            uint32_t didx;
            uint8_t *base;
            smp_sync_peer(v);
            int hit = smp_dc_find(v, line_ofs);
            if (hit >= 0) {
                didx = (uint32_t)hit;
                v->smp_dc_lru[didx >> 1] = (uint8_t)((didx & 1U) ^ 1U);
                base = v->smp_dc_data + (didx << CACHE_LINE_SHIFT);
                v->hits++;
            } else if (v->pl2_tags &&
                v->pl2_tags[(line_ofs >> CACHE_LINE_SHIFT) & SMP_PL2_MASK] ==
                ((line_ofs >> SMP_PL2_TAG_SHIFT) | CACHE_TAG_VALID | CACHE_TAG_DIRTY)) {
                base = smp_claim_m_line(v, line_ofs, 0);
                didx = (uint32_t)(base - v->smp_dc_data) >> CACHE_LINE_SHIFT;
            } else {
                uint32_t set = (line_ofs >> CACHE_LINE_SHIFT) & SMP_DC_SET_MASK;
                for (;;) {
                    v->misses++;
                    smp_wb_wait_peer(v, line_ofs);
                    smp_amo_acquire(v);
                    if (v->vlm_locks && smp_peer_has_m(v, line_ofs)) {
                        smp_amo_release(v);
                        continue;
                    }
                    didx = smp_dc_pick_victim(v, set);
                    if (v->smp_dc_tags[didx] & SMP_DC_DIRTY)
                        smp_wb_evict_to_pl2(v, didx);
                    base = v->smp_dc_data + (didx << CACHE_LINE_SHIFT);
                    uint32_t ev_tag = v->smp_dc_tags[didx];
                    if ((ev_tag & 0xfeU) == v->dc_gen && !(ev_tag & SMP_DC_DIRTY) &&
                        (ev_tag & ~0xffU) != line_ofs)
                        pl2_store_clean_smp(v, ev_tag & ~0xffU, base);
                    uint16_t old_r = v->smp_dc_rev[didx];
                    if (old_r < VL_SIZE) {
                        if (VL_DR_TBL(v)[old_r].ptr == base)
                            VL_DR_TBL(v)[old_r].tag0 = 0U;
                        v->smp_dc_rev[didx] = 0xffffU;
                    }
                    int pl2_ok = pl2_lookup_smp(v, line_ofs, base);
                    if (!pl2_ok) {
#ifndef HOST_SIM
                        mvpu_simd_copy256((uint32_t)(uintptr_t)base, v->ram_iova + line_ofs);
#else
                        mvpu_simd_copy256(base, v->ram + line_ofs);
#endif
                    }
                    v->smp_dc_tags[didx] = line_ofs | v->dc_gen;
                    v->smp_dc_lru[set] = (uint8_t)((didx & 1U) ^ 1U);
                    smp_amo_release(v);
                    smp_sync_peer(v);
                    if (v->smp_dc_tags[didx] == (line_ofs | v->dc_gen))
                        break;
                }
            }
            vl_insert(VL_DR_TBL(v), v->smp_dc_rev, didx, base, va, v->vl_cur_gen);
            uint32_t lo = ofs & CACHE_LINE_MASK;
            uint8_t *p = base + lo;
            if (size == 1U) *out = p[0];
            else if (size == 2U && (lo & 1U) == 0U) *out = *(const uint16_t *)p;
            else if (size == 4U && (lo & 3U) == 0U) *out = *(const uint32_t *)p;
            else if (size == 8U && (lo & 3U) == 0U) {
                const uint32_t *w = (const uint32_t *)p;
                *out = (uint64_t)w[0] | ((uint64_t)w[1] << 32);
            } else {
                if (size == 2U) *out = (uint64_t)p[0] | ((uint64_t)p[1] << 8);
                else if (size == 4U) *out = ram_ld4(v, ofs);
                else *out = ram_ld8(v, ofs);
            }
            return 0;
        }
        if (v->use_cache && !v->smp_mode && (ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - size) {
            uint8_t *p = cache_lookup(v, ofs, 0);
            uint32_t line_ofs = ofs & CACHE_LINE_MASK;
            uint8_t *base = p - line_ofs;
            uint32_t slot = (uint32_t)(base - v->cdata) >> CACHE_LINE_SHIFT;
            vl_insert(VL_DR_TBL(v), v->rev_dr, slot, base, va, v->vl_cur_gen);
            if (size == 1U) *out = p[0];
            else if (size == 2U && (line_ofs & 1U) == 0U) *out = *(const uint16_t *)p;
            else if (size == 4U && (line_ofs & 3U) == 0U) *out = *(const uint32_t *)p;
            else if (size == 8U && (line_ofs & 3U) == 0U) {
                const uint32_t *w = (const uint32_t *)p;
                *out = (uint64_t)w[0] | ((uint64_t)w[1] << 32);
            } else {
                if (size == 2U) *out = (uint64_t)p[0] | ((uint64_t)p[1] << 8);
                else if (size == 4U) *out = ram_ld4(v, ofs);
                else *out = ram_ld8(v, ofs);
            }
            return 0;
        }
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

__attribute__((always_inline))
static inline int vmem_read(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t *out)
{
    uint32_t off = (uint32_t)va & 0xffU;
    struct vl_entry *e = &VL_DR_TBL(v)[((uint32_t)va >> 8) & VL_MASK];
    if (vl_tag_match(e->tag0, va, v->vl_cur_gen) &&
        ((off & (size - 1U)) == 0U)) {
        const uint8_t *p = e->ptr + off;
        v->hits++;
        v->tlb_hits++;
        if (size == 8U) {
            const uint32_t *w = (const uint32_t *)p;
            *out = (uint64_t)w[0] | ((uint64_t)w[1] << 32);
        } else if (size == 4U) {
            *out = *(const uint32_t *)p;
        } else if (size == 2U) {
            *out = *(const uint16_t *)p;
        } else {
            *out = p[0];
        }
        return 0;
    }
    return vmem_read_slow(v, va, size, out);
}

COLD_FN
static int vmem_write_slow(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t val)
{
    if (((va & 0xfffULL) + size) > 0x1000ULL) {
        for (uint32_t i = 0; i < size; i++) {
            int err = vmem_write_slow(v, va + i, 1U, (val >> (i * 8U)) & 0xffULL);
            if (err) return err;
        }
        return 0;
    }
    uint64_t pa = 0ULL;
    int err = sv39_translate(v, va, 2, &pa);
    if (err) return err;
    if (pa >= MVPU64_RAM_BASE && pa - MVPU64_RAM_BASE <= (uint64_t)v->ram_size - size) {
        uint32_t ofs = (uint32_t)(pa - MVPU64_RAM_BASE);
        if (v->use_cache && !v->smp_mode && (ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - size) {
            uint8_t *p = cache_lookup(v, ofs, 1);
            uint32_t line_ofs = ofs & CACHE_LINE_MASK;
            uint8_t *base = p - line_ofs;
            uint32_t slot = (uint32_t)(base - v->cdata) >> CACHE_LINE_SHIFT;
            vl_insert(VL_DW_TBL(v), v->rev_dw, slot, base, va, v->vl_cur_gen);
            if (size == 1U) p[0] = (uint8_t)val;
            else if (size == 2U && (line_ofs & 1U) == 0U) *(uint16_t *)p = (uint16_t)val;
            else if (size == 4U && (line_ofs & 3U) == 0U) *(uint32_t *)p = (uint32_t)val;
            else if (size == 8U && (line_ofs & 3U) == 0U) {
                uint32_t *w = (uint32_t *)p;
                w[0] = (uint32_t)val;
                w[1] = (uint32_t)(val >> 32);
            } else {
                if (size == 2U) ram_st2(v, ofs, (uint16_t)val);
                else if (size == 4U) ram_st4(v, ofs, (uint32_t)val);
                else ram_st8(v, ofs, val);
            }
            return 0;
        }
        if (v->use_cache && v->smp_mode && (ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - size) {
            uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
            uint32_t lo = ofs & CACHE_LINE_MASK;
            uint8_t *base = smp_claim_m_line(v, line_ofs, 0);
            uint32_t didx = (uint32_t)(base - v->smp_dc_data) >> CACHE_LINE_SHIFT;
            vl_insert(VL_DW_TBL(v), v->smp_dc_rev_dw, didx, base, va, v->vl_cur_gen);
            vl_insert(VL_DR_TBL(v), v->smp_dc_rev, didx, base, va, v->vl_cur_gen);
            uint8_t *p = base + lo;
            if (size == 1U) p[0] = (uint8_t)val;
            else if (size == 2U && (lo & 1U) == 0U) *(uint16_t *)p = (uint16_t)val;
            else if (size == 4U && (lo & 3U) == 0U) *(uint32_t *)p = (uint32_t)val;
            else if (size == 8U && (lo & 3U) == 0U) {
                uint32_t *w = (uint32_t *)p;
                w[0] = (uint32_t)val;
                w[1] = (uint32_t)(val >> 32);
            } else if (size == 2U) {
                p[0] = (uint8_t)val; p[1] = (uint8_t)(val >> 8);
            } else if (size == 4U) {
                p[0] = (uint8_t)val; p[1] = (uint8_t)(val >> 8);
                p[2] = (uint8_t)(val >> 16); p[3] = (uint8_t)(val >> 24);
            } else {
                uint32_t vl = (uint32_t)val, vh = (uint32_t)(val >> 32);
                for (int i = 0; i < 4; i++) p[i] = (uint8_t)(vl >> (i * 8));
                for (int i = 0; i < 4; i++) p[4 + i] = (uint8_t)(vh >> (i * 8));
            }
            return 0;
        }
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

__attribute__((always_inline))
static inline int vmem_write(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t val)
{
    uint32_t off = (uint32_t)va & 0xffU;
    struct vl_entry *e = &VL_DW_TBL(v)[((uint32_t)va >> 8) & VL_MASK];
    if (vl_tag_match(e->tag0, va, v->vl_cur_gen) &&
        ((off & (size - 1U)) == 0U)) {
        uint8_t *p = e->ptr + off;
        v->hits++;
        v->tlb_hits++;
        if (size == 8U) {
            uint32_t *w = (uint32_t *)p;
            w[0] = (uint32_t)val;
            w[1] = (uint32_t)(val >> 32);
        } else if (size == 4U) {
            *(uint32_t *)p = (uint32_t)val;
        } else if (size == 2U) {
            *(uint16_t *)p = (uint16_t)val;
        } else {
            p[0] = (uint8_t)val;
        }
        return 0;
    }
    return vmem_write_slow(v, va, size, val);
}

COLD_FN
static int fetch_inst_slow(struct vm64_ctx *v, uint64_t pc, uint32_t *ir_out, uint32_t *ilen_out)
{
    uint32_t pco = (uint32_t)pc & 0xffU;
    uint32_t pgen = v->vl_cur_pc_gen;
    if (v->use_cache && pco <= 0xfcU && ((pco & 1U) == 0U)) {
        struct vl_entry *e = &VL_PC_TBL(v)[((uint32_t)pc >> 8) & VL_MASK];
        if (vl_tag_match(e->tag0, pc, pgen)) {
            const uint8_t *p = e->ptr + pco;
            v->l0_pc_base = pc & ~0xffULL;
            v->l0_pc_ptr = e->ptr;
            v->hits++;
            v->tlb_hits++;
            uint16_t h0 = *(const uint16_t *)p;
            if ((h0 & 3U) != 3U) {
                *ir_out = h0;
                *ilen_out = 2U;
                return 0;
            }
            uint16_t h1 = *(const uint16_t *)(p + 2);
            *ir_out = (uint32_t)h0 | ((uint32_t)h1 << 16);
            *ilen_out = 4U;
            return 0;
        }
    }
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
        uint8_t *base = p - line_ofs;
        uint32_t slot = (uint32_t)(base - v->cdata) >> CACHE_LINE_SHIFT;
        v->l0_pc_base = pc & ~0xffULL;
        v->l0_pc_ptr = base;
        vl_insert(VL_PC_TBL(v), v->rev_pc, slot, base, pc, pgen);
        VL_PC_TBL(v)[((uint32_t)pc >> 8) & VL_MASK].pad = ofs0 & ~0xffU;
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
        if (err) return err | 0x100;
        if (pa1 < MVPU64_RAM_BASE || pa1 - MVPU64_RAM_BASE > (uint64_t)v->ram_size - 2U)
            return 1 | 0x100;
        h1 = ram_ld2(v, (uint32_t)(pa1 - MVPU64_RAM_BASE));
    }
    *ir_out = (uint32_t)h0 | ((uint32_t)h1 << 16);
    *ilen_out = 4U;
    return 0;
}

// rv64c expand
COLD_FN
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

COLD_FN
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
                a0 == 0x52464e43ULL || a0 == 0x48534dULL || a0 == 0x735049ULL || a0 <= 0x08ULL)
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
        if (v->smp_guest && v->vlm_locks) {
            if (v->smp_mode) {
                smp_wb_flush_all(v);
                smp_pub_flush(v);
                smp_amo_release(v);
                smp_inv_l1(v);
                smp_dev_lock(v->vlm_locks, v->hart_id);
                uint32_t ng = v->vlm_locks->rfence_gen + 1U;
                v->vlm_locks->rfence_gen = ng;
                smp_dev_unlock(v->vlm_locks, v->hart_id);
                v->ctrl->rfence_gen = ng;
                v->vlm_locks->rfence_ack[v->hart_id] = ng;
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
#ifndef HOST_SIM
                __asm__ volatile("fence rw,rw" ::: "memory");
#else
                __sync_synchronize();
#endif
                uint32_t other = v->hart_id ^ 1U;
                while (v->vlm_locks->hart_active[other] &&
                    (int32_t)(v->vlm_locks->rfence_ack[other] - ng) < 0) {
                    if (v->vlm_locks->wb_req[v->hart_id])
                        smp_wb_service_req(v);
                    uint32_t cur_rg = v->vlm_locks->rfence_gen;
                    if (cur_rg != v->ctrl->rfence_gen) {
                        tlb_flush(v);
                        smp_inv_l1(v);
                        v->ctrl->rfence_gen = cur_rg;
                        v->vlm_locks->rfence_ack[v->hart_id] = cur_rg;
                        v->peer_inv_tail = v->vlm_locks->inv_head[other];
                    }
#ifdef HOST_JIT_SIM
                    sched_yield();
#endif
                }
                v->peer_inv_tail = v->vlm_locks->inv_head[other];
#else
                uint64_t a1 = c->x[11];
                uint32_t mask = (a1 == ~0ULL) ? ((1U << MVPU64_MAX_HARTS) - 1U) :
                    ((a1 < 32ULL) ? (uint32_t)(a0 << a1) & ((1U << MVPU64_MAX_HARTS) - 1U) : 0U);
                v->ctrl->sbi_req_mask = mask;
                v->exit_code = MVPU64_EXIT_SBI_RFENCE;
#endif
            } else {
                tlb_flush(v);
                uint32_t ng = v->vlm_locks->rfence_gen + 1U;
                v->vlm_locks->rfence_gen = ng;
                v->ctrl->rfence_gen = ng;
            }
        }
        c->x[10] = 0ULL;
        c->x[11] = 0ULL;
        return;
    }
    if (eid == 0x735049ULL) { // SBI_EXT_IPI
        if (fid == 0ULL) {
            uint64_t a1 = c->x[11];
            uint32_t mask = (a1 == ~0ULL) ? ((1U << MVPU64_MAX_HARTS) - 1U) :
                ((a1 < 32ULL) ? (uint32_t)(a0 << a1) & ((1U << MVPU64_MAX_HARTS) - 1U) : 0U);
            if (v->smp_guest && v->vlm_locks) {
                if (v->smp_mode) { smp_pub_flush(v); smp_amo_release(v); }
                int need_exit = !v->smp_mode;
                for (uint32_t h = 0; h < MVPU64_MAX_HARTS; h++) {
                    if (mask & (1U << h))
                        v->vlm_locks->ipi_pending[h] = 1U;
                }
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
#ifndef HOST_SIM
                __asm__ volatile("fence rw,rw" ::: "memory");
#else
                __sync_synchronize();
#endif
                for (uint32_t h = 0; h < MVPU64_MAX_HARTS; h++) {
                    if ((mask & (1U << h)) && h != v->hart_id && !v->vlm_locks->hart_active[h])
                        need_exit = 1;
                }
                if (need_exit) {
                    v->ctrl->sbi_req_mask = mask;
                    v->exit_code = MVPU64_EXIT_SBI_IPI;
                }
#else
                (void)need_exit;
                v->ctrl->sbi_req_mask = mask;
                v->exit_code = MVPU64_EXIT_SBI_IPI;
#endif
            }
            if (mask & (1U << v->hart_id))
                c->sip |= (1ULL << 1);
            c->x[10] = 0ULL;
            c->x[11] = 0ULL;
            return;
        }
        c->x[10] = (uint64_t)-2LL;
        c->x[11] = 0ULL;
        return;
    }
    if (eid == 0x48534dULL) { // SBI_EXT_HSM
        if (fid == 0ULL) { // hart_start
            if (v->smp_guest && v->amo_lock && a0 < MVPU64_MAX_HARTS) {
                v->ctrl->sbi_req_hart = (uint32_t)a0;
                v->ctrl->sbi_req_a0 = c->x[11];
                v->ctrl->sbi_req_a1 = c->x[12];
                v->exit_code = MVPU64_EXIT_SBI_HSM;
                c->x[10] = 0ULL;
                c->x[11] = 0ULL;
            } else {
                c->x[10] = (uint64_t)-3LL;
                c->x[11] = 0ULL;
            }
            return;
        }
        if (fid == 1ULL) { // hart_stop
            if (v->smp_guest && v->amo_lock) {
                v->amo_lock->hsm_state[v->hart_id] = 0U;
                v->exit_code = MVPU64_EXIT_SBI_HSM;
                c->x[10] = 0ULL;
                c->x[11] = 0ULL;
            } else {
                c->x[10] = (uint64_t)-2LL;
                c->x[11] = 0ULL;
            }
            return;
        }
        if (fid == 2ULL) { // hart_get_status
            if (a0 >= MVPU64_MAX_HARTS || (!v->smp_guest && a0 != 0ULL)) {
                c->x[10] = (uint64_t)-3LL;
                c->x[11] = 0ULL;
            } else if (v->smp_guest && v->amo_lock) {
                c->x[10] = 0ULL;
                c->x[11] = v->amo_lock->hsm_state[a0] ? 0ULL : 1ULL; // STARTED=0 STOPPED=1
            } else {
                c->x[10] = 0ULL;
                c->x[11] = 0ULL;
            }
            return;
        }
        c->x[10] = (uint64_t)-2LL;
        c->x[11] = 0ULL;
        return;
    }
    c->x[10] = (uint64_t)-2LL; // SBI_ERR_NOT_SUPPORTED
    c->x[11] = 0ULL;
}

__attribute__((noinline))
COLD_FN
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
    vl_sync_gen(v);
    l0_clear_all(v);
}

COLD_FN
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

__attribute__((noinline))
COLD_FN
static uint64_t exec_m64(uint32_t f3, uint64_t a, uint64_t b)
{
    uint64_t rem = 0ULL;
    switch (f3) {
    case 0: return a * b;
    case 1: return (uint64_t)mulh64((int64_t)a, (int64_t)b);
    case 2: return (uint64_t)mulhsu64((int64_t)a, b);
    case 3: return mulhu64(a, b);
    case 4: return (uint64_t)sdiv64((int64_t)a, (int64_t)b);
    case 5: return udivmod64(a, b, 0);
    case 6: return (uint64_t)srem64((int64_t)a, (int64_t)b);
    case 7: udivmod64(a, b, &rem); return rem;
    }
    return 0ULL;
}

__attribute__((noinline))
COLD_FN
static int exec_m32(uint32_t f3, uint32_t a, uint32_t b, uint32_t *out)
{
    switch (f3) {
    case 0: *out = a * b; return 0;
    case 4:
        if (b == 0U) *out = 0xffffffffU;
        else if (a == 0x80000000U && b == 0xffffffffU) *out = a;
        else *out = (uint32_t)((int32_t)a / (int32_t)b);
        return 0;
    case 5: *out = (b == 0U) ? 0xffffffffU : (a / b); return 0;
    case 6:
        if (b == 0U) *out = a;
        else if (a == 0x80000000U && b == 0xffffffffU) *out = 0U;
        else *out = (uint32_t)((int32_t)a % (int32_t)b);
        return 0;
    case 7: *out = (b == 0U) ? a : (a % b); return 0;
    default: return 2;
    }
}

COLD_FN
static int exec_amo(struct vm64_ctx *v, uint32_t ir)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint64_t *x = c->x;
    uint32_t rd = (ir >> 7) & 0x1fU;
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint32_t rs2 = (ir >> 20) & 0x1fU;
    uint64_t va = x[rs1];
    uint32_t sz = (f3 == 2U) ? 4U : 8U;
    uint32_t amo = ir >> 27;

    if (v->smp_mode && v->vlm_locks) {
        uint64_t pa = 0ULL;
        int acc = (amo == 2U) ? 1 : 2;
        int err = sv39_translate(v, va, acc, &pa);
        if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
        if (pa >= MVPU64_RAM_BASE && pa - MVPU64_RAM_BASE <= (uint64_t)v->ram_size - sz) {
            uint32_t ofs = (uint32_t)(pa - MVPU64_RAM_BASE);
            uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
            int hit = -1;
            int in_m = 0;
            if (amo != 2U && amo != 3U) {
                if (ir & (1U << 25)) smp_pub_flush(v);
                if (ir & (1U << 26)) smp_sync_peer(v);
                hit = smp_dc_find(v, line_ofs);
                if (hit >= 0 && (v->smp_dc_tags[hit] & SMP_DC_DIRTY))
                    in_m = 1;
            } else {
                hit = smp_dc_find(v, line_ofs);
                if (hit >= 0 && (v->smp_dc_tags[hit] & SMP_DC_DIRTY))
                    smp_wb_flush_one(v, (uint32_t)hit);
            }
            if (amo == 2U) {
                for (;;) {
                    smp_wb_wait_peer(v, line_ofs);
                    smp_amo_acquire(v);
                    if (!smp_peer_has_m(v, line_ofs)) break;
                    smp_amo_release(v);
                }
                volatile uint32_t *wptr = (volatile uint32_t *)(v->ram + ofs);
                uint64_t val = (sz == 4U) ? (uint64_t)wptr[0] :
                    ((uint64_t)wptr[0] | ((uint64_t)wptr[1] << 32));
                smp_amo_release(v);
                smp_sync_peer(v);
                c->lr_addr = va;
                c->lr_valid = 1U;
                if (rd) x[rd] = (sz == 4U) ? (uint64_t)(int64_t)(int32_t)val : val;
                return 0;
            }
            if (amo == 3U) {
                if (c->lr_valid && c->lr_addr == va) {
                    for (;;) {
                        smp_wb_wait_peer(v, line_ofs);
                        smp_amo_acquire(v);
                        if (!smp_peer_has_m(v, line_ofs)) break;
                        smp_amo_release(v);
                    }
                    volatile uint32_t *wptr = (volatile uint32_t *)(v->ram + ofs);
                    if (sz == 4U) wptr[0] = (uint32_t)x[rs2];
                    else { wptr[0] = (uint32_t)x[rs2]; wptr[1] = (uint32_t)(x[rs2] >> 32); }
                    smp_inv_line(v, ofs);
                    smp_pub_line(v, line_ofs);
                    smp_pub_flush(v);
                    smp_amo_release(v);
                    smp_sync_peer(v);
                    c->lr_valid = 0U;
                    if (rd) x[rd] = 0ULL;
                } else {
                    c->lr_valid = 0U;
                    if (rd) x[rd] = 1ULL;
                }
                return 0;
            }
            volatile uint32_t *wptr;
            if (in_m) {
                wptr = (volatile uint32_t *)(v->smp_dc_data +
                    ((uint32_t)hit << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK));
            } else {
                for (;;) {
                    smp_wb_wait_peer(v, line_ofs);
                    smp_amo_acquire(v);
                    if (!smp_peer_has_m(v, line_ofs)) break;
                    smp_amo_release(v);
                }
                wptr = (volatile uint32_t *)(v->ram + ofs);
            }
            uint64_t oldv = (sz == 4U) ? (uint64_t)wptr[0] :
                ((uint64_t)wptr[0] | ((uint64_t)wptr[1] << 32));
            uint64_t src = x[rs2];
            uint64_t newv = src;
            int bad = 0;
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
                default: bad = 1; break;
                }
                if (!bad) {
                    wptr[0] = (uint32_t)newv;
                    if (!in_m) {
                        smp_inv_line(v, ofs);
                        smp_pub_line(v, line_ofs);
                    }
                }
                if (!in_m) {
                    smp_pub_flush(v);
                    smp_amo_release(v);
                    smp_sync_peer(v);
                }
                if (bad) { raise_s_trap(v, 2ULL, ir); return 1; }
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
                default: bad = 1; break;
                }
                if (!bad) {
                    wptr[0] = (uint32_t)newv;
                    wptr[1] = (uint32_t)(newv >> 32);
                    if (!in_m) {
                        smp_inv_line(v, ofs);
                        smp_pub_line(v, line_ofs);
                    }
                }
                if (!in_m) {
                    smp_pub_flush(v);
                    smp_amo_release(v);
                    smp_sync_peer(v);
                }
                if (bad) { raise_s_trap(v, 2ULL, ir); return 1; }
                if (rd) x[rd] = oldv;
            }
            return 0;
        }
    }

    if (amo == 2U) { // LR
        uint64_t val = 0ULL;
        int err = vmem_read(v, va, sz, &val);
        if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
        c->lr_addr = va;
        c->lr_valid = 1U;
        if (rd) x[rd] = (sz == 4U) ? (uint64_t)(int64_t)(int32_t)val : val;
        return 0;
    }
    if (amo == 3U) { // SC
        if (c->lr_valid && c->lr_addr == va) {
            int err = vmem_write(v, va, sz, x[rs2]);
            if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
            c->lr_valid = 0U;
            if (rd) x[rd] = 0ULL;
        } else {
            c->lr_valid = 0U;
            if (rd) x[rd] = 1ULL;
        }
        return 0;
    }
    uint64_t oldv = 0ULL;
    int err = vmem_read(v, va, sz, &oldv);
    if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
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
        default: raise_s_trap(v, 2ULL, ir); return 1;
        }
        err = vmem_write(v, va, 4U, newv);
        if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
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
        default: raise_s_trap(v, 2ULL, ir); return 1;
        }
        err = vmem_write(v, va, 8U, newv);
        if (err) { raise_s_trap(v, (uint64_t)err, va); return 1; }
        if (rd) x[rd] = oldv;
    }
    return 0;
}

#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
COLD_FN
static int smp_wfi_wait(struct vm64_ctx *v)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint32_t me = v->hart_id;
    uint32_t other = me ^ 1U;
    uint32_t sid = v->ctrl->pad0;

    smp_wb_flush_all(v);
    smp_pub_flush(v);
    smp_amo_release(v);
    v->vlm_locks->hart_active[me] = 2U;
#ifndef HOST_SIM
    __asm__ volatile("fence rw,rw" ::: "memory");
#else
    __sync_synchronize();
#endif
    while (v->vlm_locks->hart_active[other] == 1U &&
        v->vlm_locks->stop_req != sid) {
        if (v->vlm_locks->wb_req[me])
            smp_wb_service_req(v);
        uint32_t rg = v->vlm_locks->rfence_gen;
        if (rg != v->ctrl->rfence_gen) {
            tlb_flush(v);
            smp_inv_l1(v);
            v->ctrl->rfence_gen = rg;
            v->vlm_locks->rfence_ack[me] = rg;
            v->peer_inv_tail = v->vlm_locks->inv_head[other];
        }
        if (v->vlm_locks->ipi_pending[me] || (c->sip & c->sie)) {
            v->vlm_locks->hart_active[me] = 1U;
#ifndef HOST_SIM
            __asm__ volatile("fence rw,rw" ::: "memory");
#else
            __sync_synchronize();
#endif
            if (v->vlm_locks->ipi_pending[me]) {
                v->vlm_locks->ipi_pending[me] = 0U;
                c->sip |= (1ULL << 1);
            }
            c->wfi = 0U;
            smp_sync_peer(v);
            return 1;
        }
#ifdef HOST_JIT_SIM
        sched_yield();
#else
        for (uint32_t k = 0U; k < 16U; k++)
            __asm__ volatile("nop");
#endif
    }
    return 0;
}
#endif

// returns 0=ok (pc updated in c->pc if 1), 2=return slice
COLD_FN
static int exec_system(struct vm64_ctx *v, uint32_t ir, uint64_t next_pc, uint64_t cur_cycle)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint64_t *x = c->x;
    uint32_t rd = (ir >> 7) & 0x1fU;
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint32_t f7 = ir >> 25;
    uint32_t csr = ir >> 20;

    if (f3 == 0U) {
        if (csr == 0x000U) { // ECALL
            if (c->priv == 1U) {
                handle_sbi(v);
                c->pc = next_pc;
                return (v->exit_code != MVPU64_EXIT_BUDGET) ? 2 : 1;
            }
            raise_s_trap(v, 8ULL, 0ULL);
            return 1;
        }
        if (csr == 0x001U) { // EBREAK
            raise_s_trap(v, 3ULL, c->pc);
            return 1;
        }
        if (csr == 0x102U) { // SRET
            if (c->priv < 1U) { raise_s_trap(v, 2ULL, ir); return 1; }
            uint64_t spie = (c->sstatus >> 5) & 1ULL;
            uint64_t spp = (c->sstatus >> 8) & 1ULL;
            c->sstatus = (c->sstatus & ~0x122ULL) | (spie << 1) | (1ULL << 5);
            c->priv = (uint32_t)spp;
            c->pc = c->sepc;
            vl_sync_gen(v);
            l0_clear_all(v);
            if ((c->sip & c->sie) && (c->priv == 0U || (c->sstatus & 2ULL)))
                return 2;
            return 1;
        }
        if (csr == 0x105U) { // WFI
            c->pc = next_pc;
            if (c->sip & c->sie)
                return 1;
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
            if (v->smp_mode && v->vlm_locks && smp_wfi_wait(v))
                return 2;
#endif
            c->wfi = 1U;
            v->exit_code = MVPU64_EXIT_WFI;
            return 2;
        }
        if (f7 == 0x09U) { // SFENCE.VMA
            tlb_flush(v);
            return 0;
        }
        raise_s_trap(v, 2ULL, ir);
        return 1;
    }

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
    case 0xc00U: old = cur_cycle; break;
    case 0xc01U: old = c->timer; break;
    case 0xc02U: old = cur_cycle; break;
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
        case 0x100U: {
            uint64_t prev_s = c->sstatus;
            c->sstatus = (nv & 0x000de762ULL) | (2ULL << 32) | (3ULL << 13);
            if ((prev_s ^ c->sstatus) & 0xc0000ULL) {
                vl_bump_data_pc(v, 1);
                l0_clear_all(v);
            }
            if ((c->sip & c->sie) && (c->sstatus & 2ULL)) {
                c->pc = next_pc;
                return 2;
            }
            break;
        }
        case 0x104U:
            c->sie = nv & 0x222ULL;
            if ((c->sip & c->sie) && (c->sstatus & 2ULL)) {
                c->pc = next_pc;
                return 2;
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
    return 0;
}

COLD_FN
static uint8_t *cache_zero_line(struct vm64_ctx *v, uint32_t ofs)
{
    uint32_t set = (ofs >> CACHE_LINE_SHIFT) & v->cache_set_mask;
    uint32_t tag = (ofs >> CACHE_LINE_SHIFT) & CACHE_TAG_MASK;
    uint32_t want = CACHE_TAG_VALID | tag;
    uint32_t s0 = set << 1;
    uint32_t *tp = v->tags + s0;
    uint32_t slot;

    if ((tp[0] & (CACHE_TAG_VALID | CACHE_TAG_MASK)) == want) {
        v->hits++;
        slot = s0;
        tp[0] = want | CACHE_TAG_DIRTY;
        v->lru[set] = 1U;
    } else if ((tp[1] & (CACHE_TAG_VALID | CACHE_TAG_MASK)) == want) {
        v->hits++;
        slot = s0 + 1U;
        tp[1] = want | CACHE_TAG_DIRTY;
        v->lru[set] = 0U;
    } else {
        uint32_t way = v->lru[set] & 1U;
        slot = s0 | way;
        uint32_t cur = v->tags[slot];
        uint8_t *line = v->cdata + (slot << CACHE_LINE_SHIFT);
        uint16_t r;
        v->misses++;
        if (line == v->l0_pc_ptr) {
            v->l0_pc_base = L0_INVALID_BASE;
            v->l0_pc_ptr = NULL;
        }
        r = v->rev_pc[slot];
        if (r < VL_SIZE) {
            if (VL_PC_TBL(v)[r].ptr == line) VL_PC_TBL(v)[r].tag0 = 0U;
            v->rev_pc[slot] = 0xffffU;
        }
        r = v->rev_dr[slot];
        if (r < VL_SIZE) {
            if (VL_DR_TBL(v)[r].ptr == line) VL_DR_TBL(v)[r].tag0 = 0U;
            v->rev_dr[slot] = 0xffffU;
        }
        r = v->rev_dw[slot];
        if (r < VL_SIZE) {
            if (VL_DW_TBL(v)[r].ptr == line) VL_DW_TBL(v)[r].tag0 = 0U;
            v->rev_dw[slot] = 0xffffU;
        }
        if ((cur & (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) == (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) {
            uint32_t old_ofs = (cur & CACHE_TAG_MASK) << CACHE_LINE_SHIFT;
            if (v->vlm_l2_base) {
                l2_store_victim(v, old_ofs, line);
            } else {
                v->wbs++;
#ifndef HOST_SIM
                mvpu_simd_copy256(v->ram_iova + old_ofs, (uint32_t)(uintptr_t)line);
#else
                mvpu_simd_copy256(v->ram + old_ofs, line);
#endif
                pl2_store_clean(v, old_ofs, line);
                if (v->smp_guest && v->vlm_locks) {
                    v->vlm_locks->inv_ring[v->hart_id][v->my_inv_head & MVPU64_INV_RING_MASK] = old_ofs;
                    v->my_inv_head++;
                }
            }
        }
        v->tags[slot] = want | CACHE_TAG_DIRTY;
        v->lru[set] = (uint8_t)(way ^ 1U);
    }
    if (v->vlm_l2_base) {
        uint32_t l2_idx = (ofs >> CACHE_LINE_SHIFT) & L2_MASK;
        uint32_t l2_tag = ofs >> L2_TAG_SHIFT;
        if ((v->l2_tags[l2_idx] & (CACHE_TAG_VALID | CACHE_TAG_MASK)) == (CACHE_TAG_VALID | l2_tag))
            v->l2_tags[l2_idx] = 0U;
    }
    if (v->pl2_tags) {
        uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
        uint32_t pidx = (line_ofs >> CACHE_LINE_SHIFT) & SMP_PL2_MASK;
        uint32_t ptag = (line_ofs >> SMP_PL2_TAG_SHIFT) | CACHE_TAG_VALID;
        if ((v->pl2_tags[pidx] & ~CACHE_TAG_DIRTY) == ptag)
            v->pl2_tags[pidx] = 0U;
    }
    uint32_t *w = (uint32_t *)(v->cdata + (slot << CACHE_LINE_SHIFT));
    for (uint32_t i = 0; i < CACHE_LINE_SIZE / 4U; i++)
        w[i] = 0U;
    return (uint8_t *)w;
}

COLD_FN
static int try_fast_mem(struct vm64_ctx *v, uint32_t plo)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint64_t *x = c->x;

    if (plo == v->memset_pc || plo == v->clear_user_pc) {
        int is_user = (plo == v->clear_user_pc);
        uint64_t dst = x[10];
        uint8_t byte = is_user ? 0U : (uint8_t)x[11];
        uint64_t len64 = is_user ? x[11] : x[12];
        if (len64 > 65536ULL || (dst + len64) < dst)
            return 0;
        uint32_t len = (uint32_t)len64;
        if (len == 0U) {
            if (is_user) x[10] = 0ULL;
            c->pc = x[1] & ~1ULL;
            v->fast_mem_calls++;
            return 1;
        }
        uint64_t saved_ss = c->sstatus;
        if (is_user) c->sstatus |= (1ULL << 18);
        uint64_t p = dst & ~0xfffULL;
        uint64_t end = dst + len;
        uint64_t pa = 0ULL;
        while (p < end) {
            if (sv39_translate(v, p, 2, &pa) ||
                pa < MVPU64_RAM_BASE || pa - MVPU64_RAM_BASE > (uint64_t)v->ram_size - 0x1000ULL) {
                c->sstatus = saved_ss;
                return 0;
            }
            p += 0x1000ULL;
        }
        uint32_t pat = (uint32_t)byte * 0x01010101U;
        uint32_t rem = len;
        uint64_t cur = dst;
        while (rem > 0U) {
            if (sv39_translate(v, cur, 2, &pa)) { c->sstatus = saved_ss; return 0; }
            uint32_t ofs = (uint32_t)(pa - MVPU64_RAM_BASE);
            uint32_t lo = ofs & CACHE_LINE_MASK;
            uint32_t chunk = CACHE_LINE_SIZE - lo;
            if (chunk > rem) chunk = rem;
            if (v->smp_mode) {
                smp_sync_peer(v);
                uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
                if (v->use_cache) {
                    int full = (lo == 0U && chunk == CACHE_LINE_SIZE);
                    uint8_t *dp = smp_claim_m_line(v, line_ofs, full) + lo;
                    uint32_t n = chunk;
                    while (n > 0U && (((uintptr_t)dp & 3U) != 0U)) { *dp++ = byte; n--; }
                    while (n >= 4U) { *(uint32_t *)dp = pat; dp += 4; n -= 4U; }
                    while (n > 0U) { *dp++ = byte; n--; }
                    smp_inv_i_line(v, ofs);
                } else {
                    smp_wb_wait_peer(v, line_ofs);
                    smp_amo_acquire(v);
                    uint8_t *dp = v->ram + ofs;
                    uint32_t n = chunk;
                    while (n > 0U && (((uintptr_t)dp & 3U) != 0U)) { *dp++ = byte; n--; }
                    while (n >= 4U) { *(uint32_t *)dp = pat; dp += 4; n -= 4U; }
                    while (n > 0U) { *dp++ = byte; n--; }
                    smp_pub_line(v, line_ofs);
                    smp_inv_i_line(v, ofs);
                }
            } else if (byte == 0U && lo == 0U && chunk == CACHE_LINE_SIZE) {
                cache_zero_line(v, ofs);
            } else {
                uint8_t *dp = cache_lookup(v, ofs, 1);
                uint32_t n = chunk;
                while (n > 0U && (((uintptr_t)dp & 3U) != 0U)) {
                    *dp++ = byte;
                    n--;
                }
                while (n >= 4U) {
                    *(uint32_t *)dp = pat;
                    dp += 4;
                    n -= 4U;
                }
                while (n > 0U) {
                    *dp++ = byte;
                    n--;
                }
            }
            cur += chunk;
            rem -= chunk;
        }
        c->sstatus = saved_ss;
        if (is_user) {
            x[10] = 0ULL;
        } else {
            x[11] = (uint64_t)pat | ((uint64_t)pat << 32);
            x[12] = 0ULL;
        }
        c->pc = x[1] & ~1ULL;
        v->fast_mem_calls++;
        return 1;
    }

    if (plo == v->memcpy_pc || plo == v->memmove_pc || plo == v->copy_user_pc) {
        int is_user = (plo == v->copy_user_pc);
        uint64_t dst = x[10];
        uint64_t src = x[11];
        uint64_t len64 = x[12];
        if (len64 > 65536ULL || (dst + len64) < dst || (src + len64) < src)
            return 0;
        if (dst < src + len64 && src < dst + len64)
            return 0;
        uint32_t len = (uint32_t)len64;
        if (len == 0U) {
            if (is_user) x[10] = 0ULL;
            c->pc = x[1] & ~1ULL;
            v->fast_mem_calls++;
            return 1;
        }
        uint64_t saved_ss = c->sstatus;
        if (is_user) c->sstatus |= (1ULL << 18);
        uint64_t pa = 0ULL;
        for (uint64_t p = src & ~0xfffULL; p < src + len; p += 0x1000ULL) {
            if (sv39_translate(v, p, 1, &pa) ||
                pa < MVPU64_RAM_BASE || pa - MVPU64_RAM_BASE > (uint64_t)v->ram_size - 0x1000ULL) {
                c->sstatus = saved_ss;
                return 0;
            }
        }
        for (uint64_t p = dst & ~0xfffULL; p < dst + len; p += 0x1000ULL) {
            if (sv39_translate(v, p, 2, &pa) ||
                pa < MVPU64_RAM_BASE || pa - MVPU64_RAM_BASE > (uint64_t)v->ram_size - 0x1000ULL) {
                c->sstatus = saved_ss;
                return 0;
            }
        }
        uint8_t tmp[64];
        uint32_t rem = len;
        uint64_t s = src, d = dst;
        if (v->smp_mode)
            smp_sync_peer(v);
        while (rem > 0U) {
            uint64_t spa = 0ULL, dpa = 0ULL;
            sv39_translate(v, s, 1, &spa);
            sv39_translate(v, d, 2, &dpa);
            uint32_t sofs = (uint32_t)(spa - MVPU64_RAM_BASE);
            uint32_t dofs = (uint32_t)(dpa - MVPU64_RAM_BASE);
            uint32_t sc = CACHE_LINE_SIZE - (sofs & CACHE_LINE_MASK);
            uint32_t dc = CACHE_LINE_SIZE - (dofs & CACHE_LINE_MASK);
            uint32_t chunk = rem;
            if (chunk > sc) chunk = sc;
            if (chunk > dc) chunk = dc;
            if (chunk > 64U) chunk = 64U;
            if (v->smp_mode) {
                uint32_t sline = sofs & ~CACHE_LINE_MASK;
                uint32_t dline = dofs & ~CACHE_LINE_MASK;
                int dh0 = smp_dc_find(v, dline);
                if (dh0 >= 0 && (v->smp_dc_tags[dh0] & SMP_DC_DIRTY))
                    smp_wb_flush_one(v, (uint32_t)dh0);
                for (;;) {
                    smp_wb_wait_peer(v, sline);
                    if (dline != sline) smp_wb_wait_peer(v, dline);
                    smp_amo_acquire(v);
                    if (!v->vlm_locks || (!smp_peer_has_m(v, sline) && !smp_peer_has_m(v, dline)))
                        break;
                    smp_amo_release(v);
                }
                int sh = smp_dc_find(v, sline);
                const uint8_t *sp = (sh >= 0 && (v->smp_dc_tags[sh] & SMP_DC_DIRTY)) ?
                    (v->smp_dc_data + ((uint32_t)sh << CACHE_LINE_SHIFT) + (sofs & CACHE_LINE_MASK)) :
                    (v->ram + sofs);
                for (uint32_t i = 0; i < chunk; i++) tmp[i] = sp[i];
                uint8_t *dp = v->ram + dofs;
                for (uint32_t i = 0; i < chunk; i++) dp[i] = tmp[i];
                int dhit = smp_dc_find(v, dline);
                if (dhit >= 0) {
                    uint8_t *cp = v->smp_dc_data + ((uint32_t)dhit << CACHE_LINE_SHIFT) + (dofs & CACHE_LINE_MASK);
                    for (uint32_t i = 0; i < chunk; i++) cp[i] = tmp[i];
                }
                smp_pub_push(v, dline);
                smp_amo_release(v);
                smp_inv_i_line(v, dofs);
                pl2_inv(v, dline);
            } else {
                const uint8_t *sp = cache_lookup(v, sofs, 0);
                for (uint32_t i = 0; i < chunk; i++) tmp[i] = sp[i];
                uint8_t *dp = cache_lookup(v, dofs, 1);
                for (uint32_t i = 0; i < chunk; i++) dp[i] = tmp[i];
            }
            s += chunk;
            d += chunk;
            rem -= chunk;
        }
        if (v->smp_mode)
            smp_pub_flush(v);
        c->sstatus = saved_ss;
        if (is_user) x[10] = 0ULL;
        c->pc = x[1] & ~1ULL;
        v->fast_mem_calls++;
        return 1;
    }

    if (plo == v->strcmp_pc) {
        uint64_t s1 = x[10], s2 = x[11];
        uint32_t scanned = 0U;
        uint8_t tmp[32];
        while (scanned < 4096U) {
            uint64_t pa1 = 0ULL, pa2 = 0ULL;
            if (sv39_translate(v, s1 + scanned, 1, &pa1) || sv39_translate(v, s2 + scanned, 1, &pa2))
                return 0;
            if (pa1 < MVPU64_RAM_BASE || pa1 - MVPU64_RAM_BASE >= (uint64_t)v->ram_size ||
                pa2 < MVPU64_RAM_BASE || pa2 - MVPU64_RAM_BASE >= (uint64_t)v->ram_size)
                return 0;
            uint32_t o1 = (uint32_t)(pa1 - MVPU64_RAM_BASE);
            uint32_t o2 = (uint32_t)(pa2 - MVPU64_RAM_BASE);
            uint32_t c1 = CACHE_LINE_SIZE - (o1 & CACHE_LINE_MASK);
            uint32_t c2 = CACHE_LINE_SIZE - (o2 & CACHE_LINE_MASK);
            uint32_t chunk = c1 < c2 ? c1 : c2;
            if (chunk > 32U) chunk = 32U;
            if (scanned + chunk > 4096U) chunk = 4096U - scanned;
            const uint8_t *p1, *p2;
            if (v->smp_mode) {
                smp_sync_peer(v);
                uint32_t l1 = o1 & ~CACHE_LINE_MASK, l2 = o2 & ~CACHE_LINE_MASK;
                int h1 = smp_dc_find(v, l1);
                int h2 = smp_dc_find(v, l2);
                if (h1 >= 0)
                    p1 = v->smp_dc_data + ((uint32_t)h1 << CACHE_LINE_SHIFT) + (o1 & CACHE_LINE_MASK);
                else { smp_wb_wait_peer(v, l1); p1 = v->ram + o1; }
                if (h2 >= 0)
                    p2 = v->smp_dc_data + ((uint32_t)h2 << CACHE_LINE_SHIFT) + (o2 & CACHE_LINE_MASK);
                else { smp_wb_wait_peer(v, l2); p2 = v->ram + o2; }
                for (uint32_t i = 0; i < chunk; i++) {
                    if (p1[i] != p2[i] || p1[i] == 0U) {
                        x[10] = (uint64_t)(int64_t)((int32_t)p1[i] - (int32_t)p2[i]);
                        c->pc = x[1] & ~1ULL;
                        v->fast_mem_calls++;
                        return 1;
                    }
                }
            } else {
                p1 = cache_lookup(v, o1, 0);
                for (uint32_t i = 0; i < chunk; i++) tmp[i] = p1[i];
                p2 = cache_lookup(v, o2, 0);
                for (uint32_t i = 0; i < chunk; i++) {
                    if (tmp[i] != p2[i] || tmp[i] == 0U) {
                        x[10] = (uint64_t)(int64_t)((int32_t)tmp[i] - (int32_t)p2[i]);
                        c->pc = x[1] & ~1ULL;
                        v->fast_mem_calls++;
                        return 1;
                    }
                }
            }
            scanned += chunk;
        }
        return 0;
    }

    if (plo == v->strlen_pc) {
        uint64_t s = x[10];
        uint32_t scanned = 0U;
        uint64_t pa = 0ULL;
        while (scanned < 4096U) {
            if (sv39_translate(v, s + scanned, 1, &pa)) return 0;
            if (pa < MVPU64_RAM_BASE || pa - MVPU64_RAM_BASE >= (uint64_t)v->ram_size)
                return 0;
            uint32_t ofs = (uint32_t)(pa - MVPU64_RAM_BASE);
            uint32_t chunk = CACHE_LINE_SIZE - (ofs & CACHE_LINE_MASK);
            if (scanned + chunk > 4096U) chunk = 4096U - scanned;
            if (v->smp_mode) {
                smp_sync_peer(v);
                uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
                uint32_t lo = ofs & CACHE_LINE_MASK;
                const uint8_t *sp;
                int hit = smp_dc_find(v, line_ofs);
                if (hit >= 0)
                    sp = v->smp_dc_data + ((uint32_t)hit << CACHE_LINE_SHIFT) + lo;
                else {
                    smp_wb_wait_peer(v, line_ofs);
                    sp = v->ram + ofs;
                }
                for (uint32_t i = 0; i < chunk; i++) {
                    if (sp[i] == 0U) {
                        x[10] = (uint64_t)(scanned + i);
                        c->pc = x[1] & ~1ULL;
                        v->fast_mem_calls++;
                        return 1;
                    }
                }
            } else {
                const uint8_t *sp = cache_lookup(v, ofs, 0);
                for (uint32_t i = 0; i < chunk; i++) {
                    if (sp[i] == 0U) {
                        x[10] = (uint64_t)(scanned + i);
                        c->pc = x[1] & ~1ULL;
                        v->fast_mem_calls++;
                        return 1;
                    }
                }
            }
            scanned += chunk;
        }
        return 0;
    }
    return 0;
}

COLD_FN
static int exec_load_fp(struct vm64_ctx *v, uint32_t ir, uint64_t pc)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint32_t rd = (ir >> 7) & 0x1fU;
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint64_t va = c->x[rs1] + (uint64_t)(int64_t)((int32_t)ir >> 20);
    uint32_t sz = (f3 == 2U) ? 4U : 8U;
    uint64_t val = 0ULL;
    int err = vmem_read(v, va, sz, &val);
    if (err) {
        c->pc = pc;
        raise_s_trap(v, (uint64_t)err, va);
        return 1;
    }
    c->f[rd] = (sz == 4U) ? F32_BOX((uint32_t)val) : val;
    return 0;
}

COLD_FN
static int exec_store_fp(struct vm64_ctx *v, uint32_t ir, uint64_t pc)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint32_t rs2 = (ir >> 20) & 0x1fU;
    int32_t imm = (int32_t)(((ir >> 7) & 0x1fU) | ((ir & 0xfe000000U) >> 20));
    if (imm & 0x800) imm |= (int32_t)0xfffff000U;
    uint64_t va = c->x[rs1] + (uint64_t)(int64_t)imm;
    uint32_t sz = (f3 == 2U) ? 4U : 8U;
    int err = vmem_write(v, va, sz, c->f[rs2]);
    if (err) {
        c->pc = pc;
        raise_s_trap(v, (uint64_t)err, va);
        return 1;
    }
    return 0;
}

COLD_FN
static int smp_periodic_sync(struct vm64_ctx *v, uint32_t rem)
{
    if (v->vlm_locks && v->vlm_locks->wb_req[v->hart_id])
        smp_wb_service_req(v);
    smp_pub_flush(v);
    smp_amo_yield(v);
    if ((rem & 511U) == 0U) {
        uint32_t rg = v->vlm_locks->rfence_gen;
        if (rg != v->ctrl->rfence_gen) {
            smp_wb_flush_all(v);
            smp_amo_release(v);
            tlb_flush(v);
            smp_inv_l1(v);
            v->ctrl->rfence_gen = rg;
            v->vlm_locks->rfence_ack[v->hart_id] = rg;
            v->peer_inv_tail = v->vlm_locks->inv_head[v->hart_id ^ 1U];
            return 1;
        }
        smp_sync_peer(v);
        if (v->vlm_locks->ipi_pending[v->hart_id])
            return 2;
        if (v->ctrl->pad0 && v->vlm_locks->stop_req == v->ctrl->pad0)
            return 2;
    }
    return 0;
}

COLD_FN
static void handle_fence_op(struct vm64_ctx *v, uint32_t f3)
{
    if (f3 == 0U && v->smp_mode) {
        smp_pub_flush(v);
        smp_amo_release(v);
#ifndef HOST_SIM
        __asm__ volatile("fence rw,rw" ::: "memory");
#else
        __sync_synchronize();
#endif
        smp_sync_peer(v);
    } else if (f3 == 1U) {
        v->ctrl->vlm_l2_flags |= 32U;
        if (v->smp_mode) {
            smp_wb_flush_all(v);
            smp_pub_flush(v);
            smp_inv_l1(v);
            if (v->vlm_locks) v->peer_inv_tail = v->vlm_locks->inv_head[v->hart_id ^ 1U];
        } else {
            vl_bump_data_pc(v, 1);
            v->l0_pc_base = L0_INVALID_BASE;
            v->l0_pc_ptr = NULL;
        }
    }
}

#ifndef HOST_SIM
COLD_FN
#endif
static uint32_t rv64_step_batch(struct vm64_ctx *v, uint32_t elapsed_us, uint32_t count)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint64_t *x = c->x;

    if (v->smp_guest && v->amo_lock) {
        if (v->hart_id == 0U || !v->smp_mode)
            v->amo_lock->timer_us += elapsed_us;
        c->timer = v->amo_lock->timer_us;
    } else {
        c->timer += elapsed_us;
    }
    if (c->stimecmp && c->timer >= c->stimecmp) {
        c->sip |= (1ULL << 5);
        c->wfi = 0U;
    } else {
        c->sip &= ~(1ULL << 5);
    }

    plic_update_seip(v);

    if (v->smp_mode && v->vlm_locks) {
        smp_sync_peer(v);
        uint32_t rg = v->vlm_locks->rfence_gen;
        if (rg != v->ctrl->rfence_gen) {
            tlb_flush(v);
            smp_inv_l1(v);
            v->ctrl->rfence_gen = rg;
            v->peer_inv_tail = v->vlm_locks->inv_head[v->hart_id ^ 1U];
        }
        v->vlm_locks->rfence_ack[v->hart_id] = v->ctrl->rfence_gen;
        if (v->ctrl->ipi_pending || v->vlm_locks->ipi_pending[v->hart_id]) {
            v->ctrl->ipi_pending = 0U;
            v->vlm_locks->ipi_pending[v->hart_id] = 0U;
            c->sip |= (1ULL << 1);
            c->wfi = 0U;
        }
    } else if (v->ctrl->ipi_pending) {
        v->ctrl->ipi_pending = 0U;
        c->sip |= (1ULL << 1);
        c->wfi = 0U;
    }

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
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
        if (v->smp_mode && v->vlm_locks && smp_wfi_wait(v))
            return 0U;
#endif
        if (v->smp_mode) { smp_wb_flush_all(v); smp_pub_flush(v); smp_amo_release(v); }
        v->exit_code = MVPU64_EXIT_WFI;
        return 0U;
    }

    uint64_t pc = c->pc;
    uint32_t l0_pc_lo = (uint32_t)v->l0_pc_base;
    uint32_t l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
    const uint8_t *l0_pc_ptr = v->l0_pc_ptr;
    uint32_t vl_gen = v->vl_cur_gen;
#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
    uint32_t l0_sp_tag = 0x80U;
    uint8_t *l0_sp_ptr = NULL;
#define CLEAR_L0_SP() (l0_sp_tag = 0x80U)
#else
#define CLEAR_L0_SP() ((void)0)
#endif
    v->pc_slow = 0U;
    uint32_t rem = count;
#ifndef HOST_SIM
    uint32_t *fctx = (uint32_t *)(uintptr_t)SRAM_JIT_CTX;
    fctx[0] = v->fmem_min;
    fctx[1] = v->fmem_max;
    fctx[2] = v->jit_text_hi;
    fctx[10] = v->smp_mode;
    fctx[11] = MVPU64_JIT_BASE;
    fctx[16] = v->ram_size;
    fctx[17] = v->cache_set_mask;
#endif
    for (; rem > 0U; rem--) {
        if ((rem & 511U) == 0U && v->smp_mode) {
            int ps = smp_periodic_sync(v, rem);
            if (ps == 2)
                goto out;
            if (ps == 1) {
                l0_pc_lo = 0U;
                l0_pc_hi = 0x0000deadU;
                l0_pc_ptr = NULL;
            } else {
                l0_pc_lo = (uint32_t)v->l0_pc_base;
                l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                l0_pc_ptr = v->l0_pc_ptr;
            }
            vl_gen = v->vl_cur_gen;
            CLEAR_L0_SP();
        }
        uint32_t ir, ilen;
        uint32_t pco = (uint32_t)pc - l0_pc_lo;
        if (pco <= 0xfcU && (uint32_t)(pc >> 32) == l0_pc_hi) {
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
            if (v->use_cache) {
                uint32_t frem = rem;
                if (v->smp_mode) {
                    if (v->vlm_locks && v->vlm_locks->wb_req[v->hart_id])
                        smp_wb_service_req(v);
                    smp_pub_flush(v);
                    uint32_t to_sync = rem & 511U;
                    if (to_sync == 0U) to_sync = 512U;
                    if (frem > to_sync) frem = to_sync;
                }
                c->pc = pc;
#ifndef HOST_SIM
                fctx[0] = v->smode_fast ? v->fmem_min : 0xffffffffU;
                fctx[2] = (v->jit_enable && v->smode_fast) ? v->jit_text_hi : 0U;
                fctx[3] = (v->jit_enable && c->priv == 0U) ? 1U : 0U;
                fctx[7] = v->jit_hot_idx;
                fctx[8] = 0U;
                fctx[9] = 0U;
                fctx[15] = v->tlb_gen;
                fctx[18] = v->dc_gen;
                uint32_t fraw = mvpu_fast_interp(vl_gen, frem, l0_pc_ptr,
                    l0_pc_lo, l0_pc_hi, v->jit_enable);
                v->jit_hot_idx = fctx[7];
                if (fctx[8]) {
                    v->jit_hits += fctx[8];
                    v->jit_instrs += fctx[9];
                    v->pc_slow += fctx[9];
                }
                if (fctx[19]) {
                    v->hits += fctx[19];
                    v->tlb_hits += fctx[19];
                }
                uint32_t fjit = fraw >> 31;
                uint32_t fdone = fraw & 0x7fffffffU;
                if (fdone) {
                    l0_pc_lo = fctx[4];
                    l0_pc_hi = fctx[5];
                    l0_pc_ptr = (const uint8_t *)(uintptr_t)fctx[6];
                }
#else
                uint32_t dj_hits = 0U, dj_instrs = 0U, fl1_hits = 0U;
                uint32_t fraw = mvpu_fast_sim_exec(&g_host_jit, c, v->vl_dr, v->vl_dw, v->vl_pc,
                    (uint32_t)sizeof(struct vl_entry), (uint32_t)offsetof(struct vl_entry, ptr),
                    v->cdata, CACHE_NUM_SETS * 2U * CACHE_LINE_SIZE,
                    v->smp_dc_data, SMP_DC_LINES * CACHE_LINE_SIZE,
                    v->smp_mode, vl_gen, frem, &l0_pc_ptr, &l0_pc_lo, &l0_pc_hi,
                    v->fmem_min, v->fmem_max, v->jit_text_hi, v->smode_fast, v->jit_enable,
                    g_host_jit_hot[v->hart_id], &v->jit_hot_idx, &dj_hits, &dj_instrs,
                    v->tlb, v->tags, v->lru, v->rev_dr, v->rev_dw, v->rev_pc,
                    v->smp_dc_tags, v->smp_dc_rev, v->smp_dc_rev_dw, v->smp_dc_lru,
                    v->tlb_gen, v->ram_size, v->cache_set_mask, v->dc_gen, &fl1_hits);
                if (dj_hits) {
                    v->jit_hits += dj_hits;
                    v->jit_instrs += dj_instrs;
                    v->pc_slow += dj_instrs;
                }
                if (fl1_hits) {
                    v->hits += fl1_hits;
                    v->tlb_hits += fl1_hits;
                }
                uint32_t fjit = fraw >> 31;
                uint32_t fdone = fraw & 0x7fffffffU;
#endif
                if (fdone) {
                    v->l0_pc_base = ((uint64_t)l0_pc_hi << 32) | l0_pc_lo;
                    v->l0_pc_ptr = l0_pc_ptr;
                    pc = c->pc;
                    rem -= fdone;
                    CLEAR_L0_SP();
                    if (rem == 0U) goto out;
                    if (fjit) {
                        l0_pc_hi = 0x0000deadU;
                        l0_clear_all(v);
                        rem++;
                        continue;
                    }
                    pco = (uint32_t)pc - l0_pc_lo;
                    if ((v->smp_mode && (rem & 511U) == 0U) ||
                        pco > 0xfcU || (uint32_t)(pc >> 32) != l0_pc_hi) {
                        rem++;
                        continue;
                    }
                }
            }
#endif
            const uint8_t *p = l0_pc_ptr + pco;
            if ((pco & 2U) == 0U) {
                uint32_t w = *(const uint32_t *)p;
                if ((w & 3U) != 3U) {
                    ir = w & 0xffffU;
                    ilen = 2U;
                } else {
                    ir = w;
                    ilen = 4U;
                }
            } else {
                uint16_t h0 = *(const uint16_t *)p;
                if ((h0 & 3U) != 3U) {
                    ir = h0;
                    ilen = 2U;
                } else {
                    uint16_t h1 = *(const uint16_t *)(p + 2);
                    ir = (uint32_t)h0 | ((uint32_t)h1 << 16);
                    ilen = 4U;
                }
            }
        } else {
            if ((uint32_t)(pc >> 32) == 0xffffffffU && v->smode_fast) {
                uint32_t plo = (uint32_t)pc;
                if (plo >= v->fmem_min && plo <= v->fmem_max && try_fast_mem(v, plo)) {
                    pc = c->pc;
                    l0_pc_lo = (uint32_t)v->l0_pc_base;
                    l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                    l0_pc_ptr = v->l0_pc_ptr;
                    vl_gen = v->vl_cur_gen;
                    CLEAR_L0_SP();
                    continue;
                }
            }
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
            if (v->jit_enable && rem >= 48U && v->use_cache) {
                uint32_t jkey = 0U;
                if ((uint32_t)(pc >> 32) == 0xffffffffU && v->smode_fast) {
                    uint32_t plo = (uint32_t)pc;
                    if (plo >= 0x80001000U && plo < v->jit_text_hi)
                        jkey = plo;
                } else if (c->priv == 0U && ((uint32_t)pc & 1U) == 0U) {
                    uint32_t pvidx = ((uint32_t)pc >> 8) & VL_MASK;
                    __asm__("" : "+r"(pvidx));
                    struct vl_entry *pe = &VL_PC_TBL(v)[pvidx];
                    if (vl_tag_match(pe->tag0, pc, vl_gen))
                        jkey = pe->pad | ((uint32_t)pc & 0xffU);
                }
                if (jkey) {
                    uint32_t jidx = ((jkey >> 1) ^ (jkey >> 13)) & MVPU64_JIT_SLOT_MASK;
#ifndef HOST_SIM
                    __asm__("" : "+r"(jidx));
                    struct mvpu_jit_slot *jtbl = (struct mvpu_jit_slot *)(uintptr_t)SRAM_JIT_TABLE;
#else
                    struct mvpu_jit_slot *jtbl = g_host_jit.table;
#endif
                    struct mvpu_jit_slot *js = &jtbl[jidx];
                    if (js->pc_lo == jkey && js->entry) {
                        uint32_t jrem = rem;
                        if (jkey < 0x80000000U)
                            c->pc = pc;
                        if (v->smp_mode) {
                            if (v->vlm_locks && v->vlm_locks->wb_req[v->hart_id])
                                smp_wb_service_req(v);
                            smp_pub_flush(v);
                            smp_amo_release(v);
                            if (jrem > 512U) jrem = 512U;
                        }
#ifndef HOST_SIM
                        uint32_t ran = mvpu_jit_tramp(v->vl_cur_gen, jrem, js->entry);
#else
                        uint32_t ran = mvpu_jit_sim_exec(&g_host_jit, c, v->vl_dr, v->vl_dw, v->vl_pc,
                            (uint32_t)sizeof(struct vl_entry), (uint32_t)offsetof(struct vl_entry, ptr),
                            v->cdata, CACHE_NUM_SETS * 2U * CACHE_LINE_SIZE,
                            v->smp_dc_data, SMP_DC_LINES * CACHE_LINE_SIZE,
                            v->smp_mode, v->vl_cur_gen, jrem, js->entry);
#endif
                        if (ran) {
                            v->jit_hits++;
                            v->jit_instrs += ran;
                            if ((v->jit_hits & 127U) == 0U && v->jit_hot_idx < MVPU64_JIT_HOT_N) {
#ifndef HOST_SIM
                                uint32_t *hbuf = (uint32_t *)(uintptr_t)SRAM_JIT_HOT_CNT;
#else
                                uint32_t *hbuf = g_host_jit_hot[v->hart_id];
#endif
                                hbuf[v->jit_hot_idx++] = jkey | 1U;
                            }
                            v->pc_slow += ran;
                            if (ran >= rem) {
                                rem = 0U;
                                pc = c->pc;
                                goto out;
                            }
                            rem -= ran;
                            pc = c->pc;
                            l0_pc_lo = 0U;
                            l0_pc_hi = 0x0000deadU;
                            l0_pc_ptr = NULL;
                            l0_clear_all(v);
                            CLEAR_L0_SP();
                            rem++;
                            continue;
                        }
                    } else if ((v->jit_sample_cnt++ & 7U) == 0U && v->jit_hot_idx < MVPU64_JIT_HOT_N) {
#ifndef HOST_SIM
                        uint32_t *hbuf = (uint32_t *)(uintptr_t)SRAM_JIT_HOT_CNT;
#else
                        uint32_t *hbuf = g_host_jit_hot[v->hart_id];
#endif
                        hbuf[v->jit_hot_idx++] = jkey;
                    }
                }
            }
#endif
            uint32_t pc_off = (uint32_t)pc & 0xffU;
            if (v->use_cache && pc_off <= 0xfcU && ((pc_off & 1U) == 0U)) {
                uint32_t pvidx = ((uint32_t)pc >> 8) & VL_MASK;
                __asm__("" : "+r"(pvidx));
                struct vl_entry *pe = &VL_PC_TBL(v)[pvidx];
                if (vl_tag_match(pe->tag0, pc, vl_gen)) {
                    l0_pc_lo = (uint32_t)pc & ~0xffU;
                    l0_pc_hi = (uint32_t)(pc >> 32);
                    l0_pc_ptr = pe->ptr;
                    v->l0_pc_base = pc & ~0xffULL;
                    v->l0_pc_ptr = l0_pc_ptr;
                    const uint8_t *p = l0_pc_ptr + pc_off;
                    uint16_t h0 = *(const uint16_t *)p;
                    if ((h0 & 3U) != 3U) {
                        ir = h0;
                        ilen = 2U;
                    } else {
                        uint16_t h1 = *(const uint16_t *)(p + 2);
                        ir = (uint32_t)h0 | ((uint32_t)h1 << 16);
                        ilen = 4U;
                    }
                    goto decoded_ir;
                }
            }
            uint32_t fir = 0U, filen = 4U;
            v->pc_slow++;
            int ferr = fetch_inst_slow(v, pc, &fir, &filen);
            l0_pc_lo = (uint32_t)v->l0_pc_base;
            l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
            l0_pc_ptr = v->l0_pc_ptr;
            vl_gen = v->vl_cur_gen;
            CLEAR_L0_SP();
            if (ferr) {
                uint64_t tval = (ferr & 0x100) ? (pc + 2ULL) : pc;
                c->pc = pc;
                raise_s_trap(v, (uint64_t)(ferr & 0xff), tval);
                pc = c->pc;
                l0_pc_lo = (uint32_t)v->l0_pc_base;
                l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                l0_pc_ptr = v->l0_pc_ptr;
                vl_gen = v->vl_cur_gen;
                continue;
            }
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
            if (c->priv == 0U && v->jit_enable && (v->jit_sample_cnt++ & 7U) == 0U &&
                v->jit_hot_idx < MVPU64_JIT_HOT_N) {
                uint32_t pvidx = ((uint32_t)pc >> 8) & VL_MASK;
                __asm__("" : "+r"(pvidx));
                struct vl_entry *pe = &VL_PC_TBL(v)[pvidx];
                if (vl_tag_match(pe->tag0, pc, vl_gen)) {
#ifndef HOST_SIM
                    uint32_t *hbuf = (uint32_t *)(uintptr_t)SRAM_JIT_HOT_CNT;
#else
                    uint32_t *hbuf = g_host_jit_hot[v->hart_id];
#endif
                    hbuf[v->jit_hot_idx++] = pe->pad | ((uint32_t)pc & 0xffU);
                }
            }
#endif
            ir = fir;
            ilen = filen;
        }
    decoded_ir:;

        uint64_t mem_va;
        uint64_t mem_val;
        uint32_t mem_rd;
        uint32_t mem_f3;
        uint32_t mem_sz;

        if (ilen == 2U) {
#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
            uint32_t h = ir;
            uint32_t q = h & 3U;
            uint32_t cf3 = (h >> 13) & 7U;
            if (q == 2U) {
                uint32_t rd = (h >> 7) & 0x1fU;
                uint32_t rs2 = (h >> 2) & 0x1fU;
                if (cf3 == 4U) {
                    if (!((h >> 12) & 1U)) {
                        if (rs2 == 0U) { // c.jr
                            if (rd == 0U) goto trap_illegal;
                            pc = x[rd] & ~1ULL;
                            continue;
                        }
                        if (rd) x[rd] = x[rs2]; // c.mv
                        pc += 2ULL;
                        continue;
                    }
                    if (rs2 == 0U) {
                        if (rd == 0U) { // c.ebreak
                            c->pc = pc;
                            raise_s_trap(v, 3ULL, pc);
                            pc = c->pc;
                            l0_pc_lo = (uint32_t)v->l0_pc_base;
                            l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                            l0_pc_ptr = v->l0_pc_ptr;
                            vl_gen = v->vl_cur_gen;
                            l0_sp_tag = 0x80U;
                            continue;
                        }
                        uint64_t tgt = x[rd] & ~1ULL; // c.jalr
                        x[1] = pc + 2ULL;
                        pc = tgt;
                        continue;
                    }
                    if (rd) x[rd] += x[rs2]; // c.add
                    pc += 2ULL;
                    continue;
                }
                if (cf3 == 7U) { // c.sdsp
                    uint32_t imm = (((h >> 10) & 7U) << 3) | (((h >> 7) & 7U) << 6);
                    mem_va = x[2] + imm;
                    mem_val = x[rs2];
                    uint32_t vah = (uint32_t)(mem_va >> 32) + 0x40U;
                    uint32_t kso = (uint32_t)mem_va & 0xffU;
                    if ((((uint32_t)mem_va & ~0xffU) | (vah & 0x7fU)) == l0_sp_tag &&
                        vah < 0x80U && ((kso & 7U) == 0U)) {
                        uint32_t *w = (uint32_t *)(l0_sp_ptr + kso);
                        w[0] = (uint32_t)mem_val;
                        w[1] = (uint32_t)(mem_val >> 32);
                        pc += 2ULL;
                        continue;
                    }
                    mem_f3 = 1U; // update l0_sp_tag
                    goto do_sd64;
                }
                if (cf3 == 3U) { // c.ldsp
                    uint32_t imm = (((h >> 5) & 3U) << 3) | (((h >> 12) & 1U) << 5) | (((h >> 2) & 7U) << 6);
                    mem_va = x[2] + imm;
                    mem_rd = rd;
                    uint32_t vah = (uint32_t)(mem_va >> 32) + 0x40U;
                    uint32_t kso = (uint32_t)mem_va & 0xffU;
                    if ((((uint32_t)mem_va & ~0xffU) | (vah & 0x7fU)) == l0_sp_tag &&
                        vah < 0x80U && ((kso & 7U) == 0U)) {
                        const uint32_t *w = (const uint32_t *)(l0_sp_ptr + kso);
                        uint64_t val = (uint64_t)w[0] | ((uint64_t)w[1] << 32);
                        if (mem_rd) x[mem_rd] = val;
                        pc += 2ULL;
                        continue;
                    }
                    goto do_ld64;
                }
                if (cf3 == 0U) { // c.slli
                    uint32_t sh = rs2 | (((h >> 12) & 1U) << 5);
                    if (rd) x[rd] <<= sh;
                    pc += 2ULL;
                    continue;
                }
                if (cf3 == 6U) { // c.swsp
                    uint32_t imm = (((h >> 9) & 0xfU) << 2) | (((h >> 7) & 3U) << 6);
                    mem_va = x[2] + imm;
                    mem_val = x[rs2];
                    mem_sz = 4U;
                    goto do_store;
                }
                if (cf3 == 2U) { // c.lwsp
                    uint32_t imm = (((h >> 4) & 7U) << 2) | (((h >> 12) & 1U) << 5) | (((h >> 2) & 3U) << 6);
                    mem_va = x[2] + imm;
                    mem_rd = rd;
                    mem_f3 = 2U;
                    mem_sz = 4U;
                    goto do_load;
                }
            } else if (q == 1U) {
                uint32_t rd = (h >> 7) & 0x1fU;
                uint32_t rs1_p = 8U + ((h >> 7) & 7U);
                uint32_t rd_p = 8U + ((h >> 2) & 7U);
                uint32_t imm6 = ((h >> 2) & 0x1fU) | (((h >> 12) & 1U) << 5);
                int64_t simm6 = (int64_t)(int32_t)(imm6 << 26) >> 26;
                if (cf3 == 0U) { // c.addi / c.nop
                    if (rd) x[rd] += (uint64_t)simm6;
                    pc += 2ULL;
                    continue;
                }
                if (cf3 == 4U) {
                    uint32_t sub = (h >> 10) & 3U;
                    if (sub == 0U) x[rs1_p] >>= imm6;
                    else if (sub == 1U) x[rs1_p] = (uint64_t)((int64_t)x[rs1_p] >> imm6);
                    else if (sub == 2U) x[rs1_p] &= (uint64_t)simm6;
                    else {
                        uint32_t op2 = (h >> 5) & 3U;
                        uint64_t a = x[rs1_p], b = x[rd_p];
                        if (!((h >> 12) & 1U)) {
                            if (op2 == 0U) x[rs1_p] = a - b;
                            else if (op2 == 1U) x[rs1_p] = a ^ b;
                            else if (op2 == 2U) x[rs1_p] = a | b;
                            else x[rs1_p] = a & b;
                        } else {
                            if (op2 == 0U) x[rs1_p] = (uint64_t)(int64_t)(int32_t)((uint32_t)a - (uint32_t)b);
                            else if (op2 == 1U) x[rs1_p] = (uint64_t)(int64_t)(int32_t)((uint32_t)a + (uint32_t)b);
                            else goto trap_illegal;
                        }
                    }
                    pc += 2ULL;
                    continue;
                }
                if (cf3 == 6U || cf3 == 7U) { // c.beqz / c.bnez
                    uint64_t v1 = x[rs1_p];
                    if ((cf3 == 6U && v1 == 0ULL) || (cf3 == 7U && v1 != 0ULL)) {
                        uint32_t imm = (((h >> 3) & 3U) << 1) | (((h >> 10) & 3U) << 3) |
                            (((h >> 2) & 1U) << 5) | (((h >> 5) & 3U) << 6) | (((h >> 12) & 1U) << 8);
                        if (imm & 0x100U) {
                            imm |= 0xfffffe00U;
                            if (v->jit_enable) l0_pc_hi = 0x0000deadU;
                        }
                        pc += (uint64_t)(int64_t)(int32_t)imm;
                        continue;
                    }
                    pc += 2ULL;
                    continue;
                }
                if (cf3 == 2U) { // c.li
                    if (rd) x[rd] = (uint64_t)simm6;
                    pc += 2ULL;
                    continue;
                }
                if (cf3 == 3U) {
                    if (rd == 2U) { // c.addi16sp
                        uint32_t imm = (((h >> 6) & 1U) << 4) | (((h >> 2) & 1U) << 5) |
                            (((h >> 5) & 1U) << 6) | (((h >> 3) & 3U) << 7) | (((h >> 12) & 1U) << 9);
                        if (imm == 0U) goto trap_illegal;
                        if (imm & 0x200U) imm |= 0xfffffc00U;
                        x[2] += (uint64_t)(int64_t)(int32_t)imm;
                        pc += 2ULL;
                        continue;
                    }
                    if (imm6 == 0U) goto trap_illegal;
                    if (rd) x[rd] = (uint64_t)(int64_t)(simm6 << 12); // c.lui
                    pc += 2ULL;
                    continue;
                }
                if (cf3 == 5U) { // c.j
                    uint32_t imm = (((h >> 3) & 7U) << 1) | (((h >> 11) & 1U) << 4) |
                        (((h >> 2) & 1U) << 5) | (((h >> 7) & 1U) << 6) | (((h >> 6) & 1U) << 7) |
                        (((h >> 9) & 3U) << 8) | (((h >> 8) & 1U) << 10) | (((h >> 12) & 1U) << 11);
                    if (imm & 0x800U)
                        imm |= 0xfffff000U;
                    if (v->jit_enable) l0_pc_hi = 0x0000deadU;
                    pc += (uint64_t)(int64_t)(int32_t)imm;
                    continue;
                }
                // c.addiw
                if (rd) x[rd] = (uint64_t)(int64_t)(int32_t)((uint32_t)x[rd] + (uint32_t)simm6);
                pc += 2ULL;
                continue;
            } else {
                uint32_t rd_p = 8U + ((h >> 2) & 7U);
                uint32_t rs1_p = 8U + ((h >> 7) & 7U);
                if (cf3 == 3U) { // c.ld
                    uint32_t imm = (((h >> 10) & 7U) << 3) | (((h >> 5) & 3U) << 6);
                    mem_va = x[rs1_p] + imm;
                    mem_rd = rd_p;
                    goto do_ld64;
                }
                if (cf3 == 2U) { // c.lw
                    uint32_t imm = (((h >> 6) & 1U) << 2) | (((h >> 10) & 7U) << 3) | (((h >> 5) & 1U) << 6);
                    mem_va = x[rs1_p] + imm;
                    mem_rd = rd_p;
                    mem_f3 = 2U;
                    mem_sz = 4U;
                    goto do_load;
                }
                if (cf3 == 7U) { // c.sd
                    uint32_t imm = (((h >> 10) & 7U) << 3) | (((h >> 5) & 3U) << 6);
                    mem_va = x[rs1_p] + imm;
                    mem_val = x[rd_p];
                    mem_f3 = 0U;
                    goto do_sd64;
                }
                if (cf3 == 6U) { // c.sw
                    uint32_t imm = (((h >> 6) & 1U) << 2) | (((h >> 10) & 7U) << 3) | (((h >> 5) & 1U) << 6);
                    mem_va = x[rs1_p] + imm;
                    mem_val = x[rd_p];
                    mem_sz = 4U;
                    goto do_store;
                }
                if (cf3 == 0U) { // c.addi4spn
                    uint32_t imm = (((h >> 6) & 1U) << 2) | (((h >> 5) & 1U) << 3) |
                        (((h >> 11) & 3U) << 4) | (((h >> 7) & 0xfU) << 6);
                    if (imm == 0U) goto trap_illegal;
                    x[rd_p] = x[2] + imm;
                    pc += 2ULL;
                    continue;
                }
            }
#endif
            uint32_t exp = expand_rvc((uint16_t)ir);
            if (!exp) goto trap_illegal;
            ir = exp;
        }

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
            if (rd) x[rd] = pc + (uint64_t)(int64_t)(int32_t)(ir & 0xfffff000U);
            break;
        case 0x6fU: { // JAL
            uint32_t b11 = ((ir >> 20) & 1U) << 11;
            int32_t rel = (int32_t)(((ir & 0x80000000U) >> 11) |
                ((ir & 0x7fe00000U) >> 20) | b11 | (ir & 0x000ff000U));
            if (rel & 0x00100000)
                rel |= (int32_t)0xffe00000U;
            if (v->jit_enable) l0_pc_hi = 0x0000deadU;
            if (rd) x[rd] = pc + ilen;
            pc += (uint64_t)(int64_t)rel;
            continue;
        }
        case 0x67U: { // JALR
            int64_t imm = (int64_t)((int32_t)ir >> 20);
            uint64_t tgt = (x[rs1] + (uint64_t)imm) & ~1ULL;
            if (rd) x[rd] = pc + ilen;
            pc = tgt;
            continue;
        }
        case 0x63U: { // BRANCH
            uint32_t b11 = ((ir >> 7) & 1U) << 11;
            int32_t imm = (int32_t)(((ir & 0xf00U) >> 7) | ((ir & 0x7e000000U) >> 20) |
                b11 | ((ir >> 31) << 12));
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
            default: goto trap_illegal;
            }
            if (take) {
                if (imm < 0 && v->jit_enable) l0_pc_hi = 0x0000deadU;
                pc += (uint64_t)(int64_t)imm;
                continue;
            }
            break;
        }
#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
        do_ld64: {
            uint32_t loff = (uint32_t)mem_va & 0xffU;
            uint32_t vidx = ((uint32_t)mem_va >> 8) & VL_MASK;
            __asm__("" : "+r"(vidx));
            struct vl_entry *e = &VL_DR_TBL(v)[vidx];
            if (vl_tag_match(e->tag0, mem_va, vl_gen) && ((loff & 7U) == 0U)) {
                const uint32_t *w = (const uint32_t *)(e->ptr + loff);
                uint64_t val = (uint64_t)w[0] | ((uint64_t)w[1] << 32);
                if (mem_rd) x[mem_rd] = val;
                pc += 2ULL;
                continue;
            }
            mem_f3 = 3U;
            mem_sz = 8U;
            goto do_load_slow;
        }
#endif
        case 0x03U: // LOAD
            mem_va = x[rs1] + (uint64_t)(int64_t)((int32_t)ir >> 20);
            mem_rd = rd;
            mem_f3 = f3;
            mem_sz = 1U << (f3 & 3U);
#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
        do_load:
#endif
        {
            uint64_t val;
            uint32_t loff = (uint32_t)mem_va & 0xffU;
            uint32_t vidx = ((uint32_t)mem_va >> 8) & VL_MASK;
            __asm__("" : "+r"(vidx));
            struct vl_entry *e = &VL_DR_TBL(v)[vidx];
            if (vl_tag_match(e->tag0, mem_va, vl_gen) &&
                ((loff & (mem_sz - 1U)) == 0U)) {
                const uint8_t *p = e->ptr + loff;
                if (mem_sz == 8U) {
                    const uint32_t *w = (const uint32_t *)p;
                    val = (uint64_t)w[0] | ((uint64_t)w[1] << 32);
                } else if (mem_sz == 4U) val = *(const uint32_t *)p;
                else if (mem_sz == 2U) val = *(const uint16_t *)p;
                else val = p[0];
            } else {
#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
            do_load_slow:
#endif
                {
                    uint64_t sval;
                    int err = vmem_read_slow(v, mem_va, mem_sz, &sval);
                    l0_pc_lo = (uint32_t)v->l0_pc_base;
                    l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                    l0_pc_ptr = v->l0_pc_ptr;
                    vl_gen = v->vl_cur_gen;
                    CLEAR_L0_SP();
                    if (err) {
                        c->pc = pc;
                        raise_s_trap(v, (uint64_t)err, mem_va);
                        pc = c->pc;
                        l0_pc_lo = (uint32_t)v->l0_pc_base;
                        l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                        l0_pc_ptr = v->l0_pc_ptr;
                        vl_gen = v->vl_cur_gen;
                        continue;
                    }
                    val = sval;
                }
            }
            if (mem_f3 == 0U) val = (uint64_t)(int64_t)(int8_t)val;
            else if (mem_f3 == 1U) val = (uint64_t)(int64_t)(int16_t)val;
            else if (mem_f3 == 2U) val = (uint64_t)(int64_t)(int32_t)val;
            if (mem_rd) x[mem_rd] = val;
            break;
        }
        case 0x07U: // LOAD-FP
            if (exec_load_fp(v, ir, pc)) {
                pc = c->pc;
                l0_pc_lo = (uint32_t)v->l0_pc_base;
                l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                l0_pc_ptr = v->l0_pc_ptr;
                vl_gen = v->vl_cur_gen;
                CLEAR_L0_SP();
                continue;
            }
            l0_pc_lo = (uint32_t)v->l0_pc_base;
            l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
            l0_pc_ptr = v->l0_pc_ptr;
            vl_gen = v->vl_cur_gen;
            CLEAR_L0_SP();
            break;
#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
        do_sd64: {
            uint32_t soff = (uint32_t)mem_va & 0xffU;
            uint32_t vidx = ((uint32_t)mem_va >> 8) & VL_MASK;
            __asm__("" : "+r"(vidx));
            struct vl_entry *e = &VL_DW_TBL(v)[vidx];
            if (vl_tag_match(e->tag0, mem_va, vl_gen) && ((soff & 7U) == 0U)) {
                uint32_t *w = (uint32_t *)(e->ptr + soff);
                w[0] = (uint32_t)mem_val;
                w[1] = (uint32_t)(mem_val >> 32);
                if (mem_f3) {
                    uint32_t vah = (uint32_t)(mem_va >> 32) + 0x40U;
                    if (vah < 0x80U) {
                        l0_sp_tag = ((uint32_t)mem_va & ~0xffU) | (vah & 0x7fU);
                        l0_sp_ptr = e->ptr;
                    }
                }
                pc += 2ULL;
                continue;
            }
            mem_sz = 8U;
            goto do_store_slow;
        }
#endif
        case 0x23U: { // STORE
            int32_t imm = (((int32_t)ir >> 20) & ~0x1f) | (int32_t)((ir >> 7) & 0x1fU);
            mem_va = x[rs1] + (uint64_t)(int64_t)imm;
            mem_val = x[rs2];
            mem_sz = 1U << (f3 & 3U);
#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
        do_store:
#endif
        {
            uint32_t soff = (uint32_t)mem_va & 0xffU;
            uint32_t vidx = ((uint32_t)mem_va >> 8) & VL_MASK;
            __asm__("" : "+r"(vidx));
            struct vl_entry *e = &VL_DW_TBL(v)[vidx];
            if (vl_tag_match(e->tag0, mem_va, vl_gen) &&
                ((soff & (mem_sz - 1U)) == 0U)) {
                uint8_t *p = e->ptr + soff;
                if (mem_sz == 8U) {
                    uint32_t *w = (uint32_t *)p;
                    w[0] = (uint32_t)mem_val;
                    w[1] = (uint32_t)(mem_val >> 32);
                } else if (mem_sz == 4U) *(uint32_t *)p = (uint32_t)mem_val;
                else if (mem_sz == 2U) *(uint16_t *)p = (uint16_t)mem_val;
                else p[0] = (uint8_t)mem_val;
            } else {
#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
            do_store_slow:
#endif
                {
                    int err = vmem_write_slow(v, mem_va, mem_sz, mem_val);
                    l0_pc_lo = (uint32_t)v->l0_pc_base;
                    l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                    l0_pc_ptr = v->l0_pc_ptr;
                    vl_gen = v->vl_cur_gen;
                    CLEAR_L0_SP();
                    if (err) {
                        c->pc = pc;
                        raise_s_trap(v, (uint64_t)err, mem_va);
                        pc = c->pc;
                        l0_pc_lo = (uint32_t)v->l0_pc_base;
                        l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                        l0_pc_ptr = v->l0_pc_ptr;
                        vl_gen = v->vl_cur_gen;
                        continue;
                    }
                    if (v->exit_code != MVPU64_EXIT_BUDGET) {
                        pc += ilen;
                        rem--;
                        goto out;
                    }
                }
            }
            break;
        }
        }
        case 0x27U: // STORE-FP
            if (exec_store_fp(v, ir, pc)) {
                pc = c->pc;
                l0_pc_lo = (uint32_t)v->l0_pc_base;
                l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                l0_pc_ptr = v->l0_pc_ptr;
                vl_gen = v->vl_cur_gen;
                CLEAR_L0_SP();
                continue;
            }
            l0_pc_lo = (uint32_t)v->l0_pc_base;
            l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
            l0_pc_ptr = v->l0_pc_ptr;
            vl_gen = v->vl_cur_gen;
            CLEAR_L0_SP();
            break;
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
            default: goto trap_illegal;
            }
            if (rd) x[rd] = (uint64_t)(int64_t)(int32_t)r;
            break;
        }
        case 0x33U: { // OP
            uint64_t a = x[rs1], b = x[rs2], r = 0ULL;
            if (f7 == 1U) {
                r = exec_m64(f3, a, b);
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
        case 0x3bU: { // OP-32
            uint32_t a = (uint32_t)x[rs1], b = (uint32_t)x[rs2], r = 0U;
            if (f7 == 1U) {
                if (exec_m32(f3, a, b, &r))
                    goto trap_illegal;
            } else {
                switch (f3) {
                case 0: r = (f7 & 0x20U) ? (a - b) : (a + b); break;
                case 1: r = a << (b & 0x1fU); break;
                case 5: r = (f7 & 0x20U) ? (uint32_t)((int32_t)a >> (b & 0x1fU)) : (a >> (b & 0x1fU)); break;
                default: goto trap_illegal;
                }
            }
            if (rd) x[rd] = (uint64_t)(int64_t)(int32_t)r;
            break;
        }
        case 0x0fU: // FENCE / FENCE.I
            handle_fence_op(v, f3);
            if (f3 == 1U || v->smp_mode) {
                l0_pc_lo = (uint32_t)v->l0_pc_base;
                l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                l0_pc_ptr = v->l0_pc_ptr;
                vl_gen = v->vl_cur_gen;
                CLEAR_L0_SP();
            }
            break;
        case 0x2fU: // AMO
            c->pc = pc;
            if (exec_amo(v, ir)) {
                pc = c->pc;
                l0_pc_lo = (uint32_t)v->l0_pc_base;
                l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                l0_pc_ptr = v->l0_pc_ptr;
                vl_gen = v->vl_cur_gen;
                CLEAR_L0_SP();
                continue;
            }
            l0_pc_lo = (uint32_t)v->l0_pc_base;
            l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
            l0_pc_ptr = v->l0_pc_ptr;
            vl_gen = v->vl_cur_gen;
            CLEAR_L0_SP();
            if (v->exit_code != MVPU64_EXIT_BUDGET) {
                pc += ilen;
                rem--;
                goto out;
            }
            break;
        case 0x43U:
        case 0x47U:
        case 0x4bU:
        case 0x4fU:
        case 0x53U: {
            int ferr2 = exec_fp_op(v, ir);
            if (ferr2) {
                c->pc = pc;
                raise_s_trap(v, (uint64_t)ferr2, ir);
                pc = c->pc;
                l0_pc_lo = (uint32_t)v->l0_pc_base;
                l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                l0_pc_ptr = v->l0_pc_ptr;
                vl_gen = v->vl_cur_gen;
                CLEAR_L0_SP();
                continue;
            }
            break;
        }
        case 0x73U: { // SYSTEM / CSR / SBI
            c->pc = pc;
            int sr = exec_system(v, ir, pc + ilen, c->cycle + (count - rem) + 1ULL);
            l0_pc_lo = (uint32_t)v->l0_pc_base;
            l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
            l0_pc_ptr = v->l0_pc_ptr;
            vl_gen = v->vl_cur_gen;
            CLEAR_L0_SP();
            if (sr == 2) {
                pc = c->pc;
                rem--;
                goto out;
            }
            if (sr == 1) {
                pc = c->pc;
                continue;
            }
            break;
        }
        default:
        trap_illegal:
            c->pc = pc;
            raise_s_trap(v, 2ULL, ir);
            pc = c->pc;
            l0_pc_lo = (uint32_t)v->l0_pc_base;
            l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
            l0_pc_ptr = v->l0_pc_ptr;
            vl_gen = v->vl_cur_gen;
            CLEAR_L0_SP();
            continue;
        }
        pc += ilen;
    }

out:
    if (v->smp_mode) { smp_pub_flush(v); smp_amo_release(v); }
    uint32_t done = count - rem;
    c->pc = pc;
    c->cycle += done;
    uint32_t pc_hits = done - v->pc_slow;
    v->hits += pc_hits;
    v->tlb_hits += pc_hits;
    return done;
}

#ifdef HOST_SIM
void mvpu_rv64_run_slice_host_smp(struct mvpu_rv64_ctrl *ctrl, uint8_t *ram_ptr, struct mvpu_smp_shared *smp)
#else
__attribute__((section(".text.entry"), noinline, minsize))
void mvpu_vm_main(uint32_t ctrl_iova)
#endif
{
    struct vm64_ctx v;
#ifdef HOST_SIM
    uint32_t hid = ctrl->hart_id < MVPU64_MAX_HARTS ? ctrl->hart_id : 0U;
    v.ctrl = ctrl;
    v.s = (struct sram_state_blk *)&g_host_sram_state[hid];
    v.tags = g_host_tags[hid];
    v.lru = g_host_lru[hid];
    v.cdata = g_host_data[hid];
    v.tlb = g_host_tlb[hid];
    v.vl_dr = g_host_vl_dr[hid];
    v.vl_dw = g_host_vl_dw[hid];
    v.vl_pc = g_host_vl_pc[hid];
    v.rev_dr = g_host_rev_dr[hid];
    v.rev_dw = g_host_rev_dw[hid];
    v.rev_pc = g_host_rev_pc[hid];
    v.ram = ram_ptr;
    v.ram_iova = ctrl->ram_iova;
    v.amo_lock = smp;
    v.l2_tags = g_host_l2_tags;
    v.l2_data = g_host_l2_data;
    v.pl2_tags = (ctrl->smp_mode && ctrl->vlm_l2_base) ? g_host_pl2_tags[hid] : NULL;
    v.pl2_data = (ctrl->smp_mode && ctrl->vlm_l2_base) ? g_host_pl2_data[hid] : NULL;
    v.smp_dc_tags = g_host_smp_dc_tags[hid];
    v.smp_dc_rev = g_host_smp_dc_rev[hid];
    v.smp_dc_rev_dw = g_host_smp_dc_rev_dw[hid];
    v.smp_dc_lru = g_host_smp_dc_lru[hid];
    v.smp_dc_data = g_host_smp_dc_data[hid];
    v.vlm_locks = smp ? (struct mvpu_smp_vlm_locks *)smp : NULL;
#else
    struct mvpu_rv64_ctrl *ctrl = (struct mvpu_rv64_ctrl *)(uintptr_t)ctrl_iova;
    uint32_t hid = ctrl->hart_id < MVPU64_MAX_HARTS ? ctrl->hart_id : 0U;
    v.ctrl = ctrl;
    v.s = (struct sram_state_blk *)(uintptr_t)SRAM_STATE_BASE;
    v.tags = (uint32_t *)(uintptr_t)SRAM_CACHE_TAGS;
    v.lru = (uint8_t *)(uintptr_t)SRAM_CACHE_LRU;
    v.tlb = (struct sv39_tlb_entry *)(uintptr_t)SRAM_TLB_BASE;
    v.vl_dr = (struct vl_entry *)(uintptr_t)SRAM_VL_DR;
    v.vl_dw = (struct vl_entry *)(uintptr_t)SRAM_VL_DW;
    v.vl_pc = (struct vl_entry *)(uintptr_t)SRAM_VL_PC;
    v.rev_dr = (uint16_t *)(uintptr_t)SRAM_REV_DR;
    v.rev_dw = (uint16_t *)(uintptr_t)SRAM_REV_DW;
    v.rev_pc = (uint16_t *)(uintptr_t)SRAM_REV_PC;
    v.cdata = (uint8_t *)(uintptr_t)SRAM_CACHE_DATA;
    v.ram_iova = ctrl->ram_iova;
    v.ram = (uint8_t *)(uintptr_t)v.ram_iova;
    v.amo_lock = (struct mvpu_smp_shared *)(uintptr_t)ctrl->amo_lock_iova;
    v.l2_tags = (uint32_t *)(uintptr_t)ctrl->vlm_l2_base;
    v.l2_data = (uint8_t *)(uintptr_t)(ctrl->vlm_l2_base + L2_DATA_OFF);
    v.pl2_tags = (ctrl->smp_mode && ctrl->vlm_l2_base) ?
        (uint32_t *)(uintptr_t)(hid ? SMP_PL2_H1_TAGS : SMP_PL2_H0_TAGS) : NULL;
    v.pl2_data = (ctrl->smp_mode && ctrl->vlm_l2_base) ?
        (uint8_t *)(uintptr_t)(hid ? SMP_PL2_H1_DATA : SMP_PL2_H0_DATA) : NULL;
    v.smp_dc_tags = (uint32_t *)(uintptr_t)SRAM_SMP_DC_TAGS;
    v.smp_dc_rev = (uint16_t *)(uintptr_t)SRAM_SMP_DC_REV;
    v.smp_dc_rev_dw = (uint16_t *)(uintptr_t)SRAM_SMP_DC_REV_DW;
    v.smp_dc_lru = (uint8_t *)(uintptr_t)SRAM_SMP_DC_LRU;
    v.smp_dc_data = (uint8_t *)(uintptr_t)SRAM_SMP_DC_DATA;
    v.vlm_locks = ctrl->smp_mode ? (struct mvpu_smp_vlm_locks *)(uintptr_t)(ctrl->vlm_l2_base ? ctrl->vlm_l2_base : ctrl->amo_lock_iova) : NULL;
#endif
    v.hart_id = hid;
    v.smp_guest = ctrl->smp_mode ? 1U : 0U;
    uint32_t solo_fast = (v.smp_guest && (ctrl->vlm_l2_flags & 8U)) ? 1U : 0U;
    if (v.smp_guest && (ctrl->vlm_l2_flags & 16U)) {
        ctrl->exit_code = MVPU64_EXIT_WFI;
        ctrl->instrs_done = 0U;
        ctrl->cache_hits = 0U;
        ctrl->cache_misses = 0U;
        ctrl->cache_writebacks = 0U;
        ctrl->tlb_hits = 0U;
        ctrl->tlb_misses = 0U;
        ctrl->jit_hits = 0U;
        ctrl->jit_instrs = 0U;
        ctrl->fast_mem_calls = 0U;
        ctrl->vlm_l2_hits = 0U;
        ctrl->vlm_l2_misses = 0U;
        return;
    }
    v.smp_mode = solo_fast ? 0U : ctrl->smp_mode;
    v.vlm_l2_base = v.smp_guest ? 0U : ctrl->vlm_l2_base;
    v.l2_hits = 0U;
    v.l2_misses = 0U;
    if (v.smp_guest && v.amo_lock) {
        if (hid == 0U && v.vlm_locks && (ctrl->vlm_l2_flags & 1U)) {
            uint32_t *lw = (uint32_t *)v.vlm_locks;
            for (uint32_t i = 0; i < sizeof(struct mvpu_smp_vlm_locks) / 4U; i++)
                lw[i] = 0U;
            ctrl->vlm_l2_flags &= ~1U;
        }
        if (!v.amo_lock->hsm_state[hid]) {
            ctrl->exit_code = MVPU64_EXIT_WFI;
            ctrl->instrs_done = 0U;
            return;
        }
        v.plic = &v.amo_lock->plic;
        v.uart = &v.amo_lock->uart;
        v.vblk = &v.amo_lock->vblk;
        v.vnet = &v.amo_lock->vnet;
        v.mdla = &v.amo_lock->mdla;
    } else {
        v.plic = &v.s->plic;
        v.uart = &v.s->uart;
        v.vblk = &v.s->vblk;
        v.vnet = &v.s->vnet;
        v.mdla = &v.s->mdla;
    }
    if (v.vlm_l2_base && (ctrl->vlm_l2_flags & (1U | 2U))) {
        for (uint32_t i = 0; i < L2_LINES; i++)
            v.l2_tags[i] = 0U;
        ctrl->vlm_l2_flags &= ~(1U | 2U);
        ctrl->dma_inv_n = 0U;
    } else if (v.vlm_l2_base && ctrl->dma_inv_n) {
        uint32_t dn = ctrl->dma_inv_n;
        if (dn > MVPU64_DMA_INV_MAX) dn = MVPU64_DMA_INV_MAX;
        for (uint32_t i = 0; i < dn; i++) {
            for (uint32_t ofs = ctrl->dma_inv_base[i]; ofs < ctrl->dma_inv_end[i]; ofs += CACHE_LINE_SIZE)
                l2_inv(&v, ofs);
        }
        ctrl->dma_inv_n = 0U;
    }
    int pl2_flushed = 0;
    if (v.pl2_tags && (ctrl->vlm_l2_flags & 64U)) {
        for (uint32_t i = 0; i < SMP_PL2_LINES; i++)
            v.pl2_tags[i] = 0U;
        ctrl->vlm_l2_flags &= ~64U;
        ctrl->dma_inv_n = 0U;
        pl2_flushed = 1;
    } else if (v.pl2_tags && ctrl->dma_inv_n) {
        uint32_t dn = ctrl->dma_inv_n;
        if (dn > MVPU64_DMA_INV_MAX) dn = MVPU64_DMA_INV_MAX;
        for (uint32_t i = 0; i < dn; i++) {
            for (uint32_t ofs = ctrl->dma_inv_base[i]; ofs < ctrl->dma_inv_end[i]; ofs += CACHE_LINE_SIZE)
                pl2_inv(&v, ofs);
        }
        ctrl->dma_inv_n = 0U;
    }
    v.vl_gen = 2U;
    v.dc_gen = 2U;
    v.vl_pc_gen = 2U;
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
    v.jit_enable = ctrl->jit_enable;
    v.jit_text_lo = ctrl->jit_text_lo;
    v.jit_text_hi = ctrl->jit_text_hi;
    v.memset_pc = ctrl->memset_pc;
    v.memcpy_pc = ctrl->memcpy_pc;
    v.strlen_pc = ctrl->strlen_pc;
    v.memmove_pc = ctrl->memmove_pc;
    v.copy_user_pc = ctrl->copy_user_pc;
    v.clear_user_pc = ctrl->clear_user_pc;
    v.strcmp_pc = ctrl->strcmp_pc;
    {
        uint32_t fmin = 0xffffffffU, fmax = 0U;
        uint32_t fpcs[7] = {
            ctrl->memset_pc, ctrl->memcpy_pc, ctrl->strlen_pc,
            ctrl->memmove_pc, ctrl->copy_user_pc, ctrl->clear_user_pc, ctrl->strcmp_pc
        };
        for (uint32_t i = 0; i < 7U; i++) {
            if (fpcs[i]) {
                if (fpcs[i] < fmin) fmin = fpcs[i];
                if (fpcs[i] > fmax) fmax = fpcs[i];
            }
        }
        v.fmem_min = fmin;
        v.fmem_max = fmax;
    }
    v.fast_mem_calls = 0U;
    v.jit_hits = 0U;
    v.jit_instrs = 0U;
    v.jit_hot_idx = 0U;
    v.jit_sample_cnt = 0U;
    v.tlb_gen = 0xff000000U;

#ifndef HOST_SIM
    volatile uint32_t *sargs = (volatile uint32_t *)(uintptr_t)SRAM_SIMD_ARGS;
    for (uint32_t i = 0; i < 128U; i++)
        sargs[i] = 0U;
#endif

    // load sram state
    uint32_t copy_words = v.smp_guest ? (uint32_t)(sizeof(struct mvpu_rv64_cpu) / 4U) :
        (uint32_t)(sizeof(struct sram_state_blk) / 4U);
    const uint32_t *sc = (const uint32_t *)&ctrl->cpu;
    uint32_t *dc = (uint32_t *)&v.s->cpu;
    for (uint32_t i = 0; i < copy_words; i++)
        dc[i] = sc[i];
    if (v.smp_guest && v.amo_lock)
        v.s->cpu.timer = v.amo_lock->timer_us;
    if (solo_fast && v.vlm_locks) {
        ctrl->rfence_gen = v.vlm_locks->rfence_gen;
        if (v.vlm_locks->ipi_pending[hid]) {
            v.vlm_locks->ipi_pending[hid] = 0U;
            v.s->cpu.sip |= (1ULL << 1);
            v.s->cpu.wfi = 0U;
        }
    }

    v.i_page_bm0 = 0U;
    v.i_page_bm1 = 0U;
    v.hold_amo_lock = 0U;
    v.cache_set_mask = v.smp_mode ? 127U : CACHE_SET_MASK;
    v.last_inv_line = 0xffffffffU;
    v.last_inv_dirty = 0U;
    v.my_inv_head = 0U;
    v.peer_inv_tail = 0U;
    v.ndirty = 0U;
    v.npl2_dirty = 0U;
    v.m_bm_any = 0U;
    for (uint32_t i = 0; i < MVPU64_MBM_WORDS; i++)
        v.my_m_bm[i] = 0U;

    for (uint32_t i = 0; i < TLB_SIZE; i++)
        v.tlb[i].flags = 0U;
    v.tlb_gen = 0x100U;
    tlb_flush(&v);
    for (uint32_t i = 0; i < VL_SIZE; i++) {
        VL_DR_TBL(&v)[i].tag0 = 0U;
        VL_DW_TBL(&v)[i].tag0 = 0U;
        VL_PC_TBL(&v)[i].tag0 = 0U;
    }
    for (uint32_t i = 0; i < CACHE_NUM_SETS * 2U; i++) {
        v.rev_dr[i] = 0xffffU;
        v.rev_dw[i] = 0xffffU;
        v.rev_pc[i] = 0xffffU;
    }
    if (v.use_cache) {
        for (uint32_t i = 0; i < CACHE_NUM_SETS * 2U; i++) v.tags[i] = 0U;
        for (uint32_t i = 0; i < CACHE_NUM_SETS; i++) v.lru[i] = 0U;
    }
    if (v.smp_mode) {
        for (uint32_t i = 0; i < SMP_DC_LINES; i++) {
            v.smp_dc_tags[i] = 0U;
            v.smp_dc_rev[i] = 0xffffU;
            v.smp_dc_rev_dw[i] = 0xffffU;
        }
        for (uint32_t i = 0; i < SMP_DC_SETS; i++)
            v.smp_dc_lru[i] = 0U;
        if (v.vlm_locks) {
            v.my_inv_head = v.vlm_locks->inv_head[hid];
            ctrl->rfence_gen = v.vlm_locks->rfence_gen;
            v.vlm_locks->rfence_ack[hid] = ctrl->rfence_gen;
            if (!v.pl2_tags || pl2_flushed) {
                v.peer_inv_tail = v.vlm_locks->inv_head[hid ^ 1U];
                v.vlm_locks->pl2_tail[hid] = v.peer_inv_tail;
            } else {
                v.peer_inv_tail = v.vlm_locks->pl2_tail[hid];
                smp_sync_peer(&v);
            }
            v.vlm_locks->hart_active[hid] = 1U;
#ifndef HOST_SIM
            __asm__ volatile("fence rw,rw" ::: "memory");
#endif
        }
    } else if (solo_fast && v.vlm_locks) {
        v.my_inv_head = v.vlm_locks->inv_head[hid];
        if (v.pl2_tags) {
            if (pl2_flushed) {
                v.peer_inv_tail = v.vlm_locks->inv_head[hid ^ 1U];
                v.vlm_locks->pl2_tail[hid] = v.peer_inv_tail;
            } else {
                v.peer_inv_tail = v.vlm_locks->pl2_tail[hid];
                uint32_t other = hid ^ 1U;
                uint32_t head = v.vlm_locks->inv_head[other];
                if ((head - v.peer_inv_tail) > MVPU64_INV_RING_SIZE) {
                    pl2_flush_all(&v);
                } else {
                    for (uint32_t t = v.peer_inv_tail; t != head; t++)
                        pl2_inv(&v, v.vlm_locks->inv_ring[other][t & MVPU64_INV_RING_MASK]);
                }
                v.peer_inv_tail = head;
                v.vlm_locks->pl2_tail[hid] = head;
            }
        }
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
        if (v.smp_mode && v.vlm_locks && ctrl->pad0 && v.vlm_locks->stop_req == ctrl->pad0)
            break;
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

    if (v.smp_mode && v.vlm_locks) {
        smp_wb_flush_all(&v);
        smp_pub_flush(&v);
        smp_amo_release(&v);
        v.vlm_locks->pl2_tail[hid] = v.peer_inv_tail;
        if (ctrl->pad0 && v.exit_code != MVPU64_EXIT_WFI)
            v.vlm_locks->stop_req = ctrl->pad0;
        v.vlm_locks->hart_active[hid] = 0U;
#ifndef HOST_SIM
        __asm__ volatile("fence rw,rw" ::: "memory");
#else
        __sync_synchronize();
#endif
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
        if (v.vlm_locks->ipi_pending[hid]) {
            v.vlm_locks->ipi_pending[hid] = 0U;
            v.s->cpu.sip |= (1ULL << 1);
            v.s->cpu.wfi = 0U;
            if (v.exit_code == MVPU64_EXIT_WFI)
                v.exit_code = MVPU64_EXIT_BUDGET;
        }
#endif
    }
    if (v.use_cache)
        cache_flush_all(&v);
    if (solo_fast && v.vlm_locks) {
#ifndef HOST_SIM
        __asm__ volatile("fence rw,rw" ::: "memory");
#else
        __sync_synchronize();
#endif
        v.vlm_locks->inv_head[hid] = v.my_inv_head;
    }
    if (v.vlm_l2_base) {
        if ((ctrl->vlm_l2_flags & 2U) ||
            v.exit_code == MVPU64_EXIT_VIRTIO_NET ||
            v.exit_code == MVPU64_EXIT_MDLA ||
            v.exit_code == MVPU64_EXIT_POWEROFF ||
            v.exit_code == MVPU64_EXIT_REBOOT) {
            l2_flush_all(&v);
            ctrl->vlm_l2_flags &= ~2U;
        } else if (v.exit_code == MVPU64_EXIT_VIRTIO_BLK) {
            l2_writeback_dirty(&v);
        }
    }

    const uint32_t *so = (const uint32_t *)&v.s->cpu;
    uint32_t *do_ = (uint32_t *)&ctrl->cpu;
    for (uint32_t i = 0; i < copy_words; i++)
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
    ctrl->jit_hits = v.jit_hits;
    ctrl->jit_instrs = v.jit_instrs;
    ctrl->fast_mem_calls = v.fast_mem_calls;
    ctrl->vlm_l2_hits = v.l2_hits;
    ctrl->vlm_l2_misses = v.l2_misses;
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
#ifndef HOST_SIM
    uint32_t *hbuf = (uint32_t *)(uintptr_t)SRAM_JIT_HOT_CNT;
#else
    uint32_t *hbuf = g_host_jit_hot[hid];
#endif
    uint32_t hn = v.jit_hot_idx;
    if (hn > MVPU64_JIT_HOT_N) hn = MVPU64_JIT_HOT_N;
    for (uint32_t i = 0; i < hn; i++)
        ctrl->jit_hot_pc[i] = hbuf[i];
    for (uint32_t i = hn; i < MVPU64_JIT_HOT_N; i++)
        ctrl->jit_hot_pc[i] = 0U;
#endif
}

#ifdef HOST_SIM
void mvpu_rv64_run_slice_host(struct mvpu_rv64_ctrl *ctrl, uint8_t *ram_ptr)
{
    mvpu_rv64_run_slice_host_smp(ctrl, ram_ptr, NULL);
}
#endif
