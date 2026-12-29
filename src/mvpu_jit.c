#include "mvpu_jit_internal.h"

#include <stdlib.h>
#include <string.h>

#define JIT_WARM_REPACK_PAGES 160U
#define JIT_KERN_WARM_MIN 64U

static void jit_reset_alloc(struct mvpu_jit_state *js)
{
    js->cur_hot_off = 0U;
    js->hot_pages = 0U;
    js->cur_warm_page = MVPU64_JIT_HOT_SLOTS + 1U;
    js->cur_warm_off = 0U;
    js->hot_dirty_lo = MVPU64_JIT_MAX_PAGES;
    js->hot_dirty_hi = 0U;
    js->warm_dirty_lo = MVPU64_JIT_MAX_PAGES;
    js->warm_dirty_hi = 0U;
    js->misses_dirty = 0U;
    js->warm_hot_cnt = 0U;
    js->warm_full_slices = 0U;
    js->hot_dead = 0U;
    js->hot_min_score = 0U;
    js->ncont_spans = 0U;
    memset(js->warm_off, 0, sizeof(js->warm_off));
}

static int span_interior(const struct mvpu_jit_state *js, uint32_t pc)
{
    for (uint32_t i = 0; i < js->ncont_spans; i++) {
        if (pc > js->cont_spans[i].lo && pc < js->cont_spans[i].hi)
            return 1;
    }
    return 0;
}

static void span_add(struct mvpu_jit_state *js, uint32_t lo, uint32_t hi)
{
    if (hi <= lo)
        return;
    for (uint32_t i = 0; i < js->ncont_spans; i++) {
        if (lo <= js->cont_spans[i].hi && hi >= js->cont_spans[i].lo) {
            if (lo < js->cont_spans[i].lo) js->cont_spans[i].lo = lo;
            if (hi > js->cont_spans[i].hi) js->cont_spans[i].hi = hi;
            return;
        }
    }
    if (js->ncont_spans < 64U) {
        js->cont_spans[js->ncont_spans].lo = lo;
        js->cont_spans[js->ncont_spans].hi = hi;
        js->ncont_spans++;
    }
}

static int u32_cmp_asc(const void *a, const void *b)
{
    uint32_t va = *(const uint32_t *)a;
    uint32_t vb = *(const uint32_t *)b;
    if (va < vb) return -1;
    if (va > vb) return 1;
    return 0;
}

static int miss_cmp_asc(const void *a, const void *b)
{
    uint32_t oa = ((const struct mvpu_jit_miss_ent *)a)->pool_off;
    uint32_t ob = ((const struct mvpu_jit_miss_ent *)b)->pool_off;
    if (oa < ob) return -1;
    if (oa > ob) return 1;
    return 0;
}

void mvpu_jit_sort_misses(struct mvpu_jit_state *js)
{
    if (!js->misses_dirty || js->nmisses < 2U) {
        js->misses_dirty = 0U;
        return;
    }
    qsort(js->misses, js->nmisses, sizeof(js->misses[0]), miss_cmp_asc);
    js->misses_dirty = 0U;
}

void mvpu_jit_init(struct mvpu_jit_state *js, uint32_t text_lo, uint32_t text_hi)
{
    memset(js, 0, sizeof(*js));
    js->text_lo = text_lo;
    js->text_hi = text_hi;
    struct emit_buf eb = { js->resident, 0, MVPU64_JIT_RESIDENT_SIZE, MVPU64_JIT_BASE, 0U, 0 };
    jit_build_trampoline(&eb, text_lo, text_hi);
    jit_reset_alloc(js);
    js->gen = 1U;
    js->code_len = 0U;
    js->dirty = 1U;
}

void mvpu_jit_reset(struct mvpu_jit_state *js)
{
    memset(js->table, 0, sizeof(js->table));
    memset(js->user_fp, 0, sizeof(js->user_fp));
    memset(js->user_len, 0, sizeof(js->user_len));
    memset(js->prof, 0, sizeof(js->prof));
    jit_reset_alloc(js);
    js->gen++;
    js->code_len = 0U;
    js->blocks = 0U;
    js->user_blocks = 0U;
    js->npatches = 0U;
    js->nmisses = 0U;
    js->full_rejects = 0U;
    js->resets++;
    js->dirty = 1U;
}

