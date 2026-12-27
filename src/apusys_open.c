#define _POSIX_C_SOURCE 200809L
#include "apusys_open.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

int apu_open(struct apu_ctx *ctx)
{
    union mdw_hs_args hs;

    memset(ctx, 0, sizeof(*ctx));
    ctx->fd = open("/dev/apusys", O_RDWR);
    if (ctx->fd < 0)
        return -errno;

    memset(&hs, 0, sizeof(hs));
    hs.in.op = MDW_HS_IOCTL_OP_BASIC;
    if (ioctl(ctx->fd, MDW_IOCTL_HANDSHAKE, &hs) < 0) {
        int err = -errno;
        close(ctx->fd);
        ctx->fd = -1;
        return err;
    }

    ctx->version = hs.out.arg.version;
    ctx->dev_bitmask = hs.out.arg.dev_bitmask;
    ctx->mem_bitmask = hs.out.arg.mem_bitmask;
    ctx->meta_size = hs.out.arg.meta_size;
    return 0;
}

void apu_close(struct apu_ctx *ctx)
{
    if (ctx->fd >= 0) {
        close(ctx->fd);
        ctx->fd = -1;
    }
}

int apu_query_dev(struct apu_ctx *ctx, uint32_t type, struct apu_dev_info *out)
{
    union mdw_hs_args hs;

    memset(&hs, 0, sizeof(hs));
    hs.in.op = MDW_HS_IOCTL_OP_DEV;
    hs.in.dev.type = type;
    if (ioctl(ctx->fd, MDW_IOCTL_HANDSHAKE, &hs) < 0)
        return -errno;

    out->type = hs.out.dev.type;
    out->num = hs.out.dev.num;
    memcpy(out->meta, hs.out.dev.meta, MDW_DEV_META_SIZE);
    return 0;
}

int apu_query_mem(struct apu_ctx *ctx, uint32_t type, struct apu_mem_region *out)
{
    union mdw_hs_args hs;

    memset(&hs, 0, sizeof(hs));
    hs.in.op = MDW_HS_IOCTL_OP_MEM;
    hs.in.mem.type = type;
    if (ioctl(ctx->fd, MDW_IOCTL_HANDSHAKE, &hs) < 0)
        return -errno;

    out->type = hs.out.mem.type;
    out->start = hs.out.mem.start;
    out->size = hs.out.mem.size;
    return 0;
}

int apu_buf_alloc(struct apu_ctx *ctx, uint32_t size, uint32_t align, uint64_t flags, struct apu_buf *buf)
{
    union mdw_mem_args mem;
    int ret;

    memset(buf, 0, sizeof(*buf));
    buf->dmabuf_fd = -1;
    buf->size = size;

    memset(&mem, 0, sizeof(mem));
    mem.in.op = MDW_MEM_IOCTL_ALLOC;
    mem.in.alloc.type = MDW_MEM_TYPE_MAIN;
    mem.in.alloc.size = size;
    mem.in.alloc.align = align;
    mem.in.alloc.flags = flags;
    if (ioctl(ctx->fd, MDW_IOCTL_MEM, &mem) < 0)
        return -errno;

    buf->dmabuf_fd = (int)mem.out.alloc.handle;
    if (buf->dmabuf_fd < 0)
        return -EINVAL;

    memset(&mem, 0, sizeof(mem));
    mem.in.op = MDW_MEM_IOCTL_MAP;
    mem.in.map.handle = buf->dmabuf_fd;
    mem.in.map.size = size;
    mem.in.map.flags = flags;
    if (ioctl(ctx->fd, MDW_IOCTL_MEM, &mem) < 0) {
        ret = -errno;
        close(buf->dmabuf_fd);
        buf->dmabuf_fd = -1;
        return ret;
    }

    buf->iova = mem.out.map.device_va;
    buf->vaddr = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, buf->dmabuf_fd, 0);
    if (buf->vaddr == MAP_FAILED) {
        ret = -errno;
        buf->vaddr = NULL;
        apu_buf_free(ctx, buf);
        return ret;
    }

    return 0;
}

