#define _DEFAULT_SOURCE
#include "mvpu_arch_internal.h"
#include "softfp.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <termios.h>
#include <unistd.h>

volatile sig_atomic_t g_stop = 0;
static struct termios g_orig_term;
static int g_term_raw = 0;
int g_listen_fd = -1;
int g_client_fd = -1;
int g_log_fd = -1;
static uint8_t g_hist[16384];
static size_t g_hist_head = 0;
static size_t g_hist_len = 0;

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

static void hist_replay_n(int fd, size_t max_bytes)
{
    if (g_hist_len == 0)
        return;
    size_t cap = sizeof(g_hist);
    size_t replay = g_hist_len > max_bytes ? max_bytes : g_hist_len;
    size_t start = (g_hist_head + cap - replay) & (cap - 1U);
    if (start + replay <= cap) {
        sock_write_all(fd, g_hist + start, replay);
    } else {
        size_t first = cap - start;
        sock_write_all(fd, g_hist + start, first);
        sock_write_all(fd, g_hist, replay - first);
    }
}

static void hist_replay(int fd)
{
    hist_replay_n(fd, 1024U);
}

#define CTRL_MAX_CLIENTS 8
#define CTRL_ST_FREE 0
#define CTRL_ST_AUTH 1
#define CTRL_ST_CMD 2
#define CTRL_ST_STATS 3
#define CTRL_ST_CONSOLE 4

struct ctrl_client {
    int fd;
    int state;
    char lbuf[192];
    size_t llen;
};

static int g_ctrl_listen_fd = -1;
static char g_ctrl_token[128];
static struct ctrl_client g_ctrl_cli[CTRL_MAX_CLIENTS];

static void ctrl_close_cli(struct ctrl_client *c)
{
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
    c->state = CTRL_ST_FREE;
    c->llen = 0;
}

static int ctrl_send_raw(struct ctrl_client *c, const void *buf, size_t n)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t off = 0;
    while (off < n) {
        ssize_t w = send(c->fd, p + off, n - off, MSG_NOSIGNAL);
        if (w <= 0) {
            if (w < 0 && errno == EINTR)
                continue;
            if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                return 0;
            ctrl_close_cli(c);
            return -1;
        }
        off += (size_t)w;
    }
    return 0;
}

static int ctrl_tok_eq(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    if (la != lb || la == 0)
        return 0;
    uint8_t diff = 0;
    for (size_t i = 0; i < la; i++)
        diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

int ctrl_srv_init(uint16_t port, const char *token)
{
    for (int i = 0; i < CTRL_MAX_CLIENTS; i++) {
        g_ctrl_cli[i].fd = -1;
        g_ctrl_cli[i].state = CTRL_ST_FREE;
        g_ctrl_cli[i].llen = 0;
    }
    if (!port || !token || !token[0] || strlen(token) >= sizeof(g_ctrl_token))
        return -1;
    strcpy(g_ctrl_token, token);
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons(port);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(fd, 8) < 0) {
        close(fd);
        return -1;
    }
    g_ctrl_listen_fd = fd;
    return 0;
}

static void ctrl_handle_line(struct ctrl_client *c, char *line, int *poweroff_req)
{
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == '\n'))
        line[--n] = '\0';
    if (c->state == CTRL_ST_AUTH) {
        if (strncmp(line, "AUTH ", 5) == 0 && ctrl_tok_eq(line + 5, g_ctrl_token)) {
            c->state = CTRL_ST_CMD;
            ctrl_send_raw(c, "OK\n", 3);
        } else {
            ctrl_send_raw(c, "ERR AUTH\n", 9);
            ctrl_close_cli(c);
        }
        return;
    }
    if (!strcmp(line, "SUB_STATS")) {
        c->state = CTRL_ST_STATS;
        ctrl_send_raw(c, "OK\n", 3);
    } else if (!strcmp(line, "CONSOLE")) {
        c->state = CTRL_ST_CONSOLE;
        if (ctrl_send_raw(c, "OK\n", 3) == 0)
            hist_replay_n(c->fd, sizeof(g_hist));
    } else if (!strcmp(line, "CMD POWEROFF")) {
        if (poweroff_req)
            *poweroff_req = 1;
        ctrl_send_raw(c, "OK\n", 3);
    } else if (!strcmp(line, "CMD PING")) {
        ctrl_send_raw(c, "PONG\n", 5);
    } else if (n > 0) {
        ctrl_send_raw(c, "ERR\n", 4);
    }
}

void ctrl_srv_poll(struct mvpu_rv64_ctrl *ctrl, int *poweroff_req)
{
    if (g_ctrl_listen_fd < 0)
        return;
    for (;;) {
        int cfd = accept(g_ctrl_listen_fd, NULL, NULL);
        if (cfd < 0)
            break;
        int fl = fcntl(cfd, F_GETFL, 0);
        if (fl >= 0)
            fcntl(cfd, F_SETFL, fl | O_NONBLOCK);
        int slot = -1;
        for (int i = 0; i < CTRL_MAX_CLIENTS; i++) {
            if (g_ctrl_cli[i].state == CTRL_ST_FREE) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            close(cfd);
            continue;
        }
        g_ctrl_cli[slot].fd = cfd;
        g_ctrl_cli[slot].state = CTRL_ST_AUTH;
        g_ctrl_cli[slot].llen = 0;
    }

    for (int i = 0; i < CTRL_MAX_CLIENTS; i++) {
        struct ctrl_client *c = &g_ctrl_cli[i];
        if (c->state == CTRL_ST_FREE || c->fd < 0)
            continue;
        if (c->state == CTRL_ST_CONSOLE) {
            uint8_t buf[128];
            ssize_t r = read(c->fd, buf, sizeof(buf));
            if (r > 0 && ctrl) {
                for (ssize_t k = 0; k < r; k++) {
                    uint32_t next = (ctrl->rx_head + 1U) & MVPU64_RX_MASK;
                    if (next == ctrl->rx_tail)
                        break;
                    ctrl->rx_buf[ctrl->rx_head] = buf[k];
                    ctrl->rx_head = next;
                }
            } else if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                ctrl_close_cli(c);
            }
            continue;
        }
        char buf[128];
        ssize_t r = read(c->fd, buf, sizeof(buf));
        if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
            ctrl_close_cli(c);
            continue;
        }
        for (ssize_t k = 0; k < r && c->state != CTRL_ST_FREE; k++) {
            if (c->state == CTRL_ST_CONSOLE) {
                if (ctrl) {
                    uint32_t next = (ctrl->rx_head + 1U) & MVPU64_RX_MASK;
                    if (next != ctrl->rx_tail) {
                        ctrl->rx_buf[ctrl->rx_head] = (uint8_t)buf[k];
                        ctrl->rx_head = next;
                    }
                }
                continue;
            }
            char ch = buf[k];
            if (ch == '\n') {
                c->lbuf[c->llen] = '\0';
                c->llen = 0;
                ctrl_handle_line(c, c->lbuf, poweroff_req);
            } else if (c->llen + 1U < sizeof(c->lbuf)) {
                c->lbuf[c->llen++] = ch;
            } else {
                ctrl_close_cli(c);
                break;
            }
        }
    }
}