uint32_t jit_hash_ram_bytes(const uint8_t *ram, uint32_t ofs, uint32_t len)
{
    uint32_t h = 2166136261U;
    for (uint32_t i = 0; i < len; i += 2U) {
        uint32_t hw = (uint32_t)ram[ofs + i] | ((uint32_t)ram[ofs + i + 1U] << 8);
        h = (h ^ hw) * 16777619U;
    }
    return h;
}

static struct mvpu_jit_prof *prof_find(struct mvpu_jit_state *js, uint32_t pc);

static inline int smc_page_dirty(uint32_t page, int dirty_ovf,
    const uint32_t *dirty_pgs, uint32_t ndirty, const uint64_t *dirty_bm)
{
    if (dirty_ovf)
        return 1;
    uint32_t b = (page >> 12) & 255U;
    if (!(dirty_bm[b >> 6] & (1ULL << (b & 63U))))
        return 0;
    for (uint32_t d = 0; d < ndirty; d++) {
        if (dirty_pgs[d] == page)
            return 1;
    }
    return 0;
}

void mvpu_jit_check_smc(struct mvpu_jit_state *js, const uint8_t *ram, uint32_t ram_size)
{
    if (!js->blocks)
        return;
    if (js->user_blocks)
        js->user_seen = 1U;
    if (js->user_seen && !js->user_blocks)
        return;
    int check_kern = !js->user_seen;
#if defined(__aarch64__) && !defined(HOST_SIM)
    for (uint32_t s = 0; s < MVPU64_JIT_SLOTS; s++) {
        uint32_t len = js->user_len[s];
        if (!len || !js->table[s].entry)
            continue;
        uint32_t pc = js->table[s].pc_lo;
        if (!check_kern && pc >= 0x80000000U)
            continue;
        uint32_t ofs = (pc >= 0x80000000U) ? ((pc - 0x80000000U) + 0x200000U) : pc;
        if (ofs + len <= ram_size) {
            uintptr_t p = (uintptr_t)(ram + ofs) & ~(uintptr_t)63U;
            uintptr_t end = ((uintptr_t)(ram + ofs + len) + 63U) & ~(uintptr_t)63U;
            for (; p < end; p += 64U)
                __asm__ volatile("dc civac, %0" : : "r"(p) : "memory");
        }
    }
    __asm__ volatile("dsb sy" : : : "memory");
#endif
    int kern_smc = 0;
    uint32_t dirty_pgs[64];
    uint32_t ndirty = 0U;
    int dirty_ovf = 0;
    uint64_t dirty_bm[4] = { 0ULL, 0ULL, 0ULL, 0ULL };

    for (uint32_t s = 0; s < MVPU64_JIT_SLOTS; s++) {
        uint32_t len = js->user_len[s];
        if (!len || !js->table[s].entry)
            continue;
        uint32_t pc = js->table[s].pc_lo;
        if (pc < 0x80000000U) {
            if (dirty_ovf)
                continue;
            uint32_t page = pc & ~0xfffU;
            if (smc_page_dirty(page, 0, dirty_pgs, ndirty, dirty_bm))
                continue;
            if (pc + len > ram_size || jit_hash_ram_bytes(ram, pc, len) != js->user_fp[s]) {
                if (ndirty < 64U) {
                    uint32_t b = (page >> 12) & 255U;
                    dirty_pgs[ndirty++] = page;
                    dirty_bm[b >> 6] |= (1ULL << (b & 63U));
                } else {
                    dirty_ovf = 1;
                }
            }
        } else if (check_kern) {
            uint32_t ofs = (pc - 0x80000000U) + 0x200000U;
            if (ofs + len > ram_size || jit_hash_ram_bytes(ram, ofs, len) != js->user_fp[s]) {
                struct mvpu_jit_prof *pe = prof_find(js, pc);
                if (pe->smc_cnt < 255U) pe->smc_cnt++;
                pe->score = 0U;
                if (pe->smc_cnt >= 2U)
                    pe->bad = 1U;
                kern_smc = 1;
            }
        }
    }

    uint32_t hot_user_smc = 0U;
    if (ndirty || dirty_ovf) {
        for (uint32_t k = 0; k < MVPU64_JIT_SLOTS; k++) {
            if (!js->user_len[k] || !js->table[k].entry)
                continue;
            uint32_t pc = js->table[k].pc_lo;
            if (pc < 0x80000000U &&
                smc_page_dirty(pc & ~0xfffU, dirty_ovf, dirty_pgs, ndirty, dirty_bm)) {
                if ((js->table[k].entry >> 17) <= MVPU64_JIT_HOT_SLOTS)
                    hot_user_smc++;
                js->table[k].pc_lo = 0U;
                js->table[k].entry = 0U;
                js->user_fp[k] = 0U;
                js->user_len[k] = 0U;
                if (js->user_blocks) js->user_blocks--;
                if (js->blocks) js->blocks--;
            }
        }
        for (uint32_t p = 0; p < js->npatches; p++) {
            uint32_t tpc = js->patches[p].tgt_pc;
            if (tpc && tpc < 0x80000000U &&
                smc_page_dirty(tpc & ~0xfffU, dirty_ovf, dirty_pgs, ndirty, dirty_bm))
                js->patches[p].tgt_pc = 0U;
        }
        for (uint32_t i = 0; i < 8192U; i++) {
            uint32_t pc = js->prof[i].pc;
            if (pc && pc < 0x80000000U &&
                smc_page_dirty(pc & ~0xfffU, dirty_ovf, dirty_pgs, ndirty, dirty_bm)) {
                js->prof[i].score = 0U;
                js->prof[i].bad = 0U;
            }
        }
        uint32_t dst = 0U;
        for (uint32_t i = 0; i < js->ncont_spans; i++) {
            uint32_t slo = js->cont_spans[i].lo;
            if (slo < 0x80000000U &&
                smc_page_dirty(slo & ~0xfffU, dirty_ovf, dirty_pgs, ndirty, dirty_bm))
                continue;
            js->cont_spans[dst++] = js->cont_spans[i];
        }
        js->ncont_spans = dst;
        js->dirty = 1U;
    }
    js->hot_dead += hot_user_smc;
    if (kern_smc || js->hot_dead >= 24U)
        mvpu_jit_repack(js, ram, ram_size);
}

