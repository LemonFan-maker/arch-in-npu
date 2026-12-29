#ifndef MVPU_JIT_H
#define MVPU_JIT_H

#include "mvpu_rv64_abi.h"
#include <stddef.h>
#include <stdint.h>

#define MVPU64_JIT_MAX_BLOCKS 4096U
#define MVPU64_JIT_MAX_PATCHES 16384U
#define MVPU64_JIT_ENTRY_PC MVPU64_JIT_BASE
#define MVPU64_JIT_CHAIN_OFF 0x100U
#define MVPU64_JIT_EXIT_OFF 0x220U
#define MVPU64_JIT_UEXIT_OFF 0x240U
#define MVPU64_JIT_VL_DR_OFF 0x280U
#define MVPU64_JIT_VL_DW_OFF 0x288U
#define MVPU64_JIT_VL_DR8_OFF 0x290U
#define MVPU64_JIT_VL_DW8_OFF 0x298U
#define MVPU64_JIT_MISS_OFF 0x300U
#define MVPU64_JIT_SMP_CHK_OFF 0x780U
#define MVPU64_JIT_CODE_OFF MVPU64_JIT_RESIDENT_SIZE
#define MVPU64_JIT_MAX_OPS 48U
#define MVPU64_VL_MASK_JIT 0x1ff
#define MVPU64_JIT_TBL_ADDR 0x19670000U
#define MVPU64_JIT_X_ADDR 0x19645400U
#define MVPU64_JIT_PC_ADDR 0x19645600U
#define MVPU64_JIT_VL_DR_ADDR 0x19648000U
#define MVPU64_JIT_VL_DW_ADDR 0x1964a000U
#define MVPU64_JIT_VL_PC_ADDR 0x1964c000U

struct mvpu_jit_patch {
    uint16_t page_id;
    uint16_t site_off;
    uint32_t tgt_pc;
};

struct mvpu_jit_prof {
    uint32_t pc;
    uint32_t score;
    uint8_t bad;
    uint8_t smc_cnt;
};

struct mvpu_jit_span {
    uint32_t lo;
    uint32_t hi;
};

struct mvpu_jit_state {
    uint8_t resident[MVPU64_JIT_RESIDENT_SIZE];
    uint8_t pool[MVPU64_JIT_POOL_SIZE];
    uint32_t code_len;
    uint32_t cur_hot_off;
    uint32_t hot_pages;
    uint32_t cur_warm_page;
    uint32_t cur_warm_off;
    uint32_t hot_dirty_lo;
    uint32_t hot_dirty_hi;
    uint32_t warm_dirty_lo;
    uint32_t warm_dirty_hi;
    uint32_t gen;
    uint32_t misses_dirty;
    uint32_t warm_hot_cnt;
    uint32_t warm_full_slices;
    uint32_t hot_dead;
    uint32_t hot_min_score;
    uint32_t user_seen;
    uint32_t ncont_spans;
    struct mvpu_jit_span cont_spans[64];
    uint16_t warm_off[MVPU64_JIT_MAX_PAGES];
    struct mvpu_jit_slot table[MVPU64_JIT_SLOTS];
    uint32_t blocks;
    uint32_t text_lo;
    uint32_t text_hi;
    uint32_t fmem_pcs[11];
    uint32_t last_ret_pc;
    uint32_t last_cont_pc;
    uint32_t dirty;
    uint32_t no_stores;
    uint32_t no_fence_nop;
    uint32_t user_blocks;
    uint32_t full_rejects;
    uint32_t resets;
    uint32_t npatches;
    struct mvpu_jit_patch patches[MVPU64_JIT_MAX_PATCHES];
    uint32_t nmisses;
    struct mvpu_jit_miss_ent misses[MVPU64_JIT_MAX_MISSES];
    uint32_t user_fp[MVPU64_JIT_SLOTS];
    uint16_t user_len[MVPU64_JIT_SLOTS];
    struct mvpu_jit_prof prof[8192];
};

void mvpu_jit_init(struct mvpu_jit_state *js, uint32_t text_lo, uint32_t text_hi);
void mvpu_jit_reset(struct mvpu_jit_state *js);
void mvpu_jit_decay_prof(struct mvpu_jit_state *js);
void mvpu_jit_repack(struct mvpu_jit_state *js, const uint8_t *ram, uint32_t ram_size);
int mvpu_jit_seed_hot(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, uint32_t pc_lo);
void mvpu_jit_check_smc(struct mvpu_jit_state *js, const uint8_t *ram, uint32_t ram_size);
void mvpu_jit_sort_misses(struct mvpu_jit_state *js);
int mvpu_jit_compile_block(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, uint32_t pc_lo);
int mvpu_jit_compile_zone(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, uint32_t pc_lo, int want_hot, int force_slot);
int mvpu_jit_record_hot(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, const uint32_t *pcs, uint32_t n);

#endif
