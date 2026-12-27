#define _POSIX_C_SOURCE 200809L
#include "mvpu_rv64_abi.h"
#include "mdla5.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#ifndef HOST_SIM
#include "apusys_open.h"
#include "mvpu25_isa.h"
#include "mvpu_rv64_bin.h"

#define MVPU_DEV_TYPE 6
#define MDLA_DEV_TYPE 2
#define MDLA_MAGIC_PLAY 0x59414c50U
#define MVPU_REQ_SIZE 0x18aU
#define MVPU_GLSU_SIZE 0x120U
#define MVPU_EDMA_SIZE 0x300U
#define MVPU_UNSEC_MAGIC 0x02aaaaaaU
#else
void mvpu_rv64_run_slice_host(struct mvpu_rv64_ctrl *ctrl, uint8_t *ram_ptr);
#endif

static volatile sig_atomic_t g_stop = 0;
static struct termios g_orig_term;
static int g_term_raw = 0;
static int g_listen_fd = -1;
static int g_client_fd = -1;
static int g_log_fd = -1;
static uint8_t g_hist[16384];
static size_t g_hist_head = 0;
static size_t g_hist_len = 0;

static void restore_term(void);
static void setup_term_raw(void);

static void hist_push(const uint8_t *data, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        g_hist[g_hist_head] = data[i];
        g_hist_head = (g_hist_head + 1U) & (sizeof(g_hist) - 1U);
        if (g_hist_len < sizeof(g_hist))
            g_hist_len++;
    }
}

static void sock_write_all(int fd, const uint8_t *buf, size_t n)
{
    size_t off = 0;
    while (off < n) {
        ssize_t w = send(fd, buf + off, n - off, MSG_NOSIGNAL);
        if (w <= 0) {
            if (w < 0 && (errno == EINTR))
                continue;
            if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                return;
            if (fd == g_client_fd) {
                close(g_client_fd);
                g_client_fd = -1;
            }
            return;
        }
        off += (size_t)w;
    }
}

static void hist_replay(int fd)
{
    if (g_hist_len == 0)
        return;
    size_t cap = sizeof(g_hist);
    size_t replay = g_hist_len > 1024U ? 1024U : g_hist_len;
    size_t start = (g_hist_head + cap - replay) & (cap - 1U);
    if (start + replay <= cap) {
        sock_write_all(fd, g_hist + start, replay);
    } else {
        size_t first = cap - start;
        sock_write_all(fd, g_hist + start, first);
        sock_write_all(fd, g_hist, replay - first);
    }
}

static int sock_listen_open(const char *path)
{
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(sa.sun_path)) {
        close(fd);
        return -1;
    }
    strcpy(sa.sun_path, path);
    unlink(path);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(fd, 4) < 0) {
        close(fd);
        return -1;
    }
    chmod(path, 0666);
    return fd;
}

static void sock_poll_accept(void)
{
    if (g_listen_fd < 0)
        return;
    int cfd = accept(g_listen_fd, NULL, NULL);
    if (cfd < 0)
        return;
    int fl = fcntl(cfd, F_GETFL, 0);
    if (fl >= 0)
        fcntl(cfd, F_SETFL, fl | O_NONBLOCK);
    if (g_client_fd >= 0)
        close(g_client_fd);
    g_client_fd = cfd;
    hist_replay(g_client_fd);
}

static int run_attach_client(const char *sock_path)
{
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    if (strlen(sock_path) >= sizeof(sa.sun_path)) {
        fprintf(stderr, "socket path too long\n");
        close(fd);
        return 1;
    }
    strcpy(sa.sun_path, sock_path);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        fprintf(stderr, "cannot attach to %s: %s\n", sock_path, strerror(errno));
        close(fd);
        return 1;
    }

    setup_term_raw();
    fprintf(stderr, "[attached to %s, press Ctrl-] to detach]\r\n", sock_path);

    struct pollfd pfds[2];
    pfds[0].fd = fd;
    pfds[0].events = POLLIN;
    pfds[1].fd = STDIN_FILENO;
    pfds[1].events = POLLIN;

    uint8_t buf[1024];
    for (;;) {
        int pr = poll(pfds, 2, -1);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t r = read(fd, buf, sizeof(buf));
            if (r <= 0) {
                fprintf(stderr, "\r\n[detached: guest exited]\r\n");
                break;
            }
            ssize_t w = write(STDOUT_FILENO, buf, (size_t)r);
            (void)w;
        }
        if (pfds[1].revents & POLLIN) {
            ssize_t r = read(STDIN_FILENO, buf, sizeof(buf));
            if (r <= 0)
                break;
            int detach = 0;
            size_t send_n = 0;
            for (ssize_t i = 0; i < r; i++) {
                if (buf[i] == 0x1dU) { // Ctrl-]
                    detach = 1;
                    break;
                }
                buf[send_n++] = buf[i];
            }
            if (send_n > 0) {
                ssize_t w = send(fd, buf, send_n, MSG_NOSIGNAL);
                if (w < 0)
                    break;
            }
            if (detach) {
                fprintf(stderr, "\r\n[detached; Arch Linux stays running on MVPU 2.5]\r\n");
                break;
            }
        }
        if (pfds[1].revents & (POLLHUP | POLLERR))
            break;
    }

    restore_term();
    close(fd);
    return 0;
}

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
        raw.c_iflag &= ~(tcflag_t)(ICRNL | IXON);
        raw.c_lflag &= ~(tcflag_t)(ICANON | ECHO | ISIG);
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

