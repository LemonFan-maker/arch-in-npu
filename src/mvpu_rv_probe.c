#include "apusys_open.h"
#include "mvpu25_isa.h"
#include "probe_rv32_bin.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MVPU_DEV_TYPE 6
#define MVPU_REQ_SIZE 0x18aU
#define MVPU_GLSU_SIZE 0x120U
#define MVPU_EDMA_SIZE 0x300U
#define MVPU_UNSEC_MAGIC 0x02aaaaaaU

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

static int mvpu25_exec(struct apu_ctx *ctx, const uint8_t *code, size_t code_len,
    uint32_t grid_x, uint32_t local_x, const uint32_t args[4],
    uint32_t vlm_usage, uint32_t *out_ip_us, uint32_t *out_cores, int timeout_ms)
{
    struct apu_buf m_req, m_glsu, m_edma, m_arg, m_code;
    uint32_t code_aligned = align_up((uint32_t)code_len + 64U, 64U);
    uint32_t global_x = grid_x * local_x;
    int ret;

    if (apu_buf_alloc(ctx, MVPU_REQ_SIZE, 0x10, 0x3, &m_req) < 0 ||
        apu_buf_alloc(ctx, MVPU_GLSU_SIZE, 0x10, 0x3, &m_glsu) < 0 ||
        apu_buf_alloc(ctx, MVPU_EDMA_SIZE, 0x100, 0x3, &m_edma) < 0 ||
        apu_buf_alloc(ctx, 4096, 0x100, 0x3, &m_arg) < 0 ||
        apu_buf_alloc(ctx, align_up(code_aligned, 4096), 0x100, 0x3, &m_code) < 0) {
        fprintf(stderr, "dmabuf alloc failed\n");
        return -1;
    }

    memset(m_arg.vaddr, 0, 4096);
    uint8_t *ab = (uint8_t *)m_arg.vaddr;
    for (int i = 0; i < 4; i++) {
        wr32(ab + 0x030 + i * 4, args[i]);
        wr32(ab + 0x130 + i * 4, args[i]);
    }

    memset(m_code.vaddr, 0, align_up(code_aligned, 4096));
    memcpy(m_code.vaddr, code, code_len);

    memset(m_edma.vaddr, 0, MVPU_EDMA_SIZE);
    uint8_t *e0 = (uint8_t *)m_edma.vaddr;
    wr32(e0 + 0x00, 0x30404208U);
    wr32(e0 + 0x04, (uint32_t)(m_arg.iova + 0x100U));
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
    wr32(e1 + 0x04, (uint32_t)m_code.iova);
    wr32(e1 + 0x08, 0x19604000U);
    wr32(e1 + 0x0c, (1U << 16) | code_aligned);
    wr32(e1 + 0x10, 0x00010001U);
    wr32(e1 + 0x1c, code_aligned);
    wr32(e1 + 0x20, code_aligned);
    wr32(e1 + 0x24, code_aligned);
    wr32(e1 + 0x28, code_aligned);
    wr32(e1 + 0x2c, 0x78000000U | code_aligned);
    wr32(e1 + 0x30, code_aligned);

    memset(m_glsu.vaddr, 0, MVPU_GLSU_SIZE);
    uint8_t *g = (uint8_t *)m_glsu.vaddr;
    wr32(g + 0x00, 0x00000183U);
    wr32(g + 0x1c, 0x00000002U);
    wr32(g + 0x20, (uint32_t)m_edma.iova);
    wr32(g + 0x30, 0x19640000U);
    wr32(g + 0x34, 0x19640000U);
    wr32(g + 0x50, 0x19644830U);
    wr32(g + 0x58, 0x19640000U);
    wr32(g + 0x5c, 0x19640000U);
    wr32(g + 0x64, 0x20000020U);
    wr32(g + 0x68, 0x00004000U);
    wr32(g + 0x6c, grid_x);
    wr32(g + 0x70, code_aligned);
    wr32(g + 0x78, grid_x << 16);
    wr32(g + 0x7c, 0x00010001U);
    wr32(g + 0x80, (1U << 16) | (global_x & 0xffffU));
    wr32(g + 0x84, (1U << 24) | ((local_x & 0xffU) << 16) | 1U);
    wr32(g + 0x88, 0x00000101U);
    for (uint32_t i = 0; i < 8; i++)
        wr32(g + 0xa0 + i * 4, 0x19644600U + i * 0x40U);
    wr32(g + 0xdc, 0x00000001U);

    memset(m_req.vaddr, 0, MVPU_REQ_SIZE);
    uint8_t *r = (uint8_t *)m_req.vaddr;
    wr32(r + 0x00, 0x00010200U);
    wr32(r + 0x04, (uint32_t)m_glsu.iova);
    memcpy(r + 0x14, "core_0_graph_0", 14);
    wr32(r + 0xea, MVPU_UNSEC_MAGIC);
    wr32(r + 0x174, 0x00010000U);

    apu_buf_sync(&m_arg, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&m_code, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&m_edma, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&m_glsu, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&m_req, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    struct mdw_subcmd_cmdbuf cbs[2];
    memset(cbs, 0, sizeof(cbs));
    cbs[0].handle = m_req.dmabuf_fd;
    cbs[0].size = MVPU_REQ_SIZE;
    cbs[0].align = 0x10;
    cbs[0].direction = MDW_CB_BIDIR;
    cbs[1].handle = m_glsu.dmabuf_fd;
    cbs[1].size = MVPU_GLSU_SIZE;
    cbs[1].align = 0x10;
    cbs[1].direction = MDW_CB_IN;

    struct mdw_subcmd_info sc;
    memset(&sc, 0, sizeof(sc));
    sc.type = MVPU_DEV_TYPE;
    sc.boost = 100;
    sc.max_boost = 100;
    if (vlm_usage) {
        sc.vlm_usage = vlm_usage;
        sc.vlm_force = 1;
    }
    sc.num_cmdbufs = 2;
    sc.cmdbufs = (uint64_t)(uintptr_t)cbs;

    struct mdw_cmd_exec_info cinfo = {0};
    struct mdw_subcmd_exec_info scinfo = {0};
    ret = apu_cmd_run_single(ctx, &sc, &cinfo, &scinfo, timeout_ms);
    if (out_ip_us) *out_ip_us = scinfo.ip_time;
    if (out_cores) *out_cores = scinfo.executed_core_bitmap;
    if (ret != 0 || cinfo.ret != 0 || scinfo.ret != 0)
        fprintf(stderr, "exec err ret=%d cinfo=%" PRId64 " sc=%d\n", ret, cinfo.ret, scinfo.ret);

    apu_buf_free(ctx, &m_code);
    apu_buf_free(ctx, &m_arg);
    apu_buf_free(ctx, &m_edma);
    apu_buf_free(ctx, &m_glsu);
    apu_buf_free(ctx, &m_req);
    return (ret == 0 && cinfo.ret == 0 && scinfo.ret == 0) ? 0 : -1;
}

static int test_baseline_sram(struct apu_ctx *ctx)
{
    const char *src =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 ; v.movi v0, 0x0000 }\n"
        "{ u.movi u30, 0x0fec ; v.cmp.eq.s m1, l_id_x, v0 }\n"
        "{ u.st1 u31, [u30 + 0] ; u.mov u5, rv_stack }\n"
        "u.mov u6, arg_base\n"
        "u.mov u7, pkt_pc\n"
        "u.mov u8, cm_base\n"
        "u.mov u9, lm_base\n"
        "u.mov u10, pm_base\n"
        "u.mov u11, gcc\n"
        // Vector argument registers
        "v.mov32 v8:v9, u0 @m1\n"
        "v.mov32 v4:v5, u5 @m1\n"
        "v.st32i v4:v5, [v8 + 0] @m1\n"
        "v.mov32 v4:v5, u6 @m1\n"
        "v.st32i v4:v5, [v8 + 4] @m1\n"
        "v.mov32 v4:v5, u7 @m1\n"
        "v.st32i v4:v5, [v8 + 8] @m1\n"
        "v.mov32 v4:v5, u8 @m1\n"
        "v.st32i v4:v5, [v8 + 12] @m1\n"
        "v.mov32 v4:v5, u9 @m1\n"
        "v.st32i v4:v5, [v8 + 16] @m1\n"
        "v.mov32 v4:v5, u10 @m1\n"
        "v.st32i v4:v5, [v8 + 20] @m1\n"
        "v.mov32 v4:v5, u11 @m1\n"
        "v.st32i v4:v5, [v8 + 24] @m1\n"
        "u.movi u12, 0x0f00\n"
        "rv.u2x x5, u12\n"
        "rv.lui x6, 0x13579\n"
        "rv.addi x6, x6, 0x246\n"
        ".word 0x0062a023\n"
        "u.ld1 u13, [u12 + 0]\n"
        "v.mov32 v4:v5, u13 @m1\n"
        "v.st32i v4:v5, [v8 + 28] @m1\n"
        "u.eop\n"
        "rv.ret\n";

    uint8_t code[4096];
    size_t clen = 0;
    char err[256];
    if (mvpu25_assemble(src, code, sizeof(code), &clen, err, sizeof(err)) < 0) {
        fprintf(stderr, "baseline asm err: %s\n", err);
        return -1;
    }

    struct apu_buf bo;
    if (apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bo) < 0)
        return -1;
    memset(bo.vaddr, 0xcc, 4096);
    apu_buf_sync(&bo, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    uint32_t args[4] = { (uint32_t)bo.iova, 0, 0, 0 };
    uint32_t ip_us = 0, cores = 0;
    int r = mvpu25_exec(ctx, code, clen, 1, 64, args, 0, &ip_us, &cores, 2000);
    apu_buf_sync(&bo, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);

    uint32_t *out = (uint32_t *)bo.vaddr;
    printf("[baseline_sram] ret=%d ip=%uus cores=0x%x out_iova=0x%08x\n", r, ip_us, cores, (uint32_t)bo.iova);
    printf("  rv_stack=0x%08x arg_base=0x%08x pkt_pc=0x%08x cm_base=0x%08x\n",
        out[0], out[1], out[2], out[3]);
    printf("  lm_base=0x%08x pm_base=0x%08x gcc=0x%08x sram_sw_readback=0x%08x\n",
        out[4], out[5], out[6], out[7]);

    apu_buf_free(ctx, &bo);
    return r;
}

