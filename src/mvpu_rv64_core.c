#include "mvpu_rv64_internal.h"

#ifdef HOST_SIM
#ifdef HOST_JIT_SIM
static uint32_t g_host_jit_hot[MVPU64_MAX_HARTS][MVPU64_JIT_HOT_N];
static uint32_t g_host_imem_tags[MVPU64_MAX_HARTS][MVPU64_JIT_IMEM_META_WORDS];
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
static struct sram_state_blk g_host_sram_state[MVPU64_MAX_HARTS];
uint32_t g_host_l2_tags[L2_LINES];
uint8_t g_host_l2_data[L2_LINES * CACHE_LINE_SIZE];
static uint32_t g_host_pl2_tags[MVPU64_MAX_HARTS][SMP_PL2_LINES];
static uint8_t g_host_pl2_data[MVPU64_MAX_HARTS][SMP_PL2_LINES * CACHE_LINE_SIZE];
static uint32_t g_host_smp_dc_tags[MVPU64_MAX_HARTS][SMP_DC_LINES];
static uint16_t g_host_smp_dc_rev[MVPU64_MAX_HARTS][SMP_DC_LINES];
static uint16_t g_host_smp_dc_rev_dw[MVPU64_MAX_HARTS][SMP_DC_LINES];
static uint8_t g_host_smp_dc_lru[MVPU64_MAX_HARTS][SMP_DC_SETS];
static uint8_t g_host_smp_dc_data[MVPU64_MAX_HARTS][SMP_DC_LINES * CACHE_LINE_SIZE];
pthread_mutex_t g_host_amo_mtx = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t g_host_dev_mtx = PTHREAD_MUTEX_INITIALIZER;
void mvpu_rv64_host_dev_lock(void) { pthread_mutex_lock(&g_host_dev_mtx); }
void mvpu_rv64_host_dev_unlock(void) { pthread_mutex_unlock(&g_host_dev_mtx); }
#endif

_Static_assert(offsetof(struct mvpu_virtio_blk_state, last_avail_idx) ==
    offsetof(struct mvpu_virtio_blk_state, queue_desc_lo) + 24U, "vblk qwords");
_Static_assert(offsetof(struct mvpu_virtio_vq, last_avail_idx) ==
    offsetof(struct mvpu_virtio_vq, desc_lo) + 24U, "vnet qwords");
_Static_assert(offsetof(struct mvpu_rv64_ctrl, memchr_pc) ==
    offsetof(struct mvpu_rv64_ctrl, memset_pc) + 40U, "ctrl fmem pcs");
_Static_assert(offsetof(struct mvpu_rv64_ctrl, tlb_misses) ==
    offsetof(struct mvpu_rv64_ctrl, cache_hits) + 16U, "ctrl stats layout");
_Static_assert(offsetof(struct vm64_ctx, tlb_misses) ==
    offsetof(struct vm64_ctx, hits) + 16U, "ctx stats layout");
#ifndef HOST_SIM
_Static_assert(sizeof(struct sv39_tlb_entry) == 16U, "tlb_entry 16B");
_Static_assert(sizeof(struct vl_entry) == 16U, "vl_entry 16B");
_Static_assert(SRAM_VL_DW == SRAM_VL_DR + VL_SIZE * sizeof(struct vl_entry), "vl_dw contig");
_Static_assert(SRAM_VL_PC == SRAM_VL_DW + VL_SIZE * sizeof(struct vl_entry), "vl_pc contig");
_Static_assert(SRAM_REV_DW == SRAM_REV_DR + CACHE_NUM_SETS * 4U, "rev_dw contig");
_Static_assert(SRAM_REV_PC == SRAM_REV_DW + CACHE_NUM_SETS * 4U, "rev_pc contig");
#endif

static COLD_FN void fill_u32(volatile uint32_t *p, uint32_t n, uint32_t val)
{
    for (uint32_t i = 0; i < n; i++)
        p[i] = val;
}

static COLD_FN void copy_u32(uint32_t *dst, const uint32_t *src, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        dst[i] = src[i];
}

static COLD_FN void load_pl2_mbm(struct vm64_ctx *v, uint32_t hid)
{
    v->npl2_dirty = v->vlm_locks ? v->vlm_locks->npl2_dirty[hid] : 0U;
    if (v->npl2_dirty > PL2_DIRTY_MAX) v->npl2_dirty = PL2_DIRTY_MAX;
    v->m_bm_any = 0U;
    for (uint32_t i = 0; i < MVPU64_MBM_WORDS; i++) {
        uint32_t mw = v->vlm_locks ? v->vlm_locks->m_bm[hid][i] : 0U;
        v->my_m_bm[i] = mw;
        if (mw) v->m_bm_any = 1U;
    }
}

#ifndef HOST_SIM
static COLD_FN void zero_stride4(uint32_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        p[i * 4U] = 0U;
}
#endif

static COLD_FN int gpa_to_ofs(uint32_t lo, uint32_t hi, uint32_t len, uint32_t ram_size, uint32_t *out)
{
    if (hi || lo < (uint32_t)MVPU64_RAM_BASE)
        return 0;
    uint32_t rel = lo - (uint32_t)MVPU64_RAM_BASE;
    if (len > ram_size || rel > ram_size - len)
        return 0;
    *out = rel;
    return 1;
}