static struct mvpu_jit_prof *prof_lookup(struct mvpu_jit_state *js, uint32_t pc)
{
    uint32_t h = ((pc >> 1) ^ (pc >> 14)) & 8191U;
    for (uint32_t i = 0; i < 8U; i++) {
        struct mvpu_jit_prof *e = &js->prof[(h + i) & 8191U];
        if (e->pc == pc)
            return e;
        if (!e->pc)
            return NULL;
    }
    return NULL;
}

static struct mvpu_jit_prof *prof_find(struct mvpu_jit_state *js, uint32_t pc)
{
    uint32_t h = ((pc >> 1) ^ (pc >> 14)) & 8191U;
    struct mvpu_jit_prof *victim = &js->prof[h];
    for (uint32_t i = 0; i < 8U; i++) {
        struct mvpu_jit_prof *e = &js->prof[(h + i) & 8191U];
        if (e->pc == pc)
            return e;
        if (!e->pc) {
            e->pc = pc;
            e->score = 0U;
            e->bad = 0U;
            e->smc_cnt = 0U;
            return e;
        }
        if (e->score < victim->score)
            victim = e;
    }
    victim->pc = pc;
    victim->score = 0U;
    victim->bad = 0U;
    victim->smc_cnt = 0U;
    return victim;
}

