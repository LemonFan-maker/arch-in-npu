#include "mvpu_arch_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#ifndef HOST_SIM
#include "mvpu_rv64_bin.h"

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)((v >> 8) & 0xffU);
    p[2] = (uint8_t)((v >> 16) & 0xffU);
    p[3] = (uint8_t)((v >> 24) & 0xffU);
}

static uint32_t align_up(uint32_t x, uint32_t a)
{
    return (x + a - 1U) & ~(a - 1U);
}

static int build_imem_image(uint8_t *out, size_t cap, size_t *out_len)
{
    const char *entry_src =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        ".word 0x00008913\n"
        ".word 0x00010993\n"
        "rv.lui sp, 0x19680\n"
        "rv.addi sp, sp, -16\n"
        "rv.u2x a0, u0\n"
        "rv.jal ra, 0x140\n"
        ".word 0x00098113\n"
        ".word 0x00090093\n"
        "u.eop\n"
        "rv.ret\n";

    const char *simd_src =
        "rv.lui t0, 0x19645\n"
        ".word 0x00a29023\n"
        ".word 0x01055313\n"
        ".word 0x08629023\n"
        ".word 0x10b29023\n"
        ".word 0x0105d313\n"
        ".word 0x18629023\n"
        "{ u.movi u10, 0x5000 ; u.movi u11, 0x0000 }\n"
        "{ u.movhi u10, 0x1964 ; u.movi u15, 0x0080 }\n"
        "v.ld1d.u16 v0, [u10 + u11]\n"
        "{ v.red.or.u16 u12, v0 ; v.ld1d.u16 v1, [u10 + u15] }\n"
        "{ v.red.or.u16 u14, v1 ; u.movi u15, 0x0100 }\n"
        "{ u.shli u14, u14, 16 ; v.ld1d.u16 v0, [u10 + u15] }\n"
        "{ u.or u12, u12, u14 ; v.red.or.u16 u13, v0 ; u.movi u15, 0x0180 }\n"
        "v.ld1d.u16 v1, [u10 + u15]\n"
        "v.red.or.u16 u14, v1\n"
        "u.shli u14, u14, 16\n"
        "u.or u13, u13, u14\n"
        "v.ld1d.u32 v2:v3, [u13 + u11]\n"
        "v.st1d.u32 v2:v3, [u12 + u11]\n"
        "u.barrier 0x3\n"
        "rv.lui t1, 0x20000\n"
        "rv.bgeu a0, t1, dram_rb\n"
        "v.ld1d.u16 v4, [u12 + u11]\n"
        "v.red.or.u16 u14, v4\n"
        "rv.u2x t1, u14\n"
        "rv.ret\n"
        "dram_rb:\n"
        "v.ld1d.u32 v4:v5, [u12 + u11]\n"
        "v.red.or.u16 u14, v4\n"
        "rv.u2x t1, u14\n"
        "rv.ret\n";

    if (0x140U + g_mvpu_rv64_bin_len > cap || 0x4140U + g_mvpu_rv64_bin_len + 64U > MVPU64_JIT_BASE) {
        fprintf(stderr, "imem overflow: %zu (end 0x%zx > jit 0x%x)\n",
            0x140U + g_mvpu_rv64_bin_len, 0x4140U + g_mvpu_rv64_bin_len, MVPU64_JIT_BASE);
        return -1;
    }

    for (size_t i = 0; i < 0x140U; i += 2) {
        out[i] = 0x01U;
        out[i + 1] = 0x00U;
    }

    size_t elen = 0, slen = 0;
    char err[256];
    if (mvpu25_assemble(entry_src, out, 0x40U, &elen, err, sizeof(err)) < 0) {
        fprintf(stderr, "entry asm err: %s\n", err);
        return -1;
    }
    if (mvpu25_assemble(simd_src, out + 0x40U, 0x100U, &slen, err, sizeof(err)) < 0) {
        fprintf(stderr, "simd asm err: %s\n", err);
        return -1;
    }
    if (elen > 0x40U || slen > 0x100U) {
        fprintf(stderr, "trampoline too big: entry=%zu simd=%zu\n", elen, slen);
        return -1;
    }

    memcpy(out + 0x140U, g_mvpu_rv64_bin, g_mvpu_rv64_bin_len);
    *out_len = 0x140U + g_mvpu_rv64_bin_len;
    return 0;
}

