#include "mvpu_rv64_internal.h"

static void fast_copy_bytes(uint8_t *dst, const uint8_t *src, uint32_t n)
{
    if ((((uintptr_t)dst | (uintptr_t)src) & 3U) == 0U) {
        while (n >= 4U) {
            *(uint32_t *)dst = *(const uint32_t *)src;
            dst += 4;
            src += 4;
            n -= 4U;
        }
    }
    while (n > 0U) {
        *dst++ = *src++;
        n--;
    }
}

static COLD_FN void fast_fill_bytes(uint8_t *dp, uint8_t byte, uint32_t pat, uint32_t n)
{
    while (n > 0U && ((uintptr_t)dp & 3U) != 0U) {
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

static COLD_FN uint32_t fast_ram_offset(struct vm64_ctx *v, uint64_t va, int acc)
{
    uint64_t pa;
    if (sv39_translate(v, va, acc, &pa) || pa < MVPU64_RAM_BASE ||
        pa - MVPU64_RAM_BASE >= v->ram_size)
        return UINT32_MAX;
    return (uint32_t)(pa - MVPU64_RAM_BASE);
}

static COLD_FN int check_ram_pages(struct vm64_ctx *v, uint64_t va, uint32_t len, int acc)
{
    uint32_t pages = (len + ((uint32_t)va & 0xfffU) + 0xfffU) >> 12;
    if (v->ram_size < 0x1000U)
        return 0;
    va &= ~0xfffULL;
    for (; pages > 0U; pages--, va += 0x1000ULL) {
        if (fast_ram_offset(v, va, acc) > v->ram_size - 0x1000U)
            return 0;
    }
    return 1;
}

static COLD_FN const uint8_t *fast_smp_read(struct vm64_ctx *v, uint32_t ofs)
{
    uint32_t line = ofs & ~CACHE_LINE_MASK;
    int hit = smp_dc_find(v, line);
    if (hit >= 0)
        return v->smp_dc_data + ((uint32_t)hit << CACHE_LINE_SHIFT) + (ofs & CACHE_LINE_MASK);
    smp_wb_wait_peer(v, line);
    return v->ram + ofs;
}

COLD_FN
int try_fast_mem(struct vm64_ctx *v, uint32_t plo)
{
    struct mvpu_rv64_cpu *c = SRAM_CPU(v);
    uint64_t *x = c->x;

    if (plo == v->memset_pc || plo == v->clear_user_pc) {
        int is_user = (plo == v->clear_user_pc);
        uint64_t dst = x[10];
        uint8_t byte = is_user ? 0U : (uint8_t)x[11];
        uint64_t len64 = is_user ? x[11] : x[12];
        if (len64 > 4194304ULL || (dst + len64) < dst)
            return 0;
        uint32_t len = (uint32_t)len64;
        if (len == 0U) {
            if (is_user) x[10] = 0ULL;
            goto done;
        }
        uint64_t saved_ss = c->sstatus;
        if (is_user) c->sstatus |= (1ULL << 18);
        if (!check_ram_pages(v, dst, len, 2)) {
            c->sstatus = saved_ss;
            return 0;
        }
        uint32_t pat = (uint32_t)byte * 0x01010101U;
        uint32_t rem = len;
        uint64_t cur = dst;
        uint32_t ofs = fast_ram_offset(v, cur, 2);
        while (rem && ofs != UINT32_MAX) {
            uint32_t lo = ofs & CACHE_LINE_MASK;
            uint32_t chunk = CACHE_LINE_SIZE - lo;
            if (chunk > rem) chunk = rem;
            if (v->smp_mode) {
                smp_sync_peer(v);
                uint32_t line_ofs = ofs & ~CACHE_LINE_MASK;
                uint8_t *dp;
                if (v->use_cache) {
                    int full = (lo == 0U && chunk == CACHE_LINE_SIZE);
                    dp = smp_claim_m_line(v, line_ofs, full) + lo;
                } else {
                    smp_wb_wait_peer(v, line_ofs);
                    smp_amo_acquire(v);
                    dp = v->ram + ofs;
                }
                fast_fill_bytes(dp, byte, pat, chunk);
                if (!v->use_cache)
                    smp_pub_line(v, line_ofs);
                smp_inv_i_line(v, ofs);
            } else if (byte == 0U && lo == 0U && chunk == CACHE_LINE_SIZE) {
                cache_zero_line(v, ofs);
            } else {
                fast_fill_bytes(cache_lookup(v, ofs, 1), byte, pat, chunk);
            }
            cur += chunk;
            rem -= chunk;
            ofs += chunk;
            if (rem && !(ofs & 0xfffU))
                ofs = fast_ram_offset(v, cur, 2);
        }
        c->sstatus = saved_ss;
        if (rem)
            return 0;
        if (is_user) {
            x[10] = 0ULL;
        } else {
            x[11] = (uint64_t)pat | ((uint64_t)pat << 32);
            x[12] = 0ULL;
        }
        goto done;
    }

    if (plo == v->memcpy_pc || plo == v->memmove_pc || plo == v->copy_user_pc) {
        int is_user = (plo == v->copy_user_pc);
        uint64_t dst = x[10];
        uint64_t src = x[11];
        uint64_t len64 = x[12];
        if (len64 > 4194304ULL || (dst + len64) < dst || (src + len64) < src)
            return 0;
        if (dst < src + len64 && src < dst + len64)
            return 0;
        uint32_t len = (uint32_t)len64;
        if (len == 0U) {
            if (is_user) x[10] = 0ULL;
            goto done;
        }
        uint64_t saved_ss = c->sstatus;
        if (is_user) c->sstatus |= (1ULL << 18);
        if (!check_ram_pages(v, src, len, 1) || !check_ram_pages(v, dst, len, 2)) {
            c->sstatus = saved_ss;
            return 0;
        }
        uint32_t rem = len;
        uint64_t s = src, d = dst;
        if (v->smp_mode)
            smp_sync_peer(v);
        uint32_t sofs = fast_ram_offset(v, s, 1);
        uint32_t dofs = fast_ram_offset(v, d, 2);
        while (rem && sofs != UINT32_MAX && dofs != UINT32_MAX) {
            uint32_t sc = CACHE_LINE_SIZE - (sofs & CACHE_LINE_MASK);
            uint32_t dc = CACHE_LINE_SIZE - (dofs & CACHE_LINE_MASK);
            uint32_t chunk = rem;
            if (chunk > sc) chunk = sc;
            if (chunk > dc) chunk = dc;
            if (v->smp_mode) {
                uint32_t sline = sofs & ~CACHE_LINE_MASK;
                uint32_t dline = dofs & ~CACHE_LINE_MASK;
                if (v->use_cache && sline != dline) {
                    int full = ((dofs & CACHE_LINE_MASK) == 0U && chunk == CACHE_LINE_SIZE);
                    uint8_t *dp = smp_claim_m_line(v, dline, full) + (dofs & CACHE_LINE_MASK);
                    int sh = smp_dc_find(v, sline);
                    const uint8_t *sp;
                    if (sh >= 0) {
                        sp = v->smp_dc_data + ((uint32_t)sh << CACHE_LINE_SHIFT) + (sofs & CACHE_LINE_MASK);
                    } else {
                        smp_wb_wait_peer(v, sline);
                        sp = v->ram + sofs;
                    }
                    if (full && (sofs & CACHE_LINE_MASK) == 0U) {
#ifndef HOST_SIM
                        mvpu_simd_copy256((uint32_t)(uintptr_t)dp, (uint32_t)(uintptr_t)sp);
#else
                        mvpu_simd_copy256(dp, sp);
#endif
                    } else {
                        fast_copy_bytes(dp, sp, chunk);
                    }
                    smp_inv_i_line(v, dofs);
                } else {
                    if (chunk > 64U) chunk = 64U;
                    uint8_t tmp[64];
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
                    fast_copy_bytes(tmp, sp, chunk);
                    fast_copy_bytes(v->ram + dofs, tmp, chunk);
                    int dhit = smp_dc_find(v, dline);
                    if (dhit >= 0)
                        fast_copy_bytes(v->smp_dc_data + ((uint32_t)dhit << CACHE_LINE_SHIFT) + (dofs & CACHE_LINE_MASK), tmp, chunk);
                    smp_pub_push(v, dline);
                    smp_amo_release(v);
                    smp_inv_i_line(v, dofs);
                    pl2_inv(v, dline);
                }
            } else {
                if (chunk == CACHE_LINE_SIZE && (sofs & CACHE_LINE_MASK) == 0U &&
                    (dofs & CACHE_LINE_MASK) == 0U &&
                    (((sofs ^ dofs) >> CACHE_LINE_SHIFT) & v->cache_set_mask) != 0U) {
                    const uint8_t *sp = cache_lookup(v, sofs, 0);
                    uint8_t *dp = cache_lookup(v, dofs, 1);
#ifndef HOST_SIM
                    mvpu_simd_copy256((uint32_t)(uintptr_t)dp, (uint32_t)(uintptr_t)sp);
#else
                    mvpu_simd_copy256(dp, sp);
#endif
                } else {
                    if (chunk > 64U) chunk = 64U;
                    uint8_t tmp[64];
                    const uint8_t *sp = cache_lookup(v, sofs, 0);
                    fast_copy_bytes(tmp, sp, chunk);
                    uint8_t *dp = cache_lookup(v, dofs, 1);
                    fast_copy_bytes(dp, tmp, chunk);
                }
            }
            s += chunk;
            d += chunk;
            rem -= chunk;
            sofs += chunk;
            dofs += chunk;
            if (rem && !(sofs & 0xfffU))
                sofs = fast_ram_offset(v, s, 1);
            if (rem && !(dofs & 0xfffU))
                dofs = fast_ram_offset(v, d, 2);
        }
        if (v->smp_mode)
            smp_pub_flush(v);
        c->sstatus = saved_ss;
        if (rem)
            return 0;
        if (is_user) x[10] = 0ULL;
        goto done;
    }

    if (plo == v->strcmp_pc || plo == v->strncmp_pc || plo == v->memcmp_pc) {
        uint64_t s1 = x[10], s2 = x[11];
        int raw = plo == v->memcmp_pc;
        int bounded = plo != v->strcmp_pc;
        uint32_t max_n = 4096U;
        if (bounded) {
            if (x[12] > 4096ULL)
                return 0;
            max_n = (uint32_t)x[12];
        }
        uint32_t scanned = 0U;
        uint8_t tmp[32];
        while (scanned < max_n) {
            uint32_t o1 = fast_ram_offset(v, s1 + scanned, 1);
            if (o1 == UINT32_MAX)
                return 0;
            uint32_t o2 = fast_ram_offset(v, s2 + scanned, 1);
            if (o2 == UINT32_MAX)
                return 0;
            uint32_t c1 = CACHE_LINE_SIZE - (o1 & CACHE_LINE_MASK);
            uint32_t c2 = CACHE_LINE_SIZE - (o2 & CACHE_LINE_MASK);
            uint32_t chunk = c1 < c2 ? c1 : c2;
            if (chunk > 32U) chunk = 32U;
            if (scanned + chunk > max_n) chunk = max_n - scanned;
            const uint8_t *p1, *p2;
            if (v->smp_mode) {
                smp_sync_peer(v);
                p1 = fast_smp_read(v, o1);
                p2 = fast_smp_read(v, o2);
            } else {
                fast_copy_bytes(tmp, cache_lookup(v, o1, 0), chunk);
                p1 = tmp;
                p2 = cache_lookup(v, o2, 0);
            }
            uint32_t i = 0U;
            if (raw && !(((uintptr_t)p1 | (uintptr_t)p2) & 3U)) {
                while (chunk - i >= 4U && *(const uint32_t *)(p1 + i) == *(const uint32_t *)(p2 + i))
                    i += 4U;
            }
            for (; i < chunk; i++) {
                if (p1[i] != p2[i] || (!raw && p1[i] == 0U)) {
                    x[10] = (uint64_t)(int64_t)((int32_t)p1[i] - (int32_t)p2[i]);
                    goto done;
                }
            }
            scanned += chunk;
        }
        if (bounded) {
            x[10] = 0ULL;
            goto done;
        }
        return 0;
    }

    if (plo == v->strlen_pc || plo == v->strnlen_pc || plo == v->memchr_pc) {
        uint64_t s = x[10];
        int search = plo == v->memchr_pc;
        int bounded = plo != v->strlen_pc;
        uint8_t needle = search ? (uint8_t)x[11] : 0U;
        uint64_t limit = search ? x[12] : x[11];
        uint32_t max_n = 4096U;
        if (bounded) {
            if (limit > 4096ULL)
                return 0;
            max_n = (uint32_t)limit;
        }
        uint32_t pat = needle * 0x01010101U;
        uint32_t scanned = 0U;
        while (scanned < max_n) {
            uint32_t ofs = fast_ram_offset(v, s + scanned, 1);
            if (ofs == UINT32_MAX)
                return 0;
            uint32_t chunk = CACHE_LINE_SIZE - (ofs & CACHE_LINE_MASK);
            if (scanned + chunk > max_n) chunk = max_n - scanned;
            const uint8_t *sp;
            if (v->smp_mode) {
                smp_sync_peer(v);
                sp = fast_smp_read(v, ofs);
            } else {
                sp = cache_lookup(v, ofs, 0);
            }
            uint32_t i = 0U;
            if (!((uintptr_t)sp & 3U)) {
                while (chunk - i >= 4U) {
                    uint32_t w = *(const uint32_t *)(sp + i) ^ pat;
                    if ((w - 0x01010101U) & ~w & 0x80808080U)
                        break;
                    i += 4U;
                }
            }
            for (; i < chunk; i++) {
                if (sp[i] == needle) {
                    x[10] = (search ? s : 0ULL) + scanned + i;
                    goto done;
                }
            }
            scanned += chunk;
        }
        if (bounded) {
            x[10] = search ? 0ULL : (uint64_t)max_n;
            goto done;
        }
        return 0;
    }
    return 0;

done:
    c->pc = x[1] & ~1ULL;
    v->fast_mem_calls++;
    return 1;
}

