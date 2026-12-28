#include "mvpu_jit_internal.h"

#include <stdlib.h>
#include <string.h>

void mvpu_jit_init(struct mvpu_jit_state *js, uint32_t text_lo, uint32_t text_hi)
{
    memset(js, 0, sizeof(*js));
    js->text_lo = text_lo;
    js->text_hi = text_hi;
    struct emit_buf eb = { js->code, 0, MVPU64_JIT_CODE_OFF, 0 };
    jit_build_trampoline(&eb, text_lo, text_hi);
    js->code_len = MVPU64_JIT_CODE_OFF;
    js->dirty = 1U;
}

void mvpu_jit_reset(struct mvpu_jit_state *js)
{
    memset(js->table, 0, sizeof(js->table));
    memset(js->user_fp, 0, sizeof(js->user_fp));
    memset(js->user_len, 0, sizeof(js->user_len));
    memset(js->prof, 0, sizeof(js->prof));
    js->code_len = MVPU64_JIT_CODE_OFF;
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

void mvpu_jit_check_smc(struct mvpu_jit_state *js, const uint8_t *ram, uint32_t ram_size)
{
    if (!js->user_blocks)
        return;
    for (uint32_t s = 0; s < MVPU64_JIT_SLOTS; s++) {
        uint32_t len = js->user_len[s];
        if (!len)
            continue;
        uint32_t ofs = js->table[s].pc_lo;
        if (ofs + len > ram_size || jit_hash_ram_bytes(ram, ofs, len) != js->user_fp[s]) {
            uint32_t page = ofs & ~0xfffU;
            for (uint32_t k = 0; k < MVPU64_JIT_SLOTS; k++) {
                if (js->user_len[k] && (js->table[k].pc_lo & ~0xfffU) == page) {
                    js->table[k].pc_lo = 0U;
                    js->table[k].entry = 0U;
                    js->user_fp[k] = 0U;
                    js->user_len[k] = 0U;
                    if (js->user_blocks) js->user_blocks--;
                }
            }
            for (uint32_t p = 0; p < js->npatches; p++) {
                if (js->patches[p].tgt_pc && (js->patches[p].tgt_pc & ~0xfffU) == page)
                    js->patches[p].tgt_pc = 0U;
            }
            js->dirty = 1U;
        }
    }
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
            return e;
        }
        if (e->score < victim->score)
            victim = e;
    }
    victim->pc = pc;
    victim->score = 0U;
    victim->bad = 0U;
    return victim;
}

static int prof_cmp_desc(const void *a, const void *b)
{
    uint32_t sa = ((const struct mvpu_jit_prof *)a)->score;
    uint32_t sb = ((const struct mvpu_jit_prof *)b)->score;
    if (sb > sa) return 1;
    if (sb < sa) return -1;
    return 0;
}

void mvpu_jit_repack(struct mvpu_jit_state *js, const uint8_t *ram, uint32_t ram_size)
{
    struct mvpu_jit_prof cand[4096];
    uint32_t ncand = 0U;
    for (uint32_t i = 0; i < 8192U; i++) {
        struct mvpu_jit_prof *e = &js->prof[i];
        if (!e->pc || e->bad || e->score < 4U)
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
    js->code_len = MVPU64_JIT_CODE_OFF;
    js->blocks = 0U;
    js->user_blocks = 0U;
    js->npatches = 0U;
    js->nmisses = 0U;
    js->full_rejects = 0U;
    js->resets++;
    js->dirty = 1U;

    for (uint32_t i = 0; i < ncand; i++) {
        if (js->code_len + 256U > MVPU64_JIT_SIZE)
            break;
        uint32_t p0 = js->npatches;
        if (mvpu_jit_compile_block(js, ram, ram_size, cand[i].pc) > 0 && cand[i].score >= 24U) {
            uint32_t rpc = js->last_ret_pc;
            uint32_t p1 = js->npatches;
            if (rpc && js->code_len + 512U <= MVPU64_JIT_SIZE) {
                const struct mvpu_jit_prof *te = prof_lookup(js, rpc);
                if (te && !te->bad && te->score >= 8U)
                    mvpu_jit_compile_block(js, ram, ram_size, rpc);
            }
            for (uint32_t p = p0; p < p1; p++) {
                uint32_t tgt = js->patches[p].tgt_pc;
                if (!tgt || js->code_len + 512U > MVPU64_JIT_SIZE)
                    continue;
                struct mvpu_jit_prof *te = prof_lookup(js, tgt);
                if (!te || te->bad || te->score < 8U)
                    continue;
                if (te->score < (cand[i].score >> 1))
                    te->score = cand[i].score >> 1;
                mvpu_jit_compile_block(js, ram, ram_size, tgt);
            }
        }
    }
    for (uint32_t i = 0; i < 8192U; i++)
        js->prof[i].score >>= 1;
}

int mvpu_jit_record_hot(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, const uint32_t *pcs, uint32_t n)
{
    int compiled = 0;
    const uint32_t follow_limit = (MVPU64_JIT_SIZE * 2U) / 3U;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t raw = pcs[i];
        if (!raw)
            continue;
        uint32_t add = (raw & 1U) ? 32U : 4U;
        uint32_t pc = raw & ~1U;
        if (pc >= 0x80000000U) {
            if (pc < js->text_lo || pc >= js->text_hi)
                continue;
        } else if (pc >= ram_size) {
            continue;
        }
        struct mvpu_jit_prof *e = prof_find(js, pc);
        if (e->score < 0x70000000U)
            e->score += add;
        if (e->bad || (raw & 1U))
            continue;
        uint32_t slot = jit_slot_idx(pc);
        if (js->table[slot].entry) {
            uint32_t old_pc = js->table[slot].pc_lo;
            if (old_pc != pc && e->score >= 16U) {
                const struct mvpu_jit_prof *old = prof_lookup(js, old_pc);
                if (!old || e->score > 2ULL * old->score)
                    js->full_rejects++;
            }
            continue;
        }
        if (e->score >= 4U) {
            uint32_t p0 = js->npatches;
            int rc = mvpu_jit_compile_block(js, ram, ram_size, pc);
            if (rc > 0) {
                uint32_t rpc = js->last_ret_pc;
                compiled++;
                if (js->code_len < follow_limit) {
                    if (rpc && js->code_len + 512U <= MVPU64_JIT_SIZE) {
                        if (mvpu_jit_compile_block(js, ram, ram_size, rpc) > 0)
                            compiled++;
                    }
                    uint32_t p1 = js->npatches;
                    uint32_t lim = (p1 - p0 > 2U) ? (p0 + 2U) : p1;
                    for (uint32_t p = p0; p < lim && js->code_len < follow_limit; p++) {
                        uint32_t tgt = js->patches[p].tgt_pc;
                        if (tgt && js->code_len + 512U <= MVPU64_JIT_SIZE) {
                            if (mvpu_jit_compile_block(js, ram, ram_size, tgt) > 0)
                                compiled++;
                        }
                    }
                }
            }
            else if (rc == -2) js->full_rejects++;
            else if (rc == -1 && !js->table[slot].entry) e->bad = 1U;
        }
    }
    return compiled;
}
