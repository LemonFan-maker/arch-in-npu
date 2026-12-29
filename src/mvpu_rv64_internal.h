#ifndef MVPU_RV64_INTERNAL_H
#define MVPU_RV64_INTERNAL_H

#include "mvpu_rv64_abi.h"

#include <stddef.h>
#include <stdint.h>

// sram layout
#define SRAM_SIMD_ARGS 0x19645000U
#define SRAM_ZERO_LINE 0x19645200U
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
#define SRAM_JIT_IMEM_TAGS 0x1964f200U
#define VLM_JIT_POOL_BASE 0x02440000U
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
#define PL2_DIRTY_MAX MVPU64_PL2_DIRTY_MAX
_Static_assert(sizeof(struct mvpu_smp_vlm_locks) <= 0x10000U, "vlm_locks fits 64KB");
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
    uint32_t n = (uint32_t)vpn;
    return (n ^ (n >> 9) ^ (n >> 18)) & TLB_MASK;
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

#define SMP_PL2_LINES 8192U
#define SMP_PL2_SETS (SMP_PL2_LINES / 2U)
#define SMP_PL2_H0_TAGS 0x02010000U
#define SMP_PL2_H0_DATA 0x02020000U
#define SMP_PL2_H1_TAGS 0x02220000U
#define SMP_PL2_H1_DATA 0x02230000U
_Static_assert(SMP_PL2_H0_TAGS + SMP_PL2_LINES * sizeof(uint32_t) <= SMP_PL2_H0_DATA, "pl2 tags 0");
_Static_assert(SMP_PL2_H1_TAGS + SMP_PL2_LINES * sizeof(uint32_t) <= SMP_PL2_H1_DATA, "pl2 tags 1");
_Static_assert(SMP_PL2_H0_DATA + SMP_PL2_LINES * CACHE_LINE_SIZE <= SMP_PL2_H1_TAGS, "pl2 hart 0");
_Static_assert(SMP_PL2_H1_DATA + SMP_PL2_LINES * CACHE_LINE_SIZE <= VLM_JIT_POOL_BASE, "pl2 hart 1");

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
void mvpu_jit_sim_preload_hot(uint32_t hid, struct mvpu_jit_state *js,
    uint32_t *imem_tags, uint32_t hot_pages);
uint32_t mvpu_jit_sim_exec(struct mvpu_jit_state *js, struct mvpu_rv64_cpu *cpu,
    void *vl_dr, void *vl_dw, void *vl_pc, uint32_t vl_stride, uint32_t vl_ptr_off,
    uint8_t *cdata, uint32_t cdata_size, uint8_t *smp_dc_data, uint32_t smp_dc_size,
    uint32_t smp_mode, uint32_t cur_gen, uint32_t rem, uint32_t entry, uint32_t *miss_out,
    uint32_t *imem_tags, uint32_t has_vlm,
    void *tlb, uint32_t *tags, uint8_t *lru, uint16_t *rev_dr, uint16_t *rev_dw,
    uint32_t *smp_dc_tags, uint16_t *smp_dc_rev, uint16_t *smp_dc_rev_dw, uint8_t *smp_dc_lru,
    uint32_t tlb_gen, uint32_t ram_size, uint32_t cache_set_mask, uint32_t dc_gen,
    uint32_t *l1_hits_out);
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
    uint32_t *l1_hits_out, uint32_t *miss_out,
    void *vlm_locks, uint32_t hart_id, uint32_t peer_inv_tail, uint32_t rfence_gen,
    uint32_t *imem_tags, uint32_t has_vlm);
#endif

extern pthread_mutex_t g_host_amo_mtx;
extern pthread_mutex_t g_host_dev_mtx;
void mvpu_rv64_host_dev_lock(void);
void mvpu_rv64_host_dev_unlock(void);
static inline void mvpu_simd_copy256(uint8_t *dst, const uint8_t *src)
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
    uint32_t strncmp_pc;
    uint32_t strnlen_pc;
    uint32_t memcmp_pc;
    uint32_t memchr_pc;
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
    uint32_t lr_inv_head;
    uint32_t my_inv_head;
    uint32_t last_inv_line;
    uint32_t last_inv_dirty;
    uint32_t jit_hits;
    uint32_t jit_instrs;
    uint32_t jit_hot_idx;
    uint32_t pc_slow;
    uint32_t jit_sample_cnt;
    uint32_t tlb_gen;
    uint32_t walk_gen;
    uint32_t walk_vpn;
    uint32_t walk_ppn;
    uint32_t ifence_gen;
    uint16_t *pl2_dirty_slots;
    uint16_t dirty_slots[SMP_WB_MAX];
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

void vl_sync_gen(struct vm64_ctx *v);



