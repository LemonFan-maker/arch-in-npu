#ifndef MVPU_RV64_ABI_H
#define MVPU_RV64_ABI_H

#include <stdint.h>

#define MVPU64_RAM_BASE 0x80000000ULL
#define MVPU64_KERNEL_LOAD 0x80200000ULL
#define MVPU64_TX_SIZE 4096U
#define MVPU64_RX_SIZE 1024U
#define MVPU64_TX_MASK (MVPU64_TX_SIZE - 1U)
#define MVPU64_RX_MASK (MVPU64_RX_SIZE - 1U)

#define MVPU64_EXIT_BUDGET 0U
#define MVPU64_EXIT_WFI 1U
#define MVPU64_EXIT_TXFULL 2U
#define MVPU64_EXIT_VIRTIO_BLK 3U
#define MVPU64_EXIT_MDLA 4U
#define MVPU64_EXIT_VIRTIO_NET 5U
#define MVPU64_EXIT_POWEROFF 0x5555U
#define MVPU64_EXIT_REBOOT 0x7777U
#define MVPU64_EXIT_FAULT 0xdeadU

struct mvpu_rv64_cpu {
    uint64_t x[32];
    uint64_t f[32];
    uint64_t pc;
    uint64_t sstatus;
    uint64_t sie;
    uint64_t sip;
    uint64_t stvec;
    uint64_t scounteren;
    uint64_t sscratch;
    uint64_t sepc;
    uint64_t scause;
    uint64_t stval;
    uint64_t satp;
    uint64_t stimecmp;
    uint64_t timer;
    uint64_t cycle;
    uint64_t lr_addr;
    uint32_t fcsr;
    uint32_t priv;
    uint32_t wfi;
    uint32_t lr_valid;
};

struct mvpu_plic_state {
    uint32_t prio[32];
    uint32_t pending;
    uint32_t enable;
    uint32_t threshold;
    uint32_t claimed;
};

struct mvpu_uart_state {
    uint8_t ier;
    uint8_t lcr;
    uint8_t mcr;
    uint8_t scr;
    uint8_t dll;
    uint8_t dlm;
    uint8_t pad[2];
};

struct mvpu_virtio_blk_state {
    uint32_t device_features_sel;
    uint32_t driver_features_sel;
    uint32_t driver_features[2];
    uint32_t queue_sel;
    uint32_t queue_num;
    uint32_t queue_ready;
    uint32_t interrupt_status;
    uint32_t status;
    uint32_t queue_desc_lo;
    uint32_t queue_desc_hi;
    uint32_t queue_avail_lo;
    uint32_t queue_avail_hi;
    uint32_t queue_used_lo;
    uint32_t queue_used_hi;
    uint32_t last_avail_idx;
    uint32_t notify_pending;
    uint64_t disk_sectors;
};

struct mvpu_virtio_vq {
    uint32_t num;
    uint32_t ready;
    uint32_t desc_lo;
    uint32_t desc_hi;
    uint32_t avail_lo;
    uint32_t avail_hi;
    uint32_t used_lo;
    uint32_t used_hi;
    uint32_t last_avail_idx;
    uint32_t pad;
};

struct mvpu_virtio_net_state {
    uint32_t device_features_sel;
    uint32_t driver_features_sel;
    uint32_t driver_features[2];
    uint32_t queue_sel;
    uint32_t interrupt_status;
    uint32_t status;
    uint32_t notify_mask;
    uint8_t mac[6];
    uint16_t link_status;
    struct mvpu_virtio_vq q[2];
};

struct mvpu_mdla_mmio_state {
    uint32_t status;
    uint32_t ip_us;
    uint32_t cores;
    uint32_t op;
    uint64_t src_gpa;
    uint64_t wt_gpa;
    uint64_t dst_gpa;
    uint32_t dim_m;
    uint32_t dim_k;
    uint32_t dim_n;
    uint32_t shift;
    uint32_t mult;
    uint32_t doorbell;
};

struct mvpu_rv64_ctrl {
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
    uint32_t tlb_hits;
    uint32_t tlb_misses;
    uint32_t tx_head;
    uint32_t tx_tail;
    uint32_t rx_head;
    uint32_t rx_tail;
    uint32_t pad0;
    struct mvpu_rv64_cpu cpu;
    struct mvpu_plic_state plic;
    struct mvpu_uart_state uart;
    struct mvpu_virtio_blk_state vblk;
    struct mvpu_virtio_net_state vnet;
    struct mvpu_mdla_mmio_state mdla;
    uint8_t tx_buf[MVPU64_TX_SIZE];
    uint8_t rx_buf[MVPU64_RX_SIZE];
};

#endif