void apu_buf_free(struct apu_ctx *ctx, struct apu_buf *buf)
{
    union mdw_mem_args mem;

    if (buf->vaddr) {
        munmap(buf->vaddr, buf->size);
        buf->vaddr = NULL;
    }
    if (buf->dmabuf_fd >= 0) {
        memset(&mem, 0, sizeof(mem));
        mem.in.op = MDW_MEM_IOCTL_UNMAP;
        mem.in.unmap.handle = buf->dmabuf_fd;
        ioctl(ctx->fd, MDW_IOCTL_MEM, &mem);
        close(buf->dmabuf_fd);
        buf->dmabuf_fd = -1;
    }
    buf->iova = 0;
}

int apu_buf_sync(struct apu_buf *buf, uint64_t flags)
{
    struct dma_buf_sync_arg s;

    s.flags = flags;
    if (ioctl(buf->dmabuf_fd, MDW_DMA_BUF_IOCTL_SYNC, &s) < 0)
        return -errno;
    return 0;
}

int apu_power_hint(struct apu_ctx *ctx, uint32_t param, uint64_t val)
{
    union mdw_util_args u;

    memset(&u, 0, sizeof(u));
    u.in.op = MDW_UTIL_IOCTL_SET_PARAM;
    u.in.set_param.param = param;
    u.in.set_param.val = val;
    if (ioctl(ctx->fd, MDW_IOCTL_UTIL, &u) < 0)
        return -errno;
    return 0;
}

int apu_cmd_run_dag(struct apu_ctx *ctx, struct mdw_subcmd_info *scs, uint32_t num_subcmds,
    const uint8_t *adj_matrix, struct mdw_cmd_exec_info *cinfo,
    struct mdw_subcmd_exec_info *scinfos, int timeout_ms)
{
    struct apu_buf exec_buf;
    union mdw_cmd_args cmd;
    uint8_t *adj;
    struct pollfd pfd;
    uint64_t cmd_id = 0;
    int fence_fd = -1;
    int ret;
    size_t einfo_sz = sizeof(struct mdw_cmd_exec_info) +
        (size_t)num_subcmds * sizeof(struct mdw_subcmd_exec_info);

    if (num_subcmds == 0)
        return -EINVAL;

    adj = calloc((size_t)num_subcmds * num_subcmds, 1);
    if (!adj)
        return -ENOMEM;
    if (adj_matrix)
        memcpy(adj, adj_matrix, (size_t)num_subcmds * num_subcmds);

    ret = apu_buf_alloc(ctx, (uint32_t)einfo_sz, 0, 0x3, &exec_buf);
    if (ret < 0) {
        free(adj);
        return ret;
    }
    memset(exec_buf.vaddr, 0, einfo_sz);

    memset(&cmd, 0, sizeof(cmd));
    cmd.in.op = MDW_CMD_IOCTL_RUN;
    cmd.in.usr_id = (uint64_t)(uintptr_t)scs;
    cmd.in.priority = 20;
    cmd.in.num_subcmds = num_subcmds;
    cmd.in.subcmd_infos = (uint64_t)(uintptr_t)scs;
    cmd.in.adj_matrix = (uint64_t)(uintptr_t)adj;
    cmd.in.fence = -1;
    cmd.in.exec_infos = exec_buf.dmabuf_fd;

    if (ioctl(ctx->fd, MDW_IOCTL_CMD, &cmd) < 0) {
        ret = -errno;
        apu_buf_free(ctx, &exec_buf);
        free(adj);
        return ret;
    }

    cmd_id = cmd.out.id;
    fence_fd = (int)cmd.out.fence;

    if (fence_fd >= 0) {
        pfd.fd = fence_fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        ret = poll(&pfd, 1, timeout_ms);
        close(fence_fd);
        if (ret <= 0) {
            ret = (ret == 0) ? -ETIMEDOUT : -errno;
            goto del_cmd;
        }
        ret = 0;
    }

