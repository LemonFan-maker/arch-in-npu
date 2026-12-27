#define _POSIX_C_SOURCE 200809L
#include "mvpu_vm_abi.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#ifndef HOST_SIM
#include "apusys_open.h"
#include "mvpu25_isa.h"
#include "mvpu_vm_bin.h"

#define MVPU_DEV_TYPE 6
#define MVPU_REQ_SIZE 0x18aU
#define MVPU_GLSU_SIZE 0x120U
#define MVPU_EDMA_SIZE 0x300U
#define MVPU_UNSEC_MAGIC 0x02aaaaaaU
#else
void mvpu_vm_run_slice_host(struct mvpu_vm_ctrl *ctrl, uint8_t *ram_ptr);
#endif

static volatile sig_atomic_t g_stop = 0;
static struct termios g_orig_term;
static int g_term_raw = 0;

static void on_sigint(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void restore_term(void)
{
    if (g_term_raw) {
        tcsetattr(STDIN_FILENO, TCSANOW, &g_orig_term);
        g_term_raw = 0;
    }
}

static void setup_term_raw(void)
{
    if (!isatty(STDIN_FILENO))
        return;
    if (tcgetattr(STDIN_FILENO, &g_orig_term) == 0) {
        struct termios raw = g_orig_term;
        raw.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0) {
            g_term_raw = 1;
            atexit(restore_term);
        }
    }
}

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

static uint8_t *load_file(const char *path, size_t *out_len)
{
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return NULL;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(fp);
        return NULL;
    }
    uint8_t *buf = malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *out_len = (size_t)sz;
    return buf;
}

#ifndef HOST_SIM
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

struct mvpu_runner {
    struct apu_ctx ctx;
    struct apu_buf m_req;
    struct apu_buf m_glsu;
    struct apu_buf m_edma;
    struct apu_buf m_arg;
    struct apu_buf m_code;
    struct apu_buf m_ctrl;
    struct apu_buf m_ram;
    struct apu_buf m_exec;
    struct mdw_subcmd_cmdbuf cbs[2];
    struct mdw_subcmd_info sc;
    uint64_t cmd_id;
    uint32_t code_len;
};

static int build_imem_image(uint8_t *out, size_t cap, size_t *out_len)
{
    const char *entry_src =
        "{ u.ld4 u0, [arg_base + 0].arg ; u.movi u31, 0x0000 }\n"
        "u.movi u30, 0x0fec\n"
        "u.st1 u31, [u30 + 0]\n"
        ".word 0x00008913\n" // addi s2, ra, 0
        ".word 0x00010993\n" // addi s3, sp, 0
        "rv.lui sp, 0x19680\n"
        "rv.addi sp, sp, -16\n"
        "rv.u2x a0, u0\n"
        "rv.jal ra, 0x140\n"
        ".word 0x00098113\n" // addi sp, s3, 0
        ".word 0x00090093\n" // addi ra, s2, 0
        "u.eop\n"
        "rv.ret\n";

    // uncached arg slots + vliw store stall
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
        "v.ld1d.u32 v4:v5, [u12 + u11]\n"
        "v.red.or.u16 u14, v4\n"
        "rv.u2x t1, u14\n"
        "rv.ret\n";

    if (0x140U + g_mvpu_vm_bin_len > cap) {
        fprintf(stderr, "imem overflow: %zu\n", 0x140U + g_mvpu_vm_bin_len);
        return -1;
    }

    // pad with c.nop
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

    memcpy(out + 0x140U, g_mvpu_vm_bin, g_mvpu_vm_bin_len);
    *out_len = 0x140U + g_mvpu_vm_bin_len;
    return 0;
}