static int prof_cmp_desc(const void *a, const void *b)
{
    uint32_t sa = ((const struct mvpu_jit_prof *)a)->score;
    uint32_t sb = ((const struct mvpu_jit_prof *)b)->score;
    if (sb > sa) return 1;
    if (sb < sa) return -1;
    uint32_t pa = ((const struct mvpu_jit_prof *)a)->pc;
    uint32_t pb = ((const struct mvpu_jit_prof *)b)->pc;
    if (pa < pb) return -1;
    if (pa > pb) return 1;
    return 0;
}

struct warm_cand {
    uint32_t pc;
    uint32_t score;
    uint32_t pg_key;
    uint32_t grp_score;
};

static int warm_cmp_pc_asc(const void *a, const void *b)
{
    uint32_t pa = ((const struct warm_cand *)a)->pc;
    uint32_t pb = ((const struct warm_cand *)b)->pc;
    if (pa < pb) return -1;
    if (pa > pb) return 1;
    return 0;
}

static int warm_cmp_grp_desc(const void *a, const void *b)
{
    const struct warm_cand *wa = (const struct warm_cand *)a;
    const struct warm_cand *wb = (const struct warm_cand *)b;
    if (wb->grp_score > wa->grp_score) return 1;
    if (wb->grp_score < wa->grp_score) return -1;
    if (wa->pg_key < wb->pg_key) return -1;
    if (wa->pg_key > wb->pg_key) return 1;
    if (wa->pc < wb->pc) return -1;
    if (wa->pc > wb->pc) return 1;
    return 0;
}

void mvpu_jit_decay_prof(struct mvpu_jit_state *js)
{
    for (uint32_t i = 0; i < 8192U; i++)
        js->prof[i].score >>= 1;
    js->hot_min_score >>= 1;
}