void ctrl_srv_push_tx(const uint8_t *buf, size_t n)
{
    if (g_ctrl_listen_fd < 0 || !n)
        return;
    for (int i = 0; i < CTRL_MAX_CLIENTS; i++) {
        if (g_ctrl_cli[i].state == CTRL_ST_CONSOLE && g_ctrl_cli[i].fd >= 0)
            ctrl_send_raw(&g_ctrl_cli[i], buf, n);
    }
}

void ctrl_srv_emit_stats(const char *json, size_t n)
{
    if (g_ctrl_listen_fd < 0 || !n)
        return;
    for (int i = 0; i < CTRL_MAX_CLIENTS; i++) {
        if (g_ctrl_cli[i].state == CTRL_ST_STATS && g_ctrl_cli[i].fd >= 0)
            ctrl_send_raw(&g_ctrl_cli[i], json, n);
    }
}

int ctrl_srv_has_stats(void)
{
    if (g_ctrl_listen_fd < 0)
        return 0;
    for (int i = 0; i < CTRL_MAX_CLIENTS; i++) {
        if (g_ctrl_cli[i].state == CTRL_ST_STATS && g_ctrl_cli[i].fd >= 0)
            return 1;
    }
    return 0;
}

void ctrl_srv_fill_pollfds(struct pollfd *pfds, nfds_t *nfds, nfds_t max_nfds)
{
    if (g_ctrl_listen_fd < 0)
        return;
    if (*nfds < max_nfds) {
        pfds[*nfds].fd = g_ctrl_listen_fd;
        pfds[*nfds].events = POLLIN;
        (*nfds)++;
    }
    for (int i = 0; i < CTRL_MAX_CLIENTS && *nfds < max_nfds; i++) {
        if (g_ctrl_cli[i].state != CTRL_ST_FREE && g_ctrl_cli[i].fd >= 0) {
            pfds[*nfds].fd = g_ctrl_cli[i].fd;
            pfds[*nfds].events = POLLIN;
            (*nfds)++;
        }
    }
}

void ctrl_srv_close(void)
{
    for (int i = 0; i < CTRL_MAX_CLIENTS; i++)
        ctrl_close_cli(&g_ctrl_cli[i]);
    if (g_ctrl_listen_fd >= 0) {
        close(g_ctrl_listen_fd);
        g_ctrl_listen_fd = -1;
    }
}

int sock_listen_open(const char *path)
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

void sock_poll_accept(void)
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

int run_attach_client(const char *sock_path)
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

void on_sigint(int sig)
{
    (void)sig;
    g_stop = 1;
}

void restore_term(void)
{
    if (g_term_raw) {
        tcsetattr(STDIN_FILENO, TCSANOW, &g_orig_term);
        g_term_raw = 0;
    }
}

void setup_term_raw(void)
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

uint8_t *gpa_ptr(uint8_t *ram, uint32_t ram_size, uint64_t gpa, uint64_t len)
{
    if (gpa < MVPU64_RAM_BASE)
        return NULL;
    uint64_t off = gpa - MVPU64_RAM_BASE;
    if (off > ram_size || len > ram_size - off)
        return NULL;
    return ram + off;
}

void find_mem_search_pcs(const uint8_t *img, size_t len, uint32_t *memcmp_pc, uint32_t *memchr_pc)
{
    static const uint8_t cmp[] = {
        0x19, 0xca, 0x83, 0x46, 0x05, 0x00, 0x03, 0xc7, 0x05, 0x00, 0x99, 0x8e,
        0x91, 0xe6, 0x7d, 0x16, 0x05, 0x05, 0x85, 0x05, 0x7d, 0xf6, 0x81, 0x46,
        0x36, 0x85, 0x82, 0x80
    };
    static const uint8_t chr[] = {
        0x11, 0xca, 0x93, 0xf5, 0xf5, 0x0f, 0x83, 0x46, 0x05, 0x00, 0x63, 0x86,
        0xb6, 0x00, 0x7d, 0x16, 0x05, 0x05, 0x75, 0xfa, 0x01, 0x45, 0x82, 0x80
    };
    *memcmp_pc = find_kernel_sig(img, len, cmp, sizeof(cmp));
    *memchr_pc = find_kernel_sig(img, len, chr, sizeof(chr));
}

