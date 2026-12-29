#ifndef MVPU_ARCH_INTERNAL_H
#define MVPU_ARCH_INTERNAL_H

#define _POSIX_C_SOURCE 200809L
#include "mvpu_rv64_abi.h"
#include "mdla5.h"

#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>

#ifndef HOST_SIM
#include "apusys_open.h"
#include "mvpu25_isa.h"
#include "mvpu_jit.h"

#define MVPU_DEV_TYPE 6
#define MDLA_DEV_TYPE 2
#define MDLA_MAGIC_PLAY 0x59414c50U
#define MVPU_REQ_SIZE 0x18aU
#define MVPU_GLSU_SIZE 0x120U
#define MVPU_EDMA_SIZE 0x800U
#define MVPU_UNSEC_MAGIC 0x02aaaaaaU

struct mvpu_arch_runner {
    struct apu_ctx ctx;
    struct apu_buf m_req[MVPU64_MAX_HARTS];
    struct apu_buf m_glsu[MVPU64_MAX_HARTS];
    struct apu_buf m_edma[MVPU64_MAX_HARTS];
    struct apu_buf m_arg[MVPU64_MAX_HARTS];
    struct apu_buf m_ctrl[MVPU64_MAX_HARTS];
    struct apu_buf m_smp;
    struct apu_buf m_code;
    struct apu_buf m_jit;
    struct apu_buf m_jtbl;
    struct apu_buf m_jmiss;
    struct apu_buf m_jpool;
    struct apu_buf m_ram;
    struct apu_buf m_exec;
    struct apu_buf mdla_hdr;
    struct apu_buf mdla_out;
    struct apu_buf mdla_code;
    struct apu_buf mdla_meta;
    struct apu_buf mdla_wt;
    struct mdw_subcmd_cmdbuf cbs[MVPU64_MAX_HARTS][2];
    struct mdw_subcmd_info sc[MVPU64_MAX_HARTS];
    struct mvpu_jit_state jit;
    uint64_t cmd_id;
    uint8_t adj[MVPU64_MAX_HARTS * MVPU64_MAX_HARTS];
    uint32_t num_harts;
    uint32_t use_vlm_l2;
    uint32_t code_len;
    uint32_t mdla_wt_cap;
};

int mvpu_runner_init(struct mvpu_arch_runner *mr, uint32_t ram_size,
    uint32_t num_harts, uint32_t use_vlm_l2);
int mvpu_runner_step(struct mvpu_arch_runner *mr, uint32_t *out_ip_us, uint32_t *out_cores);
void mvpu_runner_fini(struct mvpu_arch_runner *mr);
void handle_mdla(struct mvpu_arch_runner *mr, struct mvpu_mdla_mmio_state *m,
    uint8_t *ram, uint32_t ram_size, uint64_t *mdla_calls);
#else
#ifdef HOST_JIT_SIM
#include "mvpu_jit.h"
extern struct mvpu_jit_state g_host_jit;
void mvpu_jit_sim_end_slice(uint32_t num_harts, struct mvpu_rv64_ctrl **ctrls);
void mvpu_jit_sim_print_stats(uint64_t tot_instrs, uint64_t jit_instrs, uint64_t misses, uint64_t wbs, uint64_t l2_hits);
#endif
void mvpu_rv64_run_slice_host_smp(struct mvpu_rv64_ctrl *ctrl, uint8_t *ram_ptr, struct mvpu_smp_shared *smp);
void mvpu_rv64_host_dev_lock(void);
void mvpu_rv64_host_dev_unlock(void);
void handle_mdla(struct mvpu_mdla_mmio_state *m,
    uint8_t *ram, uint32_t ram_size, uint64_t *mdla_calls);
#endif

static inline void ram_cache_sync_nodsb(void *ptr, size_t len)
{
#if defined(__aarch64__) && !defined(HOST_SIM)
    uintptr_t p = (uintptr_t)ptr & ~(uintptr_t)63U;
    uintptr_t end = ((uintptr_t)ptr + len + 63U) & ~(uintptr_t)63U;
    for (; p < end; p += 64U)
        __asm__ volatile("dc civac, %0" : : "r"(p) : "memory");
#else
    (void)ptr;
    (void)len;
#endif
}

static inline void ram_cache_dsb(void)
{
#if defined(__aarch64__) && !defined(HOST_SIM)
    __asm__ volatile("dsb sy" : : : "memory");
#endif
}

static inline void ram_cache_sync(void *ptr, size_t len)
{
    ram_cache_sync_nodsb(ptr, len);
    ram_cache_dsb();
}

extern volatile sig_atomic_t g_stop;
extern int g_listen_fd;
extern int g_client_fd;
extern int g_log_fd;

int sock_listen_open(const char *path);
void sock_poll_accept(void);
int run_attach_client(const char *sock_path);
int ctrl_srv_init(uint16_t port, const char *token);
void ctrl_srv_poll(struct mvpu_rv64_ctrl *ctrl, int *poweroff_req);
void ctrl_srv_push_tx(const uint8_t *buf, size_t n);
void ctrl_srv_emit_stats(const char *json, size_t n);
int ctrl_srv_has_stats(void);
void ctrl_srv_fill_pollfds(struct pollfd *pfds, nfds_t *nfds, nfds_t max_nfds);
void ctrl_srv_close(void);
void on_sigint(int sig);
void restore_term(void);
void setup_term_raw(void);
uint64_t now_us(void);

uint8_t *gpa_ptr(uint8_t *ram, uint32_t ram_size, uint64_t gpa, uint64_t len);
void dma_inv_add(struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts,
    uint64_t gpa, uint32_t len, uint32_t ram_size);
void handle_virtio_blk(struct mvpu_virtio_blk_state *b, struct mvpu_plic_state *plic,
    uint8_t *ram, uint32_t ram_size, int disk_fd, uint64_t *tot_reads, uint64_t *tot_writes,
    struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts);
int tap_open(const char *ifname);
void handle_virtio_net_tx(struct mvpu_virtio_net_state *n, struct mvpu_plic_state *plic,
    uint8_t *ram, uint32_t ram_size, int tap_fd, uint64_t *tot_tx,
    struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts);
int handle_virtio_net_rx(struct mvpu_virtio_net_state *n, struct mvpu_plic_state *plic,
    uint8_t *ram, uint32_t ram_size, int tap_fd, uint64_t *net_rx,
    struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts);
void drain_tx(struct mvpu_rv64_ctrl *ctrl, const char *stop_str, int *hit_stop);
void feed_rx(struct mvpu_rv64_ctrl *ctrl, const char *auto_cmd, size_t *auto_pos);
void host_handle_cold_insn(struct mvpu_rv64_ctrl *ch);

void patch_dtb_ram_size(uint8_t *dtb, size_t dtb_len, uint32_t ram_size);
void patch_dtb_rng_seed(uint8_t *dtb, size_t dtb_len);
uint32_t find_kernel_sig(const uint8_t *img, size_t img_len, const uint8_t *sig, size_t sig_len);
void find_mem_search_pcs(const uint8_t *img, size_t len, uint32_t *memcmp_pc, uint32_t *memchr_pc);
uint32_t find_copy_user_sig(const uint8_t *img, size_t img_len);

#endif