static int mvpu_runner_init(struct mvpu_runner *mr, uint32_t ram_size)
{
    memset(mr, 0, sizeof(*mr));
    if (apu_open(&mr->ctx) < 0) {
        fprintf(stderr, "apu_open(/dev/apusys) failed\n");
        return -1;
    }

    uint8_t imem[32768];
    size_t imem_len = 0;
    if (build_imem_image(imem, sizeof(imem), &imem_len) < 0)
        return -1;

    uint32_t code_aligned = align_up((uint32_t)imem_len + 64U, 64U);
    mr->code_len = (uint32_t)imem_len;

    size_t einfo_sz = sizeof(struct mdw_cmd_exec_info) + sizeof(struct mdw_subcmd_exec_info);
    if (apu_buf_alloc(&mr->ctx, MVPU_REQ_SIZE, 0x10, 0x3, &mr->m_req) < 0 ||
        apu_buf_alloc(&mr->ctx, MVPU_GLSU_SIZE, 0x10, 0x3, &mr->m_glsu) < 0 ||
        apu_buf_alloc(&mr->ctx, MVPU_EDMA_SIZE, 0x100, 0x3, &mr->m_edma) < 0 ||
        apu_buf_alloc(&mr->ctx, 4096, 0x100, 0x3, &mr->m_arg) < 0 ||
        apu_buf_alloc(&mr->ctx, align_up(code_aligned, 4096), 0x100, 0x3, &mr->m_code) < 0 ||
        apu_buf_alloc(&mr->ctx, align_up((uint32_t)sizeof(struct mvpu_vm_ctrl), 4096), 0x100, 0x3, &mr->m_ctrl) < 0 ||
        apu_buf_alloc(&mr->ctx, ram_size, 0x1000, 0x3, &mr->m_ram) < 0 ||
        apu_buf_alloc(&mr->ctx, (uint32_t)einfo_sz, 0, 0x3, &mr->m_exec) < 0) {
        fprintf(stderr, "mvpu dmabuf alloc failed (ram=%uMB)\n", ram_size >> 20);
        return -1;
    }

    memset(mr->m_ram.vaddr, 0, ram_size);
    memset(mr->m_ctrl.vaddr, 0, sizeof(struct mvpu_vm_ctrl));

    memset(mr->m_arg.vaddr, 0, 4096);
    uint8_t *ab = (uint8_t *)mr->m_arg.vaddr;
    uint32_t args[4] = { (uint32_t)mr->m_ctrl.iova, (uint32_t)mr->m_ram.iova, ram_size, 0 };
    for (int i = 0; i < 4; i++) {
        wr32(ab + 0x030 + i * 4, args[i]);
        wr32(ab + 0x130 + i * 4, args[i]);
    }

    memset(mr->m_code.vaddr, 0, align_up(code_aligned, 4096));
    memcpy(mr->m_code.vaddr, imem, imem_len);

    memset(mr->m_edma.vaddr, 0, MVPU_EDMA_SIZE);
    uint8_t *e0 = (uint8_t *)mr->m_edma.vaddr;
    wr32(e0 + 0x00, 0x30404208U);
    wr32(e0 + 0x04, (uint32_t)(mr->m_arg.iova + 0x100U));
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

    memset(mr->m_glsu.vaddr, 0, MVPU_GLSU_SIZE);
    uint8_t *g = (uint8_t *)mr->m_glsu.vaddr;
    wr32(g + 0x00, 0x00000183U);
    wr32(g + 0x1c, 0x00000002U);
    wr32(g + 0x20, (uint32_t)mr->m_edma.iova);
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

    memset(mr->m_req.vaddr, 0, MVPU_REQ_SIZE);
    uint8_t *r = (uint8_t *)mr->m_req.vaddr;
    wr32(r + 0x00, 0x00010200U);
    wr32(r + 0x04, (uint32_t)mr->m_glsu.iova);
    memcpy(r + 0x14, "core_0_graph_0", 14);
    wr32(r + 0xea, MVPU_UNSEC_MAGIC);
    wr32(r + 0x174, 0x00010000U);

    apu_buf_sync(&mr->m_arg, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->m_code, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->m_edma, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->m_glsu, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->m_req, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    mr->cbs[0].handle = mr->m_req.dmabuf_fd;
    mr->cbs[0].size = MVPU_REQ_SIZE;
    mr->cbs[0].align = 0x10;
    mr->cbs[0].direction = MDW_CB_BIDIR;
    mr->cbs[1].handle = mr->m_glsu.dmabuf_fd;
    mr->cbs[1].size = MVPU_GLSU_SIZE;
    mr->cbs[1].align = 0x10;
    mr->cbs[1].direction = MDW_CB_IN;

    mr->sc.type = MVPU_DEV_TYPE;
    mr->sc.boost = 100;
    mr->sc.max_boost = 100;
    mr->sc.num_cmdbufs = 2;
    mr->sc.cmdbufs = (uint64_t)(uintptr_t)mr->cbs;
    return 0;
}

static int mvpu_runner_step(struct mvpu_runner *mr, uint32_t *out_ip_us, uint32_t *out_cores)
{
    struct mdw_cmd_exec_info cinfo;
    struct mdw_subcmd_exec_info scinfo;
    apu_buf_sync(&mr->m_ctrl, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    int ret = apu_cmd_run_single(&mr->ctx, &mr->sc, &cinfo, &scinfo, 5000);
    apu_buf_sync(&mr->m_ctrl, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
    if (out_ip_us) *out_ip_us = scinfo.ip_time;
    if (out_cores) *out_cores = scinfo.executed_core_bitmap;
    if (ret != 0 || cinfo.ret != 0 || scinfo.ret != 0) {
        fprintf(stderr, "\nmvpu slice err ret=%d cinfo=%" PRId64 " sc=%d\n", ret, cinfo.ret, scinfo.ret);
        return -1;
    }
    return 0;
}

static void mvpu_runner_fini(struct mvpu_runner *mr)
{
    apu_buf_free(&mr->ctx, &mr->m_exec);
    apu_buf_free(&mr->ctx, &mr->m_ram);
    apu_buf_free(&mr->ctx, &mr->m_ctrl);
    apu_buf_free(&mr->ctx, &mr->m_code);
    apu_buf_free(&mr->ctx, &mr->m_arg);
    apu_buf_free(&mr->ctx, &mr->m_edma);
    apu_buf_free(&mr->ctx, &mr->m_glsu);
    apu_buf_free(&mr->ctx, &mr->m_req);
    apu_close(&mr->ctx);
}
#endif

static void drain_tx(struct mvpu_vm_ctrl *ctrl, const char *stop_str, int *hit_stop)
{
    static char tail_win[128];
    static size_t tail_len = 0;
    uint8_t out[MVPU_VM_TX_SIZE];
    size_t n = 0;

    while (ctrl->tx_tail != ctrl->tx_head) {
        uint8_t ch = ctrl->tx_buf[ctrl->tx_tail];
        ctrl->tx_tail = (ctrl->tx_tail + 1U) & MVPU_VM_TX_MASK;
        out[n++] = ch;
        if (stop_str) {
            if (tail_len < sizeof(tail_win) - 1U) {
                tail_win[tail_len++] = (char)ch;
            } else {
                memmove(tail_win, tail_win + 1, sizeof(tail_win) - 2U);
                tail_win[sizeof(tail_win) - 2U] = (char)ch;
            }
            tail_win[tail_len] = '\0';
            if (strstr(tail_win, stop_str))
                *hit_stop = 1;
        }
    }
    if (n > 0) {
        ssize_t w = write(STDOUT_FILENO, out, n);
        (void)w;
    }
}

static void feed_rx(struct mvpu_vm_ctrl *ctrl, const char *auto_cmd, size_t *auto_pos)
{
    if (auto_cmd && auto_cmd[*auto_pos]) {
        while (auto_cmd[*auto_pos]) {
            uint32_t next = (ctrl->rx_head + 1U) & MVPU_VM_RX_MASK;
            if (next == ctrl->rx_tail)
                break;
            uint8_t ch = (uint8_t)auto_cmd[*auto_pos];
            if (ch == '\\' && auto_cmd[*auto_pos + 1] == 'n') {
                ch = '\n';
                (*auto_pos) += 2;
            } else {
                (*auto_pos)++;
            }
            ctrl->rx_buf[ctrl->rx_head] = ch;
            ctrl->rx_head = next;
        }
        return;
    }

    int avail = 0;
    if (ioctl(STDIN_FILENO, FIONREAD, &avail) == 0 && avail > 0) {
        uint8_t buf[64];
        if (avail > (int)sizeof(buf))
            avail = (int)sizeof(buf);
        ssize_t r = read(STDIN_FILENO, buf, (size_t)avail);
        for (ssize_t i = 0; i < r; i++) {
            uint8_t ch = buf[i];
            if (ch == 0x03U) { // exit monitor
                g_stop = 1;
                return;
            }
            uint32_t next = (ctrl->rx_head + 1U) & MVPU_VM_RX_MASK;
            if (next == ctrl->rx_tail)
                break;
            ctrl->rx_buf[ctrl->rx_head] = ch;
            ctrl->rx_head = next;
        }
    }
}

static void patch_dtb_ram_size(uint8_t *dtb, size_t dtb_len, uint32_t valid_ram)
{
    // patch ram size
    uint32_t be_new = ((valid_ram >> 24) & 0xffU) |
        (((valid_ram >> 16) & 0xffU) << 8) |
        (((valid_ram >> 8) & 0xffU) << 16) |
        ((valid_ram & 0xffU) << 24);
    for (size_t i = 0; i + 4 <= dtb_len; i += 4) {
        uint32_t w;
        memcpy(&w, dtb + i, 4);
        if (w == 0x00c0ff01U || w == 0x00c0ff03U) {
            memcpy(dtb + i, &be_new, 4);
            break;
        }
    }
}

int main(int argc, char **argv)
{
    const char *img_path = "guest/Image";
    const char *dtb_path = "build/mvpu25.dtb";
    const char *stop_str = NULL;
    const char *auto_cmd = NULL;
    uint32_t ram_mb = 32U;
    uint32_t budget = 500000U;
    uint32_t batch = 4096U;
    uint32_t use_cache = 1U;
    uint32_t max_slices = 0U;
    uint32_t time_div = 1U;
    int test_simd = 0;
    int demo_mode = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-f") && i + 1 < argc) img_path = argv[++i];
        else if (!strcmp(argv[i], "-b") && i + 1 < argc) dtb_path = argv[++i];
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) ram_mb = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) budget = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) max_slices = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) time_div = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--no-cache")) use_cache = 0U;
        else if (!strcmp(argv[i], "--test-simd")) test_simd = 1;
        else if (!strcmp(argv[i], "--demo")) demo_mode = 1;
        else if (!strcmp(argv[i], "--stop-on") && i + 1 < argc) stop_str = argv[++i];
        else if (!strcmp(argv[i], "--cmd") && i + 1 < argc) auto_cmd = argv[++i];
        else {
            fprintf(stderr, "usage: %s -f <Image> -b <dtb> [-m MB] [-s budget] [--no-cache] [--test-simd] [--demo] [--stop-on str] [--cmd str]\n", argv[0]);
            return 1;
        }
    }

    size_t img_len = 0, dtb_len = 0;
    uint8_t *img = load_file(img_path, &img_len);
    uint8_t *dtb = load_file(dtb_path, &dtb_len);
    if (!img || !dtb) {
        fprintf(stderr, "failed to read image (%s) or dtb (%s)\n", img_path, dtb_path);
        return 1;
    }

    uint32_t ram_size = ram_mb * 1024U * 1024U;
    if (img_len + dtb_len + 0x4000U > ram_size) {
        fprintf(stderr, "ram too small for image (%zu B) + dtb (%zu B)\n", img_len, dtb_len);
        return 1;
    }

    uint32_t dtb_ofs = (ram_size - (uint32_t)dtb_len - 0x1000U) & ~0xffU;
    patch_dtb_ram_size(dtb, dtb_len, dtb_ofs);

    struct mvpu_vm_ctrl *ctrl = NULL;
    uint8_t *ram = NULL;
    uint32_t ram_iova = 0;