void vl_bump_data_pc(struct vm64_ctx *v, int do_data);
void smp_pub_push(struct vm64_ctx *v, uint32_t line_ofs);
void smp_pub_flush(struct vm64_ctx *v);
void l2_writeback_dirty(struct vm64_ctx *v);
void l2_flush_all(struct vm64_ctx *v);
void smp_inv_l1(struct vm64_ctx *v);
void smp_inv_dr(struct vm64_ctx *v);
void smp_inv_i_line(struct vm64_ctx *v, uint32_t ofs);
void smp_wb_flush_one(struct vm64_ctx *v, uint32_t didx);
void pl2_inv(struct vm64_ctx *v, uint32_t line_ofs);
void pl2_flush_line(struct vm64_ctx *v, uint32_t line_ofs);
int pl2_has_dirty(struct vm64_ctx *v, uint32_t line_ofs);
void smp_wb_evict_to_pl2(struct vm64_ctx *v, uint32_t didx);
void smp_evict_l1_to_pl2(struct vm64_ctx *v);
void smp_wb_flush_all(struct vm64_ctx *v);
void smp_wb_service_req(struct vm64_ctx *v);
void smp_wb_flush_peer(struct vm64_ctx *v, uint32_t req_val);
void smp_wb_wait_peer(struct vm64_ctx *v, uint32_t line_ofs);
uint8_t *smp_claim_m_line(struct vm64_ctx *v, uint32_t line_ofs, int no_read);
void smp_sync_peer(struct vm64_ctx *v);
int smp_peer_updated(struct vm64_ctx *v, uint32_t ofs, uint32_t tail, uint32_t head);
uint8_t *cache_miss(struct vm64_ctx *v, uint32_t ofs, uint32_t set, uint32_t tag, int is_write);
void cache_flush_all(struct vm64_ctx *v);
uint8_t *cache_alloc_line(struct vm64_ctx *v, uint32_t ofs);
int smp_wfi_wait(struct vm64_ctx *v);
int smp_periodic_sync(struct vm64_ctx *v, uint32_t rem);

uint64_t ram_ld_n(struct vm64_ctx *v, uint32_t ofs, uint32_t sz);
void ram_st_n(struct vm64_ctx *v, uint32_t ofs, uint32_t sz, uint64_t val);
uint64_t mvpu_load_bytes(const uint8_t *p, uint32_t sz);
void mvpu_store_bytes(uint8_t *p, uint32_t sz, uint64_t val);
int sv39_walk_slow(struct vm64_ctx *v, uint64_t va, int access, uint64_t *pa_out);
int vmem_read_slow(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t *out);
int vmem_write_slow(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t val);
#ifndef HOST_SIM
uint32_t mvpu_jit_vl_refill(struct vm64_ctx *v, uint32_t va_lo, uint32_t va_hi, uint32_t is_write);
#endif
int fetch_inst_slow(struct vm64_ctx *v, uint64_t pc, uint32_t *ir_out, uint32_t *ilen_out);
void raise_s_trap(struct vm64_ctx *v, uint64_t cause, uint64_t tval);

uint64_t mmio_read(struct vm64_ctx *v, uint64_t addr, uint32_t size);
void mmio_write(struct vm64_ctx *v, uint64_t addr, uint64_t val, uint32_t size);
void handle_sbi(struct vm64_ctx *v);

uint32_t expand_rvc(uint16_t c);
int exec_fp_fast(struct vm64_ctx *v, uint32_t ir);
int exec_fp_op(struct vm64_ctx *v, uint32_t ir);
uint64_t exec_m64(uint32_t f3, uint64_t a, uint64_t b);
int exec_m32(uint32_t f3, uint32_t a, uint32_t b, uint32_t *out);
int exec_amo(struct vm64_ctx *v, uint32_t ir);
int exec_system(struct vm64_ctx *v, uint32_t ir, uint64_t next_pc, uint64_t cur_cycle);
int exec_load_fp(struct vm64_ctx *v, uint32_t ir, uint64_t pc);
int exec_store_fp(struct vm64_ctx *v, uint32_t ir, uint64_t pc);
void handle_fence_op(struct vm64_ctx *v, uint32_t f3);

int try_fast_mem(struct vm64_ctx *v, uint32_t plo);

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

void smp_wb_flush_all(struct vm64_ctx *v);

void tlb_flush(struct vm64_ctx *v);

void l2_store_victim(struct vm64_ctx *v, uint32_t old_ofs, uint8_t *line);

int l2_fetch_line(struct vm64_ctx *v, uint32_t new_ofs, uint8_t *line);

void l2_store_clean(struct vm64_ctx *v, uint32_t old_ofs, uint8_t *line);

static inline void l2_inv(struct vm64_ctx *v, uint32_t line_ofs)
{
    uint32_t idx = (line_ofs >> CACHE_LINE_SHIFT) & L2_MASK;
    uint32_t tag = line_ofs >> L2_TAG_SHIFT;
    if ((v->l2_tags[idx] & (CACHE_TAG_VALID | CACHE_TAG_MASK)) == (CACHE_TAG_VALID | tag))
        v->l2_tags[idx] = 0U;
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

void pl2_store_clean(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *src);

int pl2_lookup_solo(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *dst);


void pl2_store_clean_smp(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *src);

int pl2_lookup_smp(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *dst);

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


static inline int smp_peer_has_m(struct vm64_ctx *v, uint32_t line_ofs)
{
    uint32_t other = v->hart_id ^ 1U;
    uint32_t bit = (line_ofs >> CACHE_LINE_SHIFT) & MVPU64_MBM_MASK;
    return (v->vlm_locks->m_bm[other][bit >> 5] & (1U << (bit & 31U))) != 0U;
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
    pl2_flush_line(v, line_ofs);
    smp_inv_i_line(v, ofs);
}

uint8_t *cache_lookup(struct vm64_ctx *v, uint32_t ofs, int is_write);


static inline uint8_t ram_ld1(struct vm64_ctx *v, uint32_t ofs) { return (uint8_t)ram_ld_n(v, ofs, 1U); }
static inline uint16_t ram_ld2(struct vm64_ctx *v, uint32_t ofs) { return (uint16_t)ram_ld_n(v, ofs, 2U); }
static inline uint32_t ram_ld4(struct vm64_ctx *v, uint32_t ofs) { return (uint32_t)ram_ld_n(v, ofs, 4U); }
static inline uint64_t ram_ld8(struct vm64_ctx *v, uint32_t ofs) { return ram_ld_n(v, ofs, 8U); }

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

int sv39_translate(struct vm64_ctx *v, uint64_t va, int access, uint64_t *pa_out);

int vmem_read(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t *out);

int vmem_write(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t val);

#endif
