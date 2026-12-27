#ifndef MVPU_JIT_H
#define MVPU_JIT_H

#include "mvpu_rv64_abi.h"
#include <stddef.h>
#include <stdint.h>

#define MVPU64_JIT_MAX_BLOCKS 800U
#define MVPU64_JIT_ENTRY_PC MVPU64_JIT_BASE
#define MVPU64_JIT_CHAIN_OFF 0x80U
#define MVPU64_JIT_CODE_OFF 0x100U
#define MVPU64_JIT_MAX_OPS 40U
#define MVPU64_VL_MASK_JIT 0x1ff
#define MVPU64_JIT_TBL_ADDR 0x19679000U
#define MVPU64_JIT_X_ADDR 0x19645400U
#define MVPU64_JIT_PC_ADDR 0x19645600U
#define MVPU64_JIT_VL_DR_ADDR 0x19648000U
#define MVPU64_JIT_VL_DW_ADDR 0x1964a000U

struct mvpu_jit_state {
    uint8_t code[MVPU64_JIT_SIZE];
    uint32_t code_len;
    struct mvpu_jit_slot table[MVPU64_JIT_SLOTS];
    uint32_t blocks;
    uint32_t text_lo;
    uint32_t text_hi;
    uint32_t dirty;
    uint32_t no_stores;
    uint32_t seen_pc[4096];
    uint32_t seen_cnt[4096];
};

void mvpu_jit_init(struct mvpu_jit_state *js, uint32_t text_lo, uint32_t text_hi);
int mvpu_jit_compile_block(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, uint32_t pc_lo);
int mvpu_jit_record_hot(struct mvpu_jit_state *js, const uint8_t *ram,
    uint32_t ram_size, const uint32_t *pcs, uint32_t n);

#endif