static int test_rv32_c_dram(struct apu_ctx *ctx)
{
    const char *stub_src =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "{ u.st1 u31, [u30 + 0] ; u.mov u4, rv_stack }\n"
        // Call IMEM stub
        ".word 0x00008913\n"
        "rv.u2x a0, u0\n"
        "rv.u2x a1, u1\n"
        "rv.u2x a2, u4\n"
        ".word 0x00010693\n"
        "rv.jal ra, 0x80\n"
        ".word 0x00090093\n"
        "u.eop\n"
        "rv.ret\n";

    uint8_t code[8192];
    memset(code, 0, sizeof(code));
    size_t slen = 0;
    char err[256];
    if (mvpu25_assemble(stub_src, code, 0x80, &slen, err, sizeof(err)) < 0) {
        fprintf(stderr, "c_dram stub asm err: %s\n", err);
        return -1;
    }
    memcpy(code + 0x80, g_probe_rv32_bin, g_probe_rv32_bin_len);
    size_t tot = 0x80 + g_probe_rv32_bin_len;

    struct apu_buf bo, bi;
    if (apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bo) < 0 ||
        apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bi) < 0)
        return -1;

    memset(bo.vaddr, 0xee, 4096);
    uint32_t *in = (uint32_t *)bi.vaddr;
    in[0] = 100000U;
    in[1] = 37U;
    apu_buf_sync(&bo, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&bi, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    uint32_t args[4] = { (uint32_t)bo.iova, (uint32_t)bi.iova, 0, 0 };
    uint32_t ip_us = 0, cores = 0;
    int r = mvpu25_exec(ctx, code, tot, 1, 64, args, 0, &ip_us, &cores, 2000);
    apu_buf_sync(&bo, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);

    uint32_t *out = (uint32_t *)bo.vaddr;
    printf("[rv32_c_dram] ret=%d ip=%uus cores=0x%x code=%zuB out_iova=0x%08x\n",
        r, ip_us, cores, tot, (uint32_t)bo.iova);
    printf("  magic=0x%08x add=%u mul=%u div=%u rem=%u sra=%u\n",
        out[0], out[1], out[2], out[3], out[4], out[5]);
    printf("  rv_stack=0x%08x sp=0x%08x b32=0x%08x h32=0x%08x sb_sext=0x%08x hu=0x%08x pc=0x%08x\n",
        out[6], out[7], out[8], out[9], out[10], out[11], out[12]);

    apu_buf_free(ctx, &bi);
    apu_buf_free(ctx, &bo);
    return r;
}