    apu_buf_sync(&exec_buf, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
    if (cinfo)
        memcpy(cinfo, exec_buf.vaddr, sizeof(*cinfo));
    if (scinfos)
        memcpy(scinfos, (uint8_t *)exec_buf.vaddr + sizeof(struct mdw_cmd_exec_info),
            (size_t)num_subcmds * sizeof(struct mdw_subcmd_exec_info));
    apu_buf_sync(&exec_buf, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ);

del_cmd:
    if (cmd_id) {
        union mdw_cmd_args del;
        memset(&del, 0, sizeof(del));
        del.in.op = MDW_CMD_IOCTL_DEL;
        del.in.id = cmd_id;
        ioctl(ctx->fd, MDW_IOCTL_CMD, &del);
    }
    apu_buf_free(ctx, &exec_buf);
    free(adj);
    return ret;
}

int apu_cmd_run_batch(struct apu_ctx *ctx, struct mdw_subcmd_info *scs, uint32_t num_subcmds,
    struct mdw_cmd_exec_info *cinfo, struct mdw_subcmd_exec_info *scinfos, int timeout_ms)
{
    return apu_cmd_run_dag(ctx, scs, num_subcmds, NULL, cinfo, scinfos, timeout_ms);
}

int apu_cmd_run_single(struct apu_ctx *ctx, struct mdw_subcmd_info *sc,
    struct mdw_cmd_exec_info *cinfo, struct mdw_subcmd_exec_info *scinfo, int timeout_ms)
{
    return apu_cmd_run_dag(ctx, sc, 1, NULL, cinfo, scinfo, timeout_ms);
}

int apu_cmd_bench_dag(struct apu_ctx *ctx, struct mdw_subcmd_info *scs, uint32_t num_subcmds,
    const uint8_t *adj_matrix, int iters, uint32_t *out_core_mask, uint64_t *out_best_cmd_us,
    uint32_t *out_best_ip_max_us, uint64_t *out_wall_ns)
{
    struct apu_buf exec_buf;
    union mdw_cmd_args cmd;
    uint8_t *adj;
    struct pollfd pfd;
    struct timespec ts0, ts1;
    uint64_t cmd_id = 0;
    uint64_t best_cmd_us = ~0ULL;
    uint32_t best_ip_max = ~0U;
    uint32_t core_mask = 0;
    size_t einfo_sz = sizeof(struct mdw_cmd_exec_info) +
        (size_t)num_subcmds * sizeof(struct mdw_subcmd_exec_info);
    int ret = 0;

    adj = calloc((size_t)num_subcmds * num_subcmds, 1);
    if (!adj)
        return -ENOMEM;
    if (adj_matrix)
        memcpy(adj, adj_matrix, (size_t)num_subcmds * num_subcmds);

    ret = apu_buf_alloc(ctx, (uint32_t)einfo_sz, 0, 0x3, &exec_buf);
    if (ret < 0) {
        free(adj);
        return ret;
    }

    // register cmd_id
    memset(&cmd, 0, sizeof(cmd));
    cmd.in.op = MDW_CMD_IOCTL_RUN;
    cmd.in.usr_id = (uint64_t)(uintptr_t)scs;
    cmd.in.priority = 20;
    cmd.in.num_subcmds = num_subcmds;
    cmd.in.subcmd_infos = (uint64_t)(uintptr_t)scs;
    cmd.in.adj_matrix = (uint64_t)(uintptr_t)adj;
    cmd.in.fence = -1;
    cmd.in.exec_infos = exec_buf.dmabuf_fd;

    if (ioctl(ctx->fd, MDW_IOCTL_CMD, &cmd) < 0) {
        ret = -errno;
        apu_buf_free(ctx, &exec_buf);
        free(adj);
        return ret;
    }
    cmd_id = cmd.out.id;
    if (cmd.out.fence >= 0) {
        pfd.fd = (int)cmd.out.fence;
        pfd.events = POLLIN;
        poll(&pfd, 1, 5000);
        close(pfd.fd);
    }

    clock_gettime(CLOCK_MONOTONIC, &ts0);
    for (int it = 0; it < iters; it++) {
        memset(&cmd, 0, sizeof(cmd));
        cmd.in.op = MDW_CMD_IOCTL_RUN_STALE;
        cmd.in.id = cmd_id;
        cmd.in.fence = -1;
        if (ioctl(ctx->fd, MDW_IOCTL_CMD, &cmd) < 0) {
            ret = -errno;
            break;
        }
        if (cmd.out.fence >= 0) {
            pfd.fd = (int)cmd.out.fence;
            pfd.events = POLLIN;
            int pr = poll(&pfd, 1, 5000);
            close(pfd.fd);
            if (pr <= 0) {
                ret = -ETIMEDOUT;
                break;
            }
        }
        apu_buf_sync(&exec_buf, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
        struct mdw_cmd_exec_info *ci = (struct mdw_cmd_exec_info *)exec_buf.vaddr;
        struct mdw_subcmd_exec_info *si = (struct mdw_subcmd_exec_info *)
            ((uint8_t *)exec_buf.vaddr + sizeof(*ci));
        if (ci->total_us < best_cmd_us)
            best_cmd_us = ci->total_us;
        uint32_t ip_max = 0;
        for (uint32_t i = 0; i < num_subcmds; i++) {
            core_mask |= si[i].executed_core_bitmap;
            if (si[i].ip_time > ip_max)
                ip_max = si[i].ip_time;
        }
        if (ip_max && ip_max < best_ip_max)
            best_ip_max = ip_max;
        apu_buf_sync(&exec_buf, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ);
    }
    clock_gettime(CLOCK_MONOTONIC, &ts1);

    if (cmd_id) {
        union mdw_cmd_args del;
        memset(&del, 0, sizeof(del));
        del.in.op = MDW_CMD_IOCTL_DEL;
        del.in.id = cmd_id;
        ioctl(ctx->fd, MDW_IOCTL_CMD, &del);
    }
    apu_buf_free(ctx, &exec_buf);
    free(adj);

    if (out_core_mask)
        *out_core_mask = core_mask;
    if (out_best_cmd_us)
        *out_best_cmd_us = best_cmd_us;
    if (out_best_ip_max_us)
        *out_best_ip_max_us = best_ip_max;
    if (out_wall_ns)
        *out_wall_ns = ((uint64_t)ts1.tv_sec * 1000000000ULL + (uint64_t)ts1.tv_nsec) -
            ((uint64_t)ts0.tv_sec * 1000000000ULL + (uint64_t)ts0.tv_nsec);
    return ret;
}

int apu_cmd_bench_stale(struct apu_ctx *ctx, struct mdw_subcmd_info *scs, uint32_t num_subcmds,
    int iters, uint32_t *out_core_mask, uint64_t *out_best_cmd_us, uint32_t *out_best_ip_max_us,
    uint64_t *out_wall_ns)
{
    return apu_cmd_bench_dag(ctx, scs, num_subcmds, NULL, iters,
        out_core_mask, out_best_cmd_us, out_best_ip_max_us, out_wall_ns);
}

const char *apu_dev_name(uint32_t type)
{
    switch (type) {
    case 0: return "none";
    case 1: return "sample";
    case 2: return "mdla";
    case 3: return "vpu";
    case 4: return "edma";
    case 5: return "edma_lite";
    case 6: return "mvpu";
    case 7: return "up";
    case 8: return "aps";
    case 9: return "edma_ext";
    case 10: return "sapu_data";
    case 11: return "sapu_lock";
    default: return "unknown";
    }
}

const char *apu_mem_name(uint32_t type)
{
    switch (type) {
    case 0: return "main";
    case 1: return "vlm";
    case 2: return "local";
    case 3: return "system";
    case 4: return "system_isp";
    case 5: return "system_apu";
    default: return "unknown";
    }
}
