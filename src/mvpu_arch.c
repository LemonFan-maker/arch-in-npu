#define _POSIX_C_SOURCE 200809L
#include "mvpu_rv64_abi.h"
#include "mdla5.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <poll.h>
#ifdef HOST_SIM
#include <pthread.h>
#endif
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
#define MVPU_EDMA_SIZE 0x800U
#define MVPU_UNSEC_MAGIC 0x02aaaaaaU
#include "mvpu_jit.h"
#else
#ifdef HOST_JIT_SIM
#include "mvpu_jit.h"
struct mvpu_jit_state g_host_jit;
void mvpu_jit_sim_end_slice(uint32_t num_harts, struct mvpu_rv64_ctrl **ctrls);
void mvpu_jit_sim_print_stats(uint64_t tot_instrs, uint64_t jit_instrs, uint64_t misses, uint64_t wbs, uint64_t l2_hits);
#endif
void mvpu_rv64_run_slice_host_smp(struct mvpu_rv64_ctrl *ctrl, uint8_t *ram_ptr, struct mvpu_smp_shared *smp);
void mvpu_rv64_host_dev_lock(void);
void mvpu_rv64_host_dev_unlock(void);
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
    struct apu_buf m_req[MVPU64_MAX_HARTS];
    struct apu_buf m_glsu[MVPU64_MAX_HARTS];
    struct apu_buf m_edma[MVPU64_MAX_HARTS];
    struct apu_buf m_arg[MVPU64_MAX_HARTS];
    struct apu_buf m_ctrl[MVPU64_MAX_HARTS];
    struct apu_buf m_smp;
    struct apu_buf m_code;
    struct apu_buf m_jit;
    struct apu_buf m_jtbl;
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

