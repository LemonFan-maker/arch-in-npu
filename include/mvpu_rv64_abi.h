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
#define MVPU64_EXIT_SBI_HSM 6U
#define MVPU64_EXIT_SBI_IPI 7U
#define MVPU64_EXIT_SBI_RFENCE 8U
#define MVPU64_EXIT_COLD_INSN 9U
#define MVPU64_EXIT_POWEROFF 0x5555U
#define MVPU64_EXIT_REBOOT 0x7777U
#define MVPU64_EXIT_FAULT 0xdeadU

#define MVPU64_MAX_HARTS 2U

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
    uint32_t enable1;
    uint32_t threshold1;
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

#define MVPU64_INV_RING_SIZE 2048U
#define MVPU64_INV_RING_MASK (MVPU64_INV_RING_SIZE - 1U)
#define MVPU64_MBM_WORDS 1024U
#define MVPU64_MBM_MASK ((MVPU64_MBM_WORDS * 32U) - 1U)
#define MVPU64_PL2_DIRTY_MAX 1024U

struct mvpu_smp_vlm_locks {
    volatile uint32_t flag[MVPU64_MAX_HARTS];
    volatile uint32_t turn;
    volatile uint32_t rfence_gen;
    volatile uint32_t ifence_gen;
    volatile uint32_t dev_flag[MVPU64_MAX_HARTS];
    volatile uint32_t dev_turn;
    volatile uint32_t ipi_pending[MVPU64_MAX_HARTS];
    volatile uint32_t stop_req;
    volatile uint32_t dma_flush_req;
    volatile uint32_t l2_inv_req;
    volatile uint32_t active_mask;
    volatile uint32_t hart_active[MVPU64_MAX_HARTS];
    volatile uint32_t rfence_ack[MVPU64_MAX_HARTS];
    volatile uint32_t wb_req[MVPU64_MAX_HARTS];
    volatile uint32_t pl2_tail[MVPU64_MAX_HARTS];
    volatile uint32_t npl2_dirty[MVPU64_MAX_HARTS];
    volatile uint32_t m_bm[MVPU64_MAX_HARTS][MVPU64_MBM_WORDS];
    volatile uint32_t inv_head[MVPU64_MAX_HARTS];
    volatile uint32_t inv_ring[MVPU64_MAX_HARTS][MVPU64_INV_RING_SIZE];
    volatile uint32_t jit_vlm_gen;
    uint16_t pl2_dirty_slots[MVPU64_MAX_HARTS][MVPU64_PL2_DIRTY_MAX];
};

struct mvpu_smp_shared {
    volatile uint32_t flag[MVPU64_MAX_HARTS];
    volatile uint32_t turn;
    volatile uint32_t rfence_gen;
    volatile uint32_t ifence_gen;
    volatile uint32_t dev_flag[MVPU64_MAX_HARTS];
    volatile uint32_t dev_turn;
    volatile uint32_t ipi_pending[MVPU64_MAX_HARTS];
    volatile uint32_t stop_req;
    volatile uint32_t dma_flush_req;
    volatile uint32_t l2_inv_req;
    volatile uint32_t active_mask;
    volatile uint32_t hart_active[MVPU64_MAX_HARTS];
    volatile uint32_t rfence_ack[MVPU64_MAX_HARTS];
    volatile uint32_t wb_req[MVPU64_MAX_HARTS];
    volatile uint32_t pl2_tail[MVPU64_MAX_HARTS];
    volatile uint32_t npl2_dirty[MVPU64_MAX_HARTS];
    volatile uint32_t m_bm[MVPU64_MAX_HARTS][MVPU64_MBM_WORDS];
    volatile uint32_t inv_head[MVPU64_MAX_HARTS];
    volatile uint32_t inv_ring[MVPU64_MAX_HARTS][MVPU64_INV_RING_SIZE];
    volatile uint32_t jit_vlm_gen;
    uint16_t pl2_dirty_slots[MVPU64_MAX_HARTS][MVPU64_PL2_DIRTY_MAX];
    volatile uint32_t hsm_state[MVPU64_MAX_HARTS];
    volatile uint64_t timer_us;
    struct mvpu_plic_state plic;
    struct mvpu_uart_state uart;
    struct mvpu_virtio_blk_state vblk;
    struct mvpu_virtio_net_state vnet;
    struct mvpu_mdla_mmio_state mdla;
};

