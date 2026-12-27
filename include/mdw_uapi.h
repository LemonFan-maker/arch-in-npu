// SPDX-License-Identifier: (GPL-2.0-only WITH Linux-syscall-note) OR MIT
#ifndef MDW_UAPI_H
#define MDW_UAPI_H

#include <stddef.h>
#include <stdint.h>
#include <sys/ioctl.h>

#define MDW_IOC_MAGIC 'A'

#define MDW_DEV_MAX 64
#define MDW_MEM_TYPE_MAX 6
#define MDW_DEV_META_SIZE 32

#define DMA_BUF_SYNC_READ (1ULL << 0)
#define DMA_BUF_SYNC_WRITE (2ULL << 0)
#define DMA_BUF_SYNC_RW (DMA_BUF_SYNC_READ | DMA_BUF_SYNC_WRITE)
#define DMA_BUF_SYNC_START (0ULL << 2)
#define DMA_BUF_SYNC_END (1ULL << 2)

struct dma_buf_sync_arg {
    uint64_t flags;
};

#define MDW_DMA_BUF_IOCTL_SYNC _IOW('b', 0, struct dma_buf_sync_arg)

enum mdw_hs_op {
    MDW_HS_IOCTL_OP_BASIC = 0,
    MDW_HS_IOCTL_OP_DEV = 1,
    MDW_HS_IOCTL_OP_MEM = 2,
};

struct mdw_hs_in {
    uint32_t op;
    uint64_t flags;
    union {
        struct {
            uint32_t type;
        } dev;
        struct {
            uint32_t type;
        } mem;
    };
};

struct mdw_hs_out {
    union {
        struct {
            uint64_t version;
            uint64_t dev_bitmask;
            uint64_t mem_bitmask;
            uint64_t flags;
            uint32_t meta_size;
            uint32_t reserved;
        } arg;
        struct {
            uint32_t type;
            uint32_t num;
            uint8_t meta[MDW_DEV_META_SIZE];
        } dev;
        struct {
            uint32_t type;
            uint32_t reserved;
            uint64_t start;
            uint32_t size;
            uint32_t pad[5];
        } mem;
    };
};

union mdw_hs_args {
    struct mdw_hs_in in;
    struct mdw_hs_out out;
};

_Static_assert(sizeof(union mdw_hs_args) == 0x28, "mdw_hs_args size mismatch");

enum mdw_mem_op {
    MDW_MEM_IOCTL_ALLOC = 0,
    MDW_MEM_IOCTL_FREE = 1,
    MDW_MEM_IOCTL_MAP = 2,
    MDW_MEM_IOCTL_UNMAP = 3,
    MDW_MEM_IOCTL_FLUSH = 4,
    MDW_MEM_IOCTL_INVALIDATE = 5,
};

enum mdw_mem_type {
    MDW_MEM_TYPE_MAIN = 0,
    MDW_MEM_TYPE_VLM = 1,
    MDW_MEM_TYPE_LOCAL = 2,
    MDW_MEM_TYPE_SYSTEM = 3,
    MDW_MEM_TYPE_SYSTEM_ISP = 4,
    MDW_MEM_TYPE_SYSTEM_APU = 5,
};

struct mdw_mem_in {
    uint32_t op;
    uint32_t pad0;
    uint64_t flags_hdr;
    union {
        struct {
            uint32_t type;
            uint32_t size;
            uint32_t align;
            uint32_t pad1;
            uint64_t flags;
            uint64_t reserved;
        } alloc;
        struct {
            int64_t handle;
        } free;
        struct {
            int64_t handle;
            uint32_t size;
            uint32_t pad1;
            uint64_t flags;
            uint64_t reserved;
        } map;
        struct {
            int64_t handle;
        } unmap;
        struct {
            int64_t handle;
            uint32_t offset;
            uint32_t size;
        } flush;
    };
};

struct mdw_mem_out {
    union {
        struct {
            int64_t handle;
        } alloc;
        struct {
            uint32_t type;
            uint32_t pad;
            uint64_t device_va;
            uint64_t reserved[4];
        } map;
        uint8_t raw[0x30];
    };
};

union mdw_mem_args {
    struct mdw_mem_in in;
    struct mdw_mem_out out;
};

_Static_assert(sizeof(union mdw_mem_args) == 0x30, "mdw_mem_args size mismatch");

enum mdw_cmd_op {
    MDW_CMD_IOCTL_RUN = 0,
    MDW_CMD_IOCTL_RUN_STALE = 1,
    MDW_CMD_IOCTL_DEL = 2,
    MDW_CMD_IOCTL_ENQ = 3,
};

enum mdw_cb_dir {
    MDW_CB_BIDIR = 0,
    MDW_CB_IN = 1,
    MDW_CB_OUT = 2,
};

struct mdw_subcmd_cmdbuf {
    int64_t handle;
    uint32_t size;
    uint32_t align;
    uint32_t direction;
    uint32_t pad;
};

_Static_assert(sizeof(struct mdw_subcmd_cmdbuf) == 0x18, "mdw_subcmd_cmdbuf size mismatch");