static int mvpu_runner_init(struct mvpu_arch_runner *mr, uint32_t ram_size,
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
    if (apu_buf_alloc(&mr->ctx, align_up(code_aligned, 4096), 0x100, 0x3, &mr->m_code) < 0 ||
        apu_buf_alloc(&mr->ctx, align_up(MVPU64_JIT_SIZE, 4096), 0x100, 0x3, &mr->m_jit) < 0 ||
        apu_buf_alloc(&mr->ctx, align_up(jtbl_bytes, 4096), 0x100, 0x3, &mr->m_jtbl) < 0 ||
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
    memcpy(mr->m_jit.vaddr, mr->jit.code, MVPU64_JIT_SIZE);
    memset(mr->m_jtbl.vaddr, 0, align_up(jtbl_bytes, 4096));
    mr->jit.dirty = 0U;

    uint32_t jit_p0 = 61440U;
    uint32_t jit_p1 = MVPU64_JIT_SIZE - jit_p0;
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
        wr32(e2 + 0x0c, (1U << 16) | jit_p0);
        wr32(e2 + 0x10, 0x00010001U);
        wr32(e2 + 0x1c, jit_p0); wr32(e2 + 0x20, jit_p0); wr32(e2 + 0x24, jit_p0);
        wr32(e2 + 0x28, jit_p0); wr32(e2 + 0x2c, 0x78000000U | jit_p0); wr32(e2 + 0x30, jit_p0);

        uint8_t *e3 = e0 + 0xc0;
        wr32(e3 + 0x00, 0x21404208U);
        wr32(e3 + 0x04, (uint32_t)(mr->m_jit.iova + jit_p0));
        wr32(e3 + 0x08, 0x19600000U + MVPU64_JIT_BASE + jit_p0);
        wr32(e3 + 0x0c, (1U << 16) | jit_p1);
        wr32(e3 + 0x10, 0x00010001U);
        wr32(e3 + 0x1c, jit_p1); wr32(e3 + 0x20, jit_p1); wr32(e3 + 0x24, jit_p1);
        wr32(e3 + 0x28, jit_p1); wr32(e3 + 0x2c, 0x78000000U | jit_p1); wr32(e3 + 0x30, jit_p1);

        uint8_t *e4 = e0 + 0x100;
        wr32(e4 + 0x00, 0x30404208U);
        wr32(e4 + 0x04, (uint32_t)mr->m_jtbl.iova);
        wr32(e4 + 0x08, MVPU64_JIT_TBL_ADDR);
        wr32(e4 + 0x0c, (1U << 16) | jtbl_bytes);
        wr32(e4 + 0x10, 0x00010001U);
        wr32(e4 + 0x1c, jtbl_bytes); wr32(e4 + 0x20, jtbl_bytes); wr32(e4 + 0x24, jtbl_bytes);
        wr32(e4 + 0x28, jtbl_bytes); wr32(e4 + 0x2c, 0x78000000U | jtbl_bytes); wr32(e4 + 0x30, jtbl_bytes);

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
            mr->sc[h].vlm_usage = 3U * 1024U * 1024U;
            mr->sc[h].vlm_force = 1U;
            mr->sc[h].vlm_ctx_id = 1U;
        }
        mr->sc[h].num_cmdbufs = 2;
        mr->sc[h].cmdbufs = (uint64_t)(uintptr_t)mr->cbs[h];
    }

    apu_buf_sync(&mr->m_code, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->m_jit, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->m_jtbl, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    apu_buf_sync(&mr->m_smp, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    return 0;
}

static int mvpu_runner_step(struct mvpu_arch_runner *mr, uint32_t *out_ip_us, uint32_t *out_cores)
{
    union mdw_cmd_args cmd;
    struct mdw_cmd_exec_info cinfo;
    struct mdw_subcmd_exec_info scinfo[MVPU64_MAX_HARTS];
    int ret = 0;

    for (uint32_t h = 0; h < mr->num_harts; h++)
        apu_buf_sync(&mr->m_ctrl[h], DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    if (mr->num_harts > 1U)
        apu_buf_sync(&mr->m_smp, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    if (mr->jit.dirty) {
        uint32_t jtbl_bytes = MVPU64_JIT_SLOTS * (uint32_t)sizeof(struct mvpu_jit_slot);
        memcpy(mr->m_jit.vaddr, mr->jit.code, MVPU64_JIT_SIZE);
        memcpy(mr->m_jtbl.vaddr, mr->jit.table, jtbl_bytes);
        apu_buf_sync(&mr->m_jit, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
        apu_buf_sync(&mr->m_jtbl, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
        mr->jit.dirty = 0U;
    }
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

static void mvpu_runner_fini(struct mvpu_arch_runner *mr)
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

static void dma_inv_add(struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts,
    uint64_t gpa, uint32_t len, uint32_t ram_size)
{
    if (!ctrls || !num_harts || !len || gpa < MVPU64_RAM_BASE)
        return;
    uint64_t rel = gpa - MVPU64_RAM_BASE;
    if (rel >= ram_size)
        return;
    uint32_t base = (uint32_t)rel & ~255U;
    uint64_t end64 = (rel + len + 255ULL) & ~255ULL;
    uint32_t end = (end64 > ram_size) ? ram_size : (uint32_t)end64;
    for (uint32_t h = 0; h < num_harts; h++) {
        struct mvpu_rv64_ctrl *ch = ctrls[h];
        uint32_t n = ch->dma_inv_n;
        if (n > 0U && base <= ch->dma_inv_end[n - 1U] && end >= ch->dma_inv_base[n - 1U]) {
            if (base < ch->dma_inv_base[n - 1U]) ch->dma_inv_base[n - 1U] = base;
            if (end > ch->dma_inv_end[n - 1U]) ch->dma_inv_end[n - 1U] = end;
        } else if (n < MVPU64_DMA_INV_MAX) {
            ch->dma_inv_base[n] = base;
            ch->dma_inv_end[n] = end;
            ch->dma_inv_n = n + 1U;
        } else {
            ch->vlm_l2_flags |= 64U | 2U;
        }
    }
}

static void handle_virtio_blk(struct mvpu_virtio_blk_state *b, struct mvpu_plic_state *plic,
    uint8_t *ram, uint32_t ram_size, int disk_fd,
    uint64_t *io_reads, uint64_t *io_writes,
    struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts)
{
    b->notify_pending = 0U;
    if (!b->queue_ready || b->queue_num == 0U || b->queue_num > 128U)
        return;

    uint32_t qnum = b->queue_num;
    uint64_t desc_gpa = ((uint64_t)b->queue_desc_hi << 32) | b->queue_desc_lo;
    uint64_t avail_gpa = ((uint64_t)b->queue_avail_hi << 32) | b->queue_avail_lo;
    uint64_t used_gpa = ((uint64_t)b->queue_used_hi << 32) | b->queue_used_lo;

    uint8_t *desc_p = gpa_ptr(ram, ram_size, desc_gpa, (uint64_t)qnum * sizeof(struct virtq_desc));
    uint8_t *avail_p = gpa_ptr(ram, ram_size, avail_gpa, 6U + (uint64_t)qnum * 2U);
    uint8_t *used_p = gpa_ptr(ram, ram_size, used_gpa, 6U + (uint64_t)qnum * sizeof(struct virtq_used_elem));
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
        uint8_t *hdr_p = gpa_ptr(ram, ram_size, d0.addr, sizeof(struct virtio_blk_req_hdr));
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
            uint8_t *buf = gpa_ptr(ram, ram_size, d.addr, d.len);
            if (!buf) {
                status = 1U;
                break;
            }
            if (!has_next) {
                buf[0] = status;
                ram_cache_sync(buf, 1);
                dma_inv_add(ctrls, num_harts, d.addr, 1U, ram_size);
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
                    dma_inv_add(ctrls, num_harts, d.addr, d.len, ram_size);
                    (*io_reads)++;
                } else {
                    memset(buf, 0, d.len);
                    ram_cache_sync(buf, d.len);
                    dma_inv_add(ctrls, num_harts, d.addr, d.len, ram_size);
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
                dma_inv_add(ctrls, num_harts, d.addr, d.len, ram_size);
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
        uint32_t used_sz = 6U + qnum * (uint32_t)sizeof(struct virtq_used_elem);
        ram_cache_sync(used_p, used_sz);
        dma_inv_add(ctrls, num_harts, used_gpa, used_sz, ram_size);
        b->interrupt_status |= 1U;
        plic->pending |= (1U << 1);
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

static void handle_virtio_net_tx(struct mvpu_virtio_net_state *n, struct mvpu_plic_state *plic,
    uint8_t *ram, uint32_t ram_size, int tap_fd, uint64_t *net_tx)
{
    struct mvpu_virtio_vq *q = &n->q[1];
    n->notify_mask &= ~2U;
    if (!q->ready || q->num == 0U || q->num > 64U)
        return;

    uint32_t qnum = q->num;
    uint64_t desc_gpa = ((uint64_t)q->desc_hi << 32) | q->desc_lo;
    uint64_t avail_gpa = ((uint64_t)q->avail_hi << 32) | q->avail_lo;
    uint64_t used_gpa = ((uint64_t)q->used_hi << 32) | q->used_lo;

    uint8_t *desc_p = gpa_ptr(ram, ram_size, desc_gpa, (uint64_t)qnum * sizeof(struct virtq_desc));
    uint8_t *avail_p = gpa_ptr(ram, ram_size, avail_gpa, 6U + (uint64_t)qnum * 2U);
    uint8_t *used_p = gpa_ptr(ram, ram_size, used_gpa, 6U + (uint64_t)qnum * sizeof(struct virtq_used_elem));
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
            uint8_t *buf = gpa_ptr(ram, ram_size, d.addr, d.len);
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
        plic->pending |= (1U << 2);
    }
}

static void handle_virtio_net_rx(struct mvpu_virtio_net_state *n, struct mvpu_plic_state *plic,
    uint8_t *ram, uint32_t ram_size, int tap_fd, uint64_t *net_rx)
{
    if (tap_fd < 0)
        return;
    struct mvpu_virtio_vq *q = &n->q[0];
    if (!q->ready || q->num == 0U || q->num > 64U)
        return;

    uint32_t qnum = q->num;
    uint64_t desc_gpa = ((uint64_t)q->desc_hi << 32) | q->desc_lo;
    uint64_t avail_gpa = ((uint64_t)q->avail_hi << 32) | q->avail_lo;
    uint64_t used_gpa = ((uint64_t)q->used_hi << 32) | q->used_lo;

    uint8_t *desc_p = gpa_ptr(ram, ram_size, desc_gpa, (uint64_t)qnum * sizeof(struct virtq_desc));
    uint8_t *avail_p = gpa_ptr(ram, ram_size, avail_gpa, 6U + (uint64_t)qnum * 2U);
    uint8_t *used_p = gpa_ptr(ram, ram_size, used_gpa, 6U + (uint64_t)qnum * sizeof(struct virtq_used_elem));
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
            uint8_t *buf = gpa_ptr(ram, ram_size, d.addr, d.len);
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
        plic->pending |= (1U << 2);
    }
}

static void handle_mdla(
#ifndef HOST_SIM
    struct mvpu_arch_runner *mr,
#endif
    struct mvpu_mdla_mmio_state *m, uint8_t *ram, uint32_t ram_size, uint64_t *mdla_calls)
{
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
        const int8_t *a = (const int8_t *)gpa_ptr(ram, ram_size, m->src_gpa, sz_in);
        const int8_t *b = (const int8_t *)gpa_ptr(ram, ram_size, m->wt_gpa, sz_wt);
        int8_t *c = (int8_t *)gpa_ptr(ram, ram_size, m->dst_gpa, sz_out);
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
        uint8_t *p_in = gpa_ptr(ram, ram_size, m->src_gpa, sz_in);
        uint8_t *p_wt = gpa_ptr(ram, ram_size, m->wt_gpa, sz_wt);
        uint8_t *p_out = gpa_ptr(ram, ram_size, m->dst_gpa, sz_out);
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
        uint8_t *p_cmd = gpa_ptr(ram, ram_size, m->src_gpa, dm);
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

static void patch_dtb_rng_seed(uint8_t *dtb, size_t dtb_len)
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

#ifdef HOST_JIT_SIM
struct jit_smp_step_arg {
    struct mvpu_rv64_ctrl *ctrl;
    uint8_t *ram;
    struct mvpu_smp_shared *smp;
};
static void *jit_smp_step_fn(void *p)
{
    struct jit_smp_step_arg *a = (struct jit_smp_step_arg *)p;
    mvpu_rv64_run_slice_host_smp(a->ctrl, a->ram, a->smp);
    return NULL;
}
#endif

static uint32_t find_kernel_sig(const uint8_t *img, size_t img_len,
    const uint8_t *sig, size_t sig_len)
{
    size_t max_off = img_len < 0x800000U ? img_len : 0x800000U;
    for (size_t i = 0x2000U; i + sig_len <= max_off; i += 2) {
        if (memcmp(img + i, sig, sig_len) == 0)
            return 0x80000000U + (uint32_t)i;
    }
    return 0U;
}

static uint32_t find_copy_user_sig(const uint8_t *img, size_t img_len)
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

static int hart_is_parked(uint32_t h, struct mvpu_rv64_ctrl *ch,
    struct mvpu_smp_shared *smp, uint64_t now_timer_us)
{
    if (!smp->hsm_state[h])
        return 1;
    if (ch->exit_code != MVPU64_EXIT_WFI)
        return 0;
    if (ch->ipi_pending || smp->ipi_pending[h])
        return 0;
    if (ch->cpu.sip & ch->cpu.sie)
        return 0;
    if (h == 0U && ch->rx_head != ch->rx_tail && (smp->uart.ier & 1U))
        return 0;
    if (h == 0U && (smp->plic.pending & smp->plic.enable))
        return 0;
    if ((ch->cpu.sie & (1ULL << 5)) && ch->cpu.stimecmp != 0ULL &&
        ch->cpu.stimecmp <= now_timer_us)
        return 0;
    return 1;
}

static void handle_sbi_hsm(struct mvpu_rv64_ctrl *src_ctrl, struct mvpu_rv64_ctrl **ctrls,
    struct mvpu_smp_shared *smp, uint32_t num_harts, uint32_t src_hart)
{
    uint64_t fid = src_ctrl->cpu.x[16];
    if (fid == 0ULL) {
        uint32_t th = src_ctrl->sbi_req_hart;
        if (th < num_harts && th != src_hart) {
            struct mvpu_rv64_ctrl *tc = ctrls[th];
            memset(&tc->cpu, 0, sizeof(tc->cpu));
            tc->cpu.priv = 1U;
            tc->cpu.pc = src_ctrl->sbi_req_a0;
            tc->cpu.x[10] = th;
            tc->cpu.x[11] = src_ctrl->sbi_req_a1;
            tc->cpu.sstatus = (2ULL << 32) | (3ULL << 13);
            tc->cpu.stimecmp = ~0ULL;
            tc->cpu.satp = 0ULL;
            tc->cpu.wfi = 0U;
            tc->rfence_gen = smp->rfence_gen;
            tc->ipi_pending = 0U;
            tc->exit_code = MVPU64_EXIT_BUDGET;
            smp->hsm_state[th] = 1U;
        }
    } else if (fid == 1ULL) {
        smp->hsm_state[src_hart] = 0U;
    }
}

#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
struct host_smp_ctx {
    struct mvpu_rv64_ctrl *ctrl[MVPU64_MAX_HARTS];
    struct mvpu_smp_shared *smp;
    uint8_t *ram;
    uint32_t ram_size;
    int disk_fd;
    int tap_fd;
    uint32_t max_slices;
    const char *stop_str;
    const char *auto_cmd;
    size_t auto_pos;
    int cmd_armed;
    int hit_stop;
    uint64_t t_boot;
    uint64_t t_prev;
    pthread_mutex_t mtx;
    pthread_cond_t cv;
    uint64_t tot_instrs;
    uint64_t tot_ip_us;
    uint64_t tot_hits;
    uint64_t tot_misses;
    uint64_t tot_wbs;
    uint64_t tot_tlb_hits;
    uint64_t tot_tlb_misses;
    uint64_t tot_l2_hits;
    uint64_t tot_l2_misses;
    uint64_t tot_fmem;
    uint64_t io_reads;
    uint64_t io_writes;
    uint64_t mdla_calls;
    uint64_t net_tx;
    uint64_t net_rx;
    uint32_t slices;
    uint32_t core_mask;
    int demo_mode;
};

struct host_smp_arg {
    struct host_smp_ctx *ctx;
    uint32_t hart_id;
};

static void *host_smp_worker(void *argp)
{
    struct host_smp_arg *arg = (struct host_smp_arg *)argp;
    struct host_smp_ctx *sc = arg->ctx;
    uint32_t h = arg->hart_id;
    struct mvpu_rv64_ctrl *c = sc->ctrl[h];

    for (;;) {
        pthread_mutex_lock(&sc->mtx);
        if (g_stop || (sc->max_slices && sc->slices >= sc->max_slices)) {
            pthread_mutex_unlock(&sc->mtx);
            break;
        }
        if (!sc->smp->hsm_state[h]) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 10000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            pthread_cond_timedwait(&sc->cv, &sc->mtx, &ts);
            pthread_mutex_unlock(&sc->mtx);
            continue;
        }
        uint64_t t_now = now_us();
        uint64_t dt = t_now - sc->t_prev;
        if (dt == 0) dt = 100U;
        if (dt > 50000U) dt = 50000U;
        sc->smp->timer_us = t_now - sc->t_boot;
        if (h == 0U) {
            sc->t_prev = t_now;
            mvpu_rv64_host_dev_lock();
            handle_virtio_net_rx(&sc->smp->vnet, &sc->smp->plic, sc->ram, sc->ram_size, sc->tap_fd, &sc->net_rx);
            mvpu_rv64_host_dev_unlock();
            if (sc->cmd_armed)
                feed_rx(c, sc->auto_cmd, &sc->auto_pos);
            else if (!sc->auto_cmd && !sc->demo_mode)
                feed_rx(c, NULL, &sc->auto_pos);
        }
        c->elapsed_us = 0U;
        pthread_mutex_unlock(&sc->mtx);

        uint64_t s0 = now_us();
        mvpu_rv64_run_slice_host_smp(c, sc->ram, sc->smp);
        uint32_t ip_us = (uint32_t)(now_us() - s0);

        pthread_mutex_lock(&sc->mtx);
        sc->slices++;
        sc->tot_instrs += c->instrs_done;
        if (h == 0U) sc->tot_ip_us += ip_us;
        sc->tot_hits += c->cache_hits;
        sc->tot_misses += c->cache_misses;
        sc->tot_wbs += c->cache_writebacks;
        sc->tot_tlb_hits += c->tlb_hits;
        sc->tot_tlb_misses += c->tlb_misses;
        sc->tot_l2_hits += c->vlm_l2_hits;
        sc->tot_l2_misses += c->vlm_l2_misses;
        sc->tot_fmem += c->fast_mem_calls;
        sc->core_mask |= (1U << h);

        drain_tx(c, sc->stop_str, &sc->hit_stop);
        if (sc->hit_stop) {
            if (sc->auto_cmd && !sc->cmd_armed) {
                sc->cmd_armed = 1;
                sc->hit_stop = 0;
                sc->stop_str = NULL;
            } else {
                g_stop = 1;
                pthread_cond_broadcast(&sc->cv);
                pthread_mutex_unlock(&sc->mtx);
                break;
            }
        }
        if (c->exit_code == MVPU64_EXIT_VIRTIO_BLK) {
            mvpu_rv64_host_dev_lock();
            handle_virtio_blk(&sc->smp->vblk, &sc->smp->plic, sc->ram, sc->ram_size, sc->disk_fd, &sc->io_reads, &sc->io_writes, sc->ctrl, MVPU64_MAX_HARTS);
            __sync_synchronize();
            sc->smp->rfence_gen++;
            mvpu_rv64_host_dev_unlock();
        } else if (c->exit_code == MVPU64_EXIT_VIRTIO_NET) {
            mvpu_rv64_host_dev_lock();
            handle_virtio_net_tx(&sc->smp->vnet, &sc->smp->plic, sc->ram, sc->ram_size, sc->tap_fd, &sc->net_tx);
            handle_virtio_net_rx(&sc->smp->vnet, &sc->smp->plic, sc->ram, sc->ram_size, sc->tap_fd, &sc->net_rx);
            for (uint32_t h = 0; h < MVPU64_MAX_HARTS; h++) sc->ctrl[h]->vlm_l2_flags |= 64U;
            __sync_synchronize();
            sc->smp->rfence_gen++;
            mvpu_rv64_host_dev_unlock();
        } else if (c->exit_code == MVPU64_EXIT_MDLA) {
            mvpu_rv64_host_dev_lock();
            handle_mdla(&sc->smp->mdla, sc->ram, sc->ram_size, &sc->mdla_calls);
            for (uint32_t h = 0; h < MVPU64_MAX_HARTS; h++) sc->ctrl[h]->vlm_l2_flags |= 64U;
            __sync_synchronize();
            sc->smp->rfence_gen++;
            mvpu_rv64_host_dev_unlock();
        }
        else if (c->exit_code == MVPU64_EXIT_SBI_HSM) {
            handle_sbi_hsm(c, sc->ctrl, sc->smp, MVPU64_MAX_HARTS, h);
            pthread_cond_broadcast(&sc->cv);
        } else if (c->exit_code == MVPU64_EXIT_SBI_IPI || c->exit_code == MVPU64_EXIT_SBI_RFENCE) {
            pthread_cond_broadcast(&sc->cv);
        } else if (c->exit_code == MVPU64_EXIT_POWEROFF) {
            fprintf(stderr, "\nguest poweroff\n");
            g_stop = 1;
            pthread_cond_broadcast(&sc->cv);
        } else if (c->exit_code == MVPU64_EXIT_REBOOT) {
            fprintf(stderr, "\nguest reboot\n");
            g_stop = 1;
            pthread_cond_broadcast(&sc->cv);
        } else if (c->exit_code == MVPU64_EXIT_WFI) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 2000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            pthread_cond_timedwait(&sc->cv, &sc->mtx, &ts);
        }
        pthread_mutex_unlock(&sc->mtx);
    }
    return NULL;
}
#endif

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
    uint32_t use_jit = 1U;
    uint32_t use_vlm_l2 = 0U;
    uint32_t num_harts = 1U;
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
        else if (!strcmp(argv[i], "--smp") && i + 1 < argc) num_harts = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--vlm-l2")) use_vlm_l2 = 1U;
        else if (!strcmp(argv[i], "--no-cache")) use_cache = 0U;
        else if (!strcmp(argv[i], "--no-jit")) use_jit = 0U;
        else if (!strcmp(argv[i], "--demo")) demo_mode = 1;
        else if (!strcmp(argv[i], "--test-mdla")) test_mdla = 1;
        else if (!strcmp(argv[i], "--stop-on") && i + 1 < argc) stop_str = argv[++i];
        else if (!strcmp(argv[i], "--cmd") && i + 1 < argc) auto_cmd = argv[++i];
        else {
            fprintf(stderr, "usage: %s -f <Image-rv64> -b <dtb> -d <disk.f2fs> [--smp 1|2] [--vlm-l2] [--daemon --sock <path>] [--attach <path>] [--demo]\n", argv[0]);
            return 1;
        }
    }
    if (num_harts < 1U || num_harts > MVPU64_MAX_HARTS) {
        fprintf(stderr, "invalid --smp %u (supported: 1..%u)\n", num_harts, MVPU64_MAX_HARTS);
        return 1;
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
    patch_dtb_rng_seed(dtb, dtb_len);

    struct mvpu_rv64_ctrl *ctrls[MVPU64_MAX_HARTS] = { NULL, NULL };
    struct mvpu_rv64_ctrl *ctrl = NULL;
    struct mvpu_smp_shared *smp = NULL;
    uint8_t *ram = NULL;
    uint32_t ram_iova = 0;
    uint32_t smp_iova = 0;

#ifndef HOST_SIM
    struct mvpu_arch_runner mr;
    if (mvpu_runner_init(&mr, ram_size, num_harts, use_vlm_l2) < 0)
        return 1;
    for (uint32_t h = 0; h < num_harts; h++)
        ctrls[h] = (struct mvpu_rv64_ctrl *)mr.m_ctrl[h].vaddr;
    ctrl = ctrls[0];
    smp = (struct mvpu_smp_shared *)mr.m_smp.vaddr;
    smp_iova = (uint32_t)mr.m_smp.iova;
    ram = (uint8_t *)mr.m_ram.vaddr;
    ram_iova = (uint32_t)mr.m_ram.iova;
    fprintf(stderr, "mvpu25 arch-riscv64: smp=%u imem=%uB ram=%uMB@0x%08x disk=%" PRIu64 "MB cache=%s vlm_l2=%s\n",
        num_harts, mr.code_len, ram_mb, ram_iova, (uint64_t)((disk_sectors * 512ULL) >> 20),
        use_cache ? "128KB-SIMD" : "off", use_vlm_l2 ? "4MB" : "off");
#else
    for (uint32_t h = 0; h < num_harts; h++)
        ctrls[h] = calloc(1, sizeof(*ctrls[h]));
    ctrl = ctrls[0];
    smp = calloc(1, sizeof(*smp));
    ram = calloc(1, ram_size);
    ram_iova = 0xb0000000U;
    fprintf(stderr, "host-sim arch-riscv64: smp=%u ram=%uMB disk=%" PRIu64 "MB cache=%u vlm_l2=%u\n",
        num_harts, ram_mb, (uint64_t)((disk_sectors * 512ULL) >> 20), use_cache, use_vlm_l2);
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
        handle_mdla(&mr, &ctrl->mdla, ram, ram_size, &calls);
#else
        handle_mdla(&ctrl->mdla, ram, ram_size, &calls);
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
    static const uint8_t sig_memset[] = { 0xaa, 0x82, 0x93, 0x36, 0x06, 0x01 };
    static const uint8_t sig_memcpy[] = { 0xaa, 0x8f, 0x93, 0x36, 0x06, 0x08 };
    static const uint8_t sig_strlen[] = {
        0x13, 0x00, 0x00, 0x00, 0x13, 0x03, 0xf5, 0xff,
        0x05, 0x03, 0x83, 0x42, 0x03, 0x00
    };
    static const uint8_t sig_memmove[] = {
        0x63, 0x0f, 0xb5, 0x16, 0x63, 0x0d, 0x06, 0x16,
        0x2a, 0x8e, 0xb3, 0x0e, 0xc5, 0x00
    };
    static const uint8_t sig_clear_user[] = {
        0xb7, 0x0f, 0x04, 0x00, 0x73, 0xa0, 0x0f, 0x10,
        0xb3, 0x06, 0xb5, 0x00, 0x93, 0x02, 0x75, 0x00
    };
    static const uint8_t sig_strcmp[] = {
        0x13, 0x00, 0x00, 0x00, 0x83, 0x42, 0x05, 0x00,
        0x03, 0xc3, 0x05, 0x00, 0x05, 0x05, 0x85, 0x05
    };
    uint32_t memset_pc = find_kernel_sig(img, img_len, sig_memset, sizeof(sig_memset));
    uint32_t memcpy_pc = find_kernel_sig(img, img_len, sig_memcpy, sizeof(sig_memcpy));
    uint32_t strlen_pc = find_kernel_sig(img, img_len, sig_strlen, sizeof(sig_strlen));
    uint32_t memmove_pc = find_kernel_sig(img, img_len, sig_memmove, sizeof(sig_memmove));
    uint32_t copy_user_pc = find_copy_user_sig(img, img_len);
    uint32_t clear_user_pc = find_kernel_sig(img, img_len, sig_clear_user, sizeof(sig_clear_user));
    uint32_t strcmp_pc = find_kernel_sig(img, img_len, sig_strcmp, sizeof(sig_strcmp));
    fprintf(stderr, "fast_mem: memset=0x%08x memcpy=0x%08x memmove=0x%08x strlen=0x%08x strcmp=0x%08x copy_u=0x%08x clear_u=0x%08x\n",
        memset_pc, memcpy_pc, memmove_pc, strlen_pc, strcmp_pc, copy_user_pc, clear_user_pc);
    free(img);
    free(dtb);

#ifndef HOST_SIM
    apu_buf_sync(&mr.m_ram, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
#endif

    uint32_t smp_mode = (num_harts > 1U) ? 1U : 0U;
    memset(smp, 0, sizeof(*smp));
    smp->hsm_state[0] = 1U;
    smp->vblk.disk_sectors = disk_sectors;
    smp->vnet.mac[0] = 0x02U;
    smp->vnet.mac[1] = 0x69U;
    smp->vnet.mac[2] = 0x89U;
    smp->vnet.mac[3] = 0x25U;
    smp->vnet.mac[4] = 0x00U;
    smp->vnet.mac[5] = 0x02U;
    smp->vnet.link_status = 1U;

    uint32_t ktext_hi = 0x80000000U + (uint32_t)((img_len < 0x700000U) ? img_len : 0x700000U);
#ifndef HOST_SIM
    mr.jit.text_hi = ktext_hi;
#endif
    for (uint32_t h = 0; h < num_harts; h++) {
        struct mvpu_rv64_ctrl *ch = ctrls[h];
        ch->ram_iova = ram_iova;
        ch->ram_size = ram_size;
        ch->step_budget = budget;
        ch->batch_size = batch;
        ch->use_cache = use_cache;
        ch->jit_enable = use_jit;
        ch->jit_text_lo = 0x80001000U;
        ch->jit_text_hi = ktext_hi;
        ch->memset_pc = memset_pc;
        ch->memcpy_pc = memcpy_pc;
        ch->strlen_pc = strlen_pc;
        ch->memmove_pc = memmove_pc;
        ch->copy_user_pc = copy_user_pc;
        ch->clear_user_pc = clear_user_pc;
        ch->strcmp_pc = strcmp_pc;
        ch->hart_id = h;
        ch->smp_mode = smp_mode;
        ch->amo_lock_iova = smp_iova;
        if (smp_mode) {
            ch->vlm_l2_base = 0x02000000U;
            ch->vlm_l2_flags = ((h == 0U) ? 1U : 0U) | 64U | (use_vlm_l2 ? 4U : 0U);
        } else if (use_vlm_l2 && h == 0U) {
            ch->vlm_l2_base = 0x02000000U;
            ch->vlm_l2_flags = 1U;
        }
        ch->cpu.priv = 1U;
        ch->cpu.pc = MVPU64_KERNEL_LOAD;
        ch->cpu.x[10] = h;
        ch->cpu.x[11] = MVPU64_RAM_BASE + dtb_ofs;
        ch->cpu.sstatus = (2ULL << 32) | (3ULL << 13);
        ch->cpu.stimecmp = ~0ULL;
        ch->vblk.disk_sectors = disk_sectors;
        ch->vnet.mac[0] = 0x02U;
        ch->vnet.mac[1] = 0x69U;
        ch->vnet.mac[2] = 0x89U;
        ch->vnet.mac[3] = 0x25U;
        ch->vnet.mac[4] = 0x00U;
        ch->vnet.mac[5] = 0x02U;
        ch->vnet.link_status = 1U;
    }

    signal(SIGINT, on_sigint);
    signal(SIGTERM, on_sigint);
    signal(SIGPIPE, SIG_IGN);
    if (g_listen_fd < 0 && !demo_mode && !auto_cmd)
        setup_term_raw();

#ifdef HOST_JIT_SIM
    mvpu_jit_init(&g_host_jit, 0x80001000U, ktext_hi);
    g_host_jit.no_stores = 0U;
    g_host_jit.no_fence_nop = (num_harts > 1U) ? 1U : 0U;
#endif
    uint64_t t_boot = now_us();
    uint64_t t_prev = t_boot;
    uint64_t smp_vtime_us = 0;
    uint64_t tot_instrs = 0, tot_ip_us = 0;
    uint64_t tot_hits = 0, tot_misses = 0, tot_wbs = 0;
    uint64_t tot_tlb_hits = 0, tot_tlb_misses = 0;
    uint64_t tot_l2_hits = 0, tot_l2_misses = 0;
    uint64_t tot_jit_hits = 0, tot_jit_instrs = 0, tot_fmem = 0;
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
    uint64_t jit_win_instrs = 0;
#endif
    uint64_t io_reads = 0, io_writes = 0, mdla_calls = 0;
    uint64_t net_tx = 0, net_rx = 0;
    uint32_t slices = 0, core_mask = 0, solo_slices = 0;
    int hit_stop = 0;
    size_t auto_pos = 0;
    if (demo_mode) {
        stop_str = "[root@arch-mvpu ";
        auto_cmd = "cat /etc/os-release\nuname -a\nnproc\nmount | head -n 4\npacman --version | head -n 2\n/root/mdla_test\n"
            "echo mvpu-f2fs-ok > /root/persist_check.txt && sync && cat /root/persist_check.txt\n"
            "poweroff -f\n";
    }
    int cmd_armed = (auto_cmd != NULL && stop_str == NULL);

#if defined(HOST_SIM) && !defined(HOST_JIT_SIM)
    if (num_harts > 1U) {
        struct host_smp_ctx sc;
        memset(&sc, 0, sizeof(sc));
        for (uint32_t h = 0; h < num_harts; h++) sc.ctrl[h] = ctrls[h];
        sc.smp = smp;
        sc.ram = ram;
        sc.ram_size = ram_size;
        sc.disk_fd = disk_fd;
        sc.tap_fd = tap_fd;
        sc.max_slices = max_slices;
        sc.stop_str = stop_str;
        sc.auto_cmd = auto_cmd;
        sc.cmd_armed = cmd_armed;
        sc.t_boot = t_boot;
        sc.t_prev = t_prev;
        sc.demo_mode = demo_mode;
        pthread_mutex_init(&sc.mtx, NULL);
        pthread_cond_init(&sc.cv, NULL);
        pthread_t th[MVPU64_MAX_HARTS];
        struct host_smp_arg args[MVPU64_MAX_HARTS];
        for (uint32_t h = 0; h < num_harts; h++) {
            args[h].ctx = &sc;
            args[h].hart_id = h;
            pthread_create(&th[h], NULL, host_smp_worker, &args[h]);
        }
        for (uint32_t h = 0; h < num_harts; h++)
            pthread_join(th[h], NULL);
        pthread_cond_destroy(&sc.cv);
        pthread_mutex_destroy(&sc.mtx);
        tot_instrs = sc.tot_instrs;
        tot_ip_us = sc.tot_ip_us;
        tot_hits = sc.tot_hits;
        tot_misses = sc.tot_misses;
        tot_wbs = sc.tot_wbs;
        tot_tlb_hits = sc.tot_tlb_hits;
        tot_tlb_misses = sc.tot_tlb_misses;
        tot_l2_hits = sc.tot_l2_hits;
        tot_l2_misses = sc.tot_l2_misses;
        tot_fmem = sc.tot_fmem;
        io_reads = sc.io_reads;
        io_writes = sc.io_writes;
        mdla_calls = sc.mdla_calls;
        net_tx = sc.net_tx;
        net_rx = sc.net_rx;
        slices = sc.slices;
        core_mask = sc.core_mask;
    } else
#endif
    while (!g_stop) {
        if (max_slices && slices >= max_slices)
            break;

        uint64_t t_now = now_us();
        uint64_t dt = t_now - t_prev;
        if (dt == 0) dt = 100U;
        if (dt > 50000U) dt = 50000U;
        t_prev = t_now;

        for (uint32_t h = 0; h < num_harts; h++) {
            ctrls[h]->elapsed_us = smp_mode ? 0U : (uint32_t)dt;
            ctrls[h]->pad0 = slices + 1U;
            ctrls[h]->step_budget = budget;
            ctrls[h]->vlm_l2_flags &= ~(8U | 16U);
        }
        if (smp_mode) {
            smp->timer_us = smp_vtime_us;
            int p0 = hart_is_parked(0U, ctrls[0], smp, smp->timer_us);
            int p1 = hart_is_parked(1U, ctrls[1], smp, smp->timer_us);
            uint32_t solo_budget = (budget < 2000000U) ? 2000000U : budget;
            if (!p0 && p1) {
                ctrls[0]->vlm_l2_flags |= 8U;
                ctrls[0]->step_budget = solo_budget;
                ctrls[1]->vlm_l2_flags |= 16U;
                ctrls[1]->step_budget = 0U;
                solo_slices++;
            } else if (p0 && !p1) {
                ctrls[1]->vlm_l2_flags |= 8U;
                ctrls[1]->step_budget = solo_budget;
                ctrls[0]->vlm_l2_flags |= 16U;
                ctrls[0]->step_budget = 0U;
                solo_slices++;
            } else if (!p0 && !p1 &&
                ((ctrls[0]->exit_code == MVPU64_EXIT_WFI) != (ctrls[1]->exit_code == MVPU64_EXIT_WFI))) {
                uint32_t probe = (budget > 32768U) ? 32768U : budget;
                ctrls[0]->step_budget = probe;
                ctrls[1]->step_budget = probe;
            }
        }
        struct mvpu_virtio_net_state *vnet_p = smp_mode ? &smp->vnet : &ctrl->vnet;
        struct mvpu_virtio_blk_state *vblk_p = smp_mode ? &smp->vblk : &ctrl->vblk;
        struct mvpu_mdla_mmio_state *mdla_p = smp_mode ? &smp->mdla : &ctrl->mdla;
        struct mvpu_plic_state *plic_p = smp_mode ? &smp->plic : &ctrl->plic;

        handle_virtio_net_rx(vnet_p, plic_p, ram, ram_size, tap_fd, &net_rx);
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
#ifdef HOST_JIT_SIM
        if (smp_mode) {
            if (ctrls[1]->vlm_l2_flags & 16U) {
                mvpu_rv64_run_slice_host_smp(ctrls[0], ram, smp);
                mvpu_rv64_run_slice_host_smp(ctrls[1], ram, smp);
                cores = 0x1;
            } else if (ctrls[0]->vlm_l2_flags & 16U) {
                mvpu_rv64_run_slice_host_smp(ctrls[1], ram, smp);
                mvpu_rv64_run_slice_host_smp(ctrls[0], ram, smp);
                cores = 0x2;
            } else {
                pthread_t th1;
                struct jit_smp_step_arg a1 = { ctrls[1], ram, smp };
                pthread_create(&th1, NULL, jit_smp_step_fn, &a1);
                mvpu_rv64_run_slice_host_smp(ctrls[0], ram, smp);
                pthread_join(th1, NULL);
                cores = 0x3;
            }
        } else {
            mvpu_rv64_run_slice_host_smp(ctrl, ram, NULL);
            cores = 0x1;
        }
#else
        mvpu_rv64_run_slice_host_smp(ctrl, ram, NULL);
        cores = 0x1;
#endif
        ip_us = (uint32_t)(now_us() - s0);
#ifdef HOST_JIT_SIM
        mvpu_jit_sim_end_slice(num_harts, ctrls);
#endif
#endif
        slices++;
        tot_ip_us += ip_us;
        core_mask |= cores;
        int all_wfi = 1;
        int do_blk = 0, do_net = 0, do_mdla = 0, do_stop = 0;
        uint32_t max_done = 0U;
        for (uint32_t h = 0; h < num_harts; h++) {
            struct mvpu_rv64_ctrl *ch = ctrls[h];
            if (ch->instrs_done > max_done)
                max_done = ch->instrs_done;
            tot_instrs += ch->instrs_done;
            tot_hits += ch->cache_hits;
            tot_misses += ch->cache_misses;
            tot_wbs += ch->cache_writebacks;
            tot_tlb_hits += ch->tlb_hits;
            tot_tlb_misses += ch->tlb_misses;
            tot_l2_hits += ch->vlm_l2_hits;
            tot_l2_misses += ch->vlm_l2_misses;
            tot_jit_hits += ch->jit_hits;
            tot_jit_instrs += ch->jit_instrs;
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
            jit_win_instrs += ch->instrs_done;
#endif
            tot_fmem += ch->fast_mem_calls;
            drain_tx(ch, stop_str, &hit_stop);
            if (ch->exit_code == MVPU64_EXIT_VIRTIO_BLK) do_blk = 1;
            else if (ch->exit_code == MVPU64_EXIT_VIRTIO_NET) do_net = 1;
            else if (ch->exit_code == MVPU64_EXIT_MDLA) do_mdla = 1;
            else if (ch->exit_code == MVPU64_EXIT_SBI_HSM && smp_mode)
                handle_sbi_hsm(ch, ctrls, smp, num_harts, h);
            else if (ch->exit_code == MVPU64_EXIT_SBI_IPI && smp_mode) {
                for (uint32_t t = 0; t < num_harts; t++) {
                    if (ch->sbi_req_mask & (1U << t)) {
                        ctrls[t]->ipi_pending = 1U;
                        if (ctrls[t]->exit_code == MVPU64_EXIT_WFI)
                            ctrls[t]->exit_code = MVPU64_EXIT_BUDGET;
                    }
                }
            }
            else if (ch->exit_code == MVPU64_EXIT_POWEROFF) {
                fprintf(stderr, "\nguest poweroff\n");
                do_stop = 1;
            } else if (ch->exit_code == MVPU64_EXIT_REBOOT) {
                fprintf(stderr, "\nguest reboot\n");
                do_stop = 1;
            }
            if (ch->exit_code != MVPU64_EXIT_WFI)
                all_wfi = 0;
        }
#ifndef HOST_SIM
        if (use_jit) {
            for (uint32_t h = 0; h < num_harts; h++) {
                if (ctrls[h]->vlm_l2_flags & 32U) {
                    ctrls[h]->vlm_l2_flags &= ~32U;
                    mvpu_jit_check_smc(&mr.jit, ram, ram_size);
                }
                if (ctrls[h]->jit_enable)
                    mvpu_jit_record_hot(&mr.jit, ram, ram_size, ctrls[h]->jit_hot_pc, MVPU64_JIT_HOT_N);
            }
            if (mr.jit.full_rejects >= 64U && jit_win_instrs >= 4000000ULL) {
                mvpu_jit_repack(&mr.jit, ram, ram_size);
                jit_win_instrs = 0ULL;
            }
        }
#elif defined(HOST_JIT_SIM)
        if (use_jit) {
            for (uint32_t h = 0; h < num_harts; h++) {
                if (ctrls[h]->vlm_l2_flags & 32U) {
                    ctrls[h]->vlm_l2_flags &= ~32U;
                    mvpu_jit_check_smc(&g_host_jit, ram, ram_size);
                }
                if (ctrls[h]->jit_enable)
                    mvpu_jit_record_hot(&g_host_jit, ram, ram_size, ctrls[h]->jit_hot_pc, MVPU64_JIT_HOT_N);
            }
            if (g_host_jit.full_rejects >= 64U && jit_win_instrs >= 4000000ULL) {
                mvpu_jit_repack(&g_host_jit, ram, ram_size);
                jit_win_instrs = 0ULL;
            }
        }
#endif
        if (hit_stop) {
            if (auto_cmd && !cmd_armed) {
                cmd_armed = 1;
                hit_stop = 0;
                stop_str = NULL;
            } else {
                break;
            }
        }
        if (do_net || do_mdla) {
            if (smp_mode) {
                for (uint32_t h = 0; h < num_harts; h++)
                    ctrls[h]->vlm_l2_flags |= 64U;
            }
        }
        if (do_blk)
            handle_virtio_blk(vblk_p, plic_p, ram, ram_size, disk_fd, &io_reads, &io_writes, ctrls, num_harts);
        if (do_net) {
            handle_virtio_net_tx(vnet_p, plic_p, ram, ram_size, tap_fd, &net_tx);
            handle_virtio_net_rx(vnet_p, plic_p, ram, ram_size, tap_fd, &net_rx);
        }
        if (do_mdla) {
#ifndef HOST_SIM
            handle_mdla(&mr, mdla_p, ram, ram_size, &mdla_calls);
#else
            handle_mdla(mdla_p, ram, ram_size, &mdla_calls);
#endif
        }
        if (do_stop)
            break;
        if (smp_mode) {
            uint64_t vdt = all_wfi ? dt : ((max_done / 200U) ? (uint64_t)(max_done / 200U) : 50ULL);
            if (!all_wfi && vdt > 2500ULL) vdt = 2500ULL;
            smp_vtime_us += vdt;
        }
        if (do_blk || do_net || do_mdla)
            continue;
        if (all_wfi) {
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
    double l2_rate = (tot_l2_hits + tot_l2_misses) ? (100.0 * (double)tot_l2_hits / (double)(tot_l2_hits + tot_l2_misses)) : 0.0;
    double host_pct = (wall_s > 0.0) ? (100.0 * host_cpu_s / wall_s) : 0.0;
    uint32_t jit_blocks = 0, jit_bytes = 0;
#ifndef HOST_SIM
    jit_blocks = mr.jit.blocks;
    jit_bytes = mr.jit.code_len;
#elif defined(HOST_JIT_SIM)
    jit_blocks = g_host_jit.blocks;
    jit_bytes = g_host_jit.code_len;
    mvpu_jit_sim_print_stats(tot_instrs, tot_jit_instrs, tot_misses, tot_wbs, tot_l2_hits);
#endif
    fprintf(stderr, "\n[stats] smp=%u wall=%.2fs npu_ip=%.2fs host_cpu=%.2fs (%.1f%%) slices=%u solo=%u cores=0x%x instrs=%" PRIu64 " guest=%.2f MIPS cache=%.2f%% (wb=%" PRIu64 ") l2=%" PRIu64 "/%" PRIu64 " (%.1f%%) tlb=%.2f%% jit=%u/%uB/%" PRIu64 "/%" PRIu64 " fmem=%" PRIu64 " blk_r=%" PRIu64 " blk_w=%" PRIu64 " net_tx=%" PRIu64 " net_rx=%" PRIu64 " mdla=%" PRIu64 " pc=0x%016" PRIx64 "\n",
        num_harts, wall_s, npu_s, host_cpu_s, host_pct, slices, solo_slices, core_mask, tot_instrs, guest_mips, hit_rate, tot_wbs,
        tot_l2_hits, tot_l2_misses, l2_rate, tlb_rate,
        jit_blocks, jit_bytes, tot_jit_hits, tot_jit_instrs, tot_fmem,
        io_reads, io_writes, net_tx, net_rx, mdla_calls, ctrl->cpu.pc);

#ifndef HOST_SIM
    mvpu_runner_fini(&mr);
#else
    free(ram);
    free(smp);
    for (uint32_t h = 0; h < num_harts; h++) free(ctrls[h]);
#endif
    return 0;
}
