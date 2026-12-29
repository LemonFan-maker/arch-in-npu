#include "mvpu_rv64_internal.h"

static uint32_t ld4_u(const uint8_t *p)
{
    if (((uintptr_t)p & 1U) == 0U)
        return (uint32_t)*(const uint16_t *)p | ((uint32_t)*(const uint16_t *)(p + 2) << 16);
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
        ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void st4_u(uint8_t *p, uint32_t v)
{
    if (((uintptr_t)p & 1U) == 0U) {
        *(uint16_t *)p = (uint16_t)v;
        *(uint16_t *)(p + 2) = (uint16_t)(v >> 16);
        return;
    }
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

__attribute__((noinline))
uint64_t mvpu_load_bytes(const uint8_t *p, uint32_t sz)
{
    uintptr_t a = (uintptr_t)p;
    if (sz == 8U) {
        if ((a & 3U) == 0U) {
            const uint32_t *w = (const uint32_t *)p;
            return (uint64_t)w[0] | ((uint64_t)w[1] << 32);
        }
        return (uint64_t)ld4_u(p) | ((uint64_t)ld4_u(p + 4) << 32);
    }
    if (sz == 4U)
        return ((a & 3U) == 0U) ? *(const uint32_t *)p : ld4_u(p);
    if (sz == 2U)
        return ((a & 1U) == 0U) ? *(const uint16_t *)p :
            ((uint32_t)p[0] | ((uint32_t)p[1] << 8));
    return p[0];
}

__attribute__((noinline))
void mvpu_store_bytes(uint8_t *p, uint32_t sz, uint64_t val)
{
    uintptr_t a = (uintptr_t)p;
    uint32_t lo = (uint32_t)val;
    if (sz == 8U) {
        uint32_t hi = (uint32_t)(val >> 32);
        if ((a & 3U) == 0U) {
            uint32_t *w = (uint32_t *)p;
            w[0] = lo;
            w[1] = hi;
        } else {
            st4_u(p, lo);
            st4_u(p + 4, hi);
        }
    } else if (sz == 4U) {
        if ((a & 3U) == 0U) *(uint32_t *)p = lo;
        else st4_u(p, lo);
    } else if (sz == 2U) {
        if ((a & 1U) == 0U) {
            *(uint16_t *)p = (uint16_t)lo;
        } else {
            p[0] = (uint8_t)lo;
            p[1] = (uint8_t)(lo >> 8);
        }
    } else {
        p[0] = (uint8_t)lo;
    }
}

__attribute__((noinline))
uint64_t ram_ld_n(struct vm64_ctx *v, uint32_t ofs, uint32_t sz)
{
    uint32_t lo = ofs & CACHE_LINE_MASK;
    if ((v->use_cache || v->smp_mode) && lo > CACHE_LINE_SIZE - sz) {
        uint32_t rlo = 0U, rhi = 0U;
        for (uint32_t i = 0; i < sz; i++) {
            uint32_t b = (uint32_t)ram_ld_n(v, ofs + i, 1U);
            if (i < 4U) rlo |= b << (i * 8U);
            else rhi |= b << ((i - 4U) * 8U);
        }
        return (uint64_t)rlo | ((uint64_t)rhi << 32);
    }
    if (v->smp_mode) {
        uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
        if (sz == 8U && v->vlm_locks)
            smp_sync_peer(v);
        int hit = smp_dc_find(v, line_ofs);
        const uint8_t *p;
        if (hit >= 0) {
            p = v->smp_dc_data + ((uint32_t)hit << CACHE_LINE_SHIFT) + lo;
        } else {
            smp_wb_wait_peer(v, line_ofs);
            smp_sync_peer(v);
            p = v->ram + ofs;
        }
        return mvpu_load_bytes(p, sz);
    }
    return mvpu_load_bytes(v->use_cache ? cache_lookup(v, ofs, 0) : (v->ram + ofs), sz);
}

__attribute__((noinline))
void ram_st_n(struct vm64_ctx *v, uint32_t ofs, uint32_t sz, uint64_t val)
{
    uint32_t lo = ofs & CACHE_LINE_MASK;
    if ((v->use_cache || v->smp_mode) && lo > CACHE_LINE_SIZE - sz) {
        uint32_t vlo = (uint32_t)val;
        uint32_t vhi = (uint32_t)(val >> 32);
        for (uint32_t i = 0; i < sz; i++) {
            uint32_t b = (i < 4U) ? (vlo >> (i * 8U)) : (vhi >> ((i - 4U) * 8U));
            ram_st_n(v, ofs + i, 1U, b & 0xffU);
        }
        return;
    }
    if (v->smp_mode) {
        uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
        if (v->use_cache) {
            mvpu_store_bytes(smp_claim_m_line(v, line_ofs, 0) + lo, sz, val);
            return;
        }
        smp_amo_acquire(v);
        mvpu_store_bytes(v->ram + ofs, sz, val);
        smp_pub_push(v, line_ofs);
        smp_amo_release(v);
        smp_inv_i_line(v, ofs);
        return;
    }
    mvpu_store_bytes(v->use_cache ? cache_lookup(v, ofs, 1) : (v->ram + ofs), sz, val);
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

COLD_FN void tlb_flush(struct vm64_ctx *v)
{
    v->walk_gen = 0U;
    v->tlb_gen += 0x100U;
    if (v->tlb_gen == 0U) {
        for (uint32_t i = 0; i < TLB_SIZE; i++)
            v->tlb[i].flags = 0U;
        v->tlb_gen = 0x100U;
    }
    vl_bump_data_pc(v, 1);
    l0_clear_all(v);
}

COLD_FN

int sv39_walk_slow(struct vm64_ctx *v, uint64_t va, int access, uint64_t *pa_out)
{
    struct mvpu_rv64_cpu *c = &v->s->cpu;
    uint32_t priv = c->priv;
    uint32_t sum = (uint32_t)((c->sstatus >> 18) & 1ULL);
    uint32_t mxr = (uint32_t)((c->sstatus >> 19) & 1ULL);
    uint64_t vpn = va >> 12;
    struct sv39_tlb_entry *te = &v->tlb[tlb_idx(vpn)];

    v->tlb_misses++;
    uint32_t dir = (uint32_t)(vpn >> 9) & 0x3ffffU;
    int lvl = 2;
    uint64_t ppn = c->satp & ((1ULL << 44) - 1ULL);
    if (v->walk_gen == v->tlb_gen && v->walk_vpn == dir) {
        ppn = v->walk_ppn;
        lvl = 0;
    }
    for (; lvl >= 0; lvl--) {
        uint32_t shift = 9U * (uint32_t)lvl;
        uint32_t idx = ((uint32_t)vpn >> shift) & 0x1ffU;
        uint64_t pte_ofs64 = ((ppn - (MVPU64_RAM_BASE >> 12)) << 12) + (idx << 3);
        if (pte_ofs64 + 7ULL >= v->ram_size)
            return (access == 0) ? 1 : (access == 1 ? 5 : 7);
        uint32_t pte_ofs = (uint32_t)pte_ofs64;
        uint64_t pte = ram_ld8(v, pte_ofs);
        uint32_t fl = (uint32_t)pte & 0xffU;
        if (!(fl & 1U) || (!(fl & 2U) && (fl & 4U)))
            break;
        ppn = (pte >> 10) & ((1ULL << 44) - 1ULL);
        if (fl & 0xeU) {
            uint32_t page_mask = (1U << shift) - 1U;
            if ((uint32_t)ppn & page_mask)
                break;
            if (priv == 0U && !(fl & 0x10U))
                break;
            if (priv == 1U && (fl & 0x10U) && (access == 0 || !sum))
                break;
            if (access == 0 && !(fl & 0x08U)) return 12;
            if (access == 1 && !((fl & 0x02U) || (mxr && (fl & 0x08U)))) return 13;
            if (access == 2 && !(fl & 0x04U)) return 15;

            uint32_t required = access == 2 ? 0xc0U : 0x40U;
            if ((fl & required) != required) {
                ram_st8(v, pte_ofs, pte | required);
                fl |= required;
            }
            uint32_t mask = (page_mask << 12) | 0xfffU;
            uint64_t pa = (ppn << 12) | ((uint32_t)va & mask);
            *pa_out = pa;
            if ((pa >> 32) == 0ULL) {
                te->vpn = vpn;
                te->pa_base = (uint32_t)pa & ~0xfffU;
                te->flags = fl | v->tlb_gen;
            }
            return 0;
        }
        if (lvl == 1 && ppn <= UINT32_MAX) {
            v->walk_vpn = dir;
            v->walk_ppn = (uint32_t)ppn;
            v->walk_gen = v->tlb_gen;
        }
    }
    return (access == 0) ? 12 : (access == 1 ? 13 : 15);
}

// 0=exec 1=load 2=store

static uint8_t *vmem_fill_line(struct vm64_ctx *v, uint64_t va, uint32_t ofs, int is_write)
{
    uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
    uint32_t lo = ofs & CACHE_LINE_MASK;
    if (!v->smp_mode) {
        uint8_t *p = cache_lookup(v, ofs, is_write);
        uint8_t *base = p - lo;
        uint32_t slot = (uint32_t)(base - v->cdata) >> CACHE_LINE_SHIFT;
        if (is_write)
            vl_insert(VL_DW_TBL(v), v->rev_dw, slot, base, va, v->vl_cur_gen);
        else
            vl_insert(VL_DR_TBL(v), v->rev_dr, slot, base, va, v->vl_cur_gen);
        return p;
    }
    if (is_write) {
        uint8_t *base = smp_claim_m_line(v, line_ofs, 0);
        uint32_t didx = (uint32_t)(base - v->smp_dc_data) >> CACHE_LINE_SHIFT;
        vl_insert(VL_DW_TBL(v), v->smp_dc_rev_dw, didx, base, va, v->vl_cur_gen);
        vl_insert(VL_DR_TBL(v), v->smp_dc_rev, didx, base, va, v->vl_cur_gen);
        return base + lo;
    }
    uint32_t didx;
    uint8_t *base;
    smp_sync_peer(v);
    int hit = smp_dc_find(v, line_ofs);
    if (hit >= 0) {
        didx = (uint32_t)hit;
        v->smp_dc_lru[didx >> 1] = (uint8_t)((didx & 1U) ^ 1U);
        base = v->smp_dc_data + (didx << CACHE_LINE_SHIFT);
        v->hits++;
    } else if (pl2_has_dirty(v, line_ofs)) {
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
    return base + lo;
}

#ifndef HOST_SIM
COLD_FN
uint32_t mvpu_jit_vl_refill(struct vm64_ctx *v, uint32_t va_lo, uint32_t va_hi, uint32_t mode)
{
    uint32_t ret = 0U;
    vl_sync_gen(v);
    if (v->smp_mode && v->vlm_locks && v->vlm_locks->wb_req[v->hart_id])
        smp_wb_service_req(v);
    if (mode == 2U) {
        if (v->smp_mode) {
            smp_sync_peer(v);
            smp_pub_flush(v);
        }
        ret = 1U;
    } else if (mode == 3U) {
        uint64_t va = (uint64_t)va_lo | ((uint64_t)va_hi << 32);
        uint64_t pa = 0ULL;
        if (sv39_translate(v, va, 0, &pa) == 0 &&
            pa >= MVPU64_RAM_BASE && pa - MVPU64_RAM_BASE <= (uint64_t)v->ram_size - 4U) {
            uint32_t ofs = (uint32_t)(pa - MVPU64_RAM_BASE);
            uint8_t *p = cache_lookup(v, ofs, 0);
            uint8_t *base = p - (ofs & CACHE_LINE_MASK);
            uint32_t slot = (uint32_t)(base - v->cdata) >> CACHE_LINE_SHIFT;
            vl_insert(VL_PC_TBL(v), v->rev_pc, slot, base, va, v->vl_cur_pc_gen);
            VL_PC_TBL(v)[((uint32_t)va >> 8) & VL_MASK].pad = ofs & ~0xffU;
            ret = (uint32_t)(uintptr_t)base;
        }
    } else {
        uint64_t va = (uint64_t)va_lo | ((uint64_t)va_hi << 32);
        uint64_t pa = 0ULL;
        if (sv39_translate(v, va, mode ? 2 : 1, &pa) == 0 &&
            pa >= MVPU64_RAM_BASE && pa - MVPU64_RAM_BASE <= (uint64_t)v->ram_size - 8U) {
            uint8_t *p = vmem_fill_line(v, va, (uint32_t)(pa - MVPU64_RAM_BASE), (int)mode);
            if (v->smp_mode)
                smp_pub_flush(v);
            ret = (uint32_t)(uintptr_t)p;
        }
    }
    uint32_t *fctx = (uint32_t *)(uintptr_t)SRAM_JIT_CTX;
    fctx[15] = v->tlb_gen;
    fctx[18] = v->dc_gen;
    fctx[23] = v->peer_inv_tail;
    fctx[24] = v->ctrl->rfence_gen;
    fctx[31] = v->vl_cur_gen;
    return ret;
}
#endif

int vmem_read_slow(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t *out)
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
        if (v->use_cache && (ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - size) {
            *out = mvpu_load_bytes(vmem_fill_line(v, va, ofs, 0), size);
            return 0;
        }
        *out = ram_ld_n(v, ofs, size);
        return 0;
    }
    if (pa < MVPU64_RAM_BASE) {
        *out = mmio_read(v, pa, size);
        return 0;
    }
    return 5;
}

int vmem_write_slow(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t val)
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
        if (v->use_cache && (ofs & CACHE_LINE_MASK) <= CACHE_LINE_SIZE - size) {
            mvpu_store_bytes(vmem_fill_line(v, va, ofs, 1), size, val);
            return 0;
        }
        ram_st_n(v, ofs, size, val);
        return 0;
    }
    if (pa < MVPU64_RAM_BASE) {
        mmio_write(v, pa, val, size);
        return 0;
    }
    return 7;
}

int fetch_inst_slow(struct vm64_ctx *v, uint64_t pc, uint32_t *ir_out, uint32_t *ilen_out)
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

void raise_s_trap(struct vm64_ctx *v, uint64_t cause, uint64_t tval)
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


int sv39_translate(struct vm64_ctx *v, uint64_t va, int access, uint64_t *pa_out)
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

int vmem_read(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t *out)
{
    uint32_t off = (uint32_t)va & CACHE_LINE_MASK;
    struct vl_entry *e = &VL_DR_TBL(v)[((uint32_t)va >> CACHE_LINE_SHIFT) & VL_MASK];
    if (vl_tag_match(e->tag0, va, v->vl_cur_gen) &&
        off <= CACHE_LINE_SIZE - size) {
        v->hits++;
        v->tlb_hits++;
        *out = mvpu_load_bytes(e->ptr + off, size);
        return 0;
    }
    return vmem_read_slow(v, va, size, out);
}

int vmem_write(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t val)
{
    uint32_t off = (uint32_t)va & CACHE_LINE_MASK;
    struct vl_entry *e = &VL_DW_TBL(v)[((uint32_t)va >> CACHE_LINE_SHIFT) & VL_MASK];
    if (vl_tag_match(e->tag0, va, v->vl_cur_gen) &&
        off <= CACHE_LINE_SIZE - size) {
        v->hits++;
        v->tlb_hits++;
        mvpu_store_bytes(e->ptr + off, size, val);
        return 0;
    }
    return vmem_write_slow(v, va, size, val);
}