#ifndef HOST_SIM
    struct mvpu_runner mr;
    if (mvpu_runner_init(&mr, ram_size) < 0)
        return 1;
    ctrl = (struct mvpu_vm_ctrl *)mr.m_ctrl.vaddr;
    ram = (uint8_t *)mr.m_ram.vaddr;
    ram_iova = (uint32_t)mr.m_ram.iova;
    fprintf(stderr, "mvpu25 linux: imem=%uB ram=%uMB@0x%08x ctrl@0x%08x cache=%s budget=%u\n",
        mr.code_len, ram_mb, ram_iova, (uint32_t)mr.m_ctrl.iova, use_cache ? "128KB-SIMD" : "off", budget);
#else
    ctrl = calloc(1, sizeof(*ctrl));
    ram = calloc(1, ram_size);
    ram_iova = 0xd8000000U;
    fprintf(stderr, "host-sim linux: ram=%uMB cache=%u budget=%u\n", ram_mb, use_cache, budget);
#endif

    if (test_simd) {
        uint32_t *w = (uint32_t *)ram;
        for (uint32_t i = 0; i < 64; i++) {
            w[i] = 0x11220000U | i;
            w[64 + i] = 0U;
        }
#ifndef HOST_SIM
        apu_buf_sync(&mr.m_ram, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
#endif
        ctrl->ram_iova = ram_iova;
        ctrl->ram_size = ram_size;
        ctrl->simd_selftest = 1U;
        uint32_t ip_us = 0, cores = 0;
#ifndef HOST_SIM
        int r = mvpu_runner_step(&mr, &ip_us, &cores);
        apu_buf_sync(&mr.m_ram, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
#else
        int r = 0;
        mvpu_vm_run_slice_host(ctrl, ram);
#endif
        uint32_t errs = 0;
        for (uint32_t i = 0; i < 64; i++) {
            uint32_t exp = (i == 0) ? (w[0] ^ 0x5a5a5a5aU) : w[i];
            if (w[64 + i] != exp)
                errs++;
        }
        printf("[simd_selftest] ret=%d ip=%uus cores=0x%x sram_w0=0x%08x dram_w0=0x%08x dram_w63=0x%08x errs=%u/64\n",
            r, ip_us, cores, ctrl->simd_selftest, w[64], w[127], errs);
#ifndef HOST_SIM
        mvpu_runner_fini(&mr);
#else
        free(ram);
        free(ctrl);
#endif
        return (r == 0 && errs == 0) ? 0 : 1;
    }

    memcpy(ram, img, img_len);
    memcpy(ram + dtb_ofs, dtb, dtb_len);
    free(img);
    free(dtb);

#ifndef HOST_SIM
    apu_buf_sync(&mr.m_ram, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
#endif

    ctrl->ram_iova = ram_iova;
    ctrl->ram_size = ram_size;
    ctrl->step_budget = budget;
    ctrl->batch_size = batch;
    ctrl->use_cache = use_cache;
    ctrl->cpu.pc = MVPU_VM_RAM_BASE;
    ctrl->cpu.regs[10] = 0U;
    ctrl->cpu.regs[11] = MVPU_VM_RAM_BASE + dtb_ofs;
    ctrl->cpu.extraflags = 3U;

    signal(SIGINT, on_sigint);
    setup_term_raw();

    uint64_t t_boot = now_us();
    uint64_t t_prev = t_boot;
    uint64_t tot_instrs = 0;
    uint64_t tot_ip_us = 0;
    uint64_t tot_hits = 0, tot_misses = 0, tot_wbs = 0;
    uint32_t slices = 0;
    uint32_t core_mask = 0;
    int hit_stop = 0;
    size_t auto_pos = 0;
    int demo_stage = 0;
    if (demo_mode)
        stop_str = "buildroot login:";
    int cmd_armed = (auto_cmd != NULL && stop_str == NULL);

    while (!g_stop) {
        if (max_slices && slices >= max_slices)
            break;

        uint64_t t_now = now_us();
        uint64_t dt = (t_now - t_prev) / (time_div ? time_div : 1U);
        if (dt == 0)
            dt = 100U;
        if (dt > 50000U)
            dt = 50000U;
        t_prev = t_now;

        ctrl->elapsed_us = (uint32_t)dt;
        if (cmd_armed)
            feed_rx(ctrl, auto_cmd, &auto_pos);
        else if (!auto_cmd && !demo_mode)
            feed_rx(ctrl, NULL, &auto_pos);

        uint32_t ip_us = 0, cores = 0;
#ifndef HOST_SIM
        if (mvpu_runner_step(&mr, &ip_us, &cores) < 0)
            break;
#else
        uint64_t s0 = now_us();
        mvpu_vm_run_slice_host(ctrl, ram);
        ip_us = (uint32_t)(now_us() - s0);
        cores = 0x1;
#endif
        slices++;
        tot_instrs += ctrl->instrs_done;
        tot_ip_us += ip_us;
        tot_hits += ctrl->cache_hits;
        tot_misses += ctrl->cache_misses;
        tot_wbs += ctrl->cache_writebacks;
        core_mask |= cores;

        drain_tx(ctrl, stop_str, &hit_stop);

        if (hit_stop) {
            if (demo_mode && demo_stage == 0) {
                demo_stage = 1;
                auto_cmd = "root\n";
                auto_pos = 0;
                cmd_armed = 1;
                stop_str = "~ # ";
                hit_stop = 0;
            } else if (demo_mode && demo_stage == 1) {
                demo_stage = 2;
                auto_cmd = "uname -a\ncat /proc/cpuinfo\nfree\nls /\npoweroff\n";
                auto_pos = 0;
                cmd_armed = 1;
                stop_str = NULL;
                hit_stop = 0;
            } else if (auto_cmd && !cmd_armed) {
                cmd_armed = 1;
                hit_stop = 0;
                stop_str = NULL;
            } else {
                break;
            }
        }

        if (ctrl->exit_code == MVPU_VM_EXIT_POWEROFF) {
            fprintf(stderr, "\nguest poweroff\n");
            break;
        }
        if (ctrl->exit_code == MVPU_VM_EXIT_REBOOT) {
            fprintf(stderr, "\nguest reboot requested\n");
            break;
        }
        if (ctrl->exit_code == MVPU_VM_EXIT_WFI) {
            struct timespec ts = { 0, 1000000L };
            nanosleep(&ts, NULL);
        }
    }

    restore_term();
    struct rusage ru;
    double host_cpu_s = 0.0;
    if (getrusage(RUSAGE_SELF, &ru) == 0) {
        host_cpu_s = (double)ru.ru_utime.tv_sec + (double)ru.ru_utime.tv_usec / 1e6 +
            (double)ru.ru_stime.tv_sec + (double)ru.ru_stime.tv_usec / 1e6;
    }
    double wall_s = (double)(now_us() - t_boot) / 1e6;
    double npu_s = (double)tot_ip_us / 1e6;
    double guest_mips = (npu_s > 0.0) ? ((double)tot_instrs / (npu_s * 1e6)) : 0.0;
    double hit_rate = (tot_hits + tot_misses) ? (100.0 * (double)tot_hits / (double)(tot_hits + tot_misses)) : 0.0;
    double host_pct = (wall_s > 0.0) ? (100.0 * host_cpu_s / wall_s) : 0.0;
    fprintf(stderr, "\n[stats] wall=%.2fs npu_ip=%.2fs host_cpu=%.2fs (%.1f%%) slices=%u cores=0x%x instrs=%" PRIu64 " guest=%.2f MIPS cache_hit=%.2f%% (miss=%" PRIu64 " wb=%" PRIu64 ") pc=0x%08x\n",
        wall_s, npu_s, host_cpu_s, host_pct, slices, core_mask, tot_instrs, guest_mips, hit_rate, tot_misses, tot_wbs, ctrl->cpu.pc);

#ifndef HOST_SIM
    mvpu_runner_fini(&mr);
#else
    free(ram);
    free(ctrl);
#endif
    return 0;
}