void dma_inv_add(struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts,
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
    if (end <= base)
        return;
    for (uint32_t h = 0; h < num_harts; h++) {
        struct mvpu_rv64_ctrl *ch = ctrls[h];
        if (!ch->vlm_l2_base)
            continue;
        uint32_t ovf = ch->smp_mode ? 64U : 2U;
        if (ch->vlm_l2_flags & ovf)
            continue;
        uint32_t n = ch->dma_inv_n;
        uint32_t b = base;
        uint32_t e = end;
        uint32_t lo = 0U;
        while (lo < n && ch->dma_inv_end[lo] < b)
            lo++;
        uint32_t hi = lo;
        while (hi < n && ch->dma_inv_base[hi] <= e)
            hi++;
        if (lo < hi) {
            if (ch->dma_inv_base[lo] < b) b = ch->dma_inv_base[lo];
            if (ch->dma_inv_end[hi - 1U] > e) e = ch->dma_inv_end[hi - 1U];
            ch->dma_inv_base[lo] = b;
            ch->dma_inv_end[lo] = e;
            uint32_t drop = hi - lo - 1U;
            if (drop > 0U) {
                uint32_t tail = n - hi;
                if (tail > 0U) {
                    memmove(ch->dma_inv_base + lo + 1U, ch->dma_inv_base + hi, tail * sizeof(uint32_t));
                    memmove(ch->dma_inv_end + lo + 1U, ch->dma_inv_end + hi, tail * sizeof(uint32_t));
                }
                ch->dma_inv_n = n - drop;
            }
        } else if (n < MVPU64_DMA_INV_MAX) {
            uint32_t tail = n - lo;
            if (tail > 0U) {
                memmove(ch->dma_inv_base + lo + 1U, ch->dma_inv_base + lo, tail * sizeof(uint32_t));
                memmove(ch->dma_inv_end + lo + 1U, ch->dma_inv_end + lo, tail * sizeof(uint32_t));
            }
            ch->dma_inv_base[lo] = b;
            ch->dma_inv_end[lo] = e;
            ch->dma_inv_n = n + 1U;
        } else {
            ch->vlm_l2_flags |= ovf;
        }
    }
}

#define BLK_IOV_MAX 128

struct io_span {
    uint32_t off;
    uint32_t end;
};

static void io_sync_spans(struct io_span *spans, int n, uint8_t *ram, uint32_t ram_size,
    struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts, int do_dma_inv, int do_dsb)
{
    if (n <= 0)
        return;
    for (int i = 1; i < n; i++) {
        struct io_span key = spans[i];
        int j = i;
        while (j > 0 && spans[j - 1].off > key.off) {
            spans[j] = spans[j - 1];
            j--;
        }
        spans[j] = key;
    }
    int k = 0;
    while (k < n) {
        uint32_t off = spans[k].off;
        uint32_t end = spans[k].end;
        while (++k < n && spans[k].off <= end) {
            if (spans[k].end > end)
                end = spans[k].end;
        }
        ram_cache_sync_nodsb(ram + off, end - off);
        if (do_dma_inv)
            dma_inv_add(ctrls, num_harts, MVPU64_RAM_BASE + off, end - off, ram_size);
    }
    if (do_dsb)
        ram_cache_dsb();
}

static void blk_sync_iov(const struct iovec *iov, int niov, uint8_t *ram, uint32_t ram_size,
    struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts, int do_dma_inv)
{
    struct io_span spans[BLK_IOV_MAX];
    int n = 0;
    for (int k = 0; k < niov; k++) {
        uint32_t off = (uint32_t)((const uint8_t *)iov[k].iov_base - ram);
        spans[n].off = off;
        spans[n].end = off + (uint32_t)iov[k].iov_len;
        n++;
        if (n == BLK_IOV_MAX) {
            io_sync_spans(spans, n, ram, ram_size, ctrls, num_harts, do_dma_inv, 0);
            n = 0;
        }
    }
    io_sync_spans(spans, n, ram, ram_size, ctrls, num_harts, do_dma_inv, 0);
    ram_cache_dsb();
}

struct blk_pending_req {
    uint16_t head;
    uint8_t *st_buf;
    uint64_t st_gpa;
    uint32_t written;
};

struct blk_batch {
    int dir;
    uint64_t off;
    uint64_t end;
    struct iovec iov[BLK_IOV_MAX];
    int niov;
    struct blk_pending_req reqs[128];
    int nreqs;
};

static int blk_preadv_all(int fd, const struct iovec *iov, int niov, uint64_t off)
{
    int idx = 0;
    size_t skip = 0;
    while (idx < niov) {
        ssize_t r;
        if (skip == 0) {
            r = (niov - idx == 1) ?
                pread(fd, iov[idx].iov_base, iov[idx].iov_len, (off_t)off) :
                preadv(fd, iov + idx, niov - idx, (off_t)off);
        } else {
            r = pread(fd, (uint8_t *)iov[idx].iov_base + skip,
                iov[idx].iov_len - skip, (off_t)off);
        }
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (r == 0) {
            while (idx < niov) {
                memset((uint8_t *)iov[idx].iov_base + skip, 0, iov[idx].iov_len - skip);
                skip = 0;
                idx++;
            }
            return 0;
        }
        off += (uint64_t)r;
        size_t adv = (size_t)r;
        while (idx < niov && adv > 0) {
            size_t rem = iov[idx].iov_len - skip;
            if (adv < rem) {
                skip += adv;
                adv = 0;
            } else {
                adv -= rem;
                skip = 0;
                idx++;
            }
        }
    }
    return 0;
}

static int blk_pwritev_all(int fd, const struct iovec *iov, int niov, uint64_t off)
{
    int idx = 0;
    size_t skip = 0;
    while (idx < niov) {
        ssize_t w;
        if (skip == 0) {
            w = (niov - idx == 1) ?
                pwrite(fd, iov[idx].iov_base, iov[idx].iov_len, (off_t)off) :
                pwritev(fd, iov + idx, niov - idx, (off_t)off);
        } else {
            w = pwrite(fd, (uint8_t *)iov[idx].iov_base + skip,
                iov[idx].iov_len - skip, (off_t)off);
        }
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (w == 0)
            return -1;
        off += (uint64_t)w;
        size_t adv = (size_t)w;
        while (idx < niov && adv > 0) {
            size_t rem = iov[idx].iov_len - skip;
            if (adv < rem) {
                skip += adv;
                adv = 0;
            } else {
                adv -= rem;
                skip = 0;
                idx++;
            }
        }
    }
    return 0;
}