static COLD_FN void l2_wb_idx(struct vm64_ctx *v, uint32_t idx, uint32_t cur)
{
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

static COLD_FN void l2_wb_ofs_range(struct vm64_ctx *v, uint32_t rel, uint32_t len)
{
    uint32_t base = rel & ~CACHE_LINE_MASK;
    uint32_t end = (rel + len + CACHE_LINE_MASK) & ~CACHE_LINE_MASK;
    for (uint32_t ofs = base; ofs < end; ofs += CACHE_LINE_SIZE) {
        uint32_t idx = (ofs >> CACHE_LINE_SHIFT) & L2_MASK;
        uint32_t want = CACHE_TAG_VALID | CACHE_TAG_DIRTY | (ofs >> L2_TAG_SHIFT);
        if (v->l2_tags[idx] == want)
            l2_wb_idx(v, idx, want);
    }
}

static COLD_FN void l2_scrub_quad(struct vm64_ctx *v, uint32_t q)
{
    uint32_t base = (q & 3U) << 12;
    for (uint32_t idx = base; idx < base + 4096U; idx++) {
        uint32_t cur = v->l2_tags[idx];
        if ((cur & (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) == (CACHE_TAG_VALID | CACHE_TAG_DIRTY))
            l2_wb_idx(v, idx, cur);
    }
}

static COLD_FN const uint8_t *l2_or_ram(struct vm64_ctx *v, uint32_t ofs)
{
    uint32_t idx = (ofs >> CACHE_LINE_SHIFT) & L2_MASK;
    if ((v->l2_tags[idx] & (CACHE_TAG_VALID | CACHE_TAG_MASK)) ==
        (CACHE_TAG_VALID | (ofs >> L2_TAG_SHIFT)))
        return v->l2_data + (idx << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK);
    return v->ram + ofs;
}

static COLD_FN int l2_wb_virtq(struct vm64_ctx *v, uint32_t ready, uint32_t qnum,
    const uint32_t *qw, int flush_wr_full)
{
    if (!ready || !qnum || qnum > 128U)
        return 1;
    uint32_t rsz[3] = { qnum * 16U, 6U + qnum * 2U, 6U + qnum * 8U };
    uint32_t rofs[3];
    uint32_t rsz_ram = v->ram_size;
    for (uint32_t i = 0; i < 3U; i++) {
        if (!gpa_to_ofs(qw[i * 2U], qw[i * 2U + 1U], rsz[i], rsz_ram, &rofs[i]))
            return 0;
        l2_wb_ofs_range(v, rofs[i], rsz[i]);
    }
    if ((rofs[0] & 15U) || (rofs[1] & 1U))
        return 0;

    uint16_t avail_idx = *(const uint16_t *)l2_or_ram(v, rofs[1] + 2U);
    uint16_t cur = (uint16_t)qw[6];
    if ((uint16_t)(avail_idx - cur) > qnum)
        return 0;

    uint32_t wr_descs = 0U;
    while (cur != avail_idx) {
        uint16_t idx = *(const uint16_t *)l2_or_ram(v, rofs[1] + 4U + ((uint32_t)cur % qnum) * 2U);
        cur++;
        for (uint32_t guard = 0U; idx < qnum; ) {
            if (++guard > (flush_wr_full ? 1U : 64U))
                return 0;
            const uint32_t *d = (const uint32_t *)l2_or_ram(v, rofs[0] + (uint32_t)idx * 16U);
            uint32_t len = d[2], fn = d[3], flags = fn & 0xffffU;
            if (flags & 4U)
                return 0;
            if (len) {
                uint32_t ofs;
                if (!gpa_to_ofs(d[0], d[1], len, rsz_ram, &ofs))
                    return 0;
                if (!(flags & 2U) || flush_wr_full) {
                    l2_wb_ofs_range(v, ofs, len);
                } else {
                    if (++wr_descs > 50U)
                        return 0;
                    if (ofs & CACHE_LINE_MASK)
                        l2_wb_ofs_range(v, ofs, 1U);
                    if ((ofs + len) & CACHE_LINE_MASK)
                        l2_wb_ofs_range(v, ofs + len - 1U, 1U);
                }
            }
            if (!(flags & 1U))
                break;
            idx = (uint16_t)(fn >> 16);
        }
    }
    return 1;
}

#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
static COLD_FN void jit_sample_hot(struct vm64_ctx *v, uint32_t val)
{
    if ((v->jit_sample_cnt++ & 7U) == 0U && v->jit_hot_idx < MVPU64_JIT_HOT_N) {
#ifndef HOST_SIM
        uint32_t *hbuf = (uint32_t *)(uintptr_t)SRAM_JIT_HOT_CNT;
#else
        uint32_t *hbuf = g_host_jit_hot[v->hart_id];
#endif
        hbuf[v->jit_hot_idx++] = val;
    }
}

COLD_FN
static uint32_t jit_recover_miss(struct vm64_ctx *v, uint32_t miss_ra
#ifdef HOST_SIM
    , const uint32_t *miss_rc
#endif
)
{
#ifndef HOST_SIM
    const struct mvpu_jit_miss_ent *tbl = (const struct mvpu_jit_miss_ent *)(uintptr_t)v->ctrl->jit_miss_iova;
    uint32_t n = v->ctrl->jit_miss_n;
    const uint32_t *itags = (const uint32_t *)(uintptr_t)SRAM_JIT_IMEM_TAGS;
    const uint32_t *fctx = (const uint32_t *)(uintptr_t)SRAM_JIT_CTX;
    uint32_t miss_rc[6] = { fctx[32], fctx[33], fctx[34], fctx[35], fctx[37], fctx[38] };
#else
    const struct mvpu_jit_miss_ent *tbl = g_host_jit.misses;
    uint32_t n = g_host_jit.nmisses;
    const uint32_t *itags = g_host_imem_tags[v->hart_id];
#endif
    uint32_t key;
    if (miss_ra < MVPU64_JIT_WARM_BASE) {
        key = (miss_ra - MVPU64_JIT_PAGE_BASE) + MVPU64_JIT_PAGE_SIZE;
    } else {
        uint32_t slot = (miss_ra - MVPU64_JIT_WARM_BASE) >> MVPU64_JIT_PAGE_SHIFT;
        const uint16_t *s2p = (const uint16_t *)((const uint8_t *)itags + MVPU64_JIT_SLOT2PG_OFF);
        uint32_t page_id = (slot < MVPU64_JIT_WARM_SLOTS) ? (uint32_t)s2p[slot] : 0U;
        key = (page_id << MVPU64_JIT_PAGE_SHIFT) | (miss_ra & (MVPU64_JIT_PAGE_SIZE - 1U));
    }
    uint32_t lo = 0U, hi = n;
    while (lo < hi) {
        uint32_t mid = (lo + hi) >> 1;
        uint32_t mo = tbl[mid].pool_off;
        if (mo < key) lo = mid + 1U;
        else if (mo > key) hi = mid;
        else {
            struct mvpu_rv64_cpu *c = SRAM_CPU(v);
            uint16_t info = tbl[mid].info;
            uint32_t rc0 = (info >> 6) & 31U;
            uint32_t rc1 = (info >> 11) & 31U;
            uint32_t rc2 = tbl[mid].pad & 31U;
            if (rc0)
                c->x[rc0] = (uint64_t)miss_rc[0] | ((uint64_t)miss_rc[1] << 32);
            if (rc1)
                c->x[rc1] = (uint64_t)miss_rc[2] | ((uint64_t)miss_rc[3] << 32);
            if (rc2)
                c->x[rc2] = (uint64_t)miss_rc[4] | ((uint64_t)miss_rc[5] << 32);
            uint32_t plo = tbl[mid].pc_lo;
            if (plo >= 0x80000000U)
                c->pc = 0xffffffff00000000ULL | (uint64_t)plo;
            else
                c->pc = (c->pc & ~0xfffULL) | (uint64_t)(plo & 0xfffU);
            return info & 0x3fU;
        }
    }
    return 0U;
}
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
        if (v->smp_mode && v->vlm_locks && smp_wfi_wait(v))
            return 0U;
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
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
    int skip_jit_once = 0;
#endif
#ifndef HOST_SIM
    uint32_t *fctx = (uint32_t *)(uintptr_t)SRAM_JIT_CTX;
    fctx[1] = v->fmem_max;
    fctx[10] = v->smp_mode;
    fctx[11] = MVPU64_JIT_BASE + MVPU64_JIT_DISPATCH_CALL_OFF;
    fctx[16] = v->ram_size;
    fctx[17] = v->cache_set_mask;
    fctx[26] = (v->ctrl->vlm_l2_base) ? VLM_JIT_POOL_BASE : v->ctrl->jit_pool_iova;
    fctx[27] = v->memcmp_pc;
    fctx[28] = v->memchr_pc;
    fctx[29] = (uint32_t)(uintptr_t)v;
    fctx[30] = (uint32_t)(uintptr_t)&mvpu_jit_vl_refill;
    fctx[31] = v->vl_cur_gen;
    fctx[40] = 0U;
#endif
    for (; rem > 0U; rem--) {
        if ((rem & 4095U) == 0U && v->smp_mode) {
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
                    uint32_t to_sync = rem & 4095U;
                    if (to_sync == 0U) to_sync = 4096U;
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
                fctx[21] = (v->smp_mode && v->vlm_locks) ? (uint32_t)(uintptr_t)&v->vlm_locks->wb_req[v->hart_id] : 0U;
                fctx[22] = (v->smp_mode && v->vlm_locks) ? (uint32_t)(uintptr_t)&v->vlm_locks->inv_head[v->hart_id ^ 1U] : 0U;
                fctx[23] = v->peer_inv_tail;
                fctx[24] = v->ctrl->rfence_gen;
                fctx[25] = (v->smp_mode && v->vlm_locks) ? (uint32_t)(uintptr_t)&v->vlm_locks->rfence_gen : 0U;
                uint32_t fraw = mvpu_fast_interp(vl_gen, frem, l0_pc_ptr,
                    l0_pc_lo, l0_pc_hi, v->jit_enable);
                vl_sync_gen(v);
                vl_gen = v->vl_cur_gen;
                v->jit_hot_idx = fctx[7];
                uint32_t f_jhits = fctx[8];
                if (f_jhits) {
                    v->jit_hits += f_jhits;
                    v->jit_instrs += fctx[9];
                    v->pc_slow += fctx[9];
                }
                if (fctx[19]) {
                    v->hits += fctx[19];
                    v->tlb_hits += fctx[19];
                }
                uint32_t fjit = fraw >> 31;
                uint32_t fdone = fraw & 0x7fffffffU;
                uint32_t f_miss_ra = fctx[36];
                if (fdone) {
                    l0_pc_lo = fctx[4];
                    l0_pc_hi = fctx[5];
                    l0_pc_ptr = (const uint8_t *)(uintptr_t)fctx[6];
                }
#else
                uint32_t dj_hits = 0U, dj_instrs = 0U, fl1_hits = 0U;
                uint32_t f_miss[7] = { 0U, 0U, 0U, 0U, 0U, 0U, 0U };
                uint32_t fraw = mvpu_fast_sim_exec(&g_host_jit, c, v->vl_dr, v->vl_dw, v->vl_pc,
                    (uint32_t)sizeof(struct vl_entry), (uint32_t)offsetof(struct vl_entry, ptr),
                    v->cdata, CACHE_NUM_SETS * 2U * CACHE_LINE_SIZE,
                    v->smp_dc_data, SMP_DC_LINES * CACHE_LINE_SIZE,
                    v->smp_mode, vl_gen, frem, &l0_pc_ptr, &l0_pc_lo, &l0_pc_hi,
                    v->fmem_min, v->fmem_max, v->jit_text_hi, v->smode_fast, v->jit_enable,
                    g_host_jit_hot[v->hart_id], &v->jit_hot_idx, &dj_hits, &dj_instrs,
                    v->tlb, v->tags, v->lru, v->rev_dr, v->rev_dw, v->rev_pc,
                    v->smp_dc_tags, v->smp_dc_rev, v->smp_dc_rev_dw, v->smp_dc_lru,
                    v->tlb_gen, v->ram_size, v->cache_set_mask, v->dc_gen, &fl1_hits, f_miss,
                    v->smp_mode ? (void *)v->vlm_locks : NULL, v->hart_id, v->peer_inv_tail, v->ctrl->rfence_gen,
                    g_host_imem_tags[v->hart_id], v->ctrl->vlm_l2_base ? 1U : 0U);
                uint32_t f_jhits = dj_hits;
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
                uint32_t f_miss_ra = f_miss[6];
                uint32_t *f_miss_rc = f_miss;
#endif
                if (f_miss_ra) {
#ifndef HOST_SIM
                    uint32_t mdone = jit_recover_miss(v, f_miss_ra);
#else
                    uint32_t mdone = jit_recover_miss(v, f_miss_ra, f_miss_rc);
#endif
                    if (mdone) {
                        if (!f_jhits) v->jit_hits++;
                        v->jit_instrs += mdone;
                        v->pc_slow += mdone;
                        fdone += mdone;
                    }
                    pc = c->pc;
                    l0_pc_hi = 0x0000deadU;
                    l0_clear_all(v);
                    CLEAR_L0_SP();
                    if (fdone >= rem) {
                        rem = 0U;
                        goto out;
                    }
                    rem -= fdone;
                    skip_jit_once = 1;
                    rem++;
                    continue;
                }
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
                    if ((v->smp_mode && (rem & 4095U) == 0U) ||
                        pco > 0xfcU || (uint32_t)(pc >> 32) != l0_pc_hi) {
                        rem++;
                        continue;
                    }
                }
            }
#endif
            const uint8_t *p = l0_pc_ptr + pco;
            uint16_t h0 = *(const uint16_t *)p;
            if ((h0 & 3U) != 3U) {
                ir = h0;
                ilen = 2U;
            } else {
                uint16_t h1 = *(const uint16_t *)(p + 2);
                ir = (uint32_t)h0 | ((uint32_t)h1 << 16);
                ilen = 4U;
            }
        } else {
            if ((uint32_t)(pc >> 32) == 0xffffffffU && v->smode_fast) {
                uint32_t plo = (uint32_t)pc;
                if (((plo >= v->fmem_min && plo <= v->fmem_max) ||
                    plo == v->memcmp_pc || plo == v->memchr_pc) && try_fast_mem(v, plo)) {
                    pc = c->pc;
                    l0_pc_lo = (uint32_t)v->l0_pc_base;
                    l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                    l0_pc_ptr = v->l0_pc_ptr;
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
                    if (v->jit_enable && (uint32_t)(pc >> 32) == 0xffffffffU) {
                        uint32_t rlo = (uint32_t)pc;
                        uint32_t ridx = (((rlo >> 1) ^ (rlo >> 12)) & MVPU64_JIT_SET_MASK) << 1;
#ifndef HOST_SIM
                        struct mvpu_jit_slot *jtbl = (struct mvpu_jit_slot *)(uintptr_t)SRAM_JIT_TABLE;
#else
                        struct mvpu_jit_slot *jtbl = g_host_jit.table;
#endif
                        if ((jtbl[ridx].pc_lo == rlo && jtbl[ridx].entry) ||
                            (jtbl[ridx + 1U].pc_lo == rlo && jtbl[ridx + 1U].entry)) {
                            l0_pc_hi = 0x0000deadU;
                        } else if (rlo >= 0x80001000U && rlo < v->jit_text_hi) {
                            jit_sample_hot(v, rlo);
                        }
                    }
#endif
                    vl_gen = v->vl_cur_gen;
                    CLEAR_L0_SP();
                    continue;
                }
            }
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
            if (skip_jit_once) {
                skip_jit_once = 0;
            } else if (v->jit_enable && rem >= 48U && v->use_cache) {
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
                    uint32_t jidx = (((jkey >> 1) ^ (jkey >> 12)) & MVPU64_JIT_SET_MASK) << 1;
#ifndef HOST_SIM
                    __asm__("" : "+r"(jidx));
                    struct mvpu_jit_slot *jtbl = (struct mvpu_jit_slot *)(uintptr_t)SRAM_JIT_TABLE;
#else
                    struct mvpu_jit_slot *jtbl = g_host_jit.table;
#endif
                    struct mvpu_jit_slot *js = &jtbl[jidx];
                    if (js->pc_lo != jkey || !js->entry)
                        js = &jtbl[jidx + 1U];
                    if (js->pc_lo == jkey && js->entry) {
                        uint32_t jrem = rem;
                        if (jkey < 0x80000000U)
                            c->pc = pc;
                        if (v->smp_mode) {
                            if (v->vlm_locks && v->vlm_locks->wb_req[v->hart_id])
                                smp_wb_service_req(v);
                            smp_pub_flush(v);
                            smp_amo_release(v);
                            if (jrem > 4096U) jrem = 4096U;
                        }
#ifndef HOST_SIM
                        fctx[15] = v->tlb_gen;
                        fctx[18] = v->dc_gen;
                        fctx[19] = 0U;
                        fctx[36] = 0U;
                        uint32_t ran = mvpu_jit_tramp(v->vl_cur_gen, jrem, js->entry);
                        vl_sync_gen(v);
                        vl_gen = v->vl_cur_gen;
                        if (fctx[19]) {
                            v->hits += fctx[19];
                            v->tlb_hits += fctx[19];
                        }
                        uint32_t j_miss_ra = fctx[36];
#else
                        uint32_t j_miss[7] = { 0U, 0U, 0U, 0U, 0U, 0U, 0U };
                        uint32_t jl1_hits = 0U;
                        uint32_t ran = mvpu_jit_sim_exec(&g_host_jit, c, v->vl_dr, v->vl_dw, v->vl_pc,
                            (uint32_t)sizeof(struct vl_entry), (uint32_t)offsetof(struct vl_entry, ptr),
                            v->cdata, CACHE_NUM_SETS * 2U * CACHE_LINE_SIZE,
                            v->smp_dc_data, SMP_DC_LINES * CACHE_LINE_SIZE,
                            v->smp_mode, v->vl_cur_gen, jrem, js->entry, j_miss,
                            g_host_imem_tags[v->hart_id], v->ctrl->vlm_l2_base ? 1U : 0U,
                            v->tlb, v->tags, v->lru, v->rev_dr, v->rev_dw,
                            v->smp_dc_tags, v->smp_dc_rev, v->smp_dc_rev_dw, v->smp_dc_lru,
                            v->tlb_gen, v->ram_size, v->cache_set_mask, v->dc_gen, &jl1_hits);
                        if (jl1_hits) {
                            v->hits += jl1_hits;
                            v->tlb_hits += jl1_hits;
                        }
                        uint32_t j_miss_ra = j_miss[6];
                        uint32_t *j_miss_rc = j_miss;
#endif
                        if (j_miss_ra) {
#ifndef HOST_SIM
                            ran += jit_recover_miss(v, j_miss_ra);
#else
                            ran += jit_recover_miss(v, j_miss_ra, j_miss_rc);
#endif
                            skip_jit_once = 1;
                        }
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
                        if (j_miss_ra) {
                            pc = c->pc;
                            skip_jit_once = 0;
                        } else {
                            jkey |= 1U;
                            goto sample_jit_pc;
                        }
                    } else {
                    sample_jit_pc:
                        jit_sample_hot(v, jkey);
                    }
                }
            }
#endif
#ifdef HOST_SIM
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
#endif
            uint32_t fir = 0U, filen = 4U;
            v->pc_slow++;
            int ferr = fetch_inst_slow(v, pc, &fir, &filen);
            if (ferr) {
                uint64_t tval = (ferr & 0x100) ? (pc + 2ULL) : pc;
                c->pc = pc;
                raise_s_trap(v, (uint64_t)(ferr & 0xff), tval);
                pc = c->pc;
                goto sync_cont;
            }
            l0_pc_lo = (uint32_t)v->l0_pc_base;
            l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
            l0_pc_ptr = v->l0_pc_ptr;
            vl_gen = v->vl_cur_gen;
            CLEAR_L0_SP();
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
            if (c->priv == 0U && v->jit_enable) {
                uint32_t pvidx = ((uint32_t)pc >> 8) & VL_MASK;
                __asm__("" : "+r"(pvidx));
                struct vl_entry *pe = &VL_PC_TBL(v)[pvidx];
                if (vl_tag_match(pe->tag0, pc, vl_gen))
                    jit_sample_hot(v, pe->pad | ((uint32_t)pc & 0xffU));
            }
#endif
            ir = fir;
            ilen = filen;
        }
