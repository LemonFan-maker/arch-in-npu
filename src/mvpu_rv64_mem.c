#include "mvpu_rv64_internal.h"

uint32_t ram_ld4(struct vm64_ctx *v, uint32_t ofs)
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
uint64_t ram_ld8(struct vm64_ctx *v, uint32_t ofs)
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
void ram_st_n(struct vm64_ctx *v, uint32_t ofs, uint32_t sz, uint64_t val)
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

int sv39_walk_slow(struct vm64_ctx *v, uint64_t va, int access, uint64_t *pa_out)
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

int vmem_write(struct vm64_ctx *v, uint64_t va, uint32_t size, uint64_t val)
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

uint8_t ram_ld1(struct vm64_ctx *v, uint32_t ofs)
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

uint16_t ram_ld2(struct vm64_ctx *v, uint32_t ofs)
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
