#include "mvpu_rv64_internal.h"

#ifdef HOST_SIM
extern uint32_t g_host_l2_tags[L2_LINES];
extern uint8_t g_host_l2_data[L2_LINES * CACHE_LINE_SIZE];
#endif

__attribute__((noinline))
void vl_bump_data_pc(struct vm64_ctx *v, int do_data)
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


__attribute__((noinline))
void smp_pub_push(struct vm64_ctx *v, uint32_t line_ofs)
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


__attribute__((noinline))
void smp_pub_flush(struct vm64_ctx *v)
{
    if (v->last_inv_dirty) {
        smp_pub_push(v, v->last_inv_line);
        v->last_inv_dirty = 0U;
    }
    v->last_inv_line = 0xffffffffU;
}


void l2_writeback_dirty(struct vm64_ctx *v)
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

void l2_flush_all(struct vm64_ctx *v)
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


__attribute__((noinline))
void smp_inv_l1(struct vm64_ctx *v)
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
void smp_inv_dr(struct vm64_ctx *v)
{
    pl2_flush_all(v);
    for (uint32_t i = 0; i < SMP_DC_LINES; i++) {
        if (!(v->smp_dc_tags[i] & SMP_DC_DIRTY)) {
            v->smp_dc_tags[i] = 0U;
            v->smp_dc_rev[i] = 0xffffU;
            v->smp_dc_rev_dw[i] = 0xffffU;
        }
    }
    vl_bump_data_pc(v, 1);
    l0_clear_all(v);
}

__attribute__((noinline))
void smp_inv_i_line(struct vm64_ctx *v, uint32_t ofs)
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
void smp_wb_flush_one(struct vm64_ctx *v, uint32_t didx)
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
void pl2_flush_one(struct vm64_ctx *v, uint32_t idx)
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
    if (nw >= PL2_DIRTY_MAX - 64U) {
        uint32_t fl = 128U;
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
void smp_wb_evict_to_pl2(struct vm64_ctx *v, uint32_t didx)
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
void smp_evict_l1_to_pl2(struct vm64_ctx *v)
{
    while (v->ndirty > 0U) {
        uint32_t didx = v->dirty_slots[v->ndirty - 1U];
        if (v->smp_dc_tags[didx] & SMP_DC_DIRTY)
            smp_wb_evict_to_pl2(v, didx);
        else
            v->ndirty--;
    }
}

static void pl2_store_dirty_solo(struct vm64_ctx *v, uint32_t old_ofs, uint8_t *line)
{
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
    if (v->vlm_locks) {
        v->vlm_locks->inv_ring[v->hart_id][v->my_inv_head & MVPU64_INV_RING_MASK] = old_ofs;
        v->my_inv_head++;
    }
}

__attribute__((noinline))
void smp_wb_flush_all(struct vm64_ctx *v)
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


__attribute__((noinline))
void smp_wb_service_req(struct vm64_ctx *v)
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
void smp_wb_flush_peer(struct vm64_ctx *v, uint32_t req_val)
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
            tlb_flush(v);
            if (v->vlm_locks->ifence_gen != v->ifence_gen) {
                v->ifence_gen = v->vlm_locks->ifence_gen;
                smp_wb_flush_all(v);
                smp_inv_l1(v);
                v->peer_inv_tail = v->vlm_locks->inv_head[other];
            }
            v->ctrl->rfence_gen = rg;
            v->vlm_locks->rfence_ack[me] = rg;
        }
    }
}

__attribute__((noinline))
void smp_wb_wait_peer(struct vm64_ctx *v, uint32_t line_ofs)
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

void smp_sync_peer(struct vm64_ctx *v);

