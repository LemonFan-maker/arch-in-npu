#ifndef APUSYS_OPEN_H
#define APUSYS_OPEN_H

#include <stddef.h>
#include <stdint.h>
#include "mdw_uapi.h"

struct apu_dev_info {
    uint32_t type;
    uint32_t num;
    uint8_t meta[MDW_DEV_META_SIZE];
};

struct apu_mem_region {
    uint32_t type;
    uint64_t start;
    uint32_t size;
};

struct apu_ctx {
    int fd;
    uint64_t version;
    uint64_t dev_bitmask;
    uint64_t mem_bitmask;
    uint32_t meta_size;
};

struct apu_buf {
    int dmabuf_fd;
    uint32_t size;
    uint64_t iova;
    void *vaddr;
};

int apu_open(struct apu_ctx *ctx);
void apu_close(struct apu_ctx *ctx);
int apu_query_dev(struct apu_ctx *ctx, uint32_t type, struct apu_dev_info *out);
int apu_query_mem(struct apu_ctx *ctx, uint32_t type, struct apu_mem_region *out);
int apu_buf_alloc(struct apu_ctx *ctx, uint32_t size, uint32_t align, uint64_t flags, struct apu_buf *buf);
void apu_buf_free(struct apu_ctx *ctx, struct apu_buf *buf);
int apu_buf_sync(struct apu_buf *buf, uint64_t flags);
int apu_power_hint(struct apu_ctx *ctx, uint32_t param, uint64_t val);
int apu_cmd_run_single(struct apu_ctx *ctx, struct mdw_subcmd_info *sc,
    struct mdw_cmd_exec_info *cinfo, struct mdw_subcmd_exec_info *scinfo, int timeout_ms);
int apu_cmd_run_dag(struct apu_ctx *ctx, struct mdw_subcmd_info *scs, uint32_t num_subcmds,
    const uint8_t *adj_matrix, struct mdw_cmd_exec_info *cinfo,
    struct mdw_subcmd_exec_info *scinfos, int timeout_ms);
int apu_cmd_run_batch(struct apu_ctx *ctx, struct mdw_subcmd_info *scs, uint32_t num_subcmds,
    struct mdw_cmd_exec_info *cinfo, struct mdw_subcmd_exec_info *scinfos, int timeout_ms);
int apu_cmd_bench_dag(struct apu_ctx *ctx, struct mdw_subcmd_info *scs, uint32_t num_subcmds,
    const uint8_t *adj_matrix, int iters, uint32_t *out_core_mask, uint64_t *out_best_cmd_us,
    uint32_t *out_best_ip_max_us, uint64_t *out_wall_ns);
int apu_cmd_bench_stale(struct apu_ctx *ctx, struct mdw_subcmd_info *scs, uint32_t num_subcmds,
    int iters, uint32_t *out_core_mask, uint64_t *out_best_cmd_us, uint32_t *out_best_ip_max_us,
    uint64_t *out_wall_ns);
const char *apu_dev_name(uint32_t type);
const char *apu_mem_name(uint32_t type);

#endif