void mvpu_jit_repack(struct mvpu_jit_state *js, const uint8_t *ram, uint32_t ram_size)
{
    struct mvpu_jit_prof cand[4096];
    uint32_t ncand = 0U;
    for (uint32_t i = 0; i < 8192U; i++) {
        struct mvpu_jit_prof *e = &js->prof[i];
        if (!e->pc || e->bad || e->score < ((e->pc < 0x80000000U) ? 4U : 16U))
            continue;
        if (e->pc >= 0x80000000U) {
            if (e->pc < js->text_lo || e->pc >= js->text_hi)
                continue;
        } else if (e->pc >= ram_size) {
            continue;
        }
        if (ncand < 4096U)
            cand[ncand++] = *e;
    }
    qsort(cand, ncand, sizeof(cand[0]), prof_cmp_desc);

    memset(js->table, 0, sizeof(js->table));
    memset(js->user_fp, 0, sizeof(js->user_fp));
    memset(js->user_len, 0, sizeof(js->user_len));
    jit_reset_alloc(js);
    js->gen++;
    js->code_len = 0U;
    js->blocks = 0U;
    js->user_blocks = 0U;
    js->npatches = 0U;
    js->nmisses = 0U;
    js->full_rejects = 0U;
    js->resets++;
    js->dirty = 1U;

    uint32_t min_hot = 0U;
    int hot_full = 0;
    for (uint32_t i = 0; i < ncand; i++) {
        if (js->cur_hot_off + 256U > MVPU64_JIT_HOT_SIZE) {
            hot_full = 1;
            break;
        }
        uint32_t pc = cand[i].pc;
        int is_kern = (pc >= 0x80000000U);
        if (!is_kern && cand[i].score < 16U)
            continue;
        if (span_interior(js, pc))
            continue;
        uint32_t p0 = js->npatches;
        js->last_ret_pc = 0U;
        js->last_cont_pc = 0U;
        if (mvpu_jit_compile_zone(js, ram, ram_size, pc, 1, -1) > 0) {
            min_hot = cand[i].score;
            uint32_t rpc = js->last_ret_pc;
            uint32_t cpc = js->last_cont_pc;
            uint32_t p1 = js->npatches;
            if (cpc && (!is_kern ? (cand[i].score >= 24U) : (cand[i].score >= 64U))) {
                uint32_t hi = cpc;
                int max_cd = !is_kern ? 24 : 4;
                int cd = 0;
                for (; cd < max_cd && cpc && ((cpc ^ pc) < 8192U) &&
                    !span_interior(js, cpc) &&
                    js->cur_hot_off + 256U <= MVPU64_JIT_HOT_SIZE; cd++) {
                    js->last_cont_pc = 0U;
                    if (mvpu_jit_compile_zone(js, ram, ram_size, cpc, 1, -1) <= 0)
                        break;
                    int cs = jit_table_find(js, cpc);
                    if (cs >= 0 && cpc + js->user_len[cs] > hi)
                        hi = cpc + js->user_len[cs];
                    cpc = js->last_cont_pc;
                }
                if (cd >= 2)
                    span_add(js, pc, hi);
            }
            if (cand[i].score >= 24U && js->cur_hot_off + 256U <= MVPU64_JIT_HOT_SIZE) {
                uint32_t tgt_min = cand[i].score >> 3;
                if (tgt_min < 16U) tgt_min = 16U;
                if (rpc && !span_interior(js, rpc)) {
                    const struct mvpu_jit_prof *te = prof_lookup(js, rpc);
                    if (te && !te->bad && te->score >= tgt_min)
                        mvpu_jit_compile_zone(js, ram, ram_size, rpc, 1, -1);
                }
                for (uint32_t p = p0; p < p1 && js->cur_hot_off + 256U <= MVPU64_JIT_HOT_SIZE; p++) {
                    uint32_t tgt = js->patches[p].tgt_pc;
                    if (!tgt || span_interior(js, tgt))
                        continue;
                    struct mvpu_jit_prof *te = prof_lookup(js, tgt);
                    if (!te || te->bad || te->score < tgt_min)
                        continue;
                    if (te->score < (cand[i].score >> 1))
                        te->score = cand[i].score >> 1;
                    mvpu_jit_compile_zone(js, ram, ram_size, tgt, 1, -1);
                }
            }
        }
    }

    struct warm_cand wc[4096];
    uint32_t nw = 0U;
    for (uint32_t i = 0; i < ncand; i++) {
        uint32_t pc = cand[i].pc;
        if (jit_table_find(js, pc) >= 0 || span_interior(js, pc))
            continue;
        if (pc >= 0x80000000U && cand[i].score < JIT_KERN_WARM_MIN)
            continue;
        wc[nw].pc = pc;
        wc[nw].score = cand[i].score;
        wc[nw].pg_key = pc & ~0xfffU;
        wc[nw].grp_score = 0U;
        nw++;
    }
    if (nw > 1U) {
        qsort(wc, nw, sizeof(wc[0]), warm_cmp_pc_asc);
        uint32_t a = 0U;
        while (a < nw) {
            uint32_t key = wc[a].pg_key;
            uint32_t sum = 0U;
            uint32_t b = a;
            while (b < nw && wc[b].pg_key == key) {
                sum += wc[b].score;
                b++;
            }
            for (uint32_t k = a; k < b; k++)
                wc[k].grp_score = sum;
            a = b;
        }
        qsort(wc, nw, sizeof(wc[0]), warm_cmp_grp_desc);
    }

    uint32_t warm_pg_lim = MVPU64_JIT_HOT_SLOTS + 1U + JIT_WARM_REPACK_PAGES;
    if (warm_pg_lim > MVPU64_JIT_MAX_PAGES - 1U)
        warm_pg_lim = MVPU64_JIT_MAX_PAGES - 1U;
    uint32_t prev_pg_key = 0xffffffffU;
    uint32_t grp_start_wpg = js->cur_warm_page;
    for (uint32_t i = 0; i < nw; i++) {
        if (js->cur_warm_page >= warm_pg_lim)
            break;
        if (js->blocks >= MVPU64_JIT_MAX_BLOCKS)
            break;
        uint32_t pc = wc[i].pc;
        if (jit_table_find(js, pc) >= 0 || span_interior(js, pc))
            continue;
        uint32_t pg_key = wc[i].pg_key;
        if (pg_key != prev_pg_key) {
            if (prev_pg_key != 0xffffffffU) {
                for (uint32_t p = grp_start_wpg; p < js->cur_warm_page; p++)
                    js->warm_off[p] = MVPU64_JIT_PAGE_SIZE;
                grp_start_wpg = js->cur_warm_page;
            }
            prev_pg_key = pg_key;
        }
        uint32_t p0 = js->npatches;
        js->last_ret_pc = 0U;
        js->last_cont_pc = 0U;
        if (mvpu_jit_compile_zone(js, ram, ram_size, pc, 0, -1) > 0) {
            uint32_t rpc = js->last_ret_pc;
            uint32_t cpc = js->last_cont_pc;
            uint32_t p1 = js->npatches;
            if (cpc && wc[i].score >= 8U) {
                uint32_t hi = cpc;
                int max_cd = (wc[i].score >= 16U) ? 24 : 8;
                int cd = 0;
                for (; cd < max_cd && cpc &&
                    (cpc & ~0xfffU) == pg_key &&
                    !span_interior(js, cpc) &&
                    js->cur_warm_page < warm_pg_lim; cd++) {
                    js->last_cont_pc = 0U;
                    if (mvpu_jit_compile_zone(js, ram, ram_size, cpc, 0, -1) <= 0)
                        break;
                    int cs = jit_table_find(js, cpc);
                    if (cs >= 0 && cpc + js->user_len[cs] > hi)
                        hi = cpc + js->user_len[cs];
                    cpc = js->last_cont_pc;
                }
                if (cd >= 2)
                    span_add(js, pc, hi);
            }
            if (wc[i].score >= 24U && js->cur_warm_page < warm_pg_lim) {
                if (rpc && (rpc & ~0xfffU) == pg_key && !span_interior(js, rpc)) {
                    const struct mvpu_jit_prof *te = prof_lookup(js, rpc);
                    uint32_t min_sc = (rpc < 0x80000000U) ? 4U : JIT_KERN_WARM_MIN;
                    if (te && !te->bad && te->score >= min_sc)
                        mvpu_jit_compile_zone(js, ram, ram_size, rpc, 0, -1);
                }
                for (uint32_t p = p0; p < p1 && js->cur_warm_page < warm_pg_lim; p++) {
                    uint32_t tgt = js->patches[p].tgt_pc;
                    if (!tgt || (tgt & ~0xfffU) != pg_key || span_interior(js, tgt))
                        continue;
                    struct mvpu_jit_prof *te = prof_lookup(js, tgt);
                    uint32_t min_sc = (tgt < 0x80000000U) ? 4U : JIT_KERN_WARM_MIN;
                    if (!te || te->bad || te->score < min_sc)
                        continue;
                    if (te->score < (wc[i].score >> 1))
                        te->score = wc[i].score >> 1;
                    mvpu_jit_compile_zone(js, ram, ram_size, tgt, 0, -1);
                }
            }
        }
    }

    mvpu_jit_sort_misses(js);
    for (uint32_t i = 0; i < 8192U; i++) {
        uint32_t s = js->prof[i].score;
        js->prof[i].score = s - (s >> 2);
    }
    js->hot_min_score = hot_full ? (min_hot - (min_hot >> 2)) : 0U;
}