static uint8_t blk_exec_iov(int dir, int disk_fd, const struct iovec *iov, int niov,
    uint64_t off, uint8_t *ram, uint32_t ram_size, int *disk_dirty,
    uint64_t *io_reads, uint64_t *io_writes,
    struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts)
{
    uint8_t status = 0U;
    if (niov <= 0)
        return status;
    if (dir == 0) {
        if (disk_fd >= 0) {
            if (blk_preadv_all(disk_fd, iov, niov, off) < 0)
                status = 1U;
            (*io_reads)++;
        } else {
            for (int k = 0; k < niov; k++)
                memset(iov[k].iov_base, 0, iov[k].iov_len);
        }
        blk_sync_iov(iov, niov, ram, ram_size, ctrls, num_harts, 1);
    } else {
        blk_sync_iov(iov, niov, ram, ram_size, ctrls, num_harts, 0);
        if (disk_fd >= 0) {
            if (blk_pwritev_all(disk_fd, iov, niov, off) < 0)
                status = 1U;
            *disk_dirty = 1;
            (*io_writes)++;
        }
    }
    return status;
}

static void blk_flush_batch(struct blk_batch *bt, int disk_fd, uint8_t *ram, uint32_t ram_size,
    uint8_t *used_p, uint32_t qnum, uint16_t *used_idx, int *disk_dirty,
    uint64_t *io_reads, uint64_t *io_writes,
    struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts)
{
    if (bt->nreqs == 0)
        return;
    uint8_t status = blk_exec_iov(bt->dir, disk_fd, bt->iov, bt->niov, bt->off,
        ram, ram_size, disk_dirty, io_reads, io_writes, ctrls, num_harts);
    struct io_span st_spans[128];
    int nst = 0;
    for (int i = 0; i < bt->nreqs; i++) {
        bt->reqs[i].st_buf[0] = status;
        uint32_t off = (uint32_t)(bt->reqs[i].st_gpa - MVPU64_RAM_BASE);
        st_spans[nst].off = off;
        st_spans[nst].end = off + 1U;
        nst++;
        struct virtq_used_elem ue = { bt->reqs[i].head, bt->reqs[i].written };
        uint16_t upos = *used_idx % qnum;
        memcpy(used_p + 4 + (size_t)upos * sizeof(ue), &ue, sizeof(ue));
        (*used_idx)++;
    }
    io_sync_spans(st_spans, nst, ram, ram_size, ctrls, num_harts, 1, 0);
    bt->dir = -1;
    bt->niov = 0;
    bt->nreqs = 0;
}