COLD_FN
uint8_t *smp_claim_m_line(struct vm64_ctx *v, uint32_t line_ofs, int no_read)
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
            if (v->ndirty >= SMP_WB_MAX) {
                for (uint32_t k = 0; k < 64U && v->ndirty; k++)
                    smp_wb_evict_to_pl2(v, v->dirty_slots[v->ndirty - 1U]);
            }
            if (v->pl2_tags[pidx] == ((line_ofs >> SMP_PL2_TAG_SHIFT) | CACHE_TAG_VALID | CACHE_TAG_DIRTY)) {
                uint32_t didx = smp_dc_pick_victim(v, set);
                if (v->smp_dc_tags[didx] & SMP_DC_DIRTY) {
                    if (((v->smp_dc_tags[didx] >> CACHE_LINE_SHIFT) & SMP_PL2_MASK) == pidx)
                        smp_wb_flush_one(v, didx);
                    else
                        smp_wb_evict_to_pl2(v, didx);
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
    if (v->ndirty >= SMP_WB_MAX) {
        if (v->pl2_tags) {
            for (uint32_t k = 0; k < 64U && v->ndirty; k++)
                smp_wb_evict_to_pl2(v, v->dirty_slots[v->ndirty - 1U]);
        } else {
            smp_wb_flush_all(v);
        }
    }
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
            smp_wb_evict_to_pl2(v, didx);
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
void smp_sync_peer(struct vm64_ctx *v)
{
    if (!v->vlm_locks) {
        smp_inv_dr(v);
        return;
    }
    uint32_t other = v->hart_id ^ 1U;
    uint32_t rg = v->vlm_locks->rfence_gen;
    if (rg != v->ctrl->rfence_gen) {
        tlb_flush(v);
        if (v->vlm_locks->ifence_gen != v->ifence_gen) {
            v->ifence_gen = v->vlm_locks->ifence_gen;
            smp_wb_flush_all(v);
            smp_inv_l1(v);
            v->peer_inv_tail = v->vlm_locks->inv_head[other];
        }
        v->ctrl->rfence_gen = rg;
        v->vlm_locks->rfence_ack[v->hart_id] = rg;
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


uint8_t *cache_miss(struct vm64_ctx *v, uint32_t ofs, uint32_t set, uint32_t tag, int is_write)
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
                pl2_store_dirty_solo(v, old_ofs, line);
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


void cache_flush_all(struct vm64_ctx *v)
{
    if (v->smp_mode) {
        for (uint32_t slot = 0; slot < CACHE_NUM_SETS * 2U; slot++)
            v->tags[slot] = 0U;
        return;
    }
    for (uint32_t slot = 0; slot < CACHE_NUM_SETS * 2U; slot++) {
        uint32_t cur = v->tags[slot];
        if ((cur & (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) == (CACHE_TAG_VALID | CACHE_TAG_DIRTY)) {
            uint32_t old_ofs = (cur & CACHE_TAG_MASK) << CACHE_LINE_SHIFT;
            uint8_t *line = v->cdata + (slot << CACHE_LINE_SHIFT);
            if (v->vlm_l2_base) {
                l2_store_victim(v, old_ofs, line);
            } else if (v->pl2_tags) {
                pl2_store_dirty_solo(v, old_ofs, line);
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


uint8_t *cache_zero_line(struct vm64_ctx *v, uint32_t ofs)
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
            } else if (v->pl2_tags) {
                pl2_store_dirty_solo(v, old_ofs, line);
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
int smp_wfi_wait(struct vm64_ctx *v)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint32_t me = v->hart_id;
    uint32_t other = me ^ 1U;
    uint32_t sid = v->ctrl->pad0;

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
            if (v->vlm_locks->ifence_gen != v->ifence_gen) {
                v->ifence_gen = v->vlm_locks->ifence_gen;
                smp_wb_flush_all(v);
                smp_inv_l1(v);
                v->peer_inv_tail = v->vlm_locks->inv_head[other];
            }
            v->ctrl->rfence_gen = rg;
            v->vlm_locks->rfence_ack[me] = rg;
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
#ifdef HOST_SIM
        sched_yield();
#else
        for (uint32_t k = 0U; k < 16U; k++)
            __asm__ volatile("nop");
#endif
    }
    return 0;
}

COLD_FN

int smp_periodic_sync(struct vm64_ctx *v, uint32_t rem)
{
    if (v->vlm_locks && v->vlm_locks->wb_req[v->hart_id])
        smp_wb_service_req(v);
    smp_pub_flush(v);
    smp_amo_yield(v);
    if ((rem & 1023U) == 0U) {
        uint32_t rg = v->vlm_locks->rfence_gen;
        if (rg != v->ctrl->rfence_gen) {
            tlb_flush(v);
            if (v->vlm_locks->ifence_gen != v->ifence_gen) {
                v->ifence_gen = v->vlm_locks->ifence_gen;
                smp_wb_flush_all(v);
                smp_amo_release(v);
                smp_inv_l1(v);
                v->peer_inv_tail = v->vlm_locks->inv_head[v->hart_id ^ 1U];
            }
            v->ctrl->rfence_gen = rg;
            v->vlm_locks->rfence_ack[v->hart_id] = rg;
            smp_sync_peer(v);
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


uint8_t *cache_lookup(struct vm64_ctx *v, uint32_t ofs, int is_write)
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

static int pl2_lookup(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *dst)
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

int pl2_lookup_smp(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *dst)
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

void pl2_store_clean_smp(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *src)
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

void l2_store_victim(struct vm64_ctx *v, uint32_t old_ofs, uint8_t *line)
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

int l2_fetch_line(struct vm64_ctx *v, uint32_t new_ofs, uint8_t *line)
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

void l2_store_clean(struct vm64_ctx *v, uint32_t old_ofs, uint8_t *line)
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

void pl2_store_clean(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *src)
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

int pl2_lookup_solo(struct vm64_ctx *v, uint32_t line_ofs, uint8_t *dst)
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