int mvpu_jit_seed_hot(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, uint32_t pc_lo)
{
    uint32_t q[16];
    uint32_t qh = 0U, qt = 0U;
    int compiled = 0;
    if (pc_lo < js->text_lo || pc_lo >= js->text_hi)
        return 0;
    q[qt++] = pc_lo;
    while (qh < qt && compiled < 12 && js->cur_hot_off + 256U <= MVPU64_JIT_HOT_SIZE) {
        uint32_t pc = q[qh++];
        if (jit_table_find(js, pc) >= 0)
            continue;
        struct mvpu_jit_prof *e = prof_find(js, pc);
        if (e->score < 256U) e->score = 256U;
        uint32_t p0 = js->npatches;
        js->last_ret_pc = 0U;
        js->last_cont_pc = 0U;
        if (mvpu_jit_compile_zone(js, ram, ram_size, pc, 1, -1) <= 0)
            continue;
        compiled++;
        uint32_t nexts[6];
        uint32_t nn = 0U;
        if (js->last_cont_pc) nexts[nn++] = js->last_cont_pc;
        if (js->last_ret_pc) nexts[nn++] = js->last_ret_pc;
        for (uint32_t p = p0; p < js->npatches && nn < 6U; p++) {
            uint32_t tgt = js->patches[p].tgt_pc;
            if (tgt >= js->text_lo && tgt < js->text_hi)
                nexts[nn++] = tgt;
        }
        for (uint32_t i = 0; i < nn && qt < 16U; i++) {
            int dup = 0;
            for (uint32_t k = 0; k < qt; k++) {
                if (q[k] == nexts[i]) { dup = 1; break; }
            }
            if (!dup) q[qt++] = nexts[i];
        }
    }
    if (js->misses_dirty)
        mvpu_jit_sort_misses(js);
    return compiled;
}