void handle_virtio_blk(struct mvpu_virtio_blk_state *b, struct mvpu_plic_state *plic,
    uint8_t *ram, uint32_t ram_size, int disk_fd,
    uint64_t *io_reads, uint64_t *io_writes,
    struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts)
{
    static int disk_dirty = 0;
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

    ram_cache_sync_nodsb(desc_p, (size_t)qnum * sizeof(struct virtq_desc));
    ram_cache_sync_nodsb(avail_p, 6U + (size_t)qnum * 2U);
    ram_cache_sync_nodsb(used_p, 6U + (size_t)qnum * sizeof(struct virtq_used_elem));
    ram_cache_dsb();

    struct virtq_desc *descs = (struct virtq_desc *)desc_p;
    uint16_t avail_idx;
    memcpy(&avail_idx, avail_p + 2, 2);
    uint16_t used_idx;
    memcpy(&used_idx, used_p + 2, 2);

    struct blk_batch bt;
    bt.dir = -1;
    bt.off = 0;
    bt.end = 0;
    bt.niov = 0;
    bt.nreqs = 0;

    uint16_t n_pending = (uint16_t)(avail_idx - (uint16_t)b->last_avail_idx);
    if (n_pending > qnum)
        n_pending = (uint16_t)qnum;
    if (n_pending > 0U) {
        for (uint16_t s = 0; s < n_pending; s++) {
            uint16_t rpos = (uint16_t)(b->last_avail_idx + s) % qnum;
            uint16_t h;
            memcpy(&h, avail_p + 4 + (size_t)rpos * 2U, 2);
            if (h >= qnum)
                continue;
            struct virtq_desc d0 = descs[h];
            uint8_t *hp = gpa_ptr(ram, ram_size, d0.addr, sizeof(struct virtio_blk_req_hdr));
            if (hp && (d0.flags & VIRTQ_DESC_F_NEXT))
                ram_cache_sync_nodsb(hp, sizeof(struct virtio_blk_req_hdr));
        }
        ram_cache_dsb();
    }

    int processed = 0;
    uint16_t done_cnt = 0;
    while ((uint16_t)b->last_avail_idx != avail_idx) {
        uint16_t ring_pos = (uint16_t)b->last_avail_idx % qnum;
        uint16_t head;
        memcpy(&head, avail_p + 4 + (size_t)ring_pos * 2U, 2);
        b->last_avail_idx = (b->last_avail_idx + 1U) & 0xffffU;
        done_cnt++;
        if (head >= qnum)
            continue;

        struct virtq_desc d0 = descs[head];
        uint8_t *hdr_p = gpa_ptr(ram, ram_size, d0.addr, sizeof(struct virtio_blk_req_hdr));
        if (!hdr_p || !(d0.flags & VIRTQ_DESC_F_NEXT))
            continue;
        if (done_cnt > n_pending)
            ram_cache_sync(hdr_p, sizeof(struct virtio_blk_req_hdr));
        struct virtio_blk_req_hdr hdr;
        memcpy(&hdr, hdr_p, sizeof(hdr));

        uint64_t byte_off = hdr.sector * 512ULL;
        if (hdr.type == 0U || hdr.type == 1U) {
            struct iovec r_iov[BLK_IOV_MAX];
            int r_niov = 0;
            int direct = 0;
            uint64_t cur_off = byte_off;
            uint32_t req_bytes = 0U;
            uint8_t status = 0U;
            uint8_t *st_buf = NULL;
            uint64_t st_gpa = 0ULL;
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
                    if (d.len > 0U) {
                        st_buf = buf;
                        st_gpa = d.addr;
                    }
                    break;
                }
                if (d.len > 0U) {
                    if (r_niov > 0 &&
                        buf == (uint8_t *)r_iov[r_niov - 1].iov_base + r_iov[r_niov - 1].iov_len) {
                        r_iov[r_niov - 1].iov_len += d.len;
                    } else {
                        if (r_niov == BLK_IOV_MAX) {
                            if (!direct) {
                                blk_flush_batch(&bt, disk_fd, ram, ram_size, used_p, qnum,
                                    &used_idx, &disk_dirty, io_reads, io_writes, ctrls, num_harts);
                                direct = 1;
                            }
                            uint8_t st = blk_exec_iov((int)hdr.type, disk_fd, r_iov, r_niov,
                                cur_off, ram, ram_size, &disk_dirty, io_reads, io_writes,
                                ctrls, num_harts);
                            if (st) status = st;
                            for (int k = 0; k < r_niov; k++)
                                cur_off += r_iov[k].iov_len;
                            r_niov = 0;
                        }
                        r_iov[r_niov].iov_base = buf;
                        r_iov[r_niov].iov_len = d.len;
                        r_niov++;
                    }
                    req_bytes += d.len;
                }
                idx = d.next;
            }

            if (!direct && status == 0U && st_buf != NULL) {
                int merge0 = (bt.niov > 0 && r_niov > 0 &&
                    r_iov[0].iov_base == (uint8_t *)bt.iov[bt.niov - 1].iov_base + bt.iov[bt.niov - 1].iov_len);
                int add_iov = r_niov - merge0;
                if (bt.nreqs > 0 && (bt.dir != (int)hdr.type || byte_off != bt.end ||
                    bt.niov + add_iov > BLK_IOV_MAX || bt.nreqs >= 128)) {
                    blk_flush_batch(&bt, disk_fd, ram, ram_size, used_p, qnum,
                        &used_idx, &disk_dirty, io_reads, io_writes, ctrls, num_harts);
                    merge0 = 0;
                }
                if (bt.nreqs == 0) {
                    bt.dir = (int)hdr.type;
                    bt.off = byte_off;
                    bt.end = byte_off;
                }
                for (int k = 0; k < r_niov; k++) {
                    if (k == 0 && merge0) {
                        bt.iov[bt.niov - 1].iov_len += r_iov[0].iov_len;
                    } else {
                        bt.iov[bt.niov++] = r_iov[k];
                    }
                }
                bt.end += req_bytes;
                bt.reqs[bt.nreqs].head = head;
                bt.reqs[bt.nreqs].st_buf = st_buf;
                bt.reqs[bt.nreqs].st_gpa = st_gpa;
                bt.reqs[bt.nreqs].written = (hdr.type == 0U ? req_bytes : 0U) + 1U;
                bt.nreqs++;
                processed = 1;
                continue;
            }

            blk_flush_batch(&bt, disk_fd, ram, ram_size, used_p, qnum,
                &used_idx, &disk_dirty, io_reads, io_writes, ctrls, num_harts);
            if (r_niov > 0 && status == 0U) {
                uint8_t st = blk_exec_iov((int)hdr.type, disk_fd, r_iov, r_niov,
                    cur_off, ram, ram_size, &disk_dirty, io_reads, io_writes,
                    ctrls, num_harts);
                if (st) status = st;
            }
            uint32_t written = (hdr.type == 0U ? req_bytes : 0U);
            if (st_buf) {
                st_buf[0] = status;
                ram_cache_sync_nodsb(st_buf, 1);
                dma_inv_add(ctrls, num_harts, st_gpa, 1U, ram_size);
                written += 1U;
            }
            struct virtq_used_elem ue = { head, written };
            uint16_t upos = used_idx % qnum;
            memcpy(used_p + 4 + (size_t)upos * sizeof(ue), &ue, sizeof(ue));
            used_idx++;
            processed = 1;
            continue;
        }

        blk_flush_batch(&bt, disk_fd, ram, ram_size, used_p, qnum,
            &used_idx, &disk_dirty, io_reads, io_writes, ctrls, num_harts);

        uint8_t status = 0U;
        uint32_t written = 0U;
        if (hdr.type == 4U) { // VIRTIO_BLK_T_FLUSH
            if (disk_dirty && disk_fd >= 0) {
                if (fdatasync(disk_fd) < 0)
                    status = 1U;
                else
                    disk_dirty = 0;
            }
        }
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
                if (d.len > 0U) {
                    buf[0] = status;
                    ram_cache_sync_nodsb(buf, 1);
                    dma_inv_add(ctrls, num_harts, d.addr, 1U, ram_size);
                    written += 1U;
                }
                break;
            }
            if (hdr.type == 8U) { // VIRTIO_BLK_T_GET_ID
                const char *id = "mvpu25-f2fs-vda";
                size_t cp = strlen(id);
                if (cp > d.len) cp = d.len;
                memset(buf, 0, d.len);
                memcpy(buf, id, cp);
                ram_cache_sync_nodsb(buf, d.len);
                dma_inv_add(ctrls, num_harts, d.addr, d.len, ram_size);
                written += d.len;
            } else if (hdr.type != 4U) {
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

    blk_flush_batch(&bt, disk_fd, ram, ram_size, used_p, qnum,
        &used_idx, &disk_dirty, io_reads, io_writes, ctrls, num_harts);

    if (processed) {
        memcpy(used_p + 2, &used_idx, 2);
        uint32_t used_sz = 6U + qnum * (uint32_t)sizeof(struct virtq_used_elem);
        ram_cache_sync(used_p, used_sz);
        dma_inv_add(ctrls, num_harts, used_gpa, used_sz, ram_size);
        b->interrupt_status |= 1U;
        plic->pending |= (1U << 1);
    }
}

int tap_open(const char *ifname)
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