#define MVPU64_JIT_BASE 0x0000e800U
#define MVPU64_JIT_DISPATCH_CALL_OFF 0x33cU
#define MVPU64_JIT_DISPATCH_OFF 0x340U
#define MVPU64_JIT_RESIDENT_SIZE 0x00000800U
#define MVPU64_JIT_PAGE_BASE 0x0000f000U
#define MVPU64_JIT_PAGE_SHIFT 9U
#define MVPU64_JIT_PAGE_SIZE (1U << MVPU64_JIT_PAGE_SHIFT)
#define MVPU64_JIT_IMEM_SLOTS 135U
#define MVPU64_JIT_HOT_SLOTS 112U
#define MVPU64_JIT_HOT_SIZE (MVPU64_JIT_HOT_SLOTS << MVPU64_JIT_PAGE_SHIFT)
#define MVPU64_JIT_WARM_BASE (MVPU64_JIT_PAGE_BASE + MVPU64_JIT_HOT_SIZE)
#define MVPU64_JIT_WARM_SLOTS (MVPU64_JIT_IMEM_SLOTS - MVPU64_JIT_HOT_SLOTS)
_Static_assert((MVPU64_JIT_WARM_BASE & 0xfffU) == 0U, "warm base 4KB aligned");
#define MVPU64_JIT_SLOT2PG_OFF 0xc00U
#define MVPU64_JIT_NEXT_SLOT_OFF 0xd20U
#define MVPU64_JIT_IMEM_META_WORDS 848U
#define MVPU64_JIT_MAX_PAGES 3072U
#define MVPU64_JIT_POOL_SIZE (MVPU64_JIT_MAX_PAGES * MVPU64_JIT_PAGE_SIZE)
#define MVPU64_JIT_SIZE MVPU64_JIT_POOL_SIZE
#define MVPU64_JIT_SLOTS 4096U
#define MVPU64_JIT_SLOT_MASK (MVPU64_JIT_SLOTS - 1U)
#define MVPU64_JIT_SETS (MVPU64_JIT_SLOTS >> 1)
#define MVPU64_JIT_SET_MASK (MVPU64_JIT_SETS - 1U)
#define MVPU64_JIT_HOT_N 256U
#define MVPU64_JIT_MAX_MISSES 32768U
#define MVPU64_DMA_INV_MAX 128U

struct mvpu_jit_slot {
    uint32_t pc_lo;
    uint32_t entry; // [16:0]=imem_entry [31:17]=page_id
};

struct mvpu_jit_miss_ent {
    uint32_t pool_off;
    uint32_t pc_lo;
    uint16_t info; // [5:0]=done [10:6]=rc0 [15:11]=rc1
    uint16_t pad;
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
    uint32_t jit_enable;
    uint32_t jit_hits;
    uint32_t jit_instrs;
    uint32_t jit_text_lo;
    uint32_t jit_text_hi;
    uint32_t jit_miss_iova;
    uint32_t jit_miss_n;
    uint32_t jit_pool_iova;
    uint32_t jit_sync_lo;
    uint32_t jit_sync_hi;
    uint32_t jit_gen;
    uint32_t jit_hot_pages;
    uint32_t memset_pc;
    uint32_t memcpy_pc;
    uint32_t strlen_pc;
    uint32_t memmove_pc;
    uint32_t copy_user_pc;
    uint32_t clear_user_pc;
    uint32_t strcmp_pc;
    uint32_t strncmp_pc;
    uint32_t strnlen_pc;
    uint32_t memcmp_pc;
    uint32_t memchr_pc;
    uint64_t bench_wall_us; // Host wall time
    uint32_t fast_mem_calls;
    uint32_t hart_id;
    uint32_t smp_mode;
    uint32_t hsm_state;
    uint32_t sbi_req_hart;
    uint32_t sbi_req_mask;
    uint32_t ipi_pending;
    uint32_t rfence_gen;
    uint32_t amo_lock_iova;
    uint32_t vlm_l2_base;
    uint32_t vlm_l2_flags; // bit0=init, bit1=flush_all
    uint32_t vlm_l2_hits;
    uint32_t vlm_l2_misses;
    uint32_t jit_warm_full;
    uint64_t sbi_req_a0;
    uint64_t sbi_req_a1;
    uint32_t jit_hot_pc[MVPU64_JIT_HOT_N];
    uint32_t dma_inv_n;
    uint32_t dma_inv_base[MVPU64_DMA_INV_MAX];
    uint32_t dma_inv_end[MVPU64_DMA_INV_MAX];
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