struct mdw_subcmd_info {
    uint32_t type;
    uint32_t suggest_time;
    uint32_t vlm_usage;
    uint32_t vlm_ctx_id;
    uint32_t vlm_force;
    uint32_t boost;
    uint32_t turbo_boost;
    uint32_t min_boost;
    uint32_t max_boost;
    uint32_t hse_en;
    uint32_t pack_id;
    uint32_t driver_time;
    uint32_t ip_time;
    uint32_t bw;
    uint32_t affinity;
    uint32_t trigger_type;
    uint32_t num_cmdbufs;
    uint32_t pad;
    uint64_t cmdbufs;
};

_Static_assert(sizeof(struct mdw_subcmd_info) == 0x50, "mdw_subcmd_info size mismatch");
_Static_assert(offsetof(struct mdw_subcmd_info, num_cmdbufs) == 0x40, "num_cmdbufs offset mismatch");
_Static_assert(offsetof(struct mdw_subcmd_info, cmdbufs) == 0x48, "cmdbufs offset mismatch");

struct mdw_cmd_exec_info {
    uint64_t sc_rets;
    int64_t ret;
    uint64_t total_us;
    uint64_t reserved;
};

struct mdw_subcmd_exec_info {
    uint32_t driver_time;
    uint32_t ip_time;
    uint32_t ip_start_ts;
    uint32_t ip_end_ts;
    uint32_t bw;
    uint32_t boost;
    uint32_t tcm_usage;
    int32_t ret;
    uint32_t was_preempted;
    uint32_t executed_core_bitmap;
    uint32_t reserved;
};

_Static_assert(sizeof(struct mdw_cmd_exec_info) + sizeof(struct mdw_subcmd_exec_info) == 76,
    "exec_infos size mismatch");

struct mdw_cmd_in {
    uint32_t op;
    uint32_t pad0;
    uint64_t flags;
    uint64_t id;
    uint64_t usr_id;
    uint32_t priority;
    uint32_t hardlimit;
    uint32_t softlimit;
    uint32_t fastmem_ms;
    uint32_t power_save;
    uint32_t power_plcy;
    uint32_t power_dtime;
    uint32_t power_etime;
    uint32_t app_type;
    uint32_t reserved0;
    uint32_t num_subcmds;
    uint32_t pad1;
    uint64_t subcmd_infos;
    uint64_t adj_matrix;
    int64_t fence;
    int64_t exec_infos;
    uint32_t num_links;
    uint32_t pad2;
    uint64_t links;
    uint32_t inference_ms;
    uint32_t tolerance_ms;
    uint64_t flags2;
    uint32_t cmd_type;
    uint32_t pad3;
};

struct mdw_cmd_out {
    uint64_t id;
    int64_t fence;
    uint64_t ext_id;
    uint64_t sc_rets;
    uint8_t pad[0x78];
};

union mdw_cmd_args {
    struct mdw_cmd_in in;
    struct mdw_cmd_out out;
};

_Static_assert(sizeof(union mdw_cmd_args) == 0x98, "mdw_cmd_args size mismatch");
_Static_assert(offsetof(struct mdw_cmd_in, num_subcmds) == 0x48, "num_subcmds offset mismatch");
_Static_assert(offsetof(struct mdw_cmd_in, subcmd_infos) == 0x50, "subcmd_infos offset mismatch");
_Static_assert(offsetof(struct mdw_cmd_in, adj_matrix) == 0x58, "adj_matrix offset mismatch");
_Static_assert(offsetof(struct mdw_cmd_in, fence) == 0x60, "fence offset mismatch");
_Static_assert(offsetof(struct mdw_cmd_in, exec_infos) == 0x68, "exec_infos offset mismatch");
_Static_assert(offsetof(struct mdw_cmd_in, num_links) == 0x70, "num_links offset mismatch");

enum mdw_util_op {
    MDW_UTIL_IOCTL_SETPOWER = 0,
    MDW_UTIL_IOCTL_UCMD = 1,
    MDW_UTIL_IOCTL_SET_PARAM = 2,
};

struct mdw_util_in {
    uint32_t op;
    uint32_t dev_type;
    union {
        struct {
            uint32_t dev_type;
            uint32_t size;
            uint64_t handle;
            uint64_t reserved;
        } ucmd;
        struct {
            uint32_t param;
            uint32_t pad;
            uint64_t val;
            uint64_t reserved;
        } set_param;
        uint8_t raw[24];
    };
};

union mdw_util_args {
    struct mdw_util_in in;
    uint8_t raw[0x20];
};

_Static_assert(sizeof(union mdw_util_args) == 0x20, "mdw_util_args size mismatch");

#define MDW_IOCTL_HANDSHAKE _IOWR(MDW_IOC_MAGIC, 0x20, union mdw_hs_args)
#define MDW_IOCTL_MEM _IOWR(MDW_IOC_MAGIC, 0x21, union mdw_mem_args)
#define MDW_IOCTL_CMD _IOWR(MDW_IOC_MAGIC, 0x22, union mdw_cmd_args)
#define MDW_IOCTL_UTIL _IOWR(MDW_IOC_MAGIC, 0x23, union mdw_util_args)

_Static_assert(MDW_IOCTL_HANDSHAKE == 0xc0284120U, "handshake ioctl mismatch");
_Static_assert(MDW_IOCTL_MEM == 0xc0304121U, "mem ioctl mismatch");
_Static_assert(MDW_IOCTL_CMD == 0xc0984122U, "cmd ioctl mismatch");
_Static_assert(MDW_IOCTL_UTIL == 0xc0204123U, "util ioctl mismatch");

#endif