void handle_virtio_net_tx(struct mvpu_virtio_net_state *n, struct mvpu_plic_state *plic,
    uint8_t *ram, uint32_t ram_size, int tap_fd, uint64_t *net_tx,
    struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts)
{
    struct mvpu_virtio_vq *q = &n->q[1];
    n->notify_mask &= ~2U;
    if (!q->ready || q->num == 0U || q->num > 128U)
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

    ram_cache_sync_nodsb(desc_p, (size_t)qnum * sizeof(struct virtq_desc));
    ram_cache_sync_nodsb(avail_p, 6U + (size_t)qnum * 2U);
    ram_cache_sync_nodsb(used_p, 6U + (size_t)qnum * sizeof(struct virtq_used_elem));
    ram_cache_dsb();

    struct virtq_desc *descs = (struct virtq_desc *)desc_p;
    uint16_t avail_idx, used_idx;
    memcpy(&avail_idx, avail_p + 2, 2);
    memcpy(&used_idx, used_p + 2, 2);

    uint16_t n_pending = (uint16_t)(avail_idx - (uint16_t)q->last_avail_idx);
    if (n_pending > qnum)
        n_pending = (uint16_t)qnum;
    if (n_pending > 0U) {
        for (uint16_t s = 0; s < n_pending; s++) {
            uint16_t rpos = (uint16_t)(q->last_avail_idx + s) % qnum;
            uint16_t h;
            memcpy(&h, avail_p + 4 + (size_t)rpos * 2U, 2);
            uint16_t idx = h;
            int guard = 0;
            while (idx < qnum && guard++ < 64) {
                struct virtq_desc d = descs[idx];
                uint8_t *buf = gpa_ptr(ram, ram_size, d.addr, d.len);
                if (buf && d.len > 0U)
                    ram_cache_sync_nodsb(buf, d.len);
                if (!(d.flags & VIRTQ_DESC_F_NEXT))
                    break;
                idx = d.next;
            }
        }
        ram_cache_dsb();
    }

    int processed = 0;
    uint16_t done_cnt = 0;
    while ((uint16_t)q->last_avail_idx != avail_idx) {
        uint16_t rpos = (uint16_t)q->last_avail_idx % qnum;
        uint16_t head;
        memcpy(&head, avail_p + 4 + (size_t)rpos * 2U, 2);
        q->last_avail_idx = (q->last_avail_idx + 1U) & 0xffffU;
        done_cnt++;
        if (head >= qnum)
            continue;

        struct iovec iov[64];
        int niov = 0;
        size_t skip = 12U;
        size_t payload = 0;
        uint16_t idx = head;
        int guard = 0;
        while (idx < qnum && guard++ < 64) {
            struct virtq_desc d = descs[idx];
            uint8_t *buf = gpa_ptr(ram, ram_size, d.addr, d.len);
            if (buf && d.len > 0U) {
                if (done_cnt > n_pending)
                    ram_cache_sync(buf, d.len);
                if (skip >= d.len) {
                    skip -= d.len;
                } else {
                    uint8_t *p = buf + skip;
                    size_t len = d.len - skip;
                    skip = 0U;
                    if (niov > 0 && p == (uint8_t *)iov[niov - 1].iov_base + iov[niov - 1].iov_len) {
                        iov[niov - 1].iov_len += len;
                    } else if (niov < 64) {
                        iov[niov].iov_base = p;
                        iov[niov].iov_len = len;
                        niov++;
                    }
                    payload += len;
                }
            }
            if (!(d.flags & VIRTQ_DESC_F_NEXT))
                break;
            idx = d.next;
        }

        if (tap_fd >= 0 && payload > 0U && niov > 0) {
            ssize_t w = (niov == 1) ?
                write(tap_fd, iov[0].iov_base, iov[0].iov_len) :
                writev(tap_fd, iov, niov);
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
        size_t ulen = 6U + (size_t)qnum * sizeof(struct virtq_used_elem);
        memcpy(used_p + 2, &used_idx, 2);
        ram_cache_sync(used_p, ulen);
        dma_inv_add(ctrls, num_harts, used_gpa, (uint32_t)ulen, ram_size);
        n->interrupt_status |= 1U;
        plic->pending |= (1U << 2);
    }
}

int handle_virtio_net_rx(struct mvpu_virtio_net_state *n, struct mvpu_plic_state *plic,
    uint8_t *ram, uint32_t ram_size, int tap_fd, uint64_t *net_rx,
    struct mvpu_rv64_ctrl **ctrls, uint32_t num_harts)
{
    if (tap_fd < 0)
        return 0;
    struct mvpu_virtio_vq *q = &n->q[0];
    n->notify_mask &= ~1U;
    if (!q->ready || q->num == 0U || q->num > 128U)
        return 0;

    uint32_t qnum = q->num;
    uint64_t desc_gpa = ((uint64_t)q->desc_hi << 32) | q->desc_lo;
    uint64_t avail_gpa = ((uint64_t)q->avail_hi << 32) | q->avail_lo;
    uint64_t used_gpa = ((uint64_t)q->used_hi << 32) | q->used_lo;

    uint8_t *desc_p = gpa_ptr(ram, ram_size, desc_gpa, (uint64_t)qnum * sizeof(struct virtq_desc));
    uint8_t *avail_p = gpa_ptr(ram, ram_size, avail_gpa, 6U + (uint64_t)qnum * 2U);
    uint8_t *used_p = gpa_ptr(ram, ram_size, used_gpa, 6U + (uint64_t)qnum * sizeof(struct virtq_used_elem));
    if (!desc_p || !avail_p || !used_p)
        return 0;

    ram_cache_sync_nodsb(desc_p, (size_t)qnum * sizeof(struct virtq_desc));
    ram_cache_sync_nodsb(avail_p, 6U + (size_t)qnum * 2U);
    ram_cache_sync_nodsb(used_p, 6U + (size_t)qnum * sizeof(struct virtq_used_elem));
    ram_cache_dsb();

    struct virtq_desc *descs = (struct virtq_desc *)desc_p;
    uint16_t avail_idx, used_idx;
    memcpy(&avail_idx, avail_p + 2, 2);
    memcpy(&used_idx, used_p + 2, 2);
    if ((uint16_t)q->last_avail_idx == avail_idx)
        return -1;

    int processed = 0;
    struct io_span rx_spans[256];
    int nrx_spans = 0;
    uint8_t frame[2048];
    while ((uint16_t)q->last_avail_idx != avail_idx && processed < (int)qnum) {
        uint16_t rpos = (uint16_t)q->last_avail_idx % qnum;
        uint16_t head;
        memcpy(&head, avail_p + 4 + (size_t)rpos * 2U, 2);
        if (head >= qnum) {
            q->last_avail_idx = (q->last_avail_idx + 1U) & 0xffffU;
            continue;
        }

        struct virtq_desc d0 = descs[head];
        uint8_t *b0 = gpa_ptr(ram, ram_size, d0.addr, d0.len);
        size_t off = 0;

        if (b0 && !(d0.flags & VIRTQ_DESC_F_NEXT) && d0.len >= 1536U) {
            ssize_t r = read(tap_fd, b0 + 12U, d0.len - 12U);
            if (r <= 0)
                break;
            memset(b0, 0, 12U);
            off = (size_t)r + 12U;
            if (nrx_spans >= 256) {
                io_sync_spans(rx_spans, nrx_spans, ram, ram_size, ctrls, num_harts, 1, 0);
                nrx_spans = 0;
            }
            rx_spans[nrx_spans].off = (uint32_t)(d0.addr - MVPU64_RAM_BASE);
            rx_spans[nrx_spans].end = rx_spans[nrx_spans].off + (uint32_t)off;
            nrx_spans++;
            q->last_avail_idx = (q->last_avail_idx + 1U) & 0xffffU;
        } else if (b0 && d0.len == 12U && (d0.flags & VIRTQ_DESC_F_NEXT) && d0.next < qnum) {
            struct virtq_desc d1 = descs[d0.next];
            uint8_t *b1 = gpa_ptr(ram, ram_size, d1.addr, d1.len);
            if (b1 && !(d1.flags & VIRTQ_DESC_F_NEXT) && d1.len >= 1514U) {
                ssize_t r = read(tap_fd, b1, d1.len);
                if (r <= 0)
                    break;
                memset(b0, 0, 12U);
                off = (size_t)r + 12U;
                if (nrx_spans >= 255) {
                    io_sync_spans(rx_spans, nrx_spans, ram, ram_size, ctrls, num_harts, 1, 0);
                    nrx_spans = 0;
                }
                rx_spans[nrx_spans].off = (uint32_t)(d0.addr - MVPU64_RAM_BASE);
                rx_spans[nrx_spans].end = rx_spans[nrx_spans].off + 12U;
                nrx_spans++;
                rx_spans[nrx_spans].off = (uint32_t)(d1.addr - MVPU64_RAM_BASE);
                rx_spans[nrx_spans].end = rx_spans[nrx_spans].off + (uint32_t)r;
                nrx_spans++;
                q->last_avail_idx = (q->last_avail_idx + 1U) & 0xffffU;
            } else {
                goto rx_slow;
            }
        } else {
rx_slow:;
            ssize_t r = read(tap_fd, frame + 12U, sizeof(frame) - 12U);
            if (r <= 0)
                break;
            memset(frame, 0, 12U);
            size_t total = (size_t)r + 12U;
            q->last_avail_idx = (q->last_avail_idx + 1U) & 0xffffU;
            uint16_t idx = head;
            int guard = 0;
            while (idx < qnum && off < total && guard++ < 64) {
                struct virtq_desc d = descs[idx];
                uint8_t *buf = gpa_ptr(ram, ram_size, d.addr, d.len);
                if (buf) {
                    size_t cp = total - off;
                    if (cp > d.len) cp = d.len;
                    memcpy(buf, frame + off, cp);
                    if (nrx_spans >= 256) {
                        io_sync_spans(rx_spans, nrx_spans, ram, ram_size, ctrls, num_harts, 1, 0);
                        nrx_spans = 0;
                    }
                    rx_spans[nrx_spans].off = (uint32_t)(d.addr - MVPU64_RAM_BASE);
                    rx_spans[nrx_spans].end = rx_spans[nrx_spans].off + (uint32_t)cp;
                    nrx_spans++;
                    off += cp;
                }
                if (!(d.flags & VIRTQ_DESC_F_NEXT))
                    break;
                idx = d.next;
            }
        }

        struct virtq_used_elem ue = { head, (uint32_t)off };
        uint16_t upos = used_idx % qnum;
        memcpy(used_p + 4 + (size_t)upos * sizeof(ue), &ue, sizeof(ue));
        used_idx++;
        (*net_rx)++;
        processed++;
    }

    if (processed) {
        io_sync_spans(rx_spans, nrx_spans, ram, ram_size, ctrls, num_harts, 1, 0);
        size_t ulen = 6U + (size_t)qnum * sizeof(struct virtq_used_elem);
        memcpy(used_p + 2, &used_idx, 2);
        ram_cache_sync(used_p, ulen);
        dma_inv_add(ctrls, num_harts, used_gpa, (uint32_t)ulen, ram_size);
        n->interrupt_status |= 1U;
        plic->pending |= (1U << 2);
    }
    return processed;
}

void handle_mdla(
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

void drain_tx(struct mvpu_rv64_ctrl *ctrl, const char *stop_str, int *hit_stop)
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
        ctrl_srv_push_tx(out, n);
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

void feed_rx(struct mvpu_rv64_ctrl *ctrl, const char *auto_cmd, size_t *auto_pos)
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

static int host_exec_fp(struct mvpu_rv64_cpu *c, uint32_t ir)
{
    uint32_t op = ir & 0x7fU;
    uint32_t rd = (ir >> 7) & 0x1fU;
    uint32_t f3 = (ir >> 12) & 7U;
    uint32_t rs1 = (ir >> 15) & 0x1fU;
    uint32_t rs2 = (ir >> 20) & 0x1fU;
    uint32_t rs3 = (ir >> 27) & 0x1fU;
    uint32_t fmt = (ir >> 25) & 3U;

    if (op == 0x43U || op == 0x47U || op == 0x4bU || op == 0x4fU) {
        uint64_t a = fmt ? c->f[rs1] : f32_to_f64(F32_UNBOX(c->f[rs1]));
        uint64_t b = fmt ? c->f[rs2] : f32_to_f64(F32_UNBOX(c->f[rs2]));
        uint64_t d = fmt ? c->f[rs3] : f32_to_f64(F32_UNBOX(c->f[rs3]));
        uint64_t p = f64_mul(a, b);
        if (op == 0x4bU || op == 0x4fU) p ^= (1ULL << 63);
        if (op == 0x47U || op == 0x4bU) d ^= (1ULL << 63);
        uint64_t r = f64_add(p, d);
        c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r));
        return 0;
    }
    if (op != 0x53U)
        return 2;

    uint32_t f5 = ir >> 27;
    uint64_t a = fmt ? c->f[rs1] : f32_to_f64(F32_UNBOX(c->f[rs1]));
    uint64_t b = fmt ? c->f[rs2] : f32_to_f64(F32_UNBOX(c->f[rs2]));

    switch (f5) {
    case 0x00: { uint64_t r = f64_add(a, b); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x01: { uint64_t r = f64_sub(a, b); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x02: { uint64_t r = f64_mul(a, b); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x03: { uint64_t r = f64_div(a, b); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x0b: { uint64_t r = f64_sqrt(a); c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r)); break; }
    case 0x04:
        if (fmt == 0U) {
            uint32_t u1 = F32_UNBOX(c->f[rs1]), u2 = F32_UNBOX(c->f[rs2]);
            uint32_t s = (f3 == 0U) ? (u2 & 0x80000000U) : ((f3 == 1U) ? ((~u2) & 0x80000000U) : ((u1 ^ u2) & 0x80000000U));
            c->f[rd] = F32_BOX((u1 & 0x7fffffffU) | s);
        } else {
            uint64_t u1 = c->f[rs1], u2 = c->f[rs2];
            uint64_t s = (f3 == 0U) ? (u2 & (1ULL << 63)) : ((f3 == 1U) ? ((~u2) & (1ULL << 63)) : ((u1 ^ u2) & (1ULL << 63)));
            c->f[rd] = (u1 & 0x7fffffffffffffffULL) | s;
        }
        break;
    case 0x05: {
        int an = f64_is_nan(a), bn = f64_is_nan(b);
        uint64_t r;
        if (an && bn) r = F64_QNAN;
        else if (an) r = b;
        else if (bn) r = a;
        else if (f64_cmp_eq(a, b)) r = (f3 == 0U) ? (a | b) : (a & b);
        else r = (f3 == 0U) ? (f64_cmp_lt(a, b) ? a : b) : (f64_cmp_lt(b, a) ? a : b);
        c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r));
        break;
    }
    case 0x08:
        if (fmt == 0U) c->f[rd] = F32_BOX(f64_to_f32(c->f[rs1]));
        else c->f[rd] = f32_to_f64(F32_UNBOX(c->f[rs1]));
        break;
    case 0x14: {
        uint64_t r = 0ULL;
        if (f3 == 2U) r = f64_cmp_eq(a, b) ? 1ULL : 0ULL;
        else if (f3 == 1U) r = f64_cmp_lt(a, b) ? 1ULL : 0ULL;
        else if (f3 == 0U) r = (f64_cmp_lt(a, b) || f64_cmp_eq(a, b)) ? 1ULL : 0ULL;
        if (rd) c->x[rd] = r;
        break;
    }
    case 0x18: {
        int is_u = (rs2 & 1U) != 0U;
        int is_32 = (rs2 < 2U);
        int64_t r = f64_to_i64(a, is_u, is_32);
        if (rd) c->x[rd] = (uint64_t)r;
        break;
    }
    case 0x1a: {
        uint64_t r;
        if (rs2 == 0U) r = i64_to_f64((int64_t)(int32_t)c->x[rs1]);
        else if (rs2 == 1U) r = u64_to_f64((uint64_t)(uint32_t)c->x[rs1]);
        else if (rs2 == 2U) r = i64_to_f64((int64_t)c->x[rs1]);
        else r = u64_to_f64(c->x[rs1]);
        c->f[rd] = fmt ? r : F32_BOX(f64_to_f32(r));
        break;
    }
    case 0x1c:
        if (f3 == 0U) {
            if (rd) c->x[rd] = fmt ? c->f[rs1] : (uint64_t)(int64_t)(int32_t)c->f[rs1];
        } else if (f3 == 1U) {
            if (rd) c->x[rd] = f64_class(a);
        }
        break;
    case 0x1e:
        c->f[rd] = fmt ? c->x[rs1] : F32_BOX((uint32_t)c->x[rs1]);
        break;
    default:
        return 2;
    }
    return 0;
}

void host_handle_cold_insn(struct mvpu_rv64_ctrl *ch)
{
    struct mvpu_rv64_cpu *c = &ch->cpu;
    uint32_t ir = (uint32_t)ch->sbi_req_a0;
    uint32_t ilen = (uint32_t)ch->sbi_req_a1;
    int err = host_exec_fp(c, ir);
    if (!err) {
        c->pc += ilen;
        c->cycle++;
    } else {
        c->sepc = c->pc;
        c->scause = (uint64_t)err;
        c->stval = ir;
        uint64_t st = c->sstatus;
        uint64_t sie = (st >> 1) & 1ULL;
        st = (st & ~((1ULL << 1) | (1ULL << 5) | (1ULL << 8))) | (sie << 5) | ((uint64_t)(c->priv & 1U) << 8);
        c->sstatus = st;
        c->priv = 1U;
        c->pc = c->stvec & ~3ULL;
    }
    ch->exit_code = MVPU64_EXIT_BUDGET;
}