static int test_loop_bench(struct apu_ctx *ctx, uint32_t iters)
{
    const char *src =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        "rv.u2x x7, u0\n"
        "rv.u2x x5, u1\n"
        "rv.addi x6, zero, 0\n"
        "loop:\n"
        "rv.add x6, x6, x5\n"
        "rv.addi x5, x5, -1\n"
        "rv.bne x5, zero, loop\n"
        ".word 0x0063a023\n"
        "u.eop\n"
        "rv.ret\n";

    uint8_t code[4096];
    size_t clen = 0;
    char err[256];
    if (mvpu25_assemble(src, code, sizeof(code), &clen, err, sizeof(err)) < 0) {
        fprintf(stderr, "loop asm err: %s\n", err);
        return -1;
    }

    struct apu_buf bo;
    if (apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bo) < 0)
        return -1;
    memset(bo.vaddr, 0, 4096);
    apu_buf_sync(&bo, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    uint32_t args[4] = { (uint32_t)bo.iova, iters, 0, 0 };
    uint32_t ip_us = 0, cores = 0;
    int r = mvpu25_exec(ctx, code, clen, 1, 64, args, 0, &ip_us, &cores, 4000);
    apu_buf_sync(&bo, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);

    uint32_t got = *(uint32_t *)bo.vaddr;
    uint32_t ref = (uint32_t)((uint64_t)iters * (iters + 1ULL) / 2ULL);
    double mips = (3.0 * (double)iters) / (double)(ip_us ? ip_us : 1);
    printf("[loop_bench] ret=%d iters=%u ip=%uus cores=0x%x got=0x%08x ref=0x%08x est=%.1f MIPS\n",
        r, iters, ip_us, cores, got, ref, mips);

    apu_buf_free(ctx, &bo);
    return r;
}

static int test_exec_dram(struct apu_ctx *ctx)
{
    const char *stub_src =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        ".word 0x00008913\n"
        "rv.u2x a0, u0\n"
        "rv.u2x a1, u1\n"
        "rv.u2x t0, u2\n" // DRAM code IOVA
        ".word 0x000280e7\n"
        ".word 0x00090093\n"
        "u.eop\n"
        "rv.ret\n";

    uint8_t code[4096];
    size_t clen = 0;
    char err[256];
    if (mvpu25_assemble(stub_src, code, sizeof(code), &clen, err, sizeof(err)) < 0) {
        fprintf(stderr, "exec_dram stub asm err: %s\n", err);
        return -1;
    }

    struct apu_buf bo, bcode;
    if (apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bo) < 0 ||
        apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bcode) < 0)
        return -1;
    memset(bo.vaddr, 0, 4096);
    memset(bcode.vaddr, 0, 4096);

    uint32_t *dc = (uint32_t *)bcode.vaddr;
    dc[0] = 0x77777337U;
    dc[1] = 0x12330313U;
    dc[2] = 0x00652023U;
    dc[3] = 0x00008067U;

    apu_buf_sync(&bo, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&bcode, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    uint32_t args[4] = { (uint32_t)bo.iova, 0, (uint32_t)bcode.iova, 0 };
    uint32_t ip_us = 0, cores = 0;
    int r = mvpu25_exec(ctx, code, clen, 1, 64, args, 0, &ip_us, &cores, 1500);
    apu_buf_sync(&bo, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);

    printf("[exec_dram] ret=%d ip=%uus cores=0x%x dram_code=0x%08x out=0x%08x\n",
        r, ip_us, cores, (uint32_t)bcode.iova, *(uint32_t *)bo.vaddr);

    apu_buf_free(ctx, &bcode);
    apu_buf_free(ctx, &bo);
    return r;
}