#ifdef HOST_SIM
    decoded_ir:;
#endif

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
                        if (rs2 == 0U) {
                            if (rd == 0U) goto trap_illegal;
                            pc = x[rd] & ~1ULL;
                            continue;
                        }
                        if (rd) x[rd] = x[rs2];
                        pc += 2ULL;
                        continue;
                    }
                    if (rs2 == 0U) {
                        if (rd == 0U) {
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
                        uint64_t tgt = x[rd] & ~1ULL;
                        x[1] = pc + 2ULL;
                        pc = tgt;
                        continue;
                    }
                    if (rd) x[rd] += x[rs2];
                    pc += 2ULL;
                    continue;
                }
                if (cf3 == 7U) {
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
                if (cf3 == 3U) {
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
                if (cf3 == 0U) {
                    uint32_t sh = rs2 | (((h >> 12) & 1U) << 5);
                    if (rd) x[rd] <<= sh;
                    pc += 2ULL;
                    continue;
                }
                if (cf3 == 6U) {
                    uint32_t imm = (((h >> 9) & 0xfU) << 2) | (((h >> 7) & 3U) << 6);
                    mem_va = x[2] + imm;
                    mem_val = x[rs2];
                    mem_sz = 4U;
                    goto do_store;
                }
                if (cf3 == 2U) {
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
                if (cf3 == 0U) {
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
                if (cf3 == 6U || cf3 == 7U) {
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
                if (cf3 == 2U) {
                    if (rd) x[rd] = (uint64_t)simm6;
                    pc += 2ULL;
                    continue;
                }
                if (cf3 == 3U) {
                    if (rd == 2U) {
                        uint32_t imm = (((h >> 6) & 1U) << 4) | (((h >> 2) & 1U) << 5) |
                            (((h >> 5) & 1U) << 6) | (((h >> 3) & 3U) << 7) | (((h >> 12) & 1U) << 9);
                        if (imm == 0U) goto trap_illegal;
                        if (imm & 0x200U) imm |= 0xfffffc00U;
                        x[2] += (uint64_t)(int64_t)(int32_t)imm;
                        pc += 2ULL;
                        continue;
                    }
                    if (imm6 == 0U) goto trap_illegal;
                    if (rd) x[rd] = (uint64_t)(int64_t)(simm6 << 12);
                    pc += 2ULL;
                    continue;
                }
                if (cf3 == 5U) {
                    uint32_t imm = (((h >> 3) & 7U) << 1) | (((h >> 11) & 1U) << 4) |
                        (((h >> 2) & 1U) << 5) | (((h >> 7) & 1U) << 6) | (((h >> 6) & 1U) << 7) |
                        (((h >> 9) & 3U) << 8) | (((h >> 8) & 1U) << 10) | (((h >> 12) & 1U) << 11);
                    if (imm & 0x800U)
                        imm |= 0xfffff000U;
                    if (v->jit_enable) l0_pc_hi = 0x0000deadU;
                    pc += (uint64_t)(int64_t)(int32_t)imm;
                    continue;
                }
                if (rd) x[rd] = (uint64_t)(int64_t)(int32_t)((uint32_t)x[rd] + (uint32_t)simm6);
                pc += 2ULL;
                continue;
            } else {
                uint32_t rd_p = 8U + ((h >> 2) & 7U);
                uint32_t rs1_p = 8U + ((h >> 7) & 7U);
                if (cf3 == 3U) {
                    uint32_t imm = (((h >> 10) & 7U) << 3) | (((h >> 5) & 3U) << 6);
                    mem_va = x[rs1_p] + imm;
                    mem_rd = rd_p;
                    goto do_ld64;
                }
                if (cf3 == 2U) {
                    uint32_t imm = (((h >> 6) & 1U) << 2) | (((h >> 10) & 7U) << 3) | (((h >> 5) & 1U) << 6);
                    mem_va = x[rs1_p] + imm;
                    mem_rd = rd_p;
                    mem_f3 = 2U;
                    mem_sz = 4U;
                    goto do_load;
                }
                if (cf3 == 7U) {
                    uint32_t imm = (((h >> 10) & 7U) << 3) | (((h >> 5) & 3U) << 6);
                    mem_va = x[rs1_p] + imm;
                    mem_val = x[rd_p];
                    mem_f3 = 0U;
                    goto do_sd64;
                }
                if (cf3 == 6U) {
                    uint32_t imm = (((h >> 6) & 1U) << 2) | (((h >> 10) & 7U) << 3) | (((h >> 5) & 1U) << 6);
                    mem_va = x[rs1_p] + imm;
                    mem_val = x[rd_p];
                    mem_sz = 4U;
                    goto do_store;
                }
                if (cf3 == 0U) {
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
        case 0x37U:
            if (rd) x[rd] = (uint64_t)(int64_t)(int32_t)(ir & 0xfffff000U);
            break;
        case 0x17U:
            if (rd) x[rd] = pc + (uint64_t)(int64_t)(int32_t)(ir & 0xfffff000U);
            break;
        case 0x6fU: {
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
        case 0x67U: {
            int64_t imm = (int64_t)((int32_t)ir >> 20);
            uint64_t tgt = (x[rs1] + (uint64_t)imm) & ~1ULL;
            if (rd) x[rd] = pc + ilen;
            pc = tgt;
            continue;
        }
        case 0x63U: {
            if ((f3 & 6U) == 2U) goto trap_illegal;
            uint32_t b11 = ((ir >> 7) & 1U) << 11;
            int32_t imm = (int32_t)(((ir & 0xf00U) >> 7) | ((ir & 0x7e000000U) >> 20) |
                b11 | ((ir >> 31) << 12));
            if (imm & 0x1000) imm |= (int32_t)0xffffe000U;
            uint64_t a = x[rs1], b = x[rs2];
            int take = (f3 < 2U) ? (a == b) :
                ((f3 & 2U) ? (a < b) : ((int64_t)a < (int64_t)b));
            if (f3 & 1U) take = !take;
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
            if (vl_tag_match(e->tag0, mem_va, vl_gen) && loff <= CACHE_LINE_SIZE - 8U) {
                uint64_t val = mvpu_load_bytes(e->ptr + loff, 8U);
                if (mem_rd) x[mem_rd] = val;
                pc += 2ULL;
                continue;
            }
            mem_f3 = 3U;
            mem_sz = 8U;
            goto do_load_slow;
        }
#endif
        case 0x03U:
            mem_va = x[rs1] + (uint64_t)(int64_t)((int32_t)ir >> 20);
            mem_rd = rd;
            mem_f3 = f3;
            mem_sz = 1U << (f3 & 3U);
#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
        do_load:
#endif
        {
            uint64_t val;
#ifdef HOST_SIM
            uint32_t loff = (uint32_t)mem_va & 0xffU;
            uint32_t vidx = ((uint32_t)mem_va >> 8) & VL_MASK;
            __asm__("" : "+r"(vidx));
            struct vl_entry *e = &VL_DR_TBL(v)[vidx];
            if (vl_tag_match(e->tag0, mem_va, vl_gen) &&
                loff <= CACHE_LINE_SIZE - mem_sz) {
                val = mvpu_load_bytes(e->ptr + loff, mem_sz);
            } else {
#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
            do_load_slow:
#endif
                {
                    uint64_t sval;
                    int err = vmem_read_slow(v, mem_va, mem_sz, &sval);
                    if (err) {
                        c->pc = pc;
                        raise_s_trap(v, (uint64_t)err, mem_va);
                        pc = c->pc;
                        goto sync_cont;
                    }
                    l0_pc_lo = (uint32_t)v->l0_pc_base;
                    l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
                    l0_pc_ptr = v->l0_pc_ptr;
                    vl_gen = v->vl_cur_gen;
                    CLEAR_L0_SP();
                    val = sval;
                }
            }
#else
            int err = vmem_read(v, mem_va, mem_sz, &val);
            if (err) {
                c->pc = pc;
                raise_s_trap(v, (uint64_t)err, mem_va);
                pc = c->pc;
                goto sync_cont;
            }
#endif
            if (mem_f3 == 0U) val = (uint64_t)(int64_t)(int8_t)val;
            else if (mem_f3 == 1U) val = (uint64_t)(int64_t)(int16_t)val;
            else if (mem_f3 == 2U) val = (uint64_t)(int64_t)(int32_t)val;
            if (mem_rd) x[mem_rd] = val;
#ifndef HOST_SIM
            goto sync_next;
#else
            break;
#endif
        }
        case 0x07U:
            if (exec_load_fp(v, ir, pc)) {
                pc = c->pc;
                goto sync_cont;
            }
            goto sync_next;
#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
        do_sd64: {
            uint32_t soff = (uint32_t)mem_va & 0xffU;
            uint32_t vidx = ((uint32_t)mem_va >> 8) & VL_MASK;
            __asm__("" : "+r"(vidx));
            struct vl_entry *e = &VL_DW_TBL(v)[vidx];
            if (vl_tag_match(e->tag0, mem_va, vl_gen) && soff <= CACHE_LINE_SIZE - 8U) {
                mvpu_store_bytes(e->ptr + soff, 8U, mem_val);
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
        case 0x23U: {
            int32_t imm = (((int32_t)ir >> 20) & ~0x1f) | (int32_t)((ir >> 7) & 0x1fU);
            mem_va = x[rs1] + (uint64_t)(int64_t)imm;
            mem_val = x[rs2];
            mem_sz = 1U << (f3 & 3U);
#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
        do_store:
#endif
        {
#ifdef HOST_SIM
            uint32_t soff = (uint32_t)mem_va & 0xffU;
            uint32_t vidx = ((uint32_t)mem_va >> 8) & VL_MASK;
            __asm__("" : "+r"(vidx));
            struct vl_entry *e = &VL_DW_TBL(v)[vidx];
            if (vl_tag_match(e->tag0, mem_va, vl_gen) &&
                soff <= CACHE_LINE_SIZE - mem_sz) {
                mvpu_store_bytes(e->ptr + soff, mem_sz, mem_val);
            } else {
#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
            do_store_slow:
#endif
                {
                    int err = vmem_write_slow(v, mem_va, mem_sz, mem_val);
                    if (err) {
                        c->pc = pc;
                        raise_s_trap(v, (uint64_t)err, mem_va);
                        pc = c->pc;
                        goto sync_cont;
                    }
                    if (v->exit_code != MVPU64_EXIT_BUDGET) {
                        pc += ilen;
                        rem--;
                        goto out;
                    }
                    goto sync_next;
                }
            }
#else
            int err = vmem_write(v, mem_va, mem_sz, mem_val);
            if (err) {
                c->pc = pc;
                raise_s_trap(v, (uint64_t)err, mem_va);
                pc = c->pc;
                goto sync_cont;
            }
            if (v->exit_code != MVPU64_EXIT_BUDGET) {
                pc += ilen;
                rem--;
                goto out;
            }
            goto sync_next;
#endif
            break;
        }
        }
        case 0x27U:
            if (exec_store_fp(v, ir, pc)) {
                pc = c->pc;
                goto sync_cont;
            }
            goto sync_next;
        case 0x13U:
        case 0x33U: {
            uint64_t a = x[rs1], r = 0ULL;
            if (op == 0x33U && f7 == 1U) {
                r = exec_m64(f3, a, x[rs2]);
            } else {
                uint64_t b = (op == 0x13U) ? (uint64_t)(int64_t)((int32_t)ir >> 20) : x[rs2];
                int is_alt = (f7 & 0x20U) != 0U;
                switch (f3) {
                case 0: r = (op == 0x33U && is_alt) ? (a - b) : (a + b); break;
                case 1: r = a << (b & 0x3fU); break;
                case 2: r = ((int64_t)a < (int64_t)b) ? 1ULL : 0ULL; break;
                case 3: r = (a < b) ? 1ULL : 0ULL; break;
                case 4: r = a ^ b; break;
                case 5: r = is_alt ? (uint64_t)((int64_t)a >> (b & 0x3fU)) : (a >> (b & 0x3fU)); break;
                case 6: r = a | b; break;
                case 7: r = a & b; break;
                }
            }
            if (rd) x[rd] = r;
            break;
        }
        case 0x1bU:
        case 0x3bU: {
            uint32_t a = (uint32_t)x[rs1], r = 0U;
            if (op == 0x3bU && f7 == 1U) {
                if (exec_m32(f3, a, (uint32_t)x[rs2], &r))
                    goto trap_illegal;
            } else {
                uint32_t b = (op == 0x1bU) ? (uint32_t)((int32_t)ir >> 20) : (uint32_t)x[rs2];
                int is_alt = (f7 & 0x20U) != 0U;
                switch (f3) {
                case 0: r = (op == 0x3bU && is_alt) ? (a - b) : (a + b); break;
                case 1: r = a << (b & 0x1fU); break;
                case 5: r = is_alt ? (uint32_t)((int32_t)a >> (b & 0x1fU)) : (a >> (b & 0x1fU)); break;
                default: goto trap_illegal;
                }
            }
            if (rd) x[rd] = (uint64_t)(int64_t)(int32_t)r;
            break;
        }
        case 0x0fU:
            handle_fence_op(v, f3);
            if (f3 == 1U || v->smp_mode)
                goto sync_next;
            break;
        case 0x2fU:
            c->pc = pc;
            if (exec_amo(v, ir)) {
                pc = c->pc;
                goto sync_cont;
            }
            if (v->exit_code != MVPU64_EXIT_BUDGET) {
                pc += ilen;
                rem--;
                goto out;
            }
            goto sync_next;
        case 0x43U:
        case 0x47U:
        case 0x4bU:
        case 0x4fU:
        case 0x53U: {
            if (exec_fp_fast(v, ir))
                break;
#ifndef HOST_SIM
            v->ctrl->sbi_req_a0 = ir;
            v->ctrl->sbi_req_a1 = ilen;
            v->exit_code = MVPU64_EXIT_COLD_INSN;
            goto out;
#else
            int ferr2 = exec_fp_op(v, ir);
            if (ferr2) {
                c->pc = pc;
                raise_s_trap(v, (uint64_t)ferr2, ir);
                pc = c->pc;
                goto sync_cont;
            }
            break;
#endif
        }
        case 0x73U: {
            c->pc = pc;
            int sr = exec_system(v, ir, pc + ilen, c->cycle + (count - rem) + 1ULL);
            if (sr == 2) {
                pc = c->pc;
                rem--;
                goto out;
            }
            if (sr == 1) {
                pc = c->pc;
                goto sync_cont;
            }
            goto sync_next;
        }
        default:
        trap_illegal:
            c->pc = pc;
            raise_s_trap(v, 2ULL, ir);
            pc = c->pc;
        sync_cont:
            l0_pc_lo = (uint32_t)v->l0_pc_base;
            l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
            l0_pc_ptr = v->l0_pc_ptr;
            vl_gen = v->vl_cur_gen;
            CLEAR_L0_SP();
            continue;
        }
        pc += ilen;
        continue;
    sync_next:
        l0_pc_lo = (uint32_t)v->l0_pc_base;
        l0_pc_hi = (uint32_t)(v->l0_pc_base >> 32);
        l0_pc_ptr = v->l0_pc_ptr;
        vl_gen = v->vl_cur_gen;
        CLEAR_L0_SP();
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
    v.pl2_dirty_slots = v.vlm_locks ? (uint16_t *)v.vlm_locks->pl2_dirty_slots[hid] : NULL;
    if (ctrl->vlm_l2_flags & 256U) {
        ctrl->vlm_l2_flags &= ~(256U | 128U);
#ifndef HOST_SIM
        fill_u32((volatile uint32_t *)(uintptr_t)SRAM_SIMD_ARGS, 128U, 0U);
#endif
        v.ram_size = ctrl->ram_size;
        v.wbs = 0U;
        if (v.smp_guest) {
            v.smp_mode = 0U;
            v.ndirty = 0U;
            v.i_page_bm0 = 0U;
            v.i_page_bm1 = 0U;
            v.last_inv_line = 0xffffffffU;
            v.last_inv_dirty = 0U;
            v.my_inv_head = v.vlm_locks ? v.vlm_locks->inv_head[hid] : 0U;
            load_pl2_mbm(&v, hid);
            smp_wb_flush_all(&v);
            if (v.vlm_locks) v.vlm_locks->npl2_dirty[hid] = 0U;
        } else if (ctrl->vlm_l2_base) {
            if (!l2_wb_virtq(&v, ctrl->vnet.q[0].ready, ctrl->vnet.q[0].num,
                &ctrl->vnet.q[0].desc_lo, 1))
                l2_writeback_dirty(&v);
        }
        goto ret_zero;
    }
    ctrl->vlm_l2_flags &= ~32U;
    uint32_t solo_fast = (v.smp_guest && (ctrl->vlm_l2_flags & 8U)) ? 1U : 0U;
    if (v.smp_guest && (ctrl->vlm_l2_flags & 16U)) {
        v.wbs = 0U;
    ret_zero:
        fill_u32(&ctrl->instrs_done, 6U, 0U);
        ctrl->cache_writebacks = v.wbs;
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
            fill_u32((volatile uint32_t *)v.vlm_locks, (uint32_t)(sizeof(struct mvpu_smp_vlm_locks) / 4U), 0U);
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
    int pl2_flushed = 0;
    if (v.vlm_l2_base && (ctrl->vlm_l2_flags & (1U | 2U))) {
        fill_u32(v.l2_tags, L2_LINES, 0U);
        ctrl->vlm_l2_flags &= ~(1U | 2U);
        ctrl->dma_inv_n = 0U;
    } else if (v.pl2_tags && (ctrl->vlm_l2_flags & 64U)) {
        fill_u32(v.pl2_tags, SMP_PL2_LINES, 0U);
        ctrl->vlm_l2_flags &= ~64U;
        ctrl->dma_inv_n = 0U;
        pl2_flushed = 1;
    } else if ((v.vlm_l2_base || v.pl2_tags) && ctrl->dma_inv_n) {
        uint32_t dn = ctrl->dma_inv_n;
        if (dn > MVPU64_DMA_INV_MAX) dn = MVPU64_DMA_INV_MAX;
        for (uint32_t i = 0; i < dn; i++) {
            for (uint32_t ofs = ctrl->dma_inv_base[i]; ofs < ctrl->dma_inv_end[i]; ofs += CACHE_LINE_SIZE) {
                if (v.vlm_l2_base) l2_inv(&v, ofs);
                else pl2_inv(&v, ofs);
            }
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
    {
        const uint32_t *fsrc = &ctrl->memset_pc;
        uint32_t *fdst = &v.memset_pc;
        uint32_t fmin = 0xffffffffU, fmax = 0U;
        for (uint32_t i = 0; i < 11U; i++) {
            uint32_t pc0 = fsrc[i];
            fdst[i] = pc0;
            if (i < 9U && pc0) {
                if (pc0 < fmin) fmin = pc0;
                if (pc0 > fmax) fmax = pc0;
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
    fill_u32((volatile uint32_t *)(uintptr_t)SRAM_SIMD_ARGS, 192U, 0U);
    uint32_t *itags = (uint32_t *)(uintptr_t)SRAM_JIT_IMEM_TAGS;
    fill_u32(itags, 64U, 0U);
    for (uint32_t off = 256U; off < 13U * 256U; off += 256U)
        mvpu_simd_copy256(SRAM_JIT_IMEM_TAGS + off, SRAM_JIT_IMEM_TAGS);
    fill_u32(itags + 13U * 64U, MVPU64_JIT_IMEM_META_WORDS - 13U * 64U, 0U);
    if (ctrl->vlm_l2_base && ctrl->jit_pool_iova) {
        if (!v.smp_mode || hid == 0U) {
            uint32_t ranges[2] = { ctrl->jit_sync_lo, ctrl->jit_sync_hi };
            for (uint32_t r = 0; r < 2U; r++) {
                uint32_t slo = ranges[r] & 0xffffU;
                uint32_t shi = ranges[r] >> 16;
                if (shi > MVPU64_JIT_MAX_PAGES) shi = MVPU64_JIT_MAX_PAGES;
                for (uint32_t p = slo; p < shi; p++) {
                    uint32_t d = VLM_JIT_POOL_BASE + (p << MVPU64_JIT_PAGE_SHIFT);
                    uint32_t s = ctrl->jit_pool_iova + (p << MVPU64_JIT_PAGE_SHIFT);
                    mvpu_simd_copy256(d, s);
                    mvpu_simd_copy256(d + 256U, s + 256U);
                }
            }
            if (v.vlm_locks) {
                __asm__ volatile("fence rw,rw" ::: "memory");
                v.vlm_locks->jit_vlm_gen = ctrl->jit_gen;
            }
        } else if (v.vlm_locks && ctrl->jit_gen) {
            while (v.vlm_locks->jit_vlm_gen != ctrl->jit_gen)
                ;
        }
    }
#elif defined(HOST_JIT_SIM)
    mvpu_jit_sim_preload_hot(hid, &g_host_jit, g_host_imem_tags[hid],
        v.jit_enable ? ctrl->jit_hot_pages : 0U);
#endif

    uint32_t copy_words = v.smp_guest ? (uint32_t)(sizeof(struct mvpu_rv64_cpu) / 4U) :
        (uint32_t)(sizeof(struct sram_state_blk) / 4U);
    copy_u32((uint32_t *)&v.s->cpu, (const uint32_t *)&ctrl->cpu, copy_words);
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
    if (v.pl2_tags && v.vlm_locks && !pl2_flushed) {
        load_pl2_mbm(&v, hid);
    } else {
        if (v.vlm_locks && pl2_flushed)
            v.vlm_locks->npl2_dirty[hid] = 0U;
        fill_u32(v.my_m_bm, MVPU64_MBM_WORDS, 0U);
    }

#ifndef HOST_SIM
    zero_stride4(&v.tlb[0].flags, TLB_SIZE);
    v.tlb_gen = 0x100U;
    tlb_flush(&v);
    zero_stride4((uint32_t *)(uintptr_t)SRAM_VL_DR, VL_SIZE * 3U);
    fill_u32((uint32_t *)(uintptr_t)SRAM_REV_DR, CACHE_NUM_SETS * 3U, 0xffffffffU);
#else
    for (uint32_t i = 0; i < TLB_SIZE; i++)
        v.tlb[i].flags = 0U;
    v.tlb_gen = 0x100U;
    tlb_flush(&v);
    for (uint32_t i = 0; i < VL_SIZE; i++) {
        VL_DR_TBL(&v)[i].tag0 = 0U;
        VL_DW_TBL(&v)[i].tag0 = 0U;
        VL_PC_TBL(&v)[i].tag0 = 0U;
    }
    fill_u32((uint32_t *)v.rev_dr, CACHE_NUM_SETS, 0xffffffffU);
    fill_u32((uint32_t *)v.rev_dw, CACHE_NUM_SETS, 0xffffffffU);
    fill_u32((uint32_t *)v.rev_pc, CACHE_NUM_SETS, 0xffffffffU);
#endif
    if (v.use_cache) {
        fill_u32(v.tags, CACHE_NUM_SETS * 2U, 0U);
        fill_u32((uint32_t *)v.lru, CACHE_NUM_SETS / 4U, 0U);
    }
    if (v.smp_mode) {
        fill_u32(v.smp_dc_tags, SMP_DC_LINES, 0U);
        fill_u32((uint32_t *)v.smp_dc_rev, SMP_DC_LINES / 2U, 0xffffffffU);
        fill_u32((uint32_t *)v.smp_dc_rev_dw, SMP_DC_LINES / 2U, 0xffffffffU);
        fill_u32((uint32_t *)v.smp_dc_lru, SMP_DC_SETS / 4U, 0U);
        if (v.vlm_locks) {
            v.my_inv_head = v.vlm_locks->inv_head[hid];
            v.ifence_gen = v.vlm_locks->ifence_gen;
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

    if (v.smp_guest)
        v.s->cpu.lr_valid = 0U;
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

    int need_dram = (v.exit_code == MVPU64_EXIT_VIRTIO_BLK ||
        v.exit_code == MVPU64_EXIT_VIRTIO_NET ||
        v.exit_code == MVPU64_EXIT_MDLA ||
        v.exit_code == MVPU64_EXIT_POWEROFF ||
        v.exit_code == MVPU64_EXIT_REBOOT ||
        v.exit_code == MVPU64_EXIT_WFI ||
        (ctrl->vlm_l2_flags & 32U) ||
        !ctrl->pad0 ||
        (v.vlm_locks && v.vlm_locks->dma_flush_req == ctrl->pad0));

    if (v.smp_mode && v.vlm_locks) {
        if (need_dram && v.exit_code != MVPU64_EXIT_WFI && ctrl->pad0)
            v.vlm_locks->dma_flush_req = ctrl->pad0;
        if (ctrl->pad0 && v.exit_code != MVPU64_EXIT_WFI)
            v.vlm_locks->stop_req = ctrl->pad0;
        if (need_dram || !v.pl2_tags) {
            smp_wb_flush_all(&v);
        } else {
            smp_evict_l1_to_pl2(&v);
        }
        smp_pub_flush(&v);
        smp_amo_release(&v);
        if (!need_dram && v.npl2_dirty > 0U && ctrl->pad0) {
            v.vlm_locks->hart_active[hid] = 2U;
#ifndef HOST_SIM
            __asm__ volatile("fence rw,rw" ::: "memory");
#else
            __sync_synchronize();
#endif
            uint32_t other = hid ^ 1U;
            if (!v.vlm_locks->hart_active[other]) {
                smp_wb_flush_all(&v);
            } else {
                while (v.vlm_locks->hart_active[other] == 1U) {
                    if (v.vlm_locks->wb_req[hid])
                        smp_wb_service_req(&v);
                    uint32_t rg = v.vlm_locks->rfence_gen;
                    if (rg != ctrl->rfence_gen) {
                        if (v.vlm_locks->ifence_gen != v.ifence_gen) {
                            v.ifence_gen = v.vlm_locks->ifence_gen;
                            smp_wb_flush_all(&v);
                            pl2_flush_all(&v);
                        }
                        ctrl->rfence_gen = rg;
                        v.vlm_locks->rfence_ack[hid] = rg;
                    }
                }
                if (v.vlm_locks->dma_flush_req == ctrl->pad0)
                    smp_wb_flush_all(&v);
            }
        }
        v.vlm_locks->npl2_dirty[hid] = v.npl2_dirty;
        if (v.npl2_dirty) {
            ctrl->vlm_l2_flags |= 128U;
        } else {
            ctrl->vlm_l2_flags &= ~128U;
            v.vlm_locks->wb_req[hid] = 0U;
        }
        v.vlm_locks->pl2_tail[hid] = v.peer_inv_tail;
        v.vlm_locks->hart_active[hid] = 0U;
#ifndef HOST_SIM
        __asm__ volatile("fence rw,rw" ::: "memory");
#else
        __sync_synchronize();
#endif
        if (v.vlm_locks->ipi_pending[hid]) {
            v.vlm_locks->ipi_pending[hid] = 0U;
            v.s->cpu.sip |= (1ULL << 1);
            v.s->cpu.wfi = 0U;
            if (v.exit_code == MVPU64_EXIT_WFI)
                v.exit_code = MVPU64_EXIT_BUDGET;
        }
    }
    if (v.use_cache)
        cache_flush_all(&v);
    if (solo_fast && v.vlm_locks) {
        if (need_dram) {
            smp_wb_flush_all(&v);
            v.vlm_locks->npl2_dirty[hid] = 0U;
            ctrl->vlm_l2_flags &= ~128U;
        } else {
            v.vlm_locks->npl2_dirty[hid] = v.npl2_dirty;
            if (v.npl2_dirty) ctrl->vlm_l2_flags |= 128U;
            else ctrl->vlm_l2_flags &= ~128U;
        }
#ifndef HOST_SIM
        __asm__ volatile("fence rw,rw" ::: "memory");
#else
        __sync_synchronize();
#endif
        v.vlm_locks->inv_head[hid] = v.my_inv_head;
    }
    if (v.vlm_l2_base) {
        if ((ctrl->vlm_l2_flags & 2U) ||
            v.exit_code == MVPU64_EXIT_MDLA ||
            v.exit_code == MVPU64_EXIT_POWEROFF ||
            v.exit_code == MVPU64_EXIT_REBOOT) {
            l2_flush_all(&v);
            ctrl->vlm_l2_flags &= ~2U;
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
        } else if ((ctrl->vlm_l2_flags & 32U) && v.jit_enable) {
            l2_writeback_dirty(&v);
#endif
        } else {
            if (done >= 65536U) {
                // clean cold dirty lines so direct-mapped l2_store_clean stays unblocked
                uint32_t q = (ctrl->vlm_l2_flags >> 10) & 3U;
                l2_scrub_quad(&v, q);
                ctrl->vlm_l2_flags = (ctrl->vlm_l2_flags & ~0xc00U) | (((q + 1U) & 3U) << 10);
            }
            if (v.exit_code == MVPU64_EXIT_VIRTIO_BLK ||
                v.exit_code == MVPU64_EXIT_VIRTIO_NET) {
                int ok = (v.exit_code == MVPU64_EXIT_VIRTIO_BLK) ?
                    l2_wb_virtq(&v, v.vblk->queue_ready, v.vblk->queue_num,
                        &v.vblk->queue_desc_lo, 0) :
                    l2_wb_virtq(&v, v.vnet->q[1].ready, v.vnet->q[1].num,
                        &v.vnet->q[1].desc_lo, 0);
                if (ok && v.vnet->q[0].ready)
                    ok = l2_wb_virtq(&v, v.vnet->q[0].ready, v.vnet->q[0].num,
                        &v.vnet->q[0].desc_lo, 1);
                if (!ok)
                    l2_writeback_dirty(&v);
            }
        }
    }

    copy_u32((uint32_t *)&ctrl->cpu, (const uint32_t *)&v.s->cpu, copy_words);

    ctrl->tx_head = v.tx_head;
    ctrl->rx_tail = v.rx_tail;
    ctrl->exit_code = v.exit_code;
    ctrl->instrs_done = done;
    copy_u32(&ctrl->cache_hits, &v.hits, 5U);
    ctrl->jit_hits = v.jit_hits;
    ctrl->jit_instrs = v.jit_instrs;
    ctrl->fast_mem_calls = v.fast_mem_calls;
    ctrl->vlm_l2_hits = v.l2_hits;
    ctrl->vlm_l2_misses = v.l2_misses;
#ifndef HOST_SIM
    ctrl->jit_warm_full = *(volatile uint32_t *)(uintptr_t)(SRAM_JIT_IMEM_TAGS + MVPU64_JIT_NEXT_SLOT_OFF + 4U);
#else
    ctrl->jit_warm_full = 0U;
#endif
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
#ifndef HOST_SIM
    uint32_t *hbuf = (uint32_t *)(uintptr_t)SRAM_JIT_HOT_CNT;
#else
    uint32_t *hbuf = g_host_jit_hot[hid];
#endif
    uint32_t hn = v.jit_hot_idx;
    if (hn > MVPU64_JIT_HOT_N) hn = MVPU64_JIT_HOT_N;
    copy_u32(ctrl->jit_hot_pc, hbuf, hn);
    fill_u32(ctrl->jit_hot_pc + hn, MVPU64_JIT_HOT_N - hn, 0U);
#endif
}

#ifdef HOST_SIM
void mvpu_rv64_run_slice_host(struct mvpu_rv64_ctrl *ctrl, uint8_t *ram_ptr)
{
    mvpu_rv64_run_slice_host_smp(ctrl, ram_ptr, NULL);
}
#endif