static inline void ram_cache_sync(void *ptr, size_t len)
{
#if defined(__aarch64__) && !defined(HOST_SIM)
    uintptr_t p = (uintptr_t)ptr & ~(uintptr_t)63U;
    uintptr_t end = ((uintptr_t)ptr + len + 63U) & ~(uintptr_t)63U;
    for (; p < end; p += 64U)
        __asm__ volatile("dc civac, %0" : : "r"(p) : "memory");
    __asm__ volatile("dsb sy" : : : "memory");
#else
    (void)ptr;
    (void)len;
#endif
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

struct mvpu_arch_runner {
    struct apu_ctx ctx;
    struct apu_buf m_req;
    struct apu_buf m_glsu;
    struct apu_buf m_edma;
    struct apu_buf m_arg;
    struct apu_buf m_code;
    struct apu_buf m_ctrl;
    struct apu_buf m_ram;
    struct apu_buf mdla_hdr;
    struct apu_buf mdla_out;
    struct apu_buf mdla_code;
    struct apu_buf mdla_meta;
    struct apu_buf mdla_wt;
    struct mdw_subcmd_cmdbuf cbs[2];
    struct mdw_subcmd_info sc;
    uint32_t code_len;
    uint32_t mdla_wt_cap;
};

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
        "v.ld1d.u32 v4:v5, [u12 + u11]\n"
        "v.red.or.u16 u14, v4\n"
        "rv.u2x t1, u14\n"
        "rv.ret\n";

    if (0x140U + g_mvpu_rv64_bin_len > cap) {
        fprintf(stderr, "imem overflow: %zu\n", 0x140U + g_mvpu_rv64_bin_len);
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

static int mvpu_runner_init(struct mvpu_arch_runner *mr, uint32_t ram_size)
{
    memset(mr, 0, sizeof(*mr));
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

    if (apu_buf_alloc(&mr->ctx, MVPU_REQ_SIZE, 0x10, 0x3, &mr->m_req) < 0 ||
        apu_buf_alloc(&mr->ctx, MVPU_GLSU_SIZE, 0x10, 0x3, &mr->m_glsu) < 0 ||
        apu_buf_alloc(&mr->ctx, MVPU_EDMA_SIZE, 0x100, 0x3, &mr->m_edma) < 0 ||
        apu_buf_alloc(&mr->ctx, 4096, 0x100, 0x3, &mr->m_arg) < 0 ||
        apu_buf_alloc(&mr->ctx, align_up(code_aligned, 4096), 0x100, 0x3, &mr->m_code) < 0 ||
        apu_buf_alloc(&mr->ctx, align_up((uint32_t)sizeof(struct mvpu_rv64_ctrl), 4096), 0x100, 0x3, &mr->m_ctrl) < 0 ||
        apu_buf_alloc(&mr->ctx, ram_size, 0x1000, 0x3, &mr->m_ram) < 0 ||
        apu_buf_alloc(&mr->ctx, 0x20, 0x100, 0x3, &mr->mdla_hdr) < 0 ||
        apu_buf_alloc(&mr->ctx, 0x10, 0x100, 0x3, &mr->mdla_out) < 0 ||
        apu_buf_alloc(&mr->ctx, MDLA5_CMD_BYTES, 0x100, 0x3, &mr->mdla_code) < 0 ||
        apu_buf_alloc(&mr->ctx, 0x264, 0x264, 0x3, &mr->mdla_meta) < 0 ||
        apu_buf_alloc(&mr->ctx, mr->mdla_wt_cap, 0x1000, 0x3, &mr->mdla_wt) < 0) {
        fprintf(stderr, "apusys dmabuf alloc failed (ram=%uMB)\n", ram_size >> 20);
        return -1;
    }

    memset(mr->m_ram.vaddr, 0, ram_size);
    memset(mr->m_ctrl.vaddr, 0, sizeof(struct mvpu_rv64_ctrl));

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

static int mvpu_runner_step(struct mvpu_arch_runner *mr, uint32_t *out_ip_us, uint32_t *out_cores)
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

static void mvpu_runner_fini(struct mvpu_arch_runner *mr)
{
    apu_buf_free(&mr->ctx, &mr->mdla_wt);
    apu_buf_free(&mr->ctx, &mr->mdla_meta);
    apu_buf_free(&mr->ctx, &mr->mdla_code);
    apu_buf_free(&mr->ctx, &mr->mdla_out);
    apu_buf_free(&mr->ctx, &mr->mdla_hdr);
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

struct virtq_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
};

struct virtq_used_elem {
    uint32_t id;
    uint32_t len;
};

struct virtio_blk_req_hdr {
    uint32_t type;
    uint32_t reserved;
    uint64_t sector;
};

#define VIRTQ_DESC_F_NEXT 1U
#define VIRTQ_DESC_F_WRITE 2U

static uint8_t *gpa_ptr(uint8_t *ram, uint32_t ram_size, uint64_t gpa, uint64_t len)
{
    if (gpa < MVPU64_RAM_BASE)
        return NULL;
    uint64_t off = gpa - MVPU64_RAM_BASE;
    if (off > ram_size || len > ram_size - off)
        return NULL;
    return ram + off;
}

static void handle_virtio_blk(struct mvpu_rv64_ctrl *ctrl, uint8_t *ram, int disk_fd,
    uint64_t *io_reads, uint64_t *io_writes)
{
    struct mvpu_virtio_blk_state *b = &ctrl->vblk;
    b->notify_pending = 0U;
    if (!b->queue_ready || b->queue_num == 0U || b->queue_num > 128U)
        return;

    uint32_t qnum = b->queue_num;
    uint64_t desc_gpa = ((uint64_t)b->queue_desc_hi << 32) | b->queue_desc_lo;
    uint64_t avail_gpa = ((uint64_t)b->queue_avail_hi << 32) | b->queue_avail_lo;
    uint64_t used_gpa = ((uint64_t)b->queue_used_hi << 32) | b->queue_used_lo;

    uint8_t *desc_p = gpa_ptr(ram, ctrl->ram_size, desc_gpa, (uint64_t)qnum * sizeof(struct virtq_desc));
    uint8_t *avail_p = gpa_ptr(ram, ctrl->ram_size, avail_gpa, 6U + (uint64_t)qnum * 2U);
    uint8_t *used_p = gpa_ptr(ram, ctrl->ram_size, used_gpa, 6U + (uint64_t)qnum * sizeof(struct virtq_used_elem));
    if (!desc_p || !avail_p || !used_p)
        return;

    ram_cache_sync(desc_p, (size_t)qnum * sizeof(struct virtq_desc));
    ram_cache_sync(avail_p, 6U + (size_t)qnum * 2U);
    ram_cache_sync(used_p, 6U + (size_t)qnum * sizeof(struct virtq_used_elem));

    struct virtq_desc *descs = (struct virtq_desc *)desc_p;
    uint16_t avail_idx;
    memcpy(&avail_idx, avail_p + 2, 2);
    uint16_t used_idx;
    memcpy(&used_idx, used_p + 2, 2);

    int processed = 0;
    while ((uint16_t)b->last_avail_idx != avail_idx) {
        uint16_t ring_pos = (uint16_t)b->last_avail_idx % qnum;
        uint16_t head;
        memcpy(&head, avail_p + 4 + (size_t)ring_pos * 2U, 2);
        b->last_avail_idx = (b->last_avail_idx + 1U) & 0xffffU;
        if (head >= qnum)
            continue;

        struct virtq_desc d0 = descs[head];
        uint8_t *hdr_p = gpa_ptr(ram, ctrl->ram_size, d0.addr, sizeof(struct virtio_blk_req_hdr));
        if (!hdr_p || !(d0.flags & VIRTQ_DESC_F_NEXT))
            continue;
        ram_cache_sync(hdr_p, sizeof(struct virtio_blk_req_hdr));
        struct virtio_blk_req_hdr hdr;
        memcpy(&hdr, hdr_p, sizeof(hdr));

        uint64_t byte_off = hdr.sector * 512ULL;
        uint8_t status = 0U;
        uint32_t written = 0U;
        uint16_t idx = d0.next;
        int guard = 0;

        while (idx < qnum && guard++ < 256) {
            struct virtq_desc d = descs[idx];
            int has_next = (d.flags & VIRTQ_DESC_F_NEXT) != 0;
            uint8_t *buf = gpa_ptr(ram, ctrl->ram_size, d.addr, d.len);
            if (!buf) {
                status = 1U;
                break;
            }
            if (!has_next) {
                buf[0] = status;
                ram_cache_sync(buf, 1);
                written += 1U;
                break;
            }

            if (hdr.type == 0U) { // VIRTIO_BLK_T_IN
                if (disk_fd >= 0) {
                    ssize_t r = pread(disk_fd, buf, d.len, (off_t)byte_off);
                    if (r < 0) {
                        status = 1U;
                    } else if ((size_t)r < d.len) {
                        memset(buf + r, 0, d.len - (size_t)r);
                    }
                    ram_cache_sync(buf, d.len);
                    (*io_reads)++;
                } else {
                    memset(buf, 0, d.len);
                    ram_cache_sync(buf, d.len);
                }
                byte_off += d.len;
                written += d.len;
            } else if (hdr.type == 1U) { // VIRTIO_BLK_T_OUT
                ram_cache_sync(buf, d.len);
                if (disk_fd >= 0) {
                    ssize_t w = pwrite(disk_fd, buf, d.len, (off_t)byte_off);
                    if (w != (ssize_t)d.len)
                        status = 1U;
                    (*io_writes)++;
                }
                byte_off += d.len;
            } else if (hdr.type == 4U) { // VIRTIO_BLK_T_FLUSH
                if (disk_fd >= 0)
                    fdatasync(disk_fd);
            } else if (hdr.type == 8U) { // VIRTIO_BLK_T_GET_ID
                const char *id = "mvpu25-f2fs-vda";
                size_t cp = strlen(id);
                if (cp > d.len) cp = d.len;
                memset(buf, 0, d.len);
                memcpy(buf, id, cp);
                ram_cache_sync(buf, d.len);
                written += d.len;
            } else {
                status = 2U;
            }
            idx = d.next;
        }

        struct virtq_used_elem ue;
        ue.id = head;
        ue.len = written;
        uint16_t upos = used_idx % qnum;
        memcpy(used_p + 4 + (size_t)upos * sizeof(ue), &ue, sizeof(ue));
        used_idx++;
        processed = 1;
    }

    if (processed) {
        memcpy(used_p + 2, &used_idx, 2);
        ram_cache_sync(used_p, 6U + (size_t)qnum * sizeof(struct virtq_used_elem));
        b->interrupt_status |= 1U;
        ctrl->plic.pending |= (1U << 1);
    }
}

static int tap_open(const char *ifname)
{
    int fd = open("/dev/net/tun", O_RDWR | O_NONBLOCK);
    if (fd < 0)
        fd = open("/dev/tun", O_RDWR | O_NONBLOCK);
    if (fd < 0)
        return -1;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    ifr.ifr_flags = IFF_TAP | IFF_NO_PI;
    if (ifname && ifname[0])
        strncpy(ifr.ifr_name, ifname, IFNAMSIZ - 1);
    if (ioctl(fd, TUNSETIFF, &ifr) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void handle_virtio_net_tx(struct mvpu_rv64_ctrl *ctrl, uint8_t *ram, int tap_fd, uint64_t *net_tx)
{
    struct mvpu_virtio_net_state *n = &ctrl->vnet;
    struct mvpu_virtio_vq *q = &n->q[1];
    n->notify_mask &= ~2U;
    if (!q->ready || q->num == 0U || q->num > 64U)
        return;

    uint32_t qnum = q->num;
    uint64_t desc_gpa = ((uint64_t)q->desc_hi << 32) | q->desc_lo;
    uint64_t avail_gpa = ((uint64_t)q->avail_hi << 32) | q->avail_lo;
    uint64_t used_gpa = ((uint64_t)q->used_hi << 32) | q->used_lo;

    uint8_t *desc_p = gpa_ptr(ram, ctrl->ram_size, desc_gpa, (uint64_t)qnum * sizeof(struct virtq_desc));
    uint8_t *avail_p = gpa_ptr(ram, ctrl->ram_size, avail_gpa, 6U + (uint64_t)qnum * 2U);
    uint8_t *used_p = gpa_ptr(ram, ctrl->ram_size, used_gpa, 6U + (uint64_t)qnum * sizeof(struct virtq_used_elem));
    if (!desc_p || !avail_p || !used_p)
        return;

    ram_cache_sync(desc_p, (size_t)qnum * sizeof(struct virtq_desc));
    ram_cache_sync(avail_p, 6U + (size_t)qnum * 2U);
    ram_cache_sync(used_p, 6U + (size_t)qnum * sizeof(struct virtq_used_elem));

    struct virtq_desc *descs = (struct virtq_desc *)desc_p;
    uint16_t avail_idx, used_idx;
    memcpy(&avail_idx, avail_p + 2, 2);
    memcpy(&used_idx, used_p + 2, 2);

    int processed = 0;
    uint8_t pkt[2048];
    while ((uint16_t)q->last_avail_idx != avail_idx) {
        uint16_t rpos = (uint16_t)q->last_avail_idx % qnum;
        uint16_t head;
        memcpy(&head, avail_p + 4 + (size_t)rpos * 2U, 2);
        q->last_avail_idx = (q->last_avail_idx + 1U) & 0xffffU;
        if (head >= qnum)
            continue;

        size_t total = 0;
        uint16_t idx = head;
        int guard = 0;
        while (idx < qnum && guard++ < 64) {
            struct virtq_desc d = descs[idx];
            uint8_t *buf = gpa_ptr(ram, ctrl->ram_size, d.addr, d.len);
            if (buf && total < sizeof(pkt)) {
                ram_cache_sync(buf, d.len);
                size_t cp = d.len;
                if (total + cp > sizeof(pkt))
                    cp = sizeof(pkt) - total;
                memcpy(pkt + total, buf, cp);
                total += cp;
            }
            if (!(d.flags & VIRTQ_DESC_F_NEXT))
                break;
            idx = d.next;
        }

        // skip virtio hdr
        if (tap_fd >= 0 && total > 12U) {
            ssize_t w = write(tap_fd, pkt + 12U, total - 12U);
            if (w > 0)
                (*net_tx)++;
        }

        struct virtq_used_elem ue = { head, 0U };
        uint16_t upos = used_idx % qnum;
        memcpy(used_p + 4 + (size_t)upos * sizeof(ue), &ue, sizeof(ue));
        used_idx++;
        processed = 1;
    }

    if (processed) {
        memcpy(used_p + 2, &used_idx, 2);
        ram_cache_sync(used_p, 6U + (size_t)qnum * sizeof(struct virtq_used_elem));
        n->interrupt_status |= 1U;
        ctrl->plic.pending |= (1U << 2);
    }
}

static void handle_virtio_net_rx(struct mvpu_rv64_ctrl *ctrl, uint8_t *ram, int tap_fd, uint64_t *net_rx)
{
    if (tap_fd < 0)
        return;
    struct mvpu_virtio_net_state *n = &ctrl->vnet;
    struct mvpu_virtio_vq *q = &n->q[0];
    if (!q->ready || q->num == 0U || q->num > 64U)
        return;

    uint32_t qnum = q->num;
    uint64_t desc_gpa = ((uint64_t)q->desc_hi << 32) | q->desc_lo;
    uint64_t avail_gpa = ((uint64_t)q->avail_hi << 32) | q->avail_lo;
    uint64_t used_gpa = ((uint64_t)q->used_hi << 32) | q->used_lo;

    uint8_t *desc_p = gpa_ptr(ram, ctrl->ram_size, desc_gpa, (uint64_t)qnum * sizeof(struct virtq_desc));
    uint8_t *avail_p = gpa_ptr(ram, ctrl->ram_size, avail_gpa, 6U + (uint64_t)qnum * 2U);
    uint8_t *used_p = gpa_ptr(ram, ctrl->ram_size, used_gpa, 6U + (uint64_t)qnum * sizeof(struct virtq_used_elem));
    if (!desc_p || !avail_p || !used_p)
        return;

    ram_cache_sync(desc_p, (size_t)qnum * sizeof(struct virtq_desc));
    ram_cache_sync(avail_p, 6U + (size_t)qnum * 2U);
    ram_cache_sync(used_p, 6U + (size_t)qnum * sizeof(struct virtq_used_elem));

    struct virtq_desc *descs = (struct virtq_desc *)desc_p;
    uint16_t avail_idx, used_idx;
    memcpy(&avail_idx, avail_p + 2, 2);
    memcpy(&used_idx, used_p + 2, 2);

    int processed = 0;
    uint8_t frame[2048];
    while ((uint16_t)q->last_avail_idx != avail_idx && processed < 8) {
        ssize_t r = read(tap_fd, frame + 12U, sizeof(frame) - 12U);
        if (r <= 0)
            break;
        memset(frame, 0, 12U);
        size_t total = (size_t)r + 12U;

        uint16_t rpos = (uint16_t)q->last_avail_idx % qnum;
        uint16_t head;
        memcpy(&head, avail_p + 4 + (size_t)rpos * 2U, 2);
        q->last_avail_idx = (q->last_avail_idx + 1U) & 0xffffU;
        if (head >= qnum)
            continue;

        size_t off = 0;
        uint16_t idx = head;
        int guard = 0;
        while (idx < qnum && off < total && guard++ < 64) {
            struct virtq_desc d = descs[idx];
            uint8_t *buf = gpa_ptr(ram, ctrl->ram_size, d.addr, d.len);
            if (buf) {
                size_t cp = total - off;
                if (cp > d.len) cp = d.len;
                memcpy(buf, frame + off, cp);
                ram_cache_sync(buf, cp);
                off += cp;
            }
            if (!(d.flags & VIRTQ_DESC_F_NEXT))
                break;
            idx = d.next;
        }

        struct virtq_used_elem ue = { head, (uint32_t)off };
        uint16_t upos = used_idx % qnum;
        memcpy(used_p + 4 + (size_t)upos * sizeof(ue), &ue, sizeof(ue));
        used_idx++;
        (*net_rx)++;
        processed++;
    }

    if (processed) {
        memcpy(used_p + 2, &used_idx, 2);
        ram_cache_sync(used_p, 6U + (size_t)qnum * sizeof(struct virtq_used_elem));
        n->interrupt_status |= 1U;
        ctrl->plic.pending |= (1U << 2);
    }
}

static void handle_mdla(
#ifndef HOST_SIM
    struct mvpu_arch_runner *mr,
#endif
    struct mvpu_rv64_ctrl *ctrl, uint8_t *ram, uint64_t *mdla_calls)
{
    struct mvpu_mdla_mmio_state *m = &ctrl->mdla;
    m->doorbell = 0U;
    m->status = 0xffffffffU;
    m->ip_us = 0U;
    m->cores = 0U;

    uint32_t op = m->op;
    uint32_t dm = m->dim_m;
    uint32_t dk = m->dim_k;
    uint32_t dn = m->dim_n;

#ifdef HOST_SIM
    if (op == 1U || op == 2U) {
        size_t sz_in = (size_t)dm * dk;
        size_t sz_wt = (size_t)dn * dk;
        size_t sz_out = (size_t)dm * dn;
        const int8_t *a = (const int8_t *)gpa_ptr(ram, ctrl->ram_size, m->src_gpa, sz_in);
        const int8_t *b = (const int8_t *)gpa_ptr(ram, ctrl->ram_size, m->wt_gpa, sz_wt);
        int8_t *c = (int8_t *)gpa_ptr(ram, ctrl->ram_size, m->dst_gpa, sz_out);
        if (!a || !b || !c || !dm || !dk || !dn)
            return;
        int8_t *b_unpacked = NULL;
        const int8_t *b_use = b;
        if (op == 1U) {
            // unpack weights
            b_unpacked = malloc(sz_wt);
            if (!b_unpacked) return;
            uint32_t k_blks = dk >> 4;
            uint32_t nbanks = dn >> 4;
            for (uint32_t co = 0; co < dn; co++) {
                uint32_t bank = co >> 4;
                uint32_t quad = (co >> 2) & 3U;
                uint32_t lane = co & 3U;
                uint32_t grp = quad * nbanks + bank;
                for (uint32_t cib = 0; cib < k_blks; cib++) {
                    uint32_t chunk = grp * (k_blks * 4U) + cib * 4U + lane;
                    memcpy(b_unpacked + (size_t)co * dk + (size_t)cib * 16U,
                        b + (size_t)chunk * 16U, 16U);
                }
            }
            b_use = b_unpacked;
        }
        uint64_t t0 = now_us();
        for (uint32_t r = 0; r < dm; r++) {
            for (uint32_t col = 0; col < dn; col++) {
                int32_t acc = 0;
                for (uint32_t j = 0; j < dk; j++)
                    acc += (int32_t)a[(size_t)r * dk + j] * (int32_t)b_use[(size_t)col * dk + j];
                c[(size_t)r * dn + col] = mdla5_requant_i8(acc, (int32_t)m->mult, m->shift);
            }
        }
        uint64_t dt = now_us() - t0;
        free(b_unpacked);
        m->status = 0U;
        m->ip_us = dt ? (uint32_t)dt : 1U;
        m->cores = 0xfU;
        (*mdla_calls)++;
    }
#else
    struct apu_buf raw_code;
    int use_raw_code = 0;
    struct apu_buf *code_buf = &mr->mdla_code;
    uint32_t cmd_bytes = MDLA5_CMD_BYTES;
    if (op == 1U || op == 2U) {
        size_t sz_in = (size_t)dm * dk;
        size_t sz_wt = (size_t)dn * dk;
        size_t sz_out = (size_t)dm * dn;
        uint8_t *p_in = gpa_ptr(ram, ctrl->ram_size, m->src_gpa, sz_in);
        uint8_t *p_wt = gpa_ptr(ram, ctrl->ram_size, m->wt_gpa, sz_wt);
        uint8_t *p_out = gpa_ptr(ram, ctrl->ram_size, m->dst_gpa, sz_out);
        if (!p_in || !p_wt || !p_out)
            return;

        struct mdla5_gemm_desc d;
        memset(&d, 0, sizeof(d));
        uint32_t h = dm, w = 1U;
        for (uint32_t f = 16U; f >= 2U; f--) {
            if ((dm % f) == 0U && (dm / f) >= 2U) {
                w = f;
                h = dm / f;
                break;
            }
        }
        d.h = h;
        d.w = w;
        d.k = dk;
        d.n = dn;
        d.mult = m->mult;
        d.shift = m->shift;
        d.iova_in = mr->m_ram.iova + (m->src_gpa - MVPU64_RAM_BASE);
        d.iova_out = mr->m_ram.iova + (m->dst_gpa - MVPU64_RAM_BASE);

        if (op == 1U) {
            d.iova_w = mr->m_ram.iova + (m->wt_gpa - MVPU64_RAM_BASE);
        } else {
            if (sz_wt > mr->mdla_wt_cap)
                return;
            ram_cache_sync(p_wt, sz_wt);
            mdla5_pack_weights_i8((const int8_t *)p_wt, (int8_t *)mr->mdla_wt.vaddr, dn, dk);
            apu_buf_sync(&mr->mdla_wt, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
            d.iova_w = mr->mdla_wt.iova;
        }

        if (mdla5_emit_gemm_i8((uint32_t *)code_buf->vaddr, &d) < 0)
            return;
        cmd_bytes = MDLA5_CMD_BYTES;
    } else if (op == 3U) {
        if (dm == 0U || dm > 65536U || (dm & 3U))
            return;
        uint8_t *p_cmd = gpa_ptr(ram, ctrl->ram_size, m->src_gpa, dm);
        if (!p_cmd)
            return;
        if (apu_buf_alloc(&mr->ctx, dm, 0x100, 0x3, &raw_code) < 0)
            return;
        use_raw_code = 1;
        code_buf = &raw_code;
        ram_cache_sync(p_cmd, dm);
        memcpy(code_buf->vaddr, p_cmd, dm);
        cmd_bytes = dm;
    } else {
        return;
    }

    uint32_t *hdr = (uint32_t *)mr->mdla_hdr.vaddr;
    memset(hdr, 0, 0x20);
    hdr[1] = MDLA_MAGIC_PLAY;
    hdr[5] = 3U;
    memset(mr->mdla_out.vaddr, 0, 0x10);
    memset(mr->mdla_meta.vaddr, 0, 0x264);

    apu_buf_sync(&mr->mdla_hdr, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->mdla_out, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(code_buf, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->mdla_meta, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    struct mdw_subcmd_cmdbuf cbs[4];
    memset(cbs, 0, sizeof(cbs));
    cbs[0].handle = mr->mdla_hdr.dmabuf_fd;
    cbs[0].size = 0x20;
    cbs[0].align = 0x100;
    cbs[0].direction = MDW_CB_IN;
    cbs[1].handle = mr->mdla_out.dmabuf_fd;
    cbs[1].size = 0x10;
    cbs[1].align = 0x100;
    cbs[1].direction = MDW_CB_OUT;
    cbs[2].handle = code_buf->dmabuf_fd;
    cbs[2].size = cmd_bytes;
    cbs[2].align = 0x100;
    cbs[2].direction = MDW_CB_IN;
    cbs[3].handle = mr->mdla_meta.dmabuf_fd;
    cbs[3].size = 0x264;
    cbs[3].align = 0x264;
    cbs[3].direction = MDW_CB_BIDIR;

    struct mdw_subcmd_info sc;
    memset(&sc, 0, sizeof(sc));
    sc.type = MDLA_DEV_TYPE;
    sc.boost = 100;
    sc.max_boost = 100;
    sc.num_cmdbufs = 4;
    sc.cmdbufs = (uint64_t)(uintptr_t)cbs;

    struct mdw_cmd_exec_info cinfo;
    struct mdw_subcmd_exec_info scinfo;
    int ret = apu_cmd_run_single(&mr->ctx, &sc, &cinfo, &scinfo, 5000);
    if (use_raw_code)
        apu_buf_free(&mr->ctx, &raw_code);
    if (ret == 0 && cinfo.ret == 0 && scinfo.ret == 0) {
        m->status = 0U;
        m->ip_us = scinfo.ip_time;
        m->cores = scinfo.executed_core_bitmap;
        (*mdla_calls)++;
    } else {
        fprintf(stderr, "\n[mdla err] ret=%d cinfo=%" PRId64 " sc=%d\n", ret, cinfo.ret, scinfo.ret);
        m->status = (uint32_t)(scinfo.ret ? scinfo.ret : (cinfo.ret ? (int)cinfo.ret : ret));
    }
#endif
}

static void drain_tx(struct mvpu_rv64_ctrl *ctrl, const char *stop_str, int *hit_stop)
{
    static char tail_win[128];
    static size_t tail_len = 0;
    uint8_t out[MVPU64_TX_SIZE];
    size_t n = 0;

    while (ctrl->tx_tail != ctrl->tx_head) {
        uint8_t ch = ctrl->tx_buf[ctrl->tx_tail];
        ctrl->tx_tail = (ctrl->tx_tail + 1U) & MVPU64_TX_MASK;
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
        hist_push(out, n);
        if (g_listen_fd >= 0) {
            if (g_log_fd >= 0) {
                ssize_t lw = write(g_log_fd, out, n);
                (void)lw;
            }
            if (g_client_fd >= 0)
                sock_write_all(g_client_fd, out, n);
        } else {
            ssize_t w = write(STDOUT_FILENO, out, n);
            (void)w;
        }
    }
}

static void feed_rx(struct mvpu_rv64_ctrl *ctrl, const char *auto_cmd, size_t *auto_pos)
{
    if (auto_cmd && auto_cmd[*auto_pos]) {
        while (auto_cmd[*auto_pos]) {
            uint32_t next = (ctrl->rx_head + 1U) & MVPU64_RX_MASK;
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

    if (g_listen_fd >= 0) {
        sock_poll_accept();
        if (g_client_fd >= 0) {
            uint8_t buf[128];
            ssize_t r = read(g_client_fd, buf, sizeof(buf));
            if (r > 0) {
                for (ssize_t i = 0; i < r; i++) {
                    uint32_t next = (ctrl->rx_head + 1U) & MVPU64_RX_MASK;
                    if (next == ctrl->rx_tail)
                        break;
                    ctrl->rx_buf[ctrl->rx_head] = buf[i];
                    ctrl->rx_head = next;
                }
            } else if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                close(g_client_fd);
                g_client_fd = -1;
            }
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
            if (ch == 0x1dU) { // detach
                g_stop = 1;
                return;
            }
            uint32_t next = (ctrl->rx_head + 1U) & MVPU64_RX_MASK;
            if (next == ctrl->rx_tail)
                break;
            ctrl->rx_buf[ctrl->rx_head] = ch;
            ctrl->rx_head = next;
        }
    }
}

static void patch_dtb_ram_size(uint8_t *dtb, size_t dtb_len, uint32_t ram_size)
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

int main(int argc, char **argv)
{
    const char *img_path = "guest/Image-rv64";
    const char *dtb_path = "build/mvpu25_rv64.dtb";
    const char *disk_path = NULL;
    const char *net_if = NULL;
    int net_fd_arg = -1;
    const char *sock_path = NULL;
    const char *log_path = NULL;
    const char *attach_path = NULL;
    const char *stop_str = NULL;
    const char *auto_cmd = NULL;
    uint32_t ram_mb = 256U;
    uint32_t budget = 500000U;
    uint32_t batch = 4096U;
    uint32_t use_cache = 1U;
    uint32_t max_slices = 0U;
    int demo_mode = 0;
    int test_mdla = 0;
    int daemon_mode = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-f") && i + 1 < argc) img_path = argv[++i];
        else if (!strcmp(argv[i], "-b") && i + 1 < argc) dtb_path = argv[++i];
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) disk_path = argv[++i];
        else if (!strcmp(argv[i], "--net") && i + 1 < argc) net_if = argv[++i];
        else if (!strcmp(argv[i], "--net-fd") && i + 1 < argc) net_fd_arg = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sock") && i + 1 < argc) sock_path = argv[++i];
        else if (!strcmp(argv[i], "--log") && i + 1 < argc) log_path = argv[++i];
        else if (!strcmp(argv[i], "--attach") && i + 1 < argc) attach_path = argv[++i];
        else if (!strcmp(argv[i], "--daemon")) daemon_mode = 1;
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) ram_mb = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) budget = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) max_slices = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--no-cache")) use_cache = 0U;
        else if (!strcmp(argv[i], "--demo")) demo_mode = 1;
        else if (!strcmp(argv[i], "--test-mdla")) test_mdla = 1;
        else if (!strcmp(argv[i], "--stop-on") && i + 1 < argc) stop_str = argv[++i];
        else if (!strcmp(argv[i], "--cmd") && i + 1 < argc) auto_cmd = argv[++i];
        else {
            fprintf(stderr, "usage: %s -f <Image-rv64> -b <dtb> -d <disk.f2fs> [--daemon --sock <path>] [--attach <path>] [--demo]\n", argv[0]);
            return 1;
        }
    }

    if (attach_path)
        return run_attach_client(attach_path);

    if (daemon_mode) {
        if (!sock_path)
            sock_path = "/data/local/tmp/mvpu_arch/console.sock";
        if (!log_path)
            log_path = "/data/local/tmp/mvpu_arch/console.log";
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            return 1;
        }
        if (pid > 0) {
            fprintf(stderr, "mvpu_arch daemon started: pid=%d sock=%s log=%s\n", (int)pid, sock_path, log_path);
            return 0;
        }
        setsid();
        signal(SIGHUP, SIG_IGN);
        signal(SIGPIPE, SIG_IGN);
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            close(devnull);
        }
        g_log_fd = open(log_path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
        if (g_log_fd >= 0) {
            dup2(g_log_fd, STDOUT_FILENO);
            dup2(g_log_fd, STDERR_FILENO);
        }
    }
    if (sock_path) {
        g_listen_fd = sock_listen_open(sock_path);
        if (g_listen_fd < 0) {
            fprintf(stderr, "failed to listen on %s: %s\n", sock_path, strerror(errno));
            return 1;
        }
    }

    int disk_fd = -1;
    uint64_t disk_sectors = 0;
    if (disk_path) {
        disk_fd = open(disk_path, O_RDWR);
        if (disk_fd < 0) {
            fprintf(stderr, "failed to open disk %s: %s\n", disk_path, strerror(errno));
            return 1;
        }
        struct stat st;
        if (fstat(disk_fd, &st) == 0 && st.st_size > 0)
            disk_sectors = (uint64_t)st.st_size / 512ULL;
    }

    int tap_fd = net_fd_arg;
    if (tap_fd < 0 && net_if) {
        tap_fd = tap_open(net_if);
        if (tap_fd < 0)
            fprintf(stderr, "warning: tap_open(%s) failed: %s\n", net_if, strerror(errno));
    }

    size_t img_len = 0, dtb_len = 0;
    uint8_t *img = load_file(img_path, &img_len);
    uint8_t *dtb = load_file(dtb_path, &dtb_len);
    if (!img || !dtb) {
        fprintf(stderr, "failed to read image (%s) or dtb (%s)\n", img_path, dtb_path);
        return 1;
    }

    uint32_t ram_size = ram_mb * 1024U * 1024U;
    uint32_t kernel_ofs = (uint32_t)(MVPU64_KERNEL_LOAD - MVPU64_RAM_BASE);
    uint32_t dtb_ofs = (ram_size - 0x10000U) & ~0xfffU;
    if (kernel_ofs + img_len >= dtb_ofs || dtb_len > 0x10000U) {
        fprintf(stderr, "ram too small for kernel (%zu B) + dtb (%zu B)\n", img_len, dtb_len);
        return 1;
    }
    patch_dtb_ram_size(dtb, dtb_len, ram_size);

    struct mvpu_rv64_ctrl *ctrl = NULL;
    uint8_t *ram = NULL;
    uint32_t ram_iova = 0;

#ifndef HOST_SIM
    struct mvpu_arch_runner mr;
    if (mvpu_runner_init(&mr, ram_size) < 0)
        return 1;
    ctrl = (struct mvpu_rv64_ctrl *)mr.m_ctrl.vaddr;
    ram = (uint8_t *)mr.m_ram.vaddr;
    ram_iova = (uint32_t)mr.m_ram.iova;
    fprintf(stderr, "mvpu25 arch-riscv64: imem=%uB ram=%uMB@0x%08x disk=%" PRIu64 "MB cache=%s\n",
        mr.code_len, ram_mb, ram_iova, (uint64_t)((disk_sectors * 512ULL) >> 20), use_cache ? "128KB-SIMD" : "off");
#else
    ctrl = calloc(1, sizeof(*ctrl));
    ram = calloc(1, ram_size);
    ram_iova = 0xb0000000U;
    fprintf(stderr, "host-sim arch-riscv64: ram=%uMB disk=%" PRIu64 "MB cache=%u\n",
        ram_mb, (uint64_t)((disk_sectors * 512ULL) >> 20), use_cache);
#endif

    if (test_mdla) {
        uint32_t m = 64, k = 64, n = 64, mult = 0x40000000U, shift = 7U;
        int8_t *a = (int8_t *)(ram + 0x10000);
        int8_t *b_packed = (int8_t *)(ram + 0x12000);
        int8_t *c = (int8_t *)(ram + 0x14000);
        int8_t b_raw[64 * 64];
        for (uint32_t i = 0; i < m * k; i++) a[i] = (int8_t)((i * 7U) % 31U - 15);
        for (uint32_t i = 0; i < n * k; i++) b_raw[i] = (int8_t)((i * 11U) % 31U - 15);
        mdla5_pack_weights_i8(b_raw, b_packed, n, k);
        memset(c, 0x55, (size_t)m * n);
        ram_cache_sync(a, 0x6000);
        ctrl->ram_size = ram_size;
        ctrl->mdla.op = 1U;
        ctrl->mdla.src_gpa = MVPU64_RAM_BASE + 0x10000ULL;
        ctrl->mdla.wt_gpa = MVPU64_RAM_BASE + 0x12000ULL;
        ctrl->mdla.dst_gpa = MVPU64_RAM_BASE + 0x14000ULL;
        ctrl->mdla.dim_m = m;
        ctrl->mdla.dim_k = k;
        ctrl->mdla.dim_n = n;
        ctrl->mdla.shift = shift;
        ctrl->mdla.mult = mult;
        uint64_t calls = 0;
#ifndef HOST_SIM
        handle_mdla(&mr, ctrl, ram, &calls);
#else
        handle_mdla(ctrl, ram, &calls);
#endif
        ram_cache_sync(c, (size_t)m * n);
        uint32_t errs = 0;
        for (uint32_t r = 0; r < m; r++) {
            for (uint32_t col = 0; col < n; col++) {
                int32_t acc = 0;
                for (uint32_t j = 0; j < k; j++)
                    acc += (int32_t)a[r * k + j] * (int32_t)b_raw[col * k + j];
                int8_t ref = mdla5_requant_i8(acc, (int32_t)mult, shift);
                if (c[r * n + col] != ref) {
                    if (errs < 8)
                        printf("  diff[%u,%u]: npu=%d ref=%d acc=%d\n", r, col, c[r * n + col], ref, acc);
                    errs++;
                }
            }
        }
        uint32_t mdla_st = ctrl->mdla.status;
        printf("[mdla_selftest] status=%u ip=%uus cores=0x%x match=%u/%u\n",
            mdla_st, ctrl->mdla.ip_us, ctrl->mdla.cores, m * n - errs, m * n);
#ifndef HOST_SIM
        mvpu_runner_fini(&mr);
#else
        free(ram);
        free(ctrl);
#endif
        return (mdla_st == 0 && errs == 0) ? 0 : 1;
    }

    memcpy(ram + kernel_ofs, img, img_len);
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
    ctrl->cpu.priv = 1U;
    ctrl->cpu.pc = MVPU64_KERNEL_LOAD;
    ctrl->cpu.x[10] = 0ULL;
    ctrl->cpu.x[11] = MVPU64_RAM_BASE + dtb_ofs;
    ctrl->cpu.sstatus = (2ULL << 32) | (3ULL << 13);
    ctrl->cpu.stimecmp = ~0ULL;
    ctrl->vblk.disk_sectors = disk_sectors;
    ctrl->vnet.mac[0] = 0x02U;
    ctrl->vnet.mac[1] = 0x69U;
    ctrl->vnet.mac[2] = 0x89U;
    ctrl->vnet.mac[3] = 0x25U;
    ctrl->vnet.mac[4] = 0x00U;
    ctrl->vnet.mac[5] = 0x02U;
    ctrl->vnet.link_status = 1U;

    signal(SIGINT, on_sigint);
    signal(SIGTERM, on_sigint);
    signal(SIGPIPE, SIG_IGN);
    if (g_listen_fd < 0)
        setup_term_raw();

    uint64_t t_boot = now_us();
    uint64_t t_prev = t_boot;
    uint64_t tot_instrs = 0, tot_ip_us = 0;
    uint64_t tot_hits = 0, tot_misses = 0, tot_wbs = 0;
    uint64_t tot_tlb_hits = 0, tot_tlb_misses = 0;
    uint64_t io_reads = 0, io_writes = 0, mdla_calls = 0;
    uint64_t net_tx = 0, net_rx = 0;
    uint32_t slices = 0, core_mask = 0;
    int hit_stop = 0;
    size_t auto_pos = 0;
    if (demo_mode) {
        stop_str = "[root@arch-mvpu ";
        auto_cmd = "cat /etc/os-release\nuname -a\nmount | head -n 4\npacman --version | head -n 2\n/root/mdla_test\n"
            "echo mvpu-f2fs-ok > /root/persist_check.txt && sync && cat /root/persist_check.txt\n"
            "poweroff -f\n";
    }
    int cmd_armed = (auto_cmd != NULL && stop_str == NULL);

    while (!g_stop) {
        if (max_slices && slices >= max_slices)
            break;

        uint64_t t_now = now_us();
        uint64_t dt = t_now - t_prev;
        if (dt == 0) dt = 100U;
        if (dt > 50000U) dt = 50000U;
        t_prev = t_now;

        ctrl->elapsed_us = (uint32_t)dt;
        handle_virtio_net_rx(ctrl, ram, tap_fd, &net_rx);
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
        mvpu_rv64_run_slice_host(ctrl, ram);
        ip_us = (uint32_t)(now_us() - s0);
        cores = 0x1;
#endif
        slices++;
        tot_instrs += ctrl->instrs_done;
        tot_ip_us += ip_us;
        tot_hits += ctrl->cache_hits;
        tot_misses += ctrl->cache_misses;
        tot_wbs += ctrl->cache_writebacks;
        tot_tlb_hits += ctrl->tlb_hits;
        tot_tlb_misses += ctrl->tlb_misses;
        core_mask |= cores;

        drain_tx(ctrl, stop_str, &hit_stop);

        if (hit_stop) {
            if (auto_cmd && !cmd_armed) {
                cmd_armed = 1;
                hit_stop = 0;
                stop_str = NULL;
            } else {
                break;
            }
        }

        if (ctrl->exit_code == MVPU64_EXIT_VIRTIO_BLK) {
            handle_virtio_blk(ctrl, ram, disk_fd, &io_reads, &io_writes);
            continue;
        }
        if (ctrl->exit_code == MVPU64_EXIT_VIRTIO_NET) {
            handle_virtio_net_tx(ctrl, ram, tap_fd, &net_tx);
            handle_virtio_net_rx(ctrl, ram, tap_fd, &net_rx);
            continue;
        }
        if (ctrl->exit_code == MVPU64_EXIT_MDLA) {
#ifndef HOST_SIM
            handle_mdla(&mr, ctrl, ram, &mdla_calls);
#else
            handle_mdla(ctrl, ram, &mdla_calls);
#endif
            continue;
        }
        if (ctrl->exit_code == MVPU64_EXIT_POWEROFF) {
            fprintf(stderr, "\nguest poweroff\n");
            break;
        }
        if (ctrl->exit_code == MVPU64_EXIT_REBOOT) {
            fprintf(stderr, "\nguest reboot\n");
            break;
        }
        if (ctrl->exit_code == MVPU64_EXIT_WFI) {
            struct pollfd pfds[3];
            nfds_t nfds = 0;
            if (g_listen_fd >= 0) {
                pfds[nfds].fd = g_listen_fd;
                pfds[nfds].events = POLLIN;
                nfds++;
                if (g_client_fd >= 0) {
                    pfds[nfds].fd = g_client_fd;
                    pfds[nfds].events = POLLIN;
                    nfds++;
                }
            } else if (!demo_mode && !auto_cmd) {
                pfds[nfds].fd = STDIN_FILENO;
                pfds[nfds].events = POLLIN;
                nfds++;
            }
            if (tap_fd >= 0) {
                pfds[nfds].fd = tap_fd;
                pfds[nfds].events = POLLIN;
                nfds++;
            }
            if (nfds > 0) {
                poll(pfds, nfds, 10);
            } else {
                struct timespec ts = { 0, 1000000L };
                nanosleep(&ts, NULL);
            }
        }
    }

    restore_term();
    if (tap_fd >= 0) close(tap_fd);
    if (g_client_fd >= 0) close(g_client_fd);
    if (g_listen_fd >= 0) {
        close(g_listen_fd);
        if (sock_path) unlink(sock_path);
    }
    if (g_log_fd >= 0) close(g_log_fd);
    if (disk_fd >= 0) {
        fsync(disk_fd);
        close(disk_fd);
    }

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
    double tlb_rate = (tot_tlb_hits + tot_tlb_misses) ? (100.0 * (double)tot_tlb_hits / (double)(tot_tlb_hits + tot_tlb_misses)) : 0.0;
    double host_pct = (wall_s > 0.0) ? (100.0 * host_cpu_s / wall_s) : 0.0;
    fprintf(stderr, "\n[stats] wall=%.2fs npu_ip=%.2fs host_cpu=%.2fs (%.1f%%) slices=%u cores=0x%x instrs=%" PRIu64 " guest=%.2f MIPS cache=%.2f%% (wb=%" PRIu64 ") tlb=%.2f%% blk_r=%" PRIu64 " blk_w=%" PRIu64 " net_tx=%" PRIu64 " net_rx=%" PRIu64 " mdla=%" PRIu64 " pc=0x%016" PRIx64 "\n",
        wall_s, npu_s, host_cpu_s, host_pct, slices, core_mask, tot_instrs, guest_mips, hit_rate, tot_wbs, tlb_rate,
        io_reads, io_writes, net_tx, net_rx, mdla_calls, ctrl->cpu.pc);

#ifndef HOST_SIM
    mvpu_runner_fini(&mr);
#else
    free(ram);
    free(ctrl);
#endif
    return 0;
}