static int test_imem_size(struct apu_ctx *ctx, uint32_t kb)
{
    uint32_t sz = kb * 1024U;
    uint8_t *code = calloc(1, sz);
    if (!code)
        return -1;

    const char *pro =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        "rv.u2x a0, u0\n";
    size_t plen = 0;
    char err[256];
    if (mvpu25_assemble(pro, code, 256, &plen, err, sizeof(err)) < 0) {
        free(code);
        return -1;
    }

    // IMEM c.nop padding
    size_t p = plen;
    while (p < sz - 64U) {
        code[p] = 0x01U;
        code[p + 1] = 0x00U;
        p += 2;
    }
    const char *epi =
        "rv.lui t1, 0x42424\n"
        "rv.addi t1, t1, 0x242\n"
        ".word 0x00652023\n"
        "u.eop\n"
        "rv.ret\n";
    size_t elen = 0;
    if (mvpu25_assemble(epi, code + p, sz - p, &elen, err, sizeof(err)) < 0) {
        free(code);
        return -1;
    }

    struct apu_buf bo;
    if (apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bo) < 0) {
        free(code);
        return -1;
    }
    memset(bo.vaddr, 0, 4096);
    apu_buf_sync(&bo, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    uint32_t args[4] = { (uint32_t)bo.iova, 0, 0, 0 };
    uint32_t ip_us = 0, cores = 0;
    int r = mvpu25_exec(ctx, code, p + elen, 1, 64, args, 0, &ip_us, &cores, 1500);
    apu_buf_sync(&bo, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);

    printf("[imem_%ukb] ret=%d ip=%uus out=0x%08x\n", kb, r, ip_us, *(uint32_t *)bo.vaddr);
    apu_buf_free(ctx, &bo);
    free(code);
    return r;
}

static int test_csr(struct apu_ctx *ctx, uint32_t csr_num, const char *name)
{
    uint32_t csrr_t1 = 0x00002373U | ((csr_num & 0xfffU) << 20);
    char src[512];
    snprintf(src, sizeof(src),
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        "rv.u2x a0, u0\n"
        ".word 0x%08x\n"
        ".word 0x00652023\n"
        "u.eop\n"
        "rv.ret\n",
        csrr_t1);

    uint8_t code[4096];
    size_t clen = 0;
    char err[256];
    if (mvpu25_assemble(src, code, sizeof(code), &clen, err, sizeof(err)) < 0)
        return -1;

    struct apu_buf bo;
    if (apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bo) < 0)
        return -1;
    memset(bo.vaddr, 0xaa, 4096);
    apu_buf_sync(&bo, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    uint32_t args[4] = { (uint32_t)bo.iova, 0, 0, 0 };
    uint32_t ip_us = 0, cores = 0;
    int r = mvpu25_exec(ctx, code, clen, 1, 64, args, 0, &ip_us, &cores, 1500);
    apu_buf_sync(&bo, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);

    printf("[csr %s 0x%03x] ret=%d ip=%uus val=0x%08x\n", name, csr_num, r, ip_us, *(uint32_t *)bo.vaddr);
    apu_buf_free(ctx, &bo);
    return r;
}