int mvpu_jit_record_hot(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, const uint32_t *pcs, uint32_t n)
{
    int compiled = 0;
    const uint32_t follow_limit = (MVPU64_JIT_SIZE * 2U) / 3U;
    uint32_t pending[MVPU64_JIT_HOT_N];
    uint32_t npend = 0U;

    for (uint32_t i = 0; i < n; i++) {
        uint32_t raw = pcs[i];
        if (!raw)
            break;
        uint32_t add = (raw & 1U) ? 32U : 4U;
        uint32_t pc = raw & ~1U;
        if (pc >= 0x80000000U) {
            if (pc < js->text_lo || pc >= js->text_hi)
                continue;
        } else if (pc >= ram_size) {
            continue;
        }
        struct mvpu_jit_prof *e = prof_find(js, pc);
        e->score += add;
        if (e->score > 1024U)
            e->score = 1024U;
        int hit = jit_table_find(js, pc);
        if (hit >= 0) {
            if (MVPU64_JIT_HOT_SLOTS > 0U) {
                uint32_t pg = js->table[hit].entry >> 17;
                if (pg > MVPU64_JIT_HOT_SLOTS && e->score >= 24U) {
                    if (js->cur_hot_off + 96U <= MVPU64_JIT_HOT_SIZE &&
                        mvpu_jit_compile_zone(js, ram, ram_size, pc, 1, hit) > 0)
                        compiled++;
                    else if (e->score >= 32U && e->score >= (js->hot_min_score >> 1))
                        js->warm_hot_cnt++;
                }
            }
            continue;
        }
        if (e->bad || (raw & 1U))
            continue;
        if (span_interior(js, pc))
            continue;
        int is_user = (pc < 0x80000000U);
        if (e->score >= (is_user ? 4U : 16U) && npend < MVPU64_JIT_HOT_N)
            pending[npend++] = pc;
    }

    if (npend > 1U)
        qsort(pending, npend, sizeof(pending[0]), u32_cmp_asc);

    uint32_t prev_pc = 0xffffffffU;
    for (uint32_t i = 0; i < npend; i++) {
        uint32_t pc = pending[i];
        if (pc == prev_pc)
            continue;
        prev_pc = pc;
        if (jit_table_find(js, pc) >= 0 || span_interior(js, pc))
            continue;
        struct mvpu_jit_prof *e = prof_lookup(js, pc);
        if (!e || e->bad)
            continue;
        int is_user = (pc < 0x80000000U);
        int hot_space = (js->cur_hot_off + 256U <= MVPU64_JIT_HOT_SIZE);
        if (!is_user && !hot_space && e->score < 128U)
            continue;
        uint32_t base = jit_set_base(pc);
        int free_slot = -1;
        if (!js->table[base].entry) free_slot = (int)base;
        else if (!js->table[base + 1U].entry) free_slot = (int)(base + 1U);
        else if (e->score >= 16U) {
            const struct mvpu_jit_prof *p0 = prof_lookup(js, js->table[base].pc_lo);
            const struct mvpu_jit_prof *p1 = prof_lookup(js, js->table[base + 1U].pc_lo);
            uint32_t s0 = p0 ? p0->score : 0U;
            uint32_t s1 = p1 ? p1->score : 0U;
            uint32_t min_s = (s0 <= s1) ? s0 : s1;
            int min_w = (s0 <= s1) ? (int)base : (int)(base + 1U);
            if (e->score > 2ULL * min_s)
                free_slot = min_w;
        }
        if (free_slot < 0)
            continue;
        uint32_t p0 = js->npatches;
        int want_hot = is_user ? (hot_space && e->score >= 16U) : 1;
        js->last_ret_pc = 0U;
        js->last_cont_pc = 0U;
        int rc = mvpu_jit_compile_zone(js, ram, ram_size, pc, want_hot, free_slot);
        if (rc > 0) {
            uint32_t rpc = js->last_ret_pc;
            uint32_t cpc = js->last_cont_pc;
            compiled++;
            if (cpc) {
                uint32_t hi = cpc;
                int max_cd = (e->score >= 8U) ? 24 : 4;
                int cd = 0;
                for (; cd < max_cd && cpc && ((cpc ^ pc) < 8192U) &&
                    !span_interior(js, cpc) &&
                    (is_user || e->score >= 16U) && js->code_len < follow_limit &&
                    js->cur_warm_page < MVPU64_JIT_MAX_PAGES - 1U; cd++) {
                    int fhs = (js->cur_hot_off + 256U <= MVPU64_JIT_HOT_SIZE);
                    if (cpc >= 0x80000000U && !fhs)
                        break;
                    int fhot = (cpc >= 0x80000000U) ? 1 : (want_hot && fhs);
                    js->last_cont_pc = 0U;
                    if (mvpu_jit_compile_zone(js, ram, ram_size, cpc, fhot, -1) <= 0)
                        break;
                    compiled++;
                    int cs = jit_table_find(js, cpc);
                    if (cs >= 0 && cpc + js->user_len[cs] > hi)
                        hi = cpc + js->user_len[cs];
                    cpc = js->last_cont_pc;
                }
                if (cd >= 2)
                    span_add(js, pc, hi);
            }
            if (e->score >= 16U && js->code_len < follow_limit) {
                if (rpc && js->cur_warm_page < MVPU64_JIT_MAX_PAGES - 1U && !span_interior(js, rpc)) {
                    int rhs = (js->cur_hot_off + 256U <= MVPU64_JIT_HOT_SIZE);
                    int rhot = (rpc >= 0x80000000U) ? 1 : (want_hot && rhs);
                    if (rpc < 0x80000000U || rhs) {
                        if (mvpu_jit_compile_zone(js, ram, ram_size, rpc, rhot, -1) > 0)
                            compiled++;
                    }
                }
                uint32_t p1 = js->npatches;
                uint32_t max_f = (e->score >= 32U) ? 2U : 1U;
                uint32_t lim = (p1 - p0 > max_f) ? (p0 + max_f) : p1;
                for (uint32_t p = p0; p < lim && js->code_len < follow_limit; p++) {
                    uint32_t tgt = js->patches[p].tgt_pc;
                    if (tgt && js->cur_warm_page < MVPU64_JIT_MAX_PAGES - 1U && !span_interior(js, tgt)) {
                        int ths = (js->cur_hot_off + 256U <= MVPU64_JIT_HOT_SIZE);
                        if (tgt >= 0x80000000U && !ths)
                            continue;
                        int thot = (tgt >= 0x80000000U) ? 1 : (want_hot && ths);
                        js->last_cont_pc = 0U;
                        if (mvpu_jit_compile_zone(js, ram, ram_size, tgt, thot, -1) > 0)
                            compiled++;
                    }
                }
            }
        }
        else if (rc == -2) js->full_rejects++;
        else if (rc == -1 && !js->table[free_slot].entry) e->bad = 1U;
    }
    if (js->misses_dirty)
        mvpu_jit_sort_misses(js);
    return compiled;
}
