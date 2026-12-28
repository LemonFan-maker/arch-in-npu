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
        if (len64 > 4194304ULL || (dst + len64) < dst || (src + len64) < src)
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
        }
        if (v->smp_mode)
            smp_pub_flush(v);
        c->sstatus = saved_ss;
        if (is_user) x[10] = 0ULL;
        c->pc = x[1] & ~1ULL;
        v->fast_mem_calls++;
        return 1;
    }

    if (plo == v->strcmp_pc || plo == v->strncmp_pc) {
        uint64_t s1 = x[10], s2 = x[11];
        uint32_t max_n = 4096U;
        if (plo == v->strncmp_pc) {
            if (x[12] == 0ULL) {
                x[10] = 0ULL;
                c->pc = x[1] & ~1ULL;
                v->fast_mem_calls++;
                return 1;
            }
            if (x[12] > 4096ULL)
                return 0;
            max_n = (uint32_t)x[12];
        }
        uint32_t scanned = 0U;
        uint8_t tmp[32];
        while (scanned < max_n) {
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
            if (scanned + chunk > max_n) chunk = max_n - scanned;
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
        if (plo == v->strncmp_pc) {
            x[10] = 0ULL;
            c->pc = x[1] & ~1ULL;
            v->fast_mem_calls++;
            return 1;
        }
        return 0;
    }

    if (plo == v->strlen_pc || plo == v->strnlen_pc) {
        uint64_t s = x[10];
        uint32_t max_n = 4096U;
        if (plo == v->strnlen_pc) {
            if (x[11] > 4096ULL)
                return 0;
            max_n = (uint32_t)x[11];
        }
        uint32_t scanned = 0U;
        uint64_t pa = 0ULL;
        while (scanned < max_n) {
            if (sv39_translate(v, s + scanned, 1, &pa)) return 0;
            if (pa < MVPU64_RAM_BASE || pa - MVPU64_RAM_BASE >= (uint64_t)v->ram_size)
                return 0;
            uint32_t ofs = (uint32_t)(pa - MVPU64_RAM_BASE);
            uint32_t chunk = CACHE_LINE_SIZE - (ofs & CACHE_LINE_MASK);
            if (scanned + chunk > max_n) chunk = max_n - scanned;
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
        if (plo == v->strnlen_pc) {
            x[10] = (uint64_t)max_n;
            c->pc = x[1] & ~1ULL;
            v->fast_mem_calls++;
            return 1;
        }
        return 0;
    }
    return 0;
}