static int test_dram_perf_and_mem(struct apu_ctx *ctx, uint32_t ram_mb)
{
    const char *stub_src =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        ".word 0x00008913\n"
        "rv.u2x a0, u0\n"
        "rv.u2x a1, u1\n"
        "rv.u2x a2, u2\n"
        "rv.u2x t0, u3\n"
        ".word 0x000280e7\n"
        ".word 0x00090093\n"
        "u.eop\n"
        "rv.ret\n";

    uint8_t code[4096];
    size_t clen = 0;
    char err[256];
    if (mvpu25_assemble(stub_src, code, sizeof(code), &clen, err, sizeof(err)) < 0)
        return -1;

    uint32_t ram_sz = ram_mb * 1024U * 1024U;
    struct apu_buf bram, bcode;
    if (apu_buf_alloc(ctx, ram_sz, 0x1000, 0x3, &bram) < 0 ||
        apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bcode) < 0) {
        fprintf(stderr, "alloc %uMB failed\n", ram_mb);
        return -1;
    }

    // DRAM guard words
    uint32_t *ram = (uint32_t *)bram.vaddr;
    ram[0] = 0x11111111U;
    ram[(ram_sz / 4U) - 1U] = 0x22222222U;
    apu_buf_sync(&bram, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    // DRAM bounds checks
    uint32_t *dc = (uint32_t *)bcode.vaddr;
    dc[0] = 0x00000313U;
    dc[1] = 0x00060393U;
    dc[2] = 0x00730333U;
    dc[3] = 0xfff38393U;
    dc[4] = 0xfe039ce3U;
    dc[5] = 0x00052e03U;
    dc[6] = 0x00b50e33U;
    dc[7] = 0xffce2e83U;
    dc[8] = 0x00652223U;
    dc[9] = 0x00052e03U;
    dc[10] = 0x01c52423U;
    dc[11] = 0x01d52623U;
    dc[12] = 0x00008067U;
    apu_buf_sync(&bcode, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    uint32_t iters = 1000000U;
    uint32_t args[4] = { (uint32_t)bram.iova, ram_sz, iters, (uint32_t)bcode.iova };
    uint32_t ip_us = 0, cores = 0;
    int r = mvpu25_exec(ctx, code, clen, 1, 64, args, 0, &ip_us, &cores, 4000);
    apu_buf_sync(&bram, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);

    double mips = (3.0 * (double)iters) / (double)(ip_us ? ip_us : 1);
    printf("[dram_perf %uMB] ret=%d iova=0x%08x..0x%08x ip=%uus est=%.1f MIPS sum=0x%08x first=0x%08x last=0x%08x\n",
        ram_mb, r, (uint32_t)bram.iova, (uint32_t)(bram.iova + ram_sz), ip_us, mips, ram[1], ram[2], ram[3]);

    apu_buf_free(ctx, &bcode);
    apu_buf_free(ctx, &bram);
    return r;
}

static int test_mem_bw(struct apu_ctx *ctx, const char *label, uint32_t base_addr, uint32_t vlm_usage, uint32_t iters)
{
    const char *src =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        "rv.u2x a0, u0\n"
        "rv.u2x a1, u1\n"
        "rv.u2x a2, u2\n"
        "rv.addi t0, zero, 0\n"
        "loop:\n"
        ".word 0x0005a303\n"
        "rv.add t0, t0, t1\n"
        "rv.addi a2, a2, -1\n"
        "rv.bne a2, zero, loop\n"
        ".word 0x00552023\n"
        "u.eop\n"
        "rv.ret\n";

    uint8_t code[4096];
    size_t clen = 0;
    char err[256];
    if (mvpu25_assemble(src, code, sizeof(code), &clen, err, sizeof(err)) < 0)
        return -1;

    struct apu_buf bo;
    if (apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bo) < 0)
        return -1;
    uint32_t *out = (uint32_t *)bo.vaddr;
    out[0] = 0;
    out[16] = 0x12345678U;
    apu_buf_sync(&bo, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    uint32_t target = base_addr ? base_addr : (uint32_t)(bo.iova + 64U);
    uint32_t args[4] = { (uint32_t)bo.iova, target, iters, 0 };
    uint32_t ip_us = 0, cores = 0;
    int r = mvpu25_exec(ctx, code, clen, 1, 64, args, vlm_usage, &ip_us, &cores, 4000);
    apu_buf_sync(&bo, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);

    double ns_per_ld = ((double)ip_us * 1000.0) / (double)(iters ? iters : 1);
    printf("[mem_lw %-8s] ret=%d addr=0x%08x iters=%u ip=%uus (%.1f ns/lw, %.1f Mld/s) sum=0x%08x\n",
        label, r, target, iters, ip_us, ns_per_ld, (double)iters / (double)(ip_us ? ip_us : 1), out[0]);

    apu_buf_free(ctx, &bo);
    return r;
}

static int test_rv32_extra(struct apu_ctx *ctx)
{
    struct apu_buf bo;
    if (apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bo) < 0)
        return -1;

    const char *src_c =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        "rv.u2x a0, u0\n"
        ".half 0x459d\n"
        ".half 0x0595\n"
        ".word 0x00b52023\n"
        "u.eop\n"
        "rv.ret\n";
    uint8_t code[4096];
    size_t clen = 0;
    char err[256];
    if (mvpu25_assemble(src_c, code, sizeof(code), &clen, err, sizeof(err)) == 0) {
        memset(bo.vaddr, 0, 4096);
        apu_buf_sync(&bo, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
        uint32_t args[4] = { (uint32_t)bo.iova, 0, 0, 0 };
        uint32_t ip_us = 0, cores = 0;
        int r = mvpu25_exec(ctx, code, clen, 1, 64, args, 0, &ip_us, &cores, 1500);
        apu_buf_sync(&bo, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
        printf("[rv32c] ret=%d ip=%uus val=%u (expect 12)\n", r, ip_us, *(uint32_t *)bo.vaddr);
    }

    // Atomic swap probe
    const char *src_a =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        "rv.u2x a0, u0\n"
        "rv.addi a1, zero, 99\n"
        ".word 0x08b5262f\n"
        ".word 0x00c52223\n"
        "u.eop\n"
        "rv.ret\n";
    if (mvpu25_assemble(src_a, code, sizeof(code), &clen, err, sizeof(err)) == 0) {
        uint32_t *out = (uint32_t *)bo.vaddr;
        out[0] = 42;
        out[1] = 0;
        apu_buf_sync(&bo, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
        uint32_t args[4] = { (uint32_t)bo.iova, 0, 0, 0 };
        uint32_t ip_us = 0, cores = 0;
        int r = mvpu25_exec(ctx, code, clen, 1, 64, args, 0, &ip_us, &cores, 1500);
        apu_buf_sync(&bo, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
        printf("[rv32a] ret=%d ip=%uus new=%u old=%u (expect 99,42)\n", r, ip_us, out[0], out[1]);
    }

    apu_buf_free(ctx, &bo);
    return 0;
}

static int test_sram_map(struct apu_ctx *ctx, uint32_t addr)
{
    const char *src =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        "rv.u2x a0, u0\n"
        "rv.u2x a1, u1\n"
        ".word 0x0005a303\n"
        "rv.lui t2, 0x5a5a5\n"
        "rv.addi t2, t2, 0x5a5\n"
        ".word 0x0075a023\n"
        ".word 0x0005ae03\n"
        ".word 0x0065a023\n"
        ".word 0x01c52023\n"
        "u.eop\n"
        "rv.ret\n";

    uint8_t code[4096];
    size_t clen = 0;
    char err[256];
    if (mvpu25_assemble(src, code, sizeof(code), &clen, err, sizeof(err)) < 0)
        return -1;
    struct apu_buf bo;
    if (apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bo) < 0)
        return -1;
    memset(bo.vaddr, 0, 4096);
    apu_buf_sync(&bo, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    uint32_t args[4] = { (uint32_t)bo.iova, addr, 0, 0 };
    uint32_t ip_us = 0, cores = 0;
    int r = mvpu25_exec(ctx, code, clen, 1, 64, args, 0, &ip_us, &cores, 1500);
    apu_buf_sync(&bo, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
    printf("[sram 0x%08x] ret=%d ip=%uus readback=0x%08x\n", addr, r, ip_us, *(uint32_t *)bo.vaddr);
    apu_buf_free(ctx, &bo);
    return r;
}

static int test_simd_sram_burst(struct apu_ctx *ctx)
{
    const char *src =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "{ u.movi u30, 0x0fec ; u.movi u4, 0x0000 }\n"
        "{ u.st1 u31, [u30 + 0] }\n"
        "rv.u2x x5, u3\n"
        "rv.do x5, end_burst\n"
        "v.ld1d.u32 v2:v3, [u0 + u4]\n"
        "end_burst:\n"
        "v.st1d.u32 v2:v3, [u1 + u4]\n"
        // SIMD writeback
        "v.ld1d.u32 v4:v5, [u1 + u4]\n"
        "v.st1d.u32 v4:v5, [u2 + u4]\n"
        "u.eop\n"
        "rv.ret\n";

    uint8_t code[4096];
    size_t clen = 0;
    char err[256];
    if (mvpu25_assemble(src, code, sizeof(code), &clen, err, sizeof(err)) < 0) {
        fprintf(stderr, "simd_burst asm err: %s\n", err);
        return -1;
    }

    struct apu_buf bi, bo;
    if (apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bi) < 0 ||
        apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bo) < 0)
        return -1;
    uint32_t *pin = (uint32_t *)bi.vaddr;
    uint32_t *pout = (uint32_t *)bo.vaddr;
    for (uint32_t i = 0; i < 64; i++) {
        pin[i] = 0xa5000000U | i;
        pout[i] = 0;
    }
    apu_buf_sync(&bi, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&bo, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    uint32_t iters = 10000U;
    uint32_t args[4] = { (uint32_t)bi.iova, 0x19648000U, (uint32_t)bo.iova, iters };
    uint32_t ip_us = 0, cores = 0;
    int r = mvpu25_exec(ctx, code, clen, 1, 64, args, 0, &ip_us, &cores, 2000);
    apu_buf_sync(&bo, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);

    uint32_t errs = 0;
    for (uint32_t i = 0; i < 64; i++)
        if (pout[i] != pin[i]) errs++;
    printf("[simd_sram_burst] ret=%d iters=%u ip=%uus (%.1f ns/256B-line) errs=%u/64 first=0x%08x last=0x%08x\n",
        r, iters, ip_us, (double)ip_us * 1000.0 / (double)iters, errs, pout[0], pout[63]);

    apu_buf_free(ctx, &bo);
    apu_buf_free(ctx, &bi);
    return r;
}

static int test_jit_and_bigmem(struct apu_ctx *ctx)
{
    struct apu_dev_info di;
    if (apu_query_dev(ctx, MVPU_DEV_TYPE, &di) == 0)
        printf("[mvpu_dev] type=%u num_cores=%u\n", di.type, di.num);

    static const uint32_t mbs[] = { 128U, 256U };
    for (size_t i = 0; i < 2; i++) {
        struct apu_buf b;
        int r = apu_buf_alloc(ctx, mbs[i] * 1024U * 1024U, 0x1000, 0x3, &b);
        if (r == 0) {
            printf("[bigmem %uMB] OK iova=0x%08" PRIx64 "..0x%08" PRIx64 "\n",
                mbs[i], b.iova, b.iova + (uint64_t)mbs[i] * (uint64_t)1048576U);
            apu_buf_free(ctx, &b);
        } else {
            printf("[bigmem %uMB] FAIL err=%d\n", mbs[i], r);
        }
    }

    // Writable IMEM probe
    const char *src =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        ".word 0x00008913\n"
        "rv.u2x a0, u0\n"
        "rv.lui t0, 0x19605\n"
        "rv.lui t1, 0x12345\n"
        "rv.addi t1, t1, 0x678\n"
        // Emit IMEM stub
        "rv.lui t2, 0x99999\n"
        "rv.addi t2, t2, 0x5b7\n"
        ".word 0x0072a023\n"
        "rv.lui t2, 0x12358\n"
        "rv.addi t2, t2, 0x593\n"
        ".word 0x0072a223\n"
        "rv.lui t2, 0x8\n"
        "rv.addi t2, t2, 0x67\n"
        ".word 0x0072a423\n"
        "rv.lui t3, 0x5\n"
        ".word 0x000e00e7\n"
        ".word 0x00b52023\n"
        ".word 0x00090093\n"
        "u.eop\n"
        "rv.ret\n";

    uint8_t code[4096];
    size_t clen = 0;
    char err[256];
    if (mvpu25_assemble(src, code, sizeof(code), &clen, err, sizeof(err)) < 0) {
        fprintf(stderr, "jit asm err: %s\n", err);
        return -1;
    }

    struct apu_buf bo;
    if (apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bo) < 0)
        return -1;
    memset(bo.vaddr, 0, 4096);
    apu_buf_sync(&bo, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    uint32_t args[4] = { (uint32_t)bo.iova, 0, 0, 0 };
    uint32_t ip_us = 0, cores = 0;
    int r = mvpu25_exec(ctx, code, clen, 1, 64, args, 0, &ip_us, &cores, 1500);
    apu_buf_sync(&bo, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
    printf("[imem_jit] ret=%d ip=%uus cores=0x%x out=0x%08x (expect 0x99999123)\n",
        r, ip_us, cores, *(uint32_t *)bo.vaddr);
    apu_buf_free(ctx, &bo);
    return r;
}

static int test_imem_self_write(struct apu_ctx *ctx)
{
    const char *src =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        ".word 0x00008913\n"
        "rv.u2x a0, u0\n"
        "rv.lui t0, 0x1960f\n"
        "rv.addi t0, t0, -0x200\n"
        "rv.lui t2, 0x12345\n"
        "rv.addi t2, t2, 0x5b7\n"
        ".word 0x0072a023\n"
        "rv.lui t2, 0x67858\n"
        "rv.addi t2, t2, 0x593\n"
        ".word 0x0072a223\n"
        "rv.lui t2, 0x8\n"
        "rv.addi t2, t2, 0x67\n"
        ".word 0x0072a423\n"
        ".word 0x0000100f\n"
        "rv.lui t3, 0xf\n"
        "rv.addi t3, t3, -0x200\n"
        ".word 0x000e00e7\n"
        ".word 0x00b52023\n"
        "rv.lui t2, 0x55aa0\n"
        "rv.addi t2, t2, 0x5b7\n"
        ".word 0x0072a023\n"
        "rv.lui t2, 0x12358\n"
        "rv.addi t2, t2, 0x593\n"
        ".word 0x0072a223\n"
        ".word 0x0000100f\n"
        ".word 0x000e00e7\n"
        ".word 0x00b52223\n"
        "rv.lui t0, 0x2000\n"
        "rv.lui t2, 0x77889\n"
        "rv.addi t2, t2, 0x5b7\n"
        ".word 0x0072a023\n"
        "rv.lui t2, 0x11158\n"
        "rv.addi t2, t2, 0x593\n"
        ".word 0x0072a223\n"
        "rv.lui t2, 0x8\n"
        "rv.addi t2, t2, 0x67\n"
        ".word 0x0072a423\n"
        "{ u.movi u13, 0x0000 ; u.movi u11, 0x0000 }\n"
        "{ u.movhi u13, 0x0200 ; u.movi u12, 0xef00 }\n"
        "u.movhi u12, 0x1960\n"
        "v.ld1d.u32 v2:v3, [u13 + u11]\n"
        "v.st1d.u32 v2:v3, [u12 + u11]\n"
        "u.barrier 0x3\n"
        ".word 0x0000100f\n"
        "rv.lui t3, 0xf\n"
        "rv.addi t3, t3, -0x100\n"
        ".word 0x000e00e7\n"
        ".word 0x00b52423\n"
        "rv.lui t0, 0x1960f\n"
        "rv.addi t0, t0, -0x100\n"
        ".word 0x0002a583\n"
        ".word 0x00b52623\n"
        ".word 0x00090093\n"
        "u.eop\n"
        "rv.ret\n";

    uint8_t code[4096];
    size_t clen = 0;
    char err[256];
    if (mvpu25_assemble(src, code, sizeof(code), &clen, err, sizeof(err)) < 0) {
        fprintf(stderr, "imem_write asm err: %s\n", err);
        return -1;
    }

    struct apu_buf bo;
    if (apu_buf_alloc(ctx, 4096, 0x100, 0x3, &bo) < 0)
        return -1;
    memset(bo.vaddr, 0, 4096);
    apu_buf_sync(&bo, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    uint32_t args[4] = { (uint32_t)bo.iova, 0, 0, 0 };
    uint32_t ip_us = 0, cores = 0;
    int r = mvpu25_exec(ctx, code, clen, 1, 64, args, 7U * 1024U * 1024U, &ip_us, &cores, 1500);
    apu_buf_sync(&bo, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
    uint32_t *out = (uint32_t *)bo.vaddr;
    printf("[imem_write] ret=%d ip=%uus cores=0x%x sw1=0x%08x sw2=0x%08x simd=0x%08x rd=0x%08x\n",
        r, ip_us, cores, out[0], out[1], out[2], out[3]);
    apu_buf_free(ctx, &bo);
    return r;
}

static int test_runtime_imem_write(struct apu_ctx *ctx)
{
    enum { STUB_SIZE = 256, IMEM_PC = 0xee00, IMEM_OFFSET = IMEM_PC - 0x4000 };
    const uint32_t first_word = 0x12345537U;
    const uint32_t expected = 0x12345678U;
    const uint32_t unset = UINT32_MAX;
    static const char stage[] =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        "u.movi u4, 0\n"
        "v.ld1d.u32 v2:v3, [u0 + u4]\n"
        "v.st1d.u32 v2:v3, [u2 + u4]\n"
        "u.barrier 0x3\n"
        "v.ld1d.u32 v4:v5, [u2 + u4]\n"
        "v.red.or.u16 u5, v4\n"
        "rv.u2x t6, u5\n";
    static const char scalar[] =
        "rv.u2x t0, u2\n"
        "rv.u2x t1, u3\n"
        "rv.addi t2, zero, 64\n"
        "copy_words:\n"
        ".word 0x0002ae03\n" // lw t3, 0(t0)
        ".word 0x01c32023\n" // sw t3, 0(t1)
        "rv.addi t0, t0, 4\n"
        "rv.addi t1, t1, 4\n"
        "rv.addi t2, t2, -1\n"
        "rv.bne t2, zero, copy_words\n";
    static const char simd[] =
        "v.st1d.u32 v4:v5, [u3 + u4]\n"
        "u.barrier 0x3\n"
        // Drain through VLM.
        "v.st1d.u32 v4:v5, [u2 + u4]\n"
        "u.barrier 0x3\n"
        "v.ld1d.u32 v6:v7, [u2 + u4]\n"
        "v.red.or.u16 u5, v6\n"
        "rv.u2x t6, u5\n";
    static const char call[] =
        "rv.addi s2, ra, 0\n"
        "rv.u2x t4, u1\n"
        "rv.lui t0, 0xf\n"
        "rv.addi t0, t0, -512\n"
        ".word 0x0000100f\n" // fence.i
        ".word 0x000280e7\n" // jalr ra, 0(t0)
        ".word 0x00aea023\n" // sw a0, 0(t4)
        ".word 0x0330000f\n" // fence rw, rw
        "rv.u2x t1, u3\n"
        ".word 0x00032e03\n" // lw t3, 0(t1)
        ".word 0x01cea223\n" // sw t3, 4(t4)
        "rv.addi ra, s2, 0\n"
        "u.eop\n"
        "rv.ret\n";

    struct apu_buf buf;
    if (apu_buf_alloc(ctx, 4096, 0x100, 0x3, &buf) < 0)
        return -1;
    uint8_t *code = calloc(1, IMEM_OFFSET + STUB_SIZE);
    if (!code) {
        apu_buf_free(ctx, &buf);
        return -1;
    }
    uint32_t *result = (uint32_t *)((uint8_t *)buf.vaddr + STUB_SIZE);
    uint32_t args[4] = {
        (uint32_t)buf.iova, (uint32_t)buf.iova + STUB_SIZE, 0x02000000U, 0x19600000U + IMEM_PC
    };
    int failed = 0;
    for (int use_simd = 0; use_simd <= 1; use_simd++) {
        const char *method = use_simd ? "simd" : "sw";
        char src[2048], err[256];
        size_t code_len;
        snprintf(src, sizeof(src), "%s%s%s", stage, use_simd ? simd : scalar, call);
        memset(code, 0, IMEM_OFFSET + STUB_SIZE);
        if (mvpu25_assemble(src, code, IMEM_OFFSET, &code_len, err, sizeof(err)) < 0) {
            fprintf(stderr, "[imem-write %s] asm err: %s\n", method, err);
            failed = 1;
            continue;
        }
        // Seed each run independently.
        wr32(code + IMEM_OFFSET, 0x00000513U);
        wr32(code + IMEM_OFFSET + 4, 0x00008067U);
        if (apu_buf_sync(&buf, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE) < 0) {
            fprintf(stderr, "[imem-write %s] DMA write sync failed\n", method);
            failed = 1;
            continue;
        }
        memset(buf.vaddr, 0, STUB_SIZE);
        wr32(buf.vaddr, first_word);
        wr32((uint8_t *)buf.vaddr + 4, 0x67850513U);
        wr32((uint8_t *)buf.vaddr + 8, 0x00008067U);
        result[0] = result[1] = unset;
        if (apu_buf_sync(&buf, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE) < 0) {
            fprintf(stderr, "[imem-write %s] DMA write sync failed\n", method);
            failed = 1;
            continue;
        }

        uint32_t ip_us = 0, cores = 0;
        int ret = mvpu25_exec(ctx, code, IMEM_OFFSET + STUB_SIZE, 1, 64, args,
            0x700000U, &ip_us, &cores, 1500);
        if (apu_buf_sync(&buf, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ) < 0) {
            fprintf(stderr, "[imem-write %s] DMA read sync failed\n", method);
            failed = 1;
            continue;
        }
        printf("[imem-write %s] ret=%d ip=%uus cores=0x%x return=0x%08x (%s) readback=0x%08x (%s)\n",
            method, ret, ip_us, cores, result[0],
            result[0] == expected ? "ok" : result[0] == unset ? "unavailable" : "mismatch",
            result[1], result[1] == first_word ? "ok" : result[1] == unset ? "unavailable" : "mismatch");
        if (ret || result[0] != expected || result[1] != first_word)
            failed = 1;
        apu_buf_sync(&buf, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ);
    }
    free(code);
    apu_buf_free(ctx, &buf);
    return failed ? -1 : 0;
}

int main(int argc, char **argv)
{
    struct apu_ctx ctx;
    if (apu_open(&ctx) < 0) {
        fprintf(stderr, "apu_open failed\n");
        return 1;
    }

    const char *mode = (argc > 1) ? argv[1] : "basic";
    if (!strcmp(mode, "--imem-write")) {
        int ret = test_runtime_imem_write(&ctx);
        apu_close(&ctx);
        return ret != 0;
    } else if (!strcmp(mode, "basic")) {
        test_baseline_sram(&ctx);
        test_rv32_c_dram(&ctx);
        test_loop_bench(&ctx, 1000000U);
    } else if (!strcmp(mode, "jit_mem")) {
        test_jit_and_bigmem(&ctx);
    } else if (!strcmp(mode, "imem_write") || !strcmp(mode, "--imem-write")) {
        test_imem_self_write(&ctx);
    } else if (!strcmp(mode, "simd_burst")) {
        test_simd_sram_burst(&ctx);
    } else if (!strcmp(mode, "sram_map")) {
        static const uint32_t addrs[] = {
            0x1963fffcU, 0x19640000U, 0x19645000U, 0x19648000U,
            0x19650000U, 0x19660000U, 0x19670000U, 0x1967fffcU, 0x19680000U
        };
        for (size_t i = 0; i < sizeof(addrs) / sizeof(addrs[0]); i++)
            test_sram_map(&ctx, addrs[i]);
    } else if (!strcmp(mode, "probe3")) {
        test_imem_size(&ctx, 4U);
        test_imem_size(&ctx, 8U);
        test_imem_size(&ctx, 16U);
        test_imem_size(&ctx, 28U);
        test_imem_size(&ctx, 32U);
        test_dram_perf_and_mem(&ctx, 64U);
        test_mem_bw(&ctx, "sram", 0x19644830U, 0, 1000000U);
        test_mem_bw(&ctx, "dram", 0U, 0, 100000U);
        test_mem_bw(&ctx, "vlm_tcm", 0x02000000U, 0x600000U, 100000U);
    } else if (!strcmp(mode, "probe2")) {
        test_imem_size(&ctx, 4U);
        test_imem_size(&ctx, 8U);
        test_imem_size(&ctx, 12U);
        test_dram_perf_and_mem(&ctx, 32U);
        test_dram_perf_and_mem(&ctx, 64U);
        test_rv32_extra(&ctx);
    } else if (!strcmp(mode, "imem")) {
        uint32_t kb = (argc > 2) ? (uint32_t)strtoul(argv[2], NULL, 0) : 16U;
        test_imem_size(&ctx, kb);
    } else if (!strcmp(mode, "exec_dram")) {
        test_exec_dram(&ctx);
    } else if (!strcmp(mode, "csr")) {
        test_csr(&ctx, 0xc00, "cycle");
        test_csr(&ctx, 0xb00, "mcycle");
        test_csr(&ctx, 0x301, "misa");
        test_csr(&ctx, 0xf14, "mhartid");
    } else if (!strcmp(mode, "loop")) {
        uint32_t iters = (argc > 2) ? (uint32_t)strtoul(argv[2], NULL, 0) : 10000000U;
        test_loop_bench(&ctx, iters);
    } else {
        fprintf(stderr, "usage: %s [basic|imem <kb>|--imem-write|exec_dram|csr|loop <iters>]\n", argv[0]);
    }

    apu_close(&ctx);
    return 0;
}