int mvpu_runner_init(struct mvpu_arch_runner *mr, uint32_t ram_size,
    uint32_t num_harts, uint32_t use_vlm_l2)
{
    memset(mr, 0, sizeof(*mr));
    if (num_harts < 1U) num_harts = 1U;
    if (num_harts > MVPU64_MAX_HARTS) num_harts = MVPU64_MAX_HARTS;
    mr->num_harts = num_harts;
    mr->use_vlm_l2 = (num_harts == 1U) ? use_vlm_l2 : 0U;
    if (apu_open(&mr->ctx) < 0) {
        fprintf(stderr, "apu_open(/dev/apusys) failed\n");
        return -1;
    }

    uint8_t imem[61440];
    size_t imem_len = 0;
    if (build_imem_image(imem, sizeof(imem), &imem_len) < 0)
        return -1;

    uint32_t code_aligned = align_up((uint32_t)imem_len + 64U, 64U);
    if (code_aligned > 65024U) {
        fprintf(stderr, "imem exceeds 16-bit edma len: %u\n", code_aligned);
        return -1;
    }
    mr->code_len = (uint32_t)imem_len;
    mr->mdla_wt_cap = 1024U * 1024U;

    uint32_t einfo_sz = (uint32_t)(sizeof(struct mdw_cmd_exec_info) +
        num_harts * sizeof(struct mdw_subcmd_exec_info));
    uint32_t jtbl_bytes = MVPU64_JIT_SLOTS * (uint32_t)sizeof(struct mvpu_jit_slot);
    uint32_t jmiss_bytes = MVPU64_JIT_MAX_MISSES * (uint32_t)sizeof(struct mvpu_jit_miss_ent);
    if (apu_buf_alloc(&mr->ctx, align_up(code_aligned, 4096), 0x100, 0x3, &mr->m_code) < 0 ||
        apu_buf_alloc(&mr->ctx, align_up(MVPU64_JIT_RESIDENT_SIZE, 4096), 0x100, 0x3, &mr->m_jit) < 0 ||
        apu_buf_alloc(&mr->ctx, align_up(jtbl_bytes, 4096), 0x100, 0x3, &mr->m_jtbl) < 0 ||
        apu_buf_alloc(&mr->ctx, align_up(jmiss_bytes, 4096), 0x100, 0x3, &mr->m_jmiss) < 0 ||
        apu_buf_alloc(&mr->ctx, align_up(MVPU64_JIT_POOL_SIZE, 4096), 0x100, 0x3, &mr->m_jpool) < 0 ||
        apu_buf_alloc(&mr->ctx, align_up((uint32_t)sizeof(struct mvpu_smp_shared), 4096), 0x100, 0x3, &mr->m_smp) < 0 ||
        apu_buf_alloc(&mr->ctx, einfo_sz, 0, 0x3, &mr->m_exec) < 0 ||
        apu_buf_alloc(&mr->ctx, ram_size, 0x1000, 0x3, &mr->m_ram) < 0 ||
        apu_buf_alloc(&mr->ctx, 0x20, 0x100, 0x3, &mr->mdla_hdr) < 0 ||
        apu_buf_alloc(&mr->ctx, 0x10, 0x100, 0x3, &mr->mdla_out) < 0 ||
        apu_buf_alloc(&mr->ctx, MDLA5_CMD_BYTES, 0x100, 0x3, &mr->mdla_code) < 0 ||
        apu_buf_alloc(&mr->ctx, 0x264, 0x264, 0x3, &mr->mdla_meta) < 0 ||
        apu_buf_alloc(&mr->ctx, mr->mdla_wt_cap, 0x1000, 0x3, &mr->mdla_wt) < 0) {
        fprintf(stderr, "apusys dmabuf alloc failed (ram=%uMB)\n", ram_size >> 20);
        return -1;
    }

    for (uint32_t h = 0; h < num_harts; h++) {
        if (apu_buf_alloc(&mr->ctx, MVPU_REQ_SIZE, 0x10, 0x3, &mr->m_req[h]) < 0 ||
            apu_buf_alloc(&mr->ctx, MVPU_GLSU_SIZE, 0x10, 0x3, &mr->m_glsu[h]) < 0 ||
            apu_buf_alloc(&mr->ctx, MVPU_EDMA_SIZE, 0x100, 0x3, &mr->m_edma[h]) < 0 ||
            apu_buf_alloc(&mr->ctx, 4096, 0x100, 0x3, &mr->m_arg[h]) < 0 ||
            apu_buf_alloc(&mr->ctx, align_up((uint32_t)sizeof(struct mvpu_rv64_ctrl), 4096), 0x100, 0x3, &mr->m_ctrl[h]) < 0) {
            fprintf(stderr, "apusys hart %u dmabuf alloc failed\n", h);
            return -1;
        }
        memset(mr->m_ctrl[h].vaddr, 0, sizeof(struct mvpu_rv64_ctrl));
    }

    memset(mr->m_ram.vaddr, 0, ram_size);
    memset(mr->m_smp.vaddr, 0, sizeof(struct mvpu_smp_shared));
    memset(mr->m_code.vaddr, 0, align_up(code_aligned, 4096));
    memcpy(mr->m_code.vaddr, imem, imem_len);
    mvpu_jit_init(&mr->jit, 0x80001000U, 0x80600000U);
    mr->jit.no_stores = 0U;
    mr->jit.no_fence_nop = (num_harts > 1U) ? 1U : 0U;
    memcpy(mr->m_jit.vaddr, mr->jit.resident, MVPU64_JIT_RESIDENT_SIZE);
    memset(mr->m_jtbl.vaddr, 0, align_up(jtbl_bytes, 4096));
    memset(mr->m_jmiss.vaddr, 0, align_up(jmiss_bytes, 4096));
    memset(mr->m_jpool.vaddr, 0, MVPU64_JIT_POOL_SIZE);
    mr->jit.dirty = 0U;

    uint32_t jit_res_sz = MVPU64_JIT_RESIDENT_SIZE;
    for (uint32_t h = 0; h < num_harts; h++) {
        memset(mr->m_arg[h].vaddr, 0, 4096);
        uint8_t *ab = (uint8_t *)mr->m_arg[h].vaddr;
        uint32_t args[4] = { (uint32_t)mr->m_ctrl[h].iova, (uint32_t)mr->m_ram.iova, ram_size, h };
        for (int i = 0; i < 4; i++) {
            wr32(ab + 0x030 + i * 4, args[i]);
            wr32(ab + 0x130 + i * 4, args[i]);
        }

        memset(mr->m_edma[h].vaddr, 0, MVPU_EDMA_SIZE);
        uint8_t *e0 = (uint8_t *)mr->m_edma[h].vaddr;
        wr32(e0 + 0x00, 0x30404208U);
        wr32(e0 + 0x04, (uint32_t)(mr->m_arg[h].iova + 0x100U));
        wr32(e0 + 0x08, 0x19644800U);
        wr32(e0 + 0x0c, 0x00010040U);
        wr32(e0 + 0x10, 0x00010001U);
        wr32(e0 + 0x1c, 0x00000040U);
        wr32(e0 + 0x20, 0x00000040U);
        wr32(e0 + 0x24, 0x00000040U);
        wr32(e0 + 0x28, 0x00000040U);
        wr32(e0 + 0x2c, 0x78000040U);
        wr32(e0 + 0x30, 0x00000040U);

        uint8_t *e1 = e0 + 0x40;
        wr32(e1 + 0x00, 0x21404208U);
        wr32(e1 + 0x04, (uint32_t)mr->m_code.iova);
        wr32(e1 + 0x08, 0x19604000U);
        wr32(e1 + 0x0c, (1U << 16) | code_aligned);
        wr32(e1 + 0x10, 0x00010001U);
        wr32(e1 + 0x1c, code_aligned);
        wr32(e1 + 0x20, code_aligned);
        wr32(e1 + 0x24, code_aligned);
        wr32(e1 + 0x28, code_aligned);
        wr32(e1 + 0x2c, 0x78000000U | code_aligned);
        wr32(e1 + 0x30, code_aligned);

        uint8_t *e2 = e0 + 0x80;
        wr32(e2 + 0x00, 0x21404208U);
        wr32(e2 + 0x04, (uint32_t)mr->m_jit.iova);
        wr32(e2 + 0x08, 0x19600000U + MVPU64_JIT_BASE);
        wr32(e2 + 0x0c, (1U << 16) | jit_res_sz);
        wr32(e2 + 0x10, 0x00010001U);
        wr32(e2 + 0x1c, jit_res_sz); wr32(e2 + 0x20, jit_res_sz); wr32(e2 + 0x24, jit_res_sz);
        wr32(e2 + 0x28, jit_res_sz); wr32(e2 + 0x2c, 0x78000000U | jit_res_sz); wr32(e2 + 0x30, jit_res_sz);

        uint8_t *e3 = e0 + 0xc0;
        wr32(e3 + 0x00, 0x30404208U);
        wr32(e3 + 0x04, (uint32_t)mr->m_jtbl.iova);
        wr32(e3 + 0x08, MVPU64_JIT_TBL_ADDR);
        wr32(e3 + 0x0c, (1U << 16) | jtbl_bytes);
        wr32(e3 + 0x10, 0x00010001U);
        wr32(e3 + 0x1c, jtbl_bytes); wr32(e3 + 0x20, jtbl_bytes); wr32(e3 + 0x24, jtbl_bytes);
        wr32(e3 + 0x28, jtbl_bytes); wr32(e3 + 0x2c, 0x78000000U | jtbl_bytes); wr32(e3 + 0x30, jtbl_bytes);

        uint32_t jit_hot_sz = MVPU64_JIT_HOT_SIZE;
        uint8_t *e4 = e0 + 0x100;
        wr32(e4 + 0x00, 0x21404208U);
        wr32(e4 + 0x04, (uint32_t)(mr->m_jpool.iova + MVPU64_JIT_PAGE_SIZE));
        wr32(e4 + 0x08, 0x19600000U + MVPU64_JIT_PAGE_BASE);
        wr32(e4 + 0x0c, (1U << 16) | jit_hot_sz);
        wr32(e4 + 0x10, 0x00010001U);
        wr32(e4 + 0x1c, jit_hot_sz); wr32(e4 + 0x20, jit_hot_sz); wr32(e4 + 0x24, jit_hot_sz);
        wr32(e4 + 0x28, jit_hot_sz); wr32(e4 + 0x2c, 0x78000000U | jit_hot_sz); wr32(e4 + 0x30, jit_hot_sz);

        memset(mr->m_glsu[h].vaddr, 0, MVPU_GLSU_SIZE);
        uint8_t *g = (uint8_t *)mr->m_glsu[h].vaddr;
        wr32(g + 0x00, 0x00000183U);
        wr32(g + 0x1c, 0x00000005U);
        wr32(g + 0x20, (uint32_t)mr->m_edma[h].iova);
        wr32(g + 0x30, 0x19640000U);
        wr32(g + 0x34, 0x19640000U);
        wr32(g + 0x50, 0x19644830U);
        wr32(g + 0x58, 0x19640000U);
        wr32(g + 0x5c, 0x19640000U);
        wr32(g + 0x64, 0x20000020U);
        wr32(g + 0x68, 0x00004000U);
        wr32(g + 0x6c, 1U);
        wr32(g + 0x70, code_aligned);
        wr32(g + 0x78, 1U << 16);
        wr32(g + 0x7c, 0x00010001U);
        wr32(g + 0x80, (1U << 16) | 64U);
        wr32(g + 0x84, (1U << 24) | (64U << 16) | 1U);
        wr32(g + 0x88, 0x00000101U);
        for (uint32_t i = 0; i < 8; i++)
            wr32(g + 0xa0 + i * 4, 0x19644600U + i * 0x40U);
        wr32(g + 0xdc, 0x00000001U);

        memset(mr->m_req[h].vaddr, 0, MVPU_REQ_SIZE);
        uint8_t *r = (uint8_t *)mr->m_req[h].vaddr;
        wr32(r + 0x00, 0x00010200U);
        wr32(r + 0x04, (uint32_t)mr->m_glsu[h].iova);
        char gname[24];
        snprintf(gname, sizeof(gname), "core_%u_graph_0", h);
        memcpy(r + 0x14, gname, strlen(gname));
        wr32(r + 0xea, MVPU_UNSEC_MAGIC);
        wr32(r + 0x174, 0x00010000U);

        apu_buf_sync(&mr->m_arg[h], DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
        apu_buf_sync(&mr->m_edma[h], DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
        apu_buf_sync(&mr->m_glsu[h], DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
        apu_buf_sync(&mr->m_req[h], DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

        mr->cbs[h][0].handle = mr->m_req[h].dmabuf_fd;
        mr->cbs[h][0].size = MVPU_REQ_SIZE;
        mr->cbs[h][0].align = 0x10;
        mr->cbs[h][0].direction = MDW_CB_BIDIR;
        mr->cbs[h][1].handle = mr->m_glsu[h].dmabuf_fd;
        mr->cbs[h][1].size = MVPU_GLSU_SIZE;
        mr->cbs[h][1].align = 0x10;
        mr->cbs[h][1].direction = MDW_CB_IN;

        mr->sc[h].type = MVPU_DEV_TYPE;
        mr->sc[h].boost = 100;
        mr->sc[h].turbo_boost = 1;
        mr->sc[h].min_boost = 100;
        mr->sc[h].max_boost = 100;
        if (mr->use_vlm_l2) {
            mr->sc[h].vlm_usage = 7U * 1024U * 1024U;
            mr->sc[h].vlm_force = 1U;
        }
        if (num_harts > 1U) {
            mr->sc[h].affinity = 1U << h;
            mr->sc[h].vlm_usage = 7U * 1024U * 1024U;
            mr->sc[h].vlm_force = 1U;
            mr->sc[h].vlm_ctx_id = 1U;
        }
        mr->sc[h].num_cmdbufs = 2;
        mr->sc[h].cmdbufs = (uint64_t)(uintptr_t)mr->cbs[h];
    }

    apu_buf_sync(&mr->m_code, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->m_jit, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->m_jtbl, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->m_jmiss, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->m_jpool, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->m_smp, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    return 0;
}

int mvpu_runner_step(struct mvpu_arch_runner *mr, uint32_t *out_ip_us, uint32_t *out_cores)
{
    union mdw_cmd_args cmd;
    struct mdw_cmd_exec_info cinfo;
    struct mdw_subcmd_exec_info scinfo[MVPU64_MAX_HARTS];
    int ret = 0;

    int flush_only = 1;
    for (uint32_t h = 0; h < mr->num_harts; h++) {
        struct mvpu_rv64_ctrl *ch = (struct mvpu_rv64_ctrl *)mr->m_ctrl[h].vaddr;
        if (!(ch->vlm_l2_flags & (16U | 256U))) {
            flush_only = 0;
            break;
        }
    }
    if (!flush_only && mr->jit.dirty) {
        uint32_t jtbl_bytes = MVPU64_JIT_SLOTS * (uint32_t)sizeof(struct mvpu_jit_slot);
        mvpu_jit_sort_misses(&mr->jit);
        memcpy(mr->m_jtbl.vaddr, mr->jit.table, jtbl_bytes);
        if (mr->jit.nmisses) {
            size_t mlen = mr->jit.nmisses * sizeof(struct mvpu_jit_miss_ent);
            memcpy(mr->m_jmiss.vaddr, mr->jit.misses, mlen);
            ram_cache_sync(mr->m_jmiss.vaddr, mlen);
        }
        uint32_t hlo = mr->jit.hot_dirty_lo, hhi = mr->jit.hot_dirty_hi;
        uint32_t wlo = mr->jit.warm_dirty_lo, whi = mr->jit.warm_dirty_hi;
        if (hlo < hhi && hhi <= MVPU64_JIT_MAX_PAGES) {
            uint32_t off = hlo << MVPU64_JIT_PAGE_SHIFT;
            uint32_t len = (hhi - hlo) << MVPU64_JIT_PAGE_SHIFT;
            memcpy((uint8_t *)mr->m_jpool.vaddr + off, mr->jit.pool + off, len);
            ram_cache_sync((uint8_t *)mr->m_jpool.vaddr + off, len);
        } else {
            hlo = 0U; hhi = 0U;
        }
        if (wlo < whi && whi <= MVPU64_JIT_MAX_PAGES) {
            uint32_t off = wlo << MVPU64_JIT_PAGE_SHIFT;
            uint32_t len = (whi - wlo) << MVPU64_JIT_PAGE_SHIFT;
            memcpy((uint8_t *)mr->m_jpool.vaddr + off, mr->jit.pool + off, len);
            ram_cache_sync((uint8_t *)mr->m_jpool.vaddr + off, len);
        } else {
            wlo = 0U; whi = 0U;
        }
        ram_cache_sync(mr->m_jtbl.vaddr, jtbl_bytes);
        mr->jit.gen++;
        uint32_t syn_h = 0U;
        uint32_t syn_w = (wlo < whi) ? ((wlo & 0xffffU) | (whi << 16)) : 0U;
        for (uint32_t h = 0; h < mr->num_harts; h++) {
            struct mvpu_rv64_ctrl *ch = (struct mvpu_rv64_ctrl *)mr->m_ctrl[h].vaddr;
            ch->jit_miss_n = mr->jit.nmisses;
            ch->jit_sync_lo = syn_h;
            ch->jit_sync_hi = syn_w;
            ch->jit_gen = mr->jit.gen;
            ch->jit_hot_pages = mr->jit.hot_pages;
        }
        mr->jit.hot_dirty_lo = MVPU64_JIT_MAX_PAGES;
        mr->jit.hot_dirty_hi = 0U;
        mr->jit.warm_dirty_lo = MVPU64_JIT_MAX_PAGES;
        mr->jit.warm_dirty_hi = 0U;
        mr->jit.dirty = 0U;
    } else if (!flush_only) {
        for (uint32_t h = 0; h < mr->num_harts; h++) {
            struct mvpu_rv64_ctrl *ch = (struct mvpu_rv64_ctrl *)mr->m_ctrl[h].vaddr;
            ch->jit_sync_lo = 0U;
            ch->jit_sync_hi = 0U;
        }
    }
    for (uint32_t h = 0; h < mr->num_harts; h++)
        apu_buf_sync(&mr->m_ctrl[h], DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    if (mr->num_harts > 1U)
        apu_buf_sync(&mr->m_smp, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    memset(&cmd, 0, sizeof(cmd));
    if (!mr->cmd_id) {
        cmd.in.op = MDW_CMD_IOCTL_RUN;
        cmd.in.usr_id = (uint64_t)(uintptr_t)&mr->sc[0];
        cmd.in.priority = 20;
        cmd.in.fastmem_ms = 5000;
        cmd.in.power_plcy = 2;
        cmd.in.power_dtime = 5000;
        cmd.in.num_subcmds = mr->num_harts;
        cmd.in.subcmd_infos = (uint64_t)(uintptr_t)&mr->sc[0];
        cmd.in.adj_matrix = (uint64_t)(uintptr_t)mr->adj;
        cmd.in.fence = -1;
        cmd.in.exec_infos = mr->m_exec.dmabuf_fd;
    } else {
        cmd.in.op = MDW_CMD_IOCTL_RUN_STALE;
        cmd.in.id = mr->cmd_id;
        cmd.in.fence = -1;
    }

    if (ioctl(mr->ctx.fd, MDW_IOCTL_CMD, &cmd) < 0) {
        ret = -errno;
        for (uint32_t h = 0; h < mr->num_harts; h++)
            apu_buf_sync(&mr->m_ctrl[h], DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
        if (mr->num_harts > 1U)
            apu_buf_sync(&mr->m_smp, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
        fprintf(stderr, "\nmvpu slice ioctl err ret=%d\n", ret);
        return -1;
    }
    if (!mr->cmd_id)
        mr->cmd_id = cmd.out.id;
    if (cmd.out.fence >= 0) {
        struct pollfd pfd;
        pfd.fd = (int)cmd.out.fence;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, 15000);
        close((int)cmd.out.fence);
        if (pr <= 0) {
            ret = (pr == 0) ? -ETIMEDOUT : -errno;
            for (uint32_t h = 0; h < mr->num_harts; h++)
                apu_buf_sync(&mr->m_ctrl[h], DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
            if (mr->num_harts > 1U)
                apu_buf_sync(&mr->m_smp, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
            fprintf(stderr, "\nmvpu slice poll err ret=%d\n", ret);
            return -1;
        }
    }

    apu_buf_sync(&mr->m_exec, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
    memcpy(&cinfo, mr->m_exec.vaddr, sizeof(cinfo));
    memcpy(scinfo, (uint8_t *)mr->m_exec.vaddr + sizeof(cinfo),
        mr->num_harts * sizeof(struct mdw_subcmd_exec_info));
    apu_buf_sync(&mr->m_exec, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ);
    for (uint32_t h = 0; h < mr->num_harts; h++)
        apu_buf_sync(&mr->m_ctrl[h], DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
    if (mr->num_harts > 1U)
        apu_buf_sync(&mr->m_smp, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);

    uint32_t max_ip = 0U, cores = 0U;
    int bad_sc = 0;
    for (uint32_t h = 0; h < mr->num_harts; h++) {
        if (scinfo[h].ip_time > max_ip) max_ip = scinfo[h].ip_time;
        cores |= scinfo[h].executed_core_bitmap;
        if (scinfo[h].ret != 0) bad_sc = scinfo[h].ret;
    }
    if (out_ip_us) *out_ip_us = max_ip;
    if (out_cores) *out_cores = cores;
    if (ret != 0 || cinfo.ret != 0 || bad_sc != 0) {
        fprintf(stderr, "\nmvpu slice err ret=%d cinfo=%" PRId64 " sc=%d\n", ret, cinfo.ret, bad_sc);
        return -1;
    }
    return 0;
}

void mvpu_runner_fini(struct mvpu_arch_runner *mr)
{
    if (mr->cmd_id) {
        union mdw_cmd_args del;
        memset(&del, 0, sizeof(del));
        del.in.op = MDW_CMD_IOCTL_DEL;
        del.in.id = mr->cmd_id;
        ioctl(mr->ctx.fd, MDW_IOCTL_CMD, &del);
        mr->cmd_id = 0;
    }
    apu_buf_free(&mr->ctx, &mr->mdla_wt);
    apu_buf_free(&mr->ctx, &mr->mdla_meta);
    apu_buf_free(&mr->ctx, &mr->mdla_code);
    apu_buf_free(&mr->ctx, &mr->mdla_out);
    apu_buf_free(&mr->ctx, &mr->mdla_hdr);
    apu_buf_free(&mr->ctx, &mr->m_ram);
    apu_buf_free(&mr->ctx, &mr->m_exec);
    apu_buf_free(&mr->ctx, &mr->m_smp);
    apu_buf_free(&mr->ctx, &mr->m_jpool);
    apu_buf_free(&mr->ctx, &mr->m_jmiss);
    apu_buf_free(&mr->ctx, &mr->m_jtbl);
    apu_buf_free(&mr->ctx, &mr->m_jit);
    apu_buf_free(&mr->ctx, &mr->m_code);
    for (uint32_t h = 0; h < mr->num_harts; h++) {
        apu_buf_free(&mr->ctx, &mr->m_ctrl[h]);
        apu_buf_free(&mr->ctx, &mr->m_arg[h]);
        apu_buf_free(&mr->ctx, &mr->m_edma[h]);
        apu_buf_free(&mr->ctx, &mr->m_glsu[h]);
        apu_buf_free(&mr->ctx, &mr->m_req[h]);
    }
    apu_close(&mr->ctx);
}
#endif

void patch_dtb_ram_size(uint8_t *dtb, size_t dtb_len, uint32_t ram_size)
{
    static const uint8_t pat[16] = {
        0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00
    };
    for (size_t i = 0; i + 16 <= dtb_len; i += 4) {
        if (memcmp(dtb + i, pat, 16) == 0) {
            dtb[i + 12] = (uint8_t)((ram_size >> 24) & 0xffU);
            dtb[i + 13] = (uint8_t)((ram_size >> 16) & 0xffU);
            dtb[i + 14] = (uint8_t)((ram_size >> 8) & 0xffU);
            dtb[i + 15] = (uint8_t)(ram_size & 0xffU);
            break;
        }
    }
}

void patch_dtb_rng_seed(uint8_t *dtb, size_t dtb_len)
{
    static const uint8_t pat[32] = {
        0x52, 0x4e, 0x47, 0x53, 0x45, 0x45, 0x44, 0x30,
        0x4d, 0x56, 0x50, 0x55, 0x36, 0x39, 0x38, 0x39,
        0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
        0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x00
    };
    for (size_t i = 0; i + 32 <= dtb_len; i += 4) {
        if (memcmp(dtb + i, pat, 32) == 0) {
            int fd = open("/dev/urandom", O_RDONLY);
            if (fd >= 0) {
                size_t got = 0;
                while (got < 32) {
                    ssize_t r = read(fd, dtb + i + got, 32 - got);
                    if (r <= 0)
                        break;
                    got += (size_t)r;
                }
                close(fd);
            }
            break;
        }
    }
}

uint32_t find_kernel_sig(const uint8_t *img, size_t img_len,
    const uint8_t *sig, size_t sig_len)
{
    size_t max_off = img_len < 0x800000U ? img_len : 0x800000U;
    for (size_t i = 0x2000U; i + sig_len <= max_off; i += 2) {
        if (memcmp(img + i, sig, sig_len) == 0)
            return 0x80000000U + (uint32_t)i;
    }
    return 0U;
}

uint32_t find_copy_user_sig(const uint8_t *img, size_t img_len)
{
    static const uint8_t head[4] = { 0x6f, 0x00, 0x80, 0x01 };
    static const uint8_t tail[4] = { 0x63, 0x74, 0x56, 0x00 };
    static const uint8_t novec_head[10] = {
        0xb7, 0x0f, 0x04, 0x00, 0x73, 0xa0, 0x0f, 0x10, 0x86, 0x8f
    };
    static const uint8_t novec_tail[12] = {
        0xfe, 0x80, 0xb7, 0x0f, 0x04, 0x00, 0x73, 0xb0, 0x0f, 0x10, 0x82, 0x80
    };
    size_t max_off = img_len < 0x800000U ? img_len : 0x800000U;
    for (size_t i = 0x2000U; i + 26U <= max_off; i += 2) {
        if (memcmp(img + i, head, 4) == 0 && img[i + 4] == 0x97 &&
            img[i + 8] == 0x83 && memcmp(img + i + 12, tail, 4) == 0)
            return 0x80000000U + (uint32_t)i;
        if (memcmp(img + i, novec_head, 10) == 0 && img[i + 10] == 0xef &&
            memcmp(img + i + 14, novec_tail, 12) == 0)
            return 0x80000000U + (uint32_t)i;
    }
    return 0U;
}

