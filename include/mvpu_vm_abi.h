#ifndef MVPU_VM_ABI_H
#define MVPU_VM_ABI_H

#include <stdint.h>

#define MVPU_VM_RAM_BASE 0x80000000U
#define MVPU_VM_TX_SIZE 4096U
#define MVPU_VM_RX_SIZE 1024U
#define MVPU_VM_TX_MASK (MVPU_VM_TX_SIZE - 1U)
#define MVPU_VM_RX_MASK (MVPU_VM_RX_SIZE - 1U)

#define MVPU_VM_EXIT_BUDGET 0U
#define MVPU_VM_EXIT_WFI 1U
#define MVPU_VM_EXIT_TXFULL 2U
#define MVPU_VM_EXIT_POWEROFF 0x5555U
#define MVPU_VM_EXIT_REBOOT 0x7777U
#define MVPU_VM_EXIT_FAULT 0xdeadU

struct mvpu_rv32_state {
    uint32_t regs[32];
    uint32_t pc;
    uint32_t mstatus;
    uint32_t cyclel;
    uint32_t cycleh;
    uint32_t timerl;
    uint32_t timerh;
    uint32_t timermatchl;
    uint32_t timermatchh;
    uint32_t mscratch;
    uint32_t mtvec;
    uint32_t mie;
    uint32_t mip;
    uint32_t mepc;
    uint32_t mtval;
    uint32_t mcause;
    uint32_t extraflags;
};

struct mvpu_vm_ctrl {
    uint32_t ram_iova;
    uint32_t ram_size;
    uint32_t step_budget;
    uint32_t batch_size;
    uint32_t elapsed_us;
    uint32_t use_cache;
    uint32_t exit_code;
    uint32_t instrs_done;
    uint32_t cache_hits;
    uint32_t cache_misses;
    uint32_t cache_writebacks;
    uint32_t simd_selftest;
    uint32_t tx_head;
    uint32_t tx_tail;
    uint32_t rx_head;
    uint32_t rx_tail;
    struct mvpu_rv32_state cpu;
    uint8_t tx_buf[MVPU_VM_TX_SIZE];
    uint8_t rx_buf[MVPU_VM_RX_SIZE];
};

#endif
