#include "mvpu_arch_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#ifdef HOST_SIM
#include <pthread.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef HOST_JIT_SIM
struct mvpu_jit_state g_host_jit;
#endif

uint64_t now_us(void)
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


#ifdef HOST_SIM
struct host_smp_step_arg {
    struct mvpu_rv64_ctrl *ctrl;
    uint8_t *ram;
    struct mvpu_smp_shared *smp;
};
static void *host_smp_step_fn(void *p)
{
    struct host_smp_step_arg *a = (struct host_smp_step_arg *)p;
    mvpu_rv64_run_slice_host_smp(a->ctrl, a->ram, a->smp);
    return NULL;
}
#endif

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
    const char *ctrl_token = NULL;
    const char *stop_str = NULL;
    const char *auto_cmd = NULL;
    uint16_t ctrl_port = 0U;
    uint32_t ram_mb = 256U;
    uint32_t budget = 500000U;
    int user_budget = 0;
    uint32_t batch = 16384U;
    uint32_t use_cache = 1U;
    uint32_t use_jit = 1U;
    uint32_t use_vlm_l2 = 0U;
    uint32_t use_mdla = 1U;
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
        else if (!strcmp(argv[i], "--ctrl-port") && i + 1 < argc) ctrl_port = (uint16_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--ctrl-token") && i + 1 < argc) ctrl_token = argv[++i];
        else if (!strcmp(argv[i], "--daemon")) daemon_mode = 1;
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) ram_mb = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) { budget = (uint32_t)strtoul(argv[++i], NULL, 0); user_budget = 1; }
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) max_slices = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--smp") && i + 1 < argc) num_harts = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--vlm-l2")) use_vlm_l2 = 1U;
        else if (!strcmp(argv[i], "--no-cache")) use_cache = 0U;
        else if (!strcmp(argv[i], "--no-jit")) use_jit = 0U;
        else if (!strcmp(argv[i], "--no-mdla")) use_mdla = 0U;
        else if (!strcmp(argv[i], "--demo")) demo_mode = 1;
        else if (!strcmp(argv[i], "--test-mdla")) test_mdla = 1;
        else if (!strcmp(argv[i], "--stop-on") && i + 1 < argc) stop_str = argv[++i];
        else if (!strcmp(argv[i], "--cmd") && i + 1 < argc) auto_cmd = argv[++i];
        else {
            fprintf(stderr, "usage: %s -f <Image-rv64> -b <dtb> -d <disk.f2fs> [--smp 1|2] [--vlm-l2] [--no-mdla] [--ctrl-port <port> --ctrl-token <tok>] [--daemon --sock <path>] [--attach <path>] [--demo]\n", argv[0]);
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
        if (!sock_path && !ctrl_port)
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
    if (ctrl_port) {
        if (!ctrl_token || !ctrl_token[0]) {
            fprintf(stderr, "--ctrl-port requires --ctrl-token\n");
            return 1;
        }
        if (ctrl_srv_init(ctrl_port, ctrl_token) < 0) {
            fprintf(stderr, "failed to listen on 127.0.0.1:%u: %s\n", ctrl_port, strerror(errno));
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
    static const uint8_t sig_strncmp[] = {
        0x13, 0x00, 0x00, 0x00, 0x81, 0x43, 0x63, 0x0d,
        0x76, 0x00, 0x83, 0x42, 0x05, 0x00, 0x03, 0xc3
    };
    static const uint8_t sig_strnlen[] = {
        0x13, 0x00, 0x00, 0x00, 0x13, 0x03, 0xf5, 0xff,
        0xb3, 0x03, 0xb5, 0x00, 0x05, 0x03, 0x63, 0x06
    };
    uint32_t memset_pc = find_kernel_sig(img, img_len, sig_memset, sizeof(sig_memset));
    uint32_t memcpy_pc = find_kernel_sig(img, img_len, sig_memcpy, sizeof(sig_memcpy));
    uint32_t strlen_pc = find_kernel_sig(img, img_len, sig_strlen, sizeof(sig_strlen));
    uint32_t memmove_pc = find_kernel_sig(img, img_len, sig_memmove, sizeof(sig_memmove));
    uint32_t copy_user_pc = find_copy_user_sig(img, img_len);
    uint32_t clear_user_pc = find_kernel_sig(img, img_len, sig_clear_user, sizeof(sig_clear_user));
    uint32_t strcmp_pc = find_kernel_sig(img, img_len, sig_strcmp, sizeof(sig_strcmp));
    uint32_t strncmp_pc = find_kernel_sig(img, img_len, sig_strncmp, sizeof(sig_strncmp));
    uint32_t strnlen_pc = find_kernel_sig(img, img_len, sig_strnlen, sizeof(sig_strnlen));
    fprintf(stderr, "fast_mem: memset=0x%08x memcpy=0x%08x memmove=0x%08x strlen=0x%08x strcmp=0x%08x strncmp=0x%08x strnlen=0x%08x copy_u=0x%08x clear_u=0x%08x\n",
        memset_pc, memcpy_pc, memmove_pc, strlen_pc, strcmp_pc, strncmp_pc, strnlen_pc, copy_user_pc, clear_user_pc);
    uint32_t memcmp_pc, memchr_pc;
    find_mem_search_pcs(img, img_len, &memcmp_pc, &memchr_pc);
    fprintf(stderr, "fast_mem: memcmp=0x%08x memchr=0x%08x page_clear=memset page_copy=memcpy\n",
        memcmp_pc, memchr_pc);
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
#if !defined(HOST_SIM) || defined(HOST_JIT_SIM)
    uint32_t fmem_list[] = {
        memset_pc, memcpy_pc, strlen_pc, memmove_pc, copy_user_pc,
        clear_user_pc, strcmp_pc, strncmp_pc, strnlen_pc, memcmp_pc, memchr_pc
    };
#endif
#ifndef HOST_SIM
    mr.jit.text_hi = ktext_hi;
    memcpy(mr.jit.fmem_pcs, fmem_list, sizeof(fmem_list));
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
#ifndef HOST_SIM
        ch->jit_miss_iova = (uint32_t)mr.m_jmiss.iova;
        ch->jit_pool_iova = (uint32_t)mr.m_jpool.iova;
#endif
        ch->memset_pc = memset_pc;
        ch->memcpy_pc = memcpy_pc;
        ch->strlen_pc = strlen_pc;
        ch->memmove_pc = memmove_pc;
        ch->copy_user_pc = copy_user_pc;
        ch->clear_user_pc = clear_user_pc;
        ch->strcmp_pc = strcmp_pc;
        ch->strncmp_pc = strncmp_pc;
        ch->strnlen_pc = strnlen_pc;
        ch->memcmp_pc = memcmp_pc;
        ch->memchr_pc = memchr_pc;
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
    if (g_listen_fd < 0 && !ctrl_port && !demo_mode && !auto_cmd)
        setup_term_raw();

#ifdef HOST_JIT_SIM
    mvpu_jit_init(&g_host_jit, 0x80001000U, ktext_hi);
    memcpy(g_host_jit.fmem_pcs, fmem_list, sizeof(fmem_list));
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
    uint64_t jit_decay_instrs = 0;
    uint32_t jit_stvec_seeded = 0U;
    uint32_t jit_wf_streak = 0U;
#endif
    int prev_jit_compiled = 0;
    uint64_t io_reads = 0, io_writes = 0, mdla_calls = 0;
    uint32_t mdla_last_us = 0U;
    uint64_t net_tx = 0, net_rx = 0;
    uint32_t slices = 0, core_mask = 0, win_cores = 0, solo_slices = 0;
    uint64_t t_stats = t_boot;
    uint64_t prev_st_instrs = 0, prev_st_ip_us = 0;
    int ctrl_poweroff = 0;
    static const char poweroff_cmd[] = "\nsync; poweroff -f\n";
    size_t poweroff_pos = 0;
    int hit_stop = 0;
    int up_l2_dirty = 0;
    int rx_wait_kick = 0;
    int prev_all_wfi = 0;
    size_t auto_pos = 0;
    if (demo_mode) {
        stop_str = "[root@arch-mvpu ";
        auto_cmd = "cat /etc/os-release\nuname -a\nnproc\nmount | head -n 4\npacman --version | head -n 2\n/root/mdla_test\n"
            "if [ -x /root/bench_mips ]; then /root/bench_mips; fi\n"
            "echo mvpu-f2fs-ok > /root/persist_check.txt && sync && cat /root/persist_check.txt\n"
            "poweroff -f\n";
    }
    int cmd_armed = (auto_cmd != NULL && stop_str == NULL);
    uint32_t prev_up_done = 0U;
    int prev_warm_full = 0;

    while (!g_stop) {
        if (max_slices && slices >= max_slices)
            break;

        uint64_t t_now = now_us();
        uint64_t dt = t_now - t_prev;
        if (dt == 0) dt = 100U;
        if (dt > 50000U) dt = 50000U;
        t_prev = t_now;
        if (smp_mode && prev_all_wfi)
            smp_vtime_us += dt;
        uint32_t up_dt = (uint32_t)dt;
        if (!smp_mode && !prev_all_wfi) {
            up_dt = (prev_up_done / 200U) ? (prev_up_done / 200U) : 50U;
            if (up_dt > 2500U) up_dt = 2500U;
        }
        prev_all_wfi = 0;

        uint32_t eff_budget = budget;
        int cold_phase = (use_jit && (slices < 16U || (!smp_mode && prev_jit_compiled >= 4)));
        if (!user_budget && !smp_mode) {
            eff_budget = cold_phase ? 250000U : (prev_warm_full ? 500000U : 1000000U);
        } else if (cold_phase && budget > 250000U) {
            eff_budget = 250000U;
        }
        for (uint32_t h = 0; h < num_harts; h++) {
            ctrls[h]->elapsed_us = smp_mode ? 0U : up_dt;
            ctrls[h]->bench_wall_us = t_now - t_boot;
            ctrls[h]->pad0 = slices + 1U;
            ctrls[h]->step_budget = eff_budget;
            ctrls[h]->vlm_l2_flags &= ~(8U | 16U);
        }
        struct mvpu_virtio_net_state *vnet_p = smp_mode ? &smp->vnet : &ctrl->vnet;
        struct mvpu_virtio_blk_state *vblk_p = smp_mode ? &smp->vblk : &ctrl->vblk;
        struct mvpu_mdla_mmio_state *mdla_p = smp_mode ? &smp->mdla : &ctrl->mdla;
        struct mvpu_plic_state *plic_p = smp_mode ? &smp->plic : &ctrl->plic;

        if (!vnet_p->q[0].ready || (vnet_p->notify_mask & 1U))
            rx_wait_kick = 0;
        if (tap_fd >= 0 && vnet_p->q[0].ready && !rx_wait_kick) {
            struct pollfd pfd = { .fd = tap_fd, .events = POLLIN };
            if (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN)) {
                if (smp_mode) {
                    int rx_dirty = 0;
                    for (uint32_t h = 0; h < num_harts; h++) {
                        if (ctrls[h]->vlm_l2_flags & 128U)
                            rx_dirty = 1;
                    }
                    if (rx_dirty) {
                        for (uint32_t h = 0; h < num_harts; h++) {
                            if (ctrls[h]->vlm_l2_flags & 128U)
                                ctrls[h]->vlm_l2_flags = (ctrls[h]->vlm_l2_flags & ~(8U | 16U)) | 256U;
                            else
                                ctrls[h]->vlm_l2_flags = (ctrls[h]->vlm_l2_flags & ~8U) | 16U;
                        }
                        uint32_t fl_us = 0, fl_cores = 0;
#ifndef HOST_SIM
                        mvpu_runner_step(&mr, &fl_us, &fl_cores);
#else
                        for (uint32_t h = 0; h < num_harts; h++)
                            mvpu_rv64_run_slice_host_smp(ctrls[h], ram, smp);
                        (void)fl_cores;
#endif
                        tot_ip_us += fl_us;
                        for (uint32_t h = 0; h < num_harts; h++) {
                            tot_wbs += ctrls[h]->cache_writebacks;
                            ctrls[h]->vlm_l2_flags &= ~(16U | 256U);
                        }
                    }
                } else if (use_vlm_l2 && up_l2_dirty) {
                    ctrl->vlm_l2_flags |= 256U;
                    uint32_t fl_us = 0, fl_cores = 0;
#ifndef HOST_SIM
                    mvpu_runner_step(&mr, &fl_us, &fl_cores);
#else
                    mvpu_rv64_run_slice_host_smp(ctrl, ram, NULL);
                    (void)fl_cores;
#endif
                    tot_ip_us += fl_us;
                    tot_wbs += ctrl->cache_writebacks;
                    ctrl->vlm_l2_flags &= ~256U;
                    up_l2_dirty = 0;
                }
                if (handle_virtio_net_rx(vnet_p, plic_p, ram, ram_size, tap_fd, &net_rx, ctrls, num_harts) < 0)
                    rx_wait_kick = 1;
            }
        }

        if (cmd_armed)
            feed_rx(ctrl, auto_cmd, &auto_pos);
        else if (!auto_cmd && !demo_mode)
            feed_rx(ctrl, NULL, &auto_pos);
        if (ctrl_port) {
            ctrl_srv_poll(ctrl, &ctrl_poweroff);
            if (ctrl_poweroff && poweroff_cmd[poweroff_pos]) {
                while (poweroff_cmd[poweroff_pos]) {
                    uint32_t next = (ctrl->rx_head + 1U) & MVPU64_RX_MASK;
                    if (next == ctrl->rx_tail)
                        break;
                    ctrl->rx_buf[ctrl->rx_head] = (uint8_t)poweroff_cmd[poweroff_pos++];
                    ctrl->rx_head = next;
                }
            }
            if (t_now - t_stats >= 1000000ULL) {
                uint64_t d_instrs = tot_instrs - prev_st_instrs;
                uint64_t d_ip = tot_ip_us - prev_st_ip_us;
                prev_st_instrs = tot_instrs;
                prev_st_ip_us = tot_ip_us;
                t_stats = t_now;
                if (ctrl_srv_has_stats()) {
                    struct rusage ru;
                    double hcpu = 0.0;
                    if (getrusage(RUSAGE_SELF, &ru) == 0) {
                        hcpu = (double)ru.ru_utime.tv_sec + (double)ru.ru_utime.tv_usec / 1e6 +
                            (double)ru.ru_stime.tv_sec + (double)ru.ru_stime.tv_usec / 1e6;
                    }
                    double ws = (double)(t_now - t_boot) / 1e6;
                    double ns = (double)tot_ip_us / 1e6;
                    double mips_inst = (d_ip > 0ULL && d_instrs > 0ULL) ? ((double)d_instrs / (double)d_ip) : 0.0;
                    double mips_avg = (tot_ip_us > 0ULL) ? ((double)tot_instrs / (double)tot_ip_us) : 0.0;
                    double jit_pct = tot_instrs ? (100.0 * (double)tot_jit_instrs / (double)tot_instrs) : 0.0;
                    double l1_pct = (tot_hits + tot_misses) ? (100.0 * (double)tot_hits / (double)(tot_hits + tot_misses)) : 0.0;
                    double l2_pct = (tot_l2_hits + tot_l2_misses) ? (100.0 * (double)tot_l2_hits / (double)(tot_l2_hits + tot_l2_misses)) : 0.0;
                    double tlb_pct = (tot_tlb_hits + tot_tlb_misses) ? (100.0 * (double)tot_tlb_hits / (double)(tot_tlb_hits + tot_tlb_misses)) : 0.0;
                    uint32_t jb = 0U, jc = 0U, jwf = 0U;
#ifndef HOST_SIM
                    jb = mr.jit.blocks;
                    jc = mr.jit.code_len;
                    jwf = mr.jit.warm_full_slices;
#elif defined(HOST_JIT_SIM)
                    jb = g_host_jit.blocks;
                    jc = g_host_jit.code_len;
                    jwf = g_host_jit.warm_full_slices;
#endif
                    char jbuf[768];
                    int jn = snprintf(jbuf, sizeof(jbuf),
                        "{\"ts\":%" PRId64 ",\"state\":\"%s\",\"smp\":%u,\"ram_mb\":%u,\"vlm_l2\":%u,\"jit\":%u,\"mdla_en\":%u,"
                        "\"wall_s\":%.2f,\"npu_ip_s\":%.2f,\"host_cpu_s\":%.2f,\"slices\":%u,\"solo\":%u,\"cores\":%u,"
                        "\"mips_inst\":%.2f,\"mips_avg\":%.2f,\"jit_pct\":%.1f,\"jit_blocks\":%u,\"jit_code_b\":%u,"
                        "\"jit_hits\":%" PRIu64 ",\"jit_wf\":%u,\"l1_pct\":%.2f,\"l2_pct\":%.1f,\"tlb_pct\":%.2f,"
                        "\"wb\":%" PRIu64 ",\"fmem\":%" PRIu64 ",\"blk_r\":%" PRIu64 ",\"blk_w\":%" PRIu64 ","
                        "\"net_tx\":%" PRIu64 ",\"net_rx\":%" PRIu64 ",\"mdla_calls\":%" PRIu64 ",\"mdla_last_us\":%u}\n",
                        (int64_t)time(NULL), ctrl_poweroff ? "stopping" : "running", num_harts, ram_mb,
                        use_vlm_l2 ? 1U : 0U, use_jit ? 1U : 0U, use_mdla ? 1U : 0U,
                        ws, ns, hcpu, slices, solo_slices, win_cores,
                        mips_inst, mips_avg, jit_pct, jb, jc, tot_jit_hits, jwf,
                        l1_pct, l2_pct, tlb_pct, tot_wbs, tot_fmem, io_reads, io_writes,
                        net_tx, net_rx, mdla_calls, mdla_last_us);
                    if (jn > 0 && (size_t)jn < sizeof(jbuf))
                        ctrl_srv_emit_stats(jbuf, (size_t)jn);
                }
                win_cores = 0U;
            }
        }

        if (smp_mode) {
            smp->timer_us = smp_vtime_us;
            int park0 = hart_is_parked(0U, ctrls[0], smp, smp->timer_us);
            int park1 = hart_is_parked(1U, ctrls[1], smp, smp->timer_us);
            int p0 = park0 && !(ctrls[0]->vlm_l2_flags & 128U);
            int p1 = park1 && !(ctrls[1]->vlm_l2_flags & 128U);
            if (park0 && park1 && !(smp->uart.ier & 2U) && !max_slices)
                goto wait_wfi;
            int cold_solo = (use_jit && (slices < 12U || prev_jit_compiled >= 8));
            uint32_t solo_budget = cold_solo ? 400000U :
                ((budget < 1000000U) ? 1000000U : budget);
            if (!p0 && !p1) {
                int need_solo_fl = 0;
                if (!park0 && !park1) {
                    for (uint32_t h = 0; h < num_harts; h++) {
                        if (ctrls[h]->vlm_l2_flags & 512U) {
                            uint32_t other = h ^ 1U;
                            if (ctrls[other]->vlm_l2_flags & 128U) {
                                need_solo_fl = 1;
                            } else {
                                ctrls[other]->vlm_l2_flags |= 64U;
                                ctrls[h]->vlm_l2_flags &= ~512U;
                            }
                        }
                    }
                } else {
                    for (uint32_t h = 0; h < num_harts; h++) {
                        if (ctrls[h]->vlm_l2_flags & 512U) {
                            if (ctrls[h]->vlm_l2_flags & 128U)
                                need_solo_fl = 1;
                            else
                                ctrls[h]->vlm_l2_flags &= ~512U;
                        }
                    }
                    if (!need_solo_fl && park0 != park1 &&
                        ((park0 && (ctrls[0]->vlm_l2_flags & 128U)) ||
                        (park1 && (ctrls[1]->vlm_l2_flags & 128U))))
                        need_solo_fl = 1;
                }
                if (need_solo_fl) {
                    for (uint32_t h = 0; h < num_harts; h++) {
                        if (ctrls[h]->vlm_l2_flags & 128U)
                            ctrls[h]->vlm_l2_flags = (ctrls[h]->vlm_l2_flags & ~(8U | 16U | 512U)) | 256U;
                        else
                            ctrls[h]->vlm_l2_flags = (ctrls[h]->vlm_l2_flags & ~(8U | 512U)) | 16U;
                    }
                    uint32_t fl_us = 0, fl_cores = 0;
#ifndef HOST_SIM
                    mvpu_runner_step(&mr, &fl_us, &fl_cores);
#else
                    for (uint32_t h = 0; h < num_harts; h++)
                        mvpu_rv64_run_slice_host_smp(ctrls[h], ram, smp);
                    (void)fl_cores;
#endif
                    tot_ip_us += fl_us;
                    for (uint32_t h = 0; h < num_harts; h++) {
                        tot_wbs += ctrls[h]->cache_writebacks;
                        ctrls[h]->vlm_l2_flags &= ~(16U | 256U | 512U);
                    }
                    p0 = park0 && !(ctrls[0]->vlm_l2_flags & 128U);
                    p1 = park1 && !(ctrls[1]->vlm_l2_flags & 128U);
                }
            }
            if (!p0 && p1) {
                if (ctrls[1]->vlm_l2_flags & 512U) {
                    ctrls[0]->vlm_l2_flags |= 64U;
                    ctrls[1]->vlm_l2_flags &= ~512U;
                }
                ctrls[0]->vlm_l2_flags |= 8U | 512U;
                ctrls[0]->step_budget = solo_budget;
                ctrls[1]->vlm_l2_flags |= 16U;
                ctrls[1]->step_budget = 0U;
                solo_slices++;
            } else if (p0 && !p1) {
                if (ctrls[0]->vlm_l2_flags & 512U) {
                    ctrls[1]->vlm_l2_flags |= 64U;
                    ctrls[0]->vlm_l2_flags &= ~512U;
                }
                ctrls[1]->vlm_l2_flags |= 8U | 512U;
                ctrls[1]->step_budget = solo_budget;
                ctrls[0]->vlm_l2_flags |= 16U;
                ctrls[0]->step_budget = 0U;
                solo_slices++;
            } else if (!p0 && !p1 &&
                ((ctrls[0]->exit_code == MVPU64_EXIT_WFI) != (ctrls[1]->exit_code == MVPU64_EXIT_WFI))) {
                uint32_t probe = (budget > 131072U) ? 131072U : budget;
                ctrls[0]->step_budget = probe;
                ctrls[1]->step_budget = probe;
            }
        }

        uint32_t ip_us = 0, cores = 0;
#ifndef HOST_SIM
        if (mvpu_runner_step(&mr, &ip_us, &cores) < 0)
            break;
#else
        uint64_t s0 = now_us();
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
                struct host_smp_step_arg a1 = { ctrls[1], ram, smp };
                pthread_create(&th1, NULL, host_smp_step_fn, &a1);
                mvpu_rv64_run_slice_host_smp(ctrls[0], ram, smp);
                pthread_join(th1, NULL);
                cores = 0x3;
            }
        } else {
            mvpu_rv64_run_slice_host_smp(ctrl, ram, NULL);
            cores = 0x1;
        }
        ip_us = (uint32_t)(now_us() - s0);
#ifdef HOST_JIT_SIM
        mvpu_jit_sim_end_slice(num_harts, ctrls);
#endif
#endif
        slices++;
        tot_ip_us += ip_us;
        core_mask |= cores;
        win_cores |= cores;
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
            jit_decay_instrs += ch->instrs_done;
#endif
            tot_fmem += ch->fast_mem_calls;
            drain_tx(ch, stop_str, &hit_stop);
            if (ch->exit_code == MVPU64_EXIT_VIRTIO_BLK) do_blk = 1;
            else if (ch->exit_code == MVPU64_EXIT_VIRTIO_NET) do_net = 1;
            else if (ch->exit_code == MVPU64_EXIT_MDLA) do_mdla = 1;
            else if (ch->exit_code == MVPU64_EXIT_COLD_INSN)
                host_handle_cold_insn(ch);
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
        if (!smp_mode && use_vlm_l2)
            up_l2_dirty = !(do_blk || do_net || do_mdla || do_stop || (ctrl->vlm_l2_flags & 32U));
#ifndef HOST_SIM
        prev_jit_compiled = 0;
        if (use_jit) {
            int smc_hit = 0;
            for (uint32_t h = 0; h < num_harts; h++) {
                if (ctrls[h]->vlm_l2_flags & 32U) {
                    ctrls[h]->vlm_l2_flags &= ~32U;
                    smc_hit = 1;
                }
            }
            if (smc_hit) {
                uint32_t r0 = mr.jit.resets;
                mvpu_jit_check_smc(&mr.jit, ram, ram_size);
                if (mr.jit.resets != r0) {
                    jit_win_instrs = 0ULL;
                    jit_wf_streak = 0U;
                }
            }
            if ((ctrls[0]->cpu.stvec >> 32) == 0xffffffffULL) {
                uint32_t stv = (uint32_t)ctrls[0]->cpu.stvec & ~3U;
                if (stv != jit_stvec_seeded && stv >= mr.jit.text_lo && stv < mr.jit.text_hi) {
                    prev_jit_compiled += mvpu_jit_seed_hot(&mr.jit, ram, ram_size, stv);
                    jit_stvec_seeded = stv;
                }
            }
            if (tot_instrs >= 16000000ULL && jit_decay_instrs >= 8000000ULL) {
                mvpu_jit_decay_prof(&mr.jit);
                jit_decay_instrs = 0ULL;
            }
            int any_wf = 0;
            uint32_t max_wf = 0U;
            for (uint32_t h = 0; h < num_harts; h++) {
                if (!ctrls[h]->instrs_done)
                    continue;
                if (ctrls[h]->jit_warm_full) {
                    any_wf = 1;
                    if (ctrls[h]->jit_warm_full > max_wf)
                        max_wf = ctrls[h]->jit_warm_full;
                }
                if (ctrls[h]->jit_enable)
                    prev_jit_compiled += mvpu_jit_record_hot(&mr.jit, ram, ram_size, ctrls[h]->jit_hot_pc, MVPU64_JIT_HOT_N);
            }
            if (any_wf)
                mr.jit.warm_full_slices++;
            prev_warm_full = (max_wf >= 512U);
            uint64_t wf_win = 16000000ULL << (jit_wf_streak > 2U ? 2U : jit_wf_streak);
            uint64_t hot_win = (mr.jit.resets >= 4U) ? 24000000ULL : 12000000ULL;
            int trig_hot = (mr.jit.full_rejects >= 32U && jit_win_instrs >= 16000000ULL) ||
                (mr.jit.warm_hot_cnt >= 160U && jit_win_instrs >= hot_win);
            int trig_wf = (mr.jit.warm_full_slices >= 12U && jit_win_instrs >= wf_win);
            if (trig_hot || trig_wf) {
                mvpu_jit_repack(&mr.jit, ram, ram_size);
                jit_win_instrs = 0ULL;
                jit_wf_streak = trig_hot ? 0U : (jit_wf_streak + 1U);
            }
        }
#elif defined(HOST_JIT_SIM)
        prev_jit_compiled = 0;
        if (use_jit) {
            int smc_hit = 0;
            for (uint32_t h = 0; h < num_harts; h++) {
                if (ctrls[h]->vlm_l2_flags & 32U) {
                    ctrls[h]->vlm_l2_flags &= ~32U;
                    smc_hit = 1;
                }
            }
            if (smc_hit) {
                uint32_t r0 = g_host_jit.resets;
                mvpu_jit_check_smc(&g_host_jit, ram, ram_size);
                if (g_host_jit.resets != r0) {
                    jit_win_instrs = 0ULL;
                    jit_wf_streak = 0U;
                }
            }
            if ((ctrls[0]->cpu.stvec >> 32) == 0xffffffffULL) {
                uint32_t stv = (uint32_t)ctrls[0]->cpu.stvec & ~3U;
                if (stv != jit_stvec_seeded && stv >= g_host_jit.text_lo && stv < g_host_jit.text_hi) {
                    prev_jit_compiled += mvpu_jit_seed_hot(&g_host_jit, ram, ram_size, stv);
                    jit_stvec_seeded = stv;
                }
            }
            if (tot_instrs >= 16000000ULL && jit_decay_instrs >= 8000000ULL) {
                mvpu_jit_decay_prof(&g_host_jit);
                jit_decay_instrs = 0ULL;
            }
            int any_wf = 0;
            for (uint32_t h = 0; h < num_harts; h++) {
                if (!ctrls[h]->instrs_done)
                    continue;
                if (ctrls[h]->jit_warm_full)
                    any_wf = 1;
                if (ctrls[h]->jit_enable)
                    prev_jit_compiled += mvpu_jit_record_hot(&g_host_jit, ram, ram_size, ctrls[h]->jit_hot_pc, MVPU64_JIT_HOT_N);
            }
            if (any_wf)
                g_host_jit.warm_full_slices++;
            uint64_t wf_win = 16000000ULL << (jit_wf_streak > 2U ? 2U : jit_wf_streak);
            uint64_t hot_win = (g_host_jit.resets >= 4U) ? 24000000ULL : 12000000ULL;
            int trig_hot = (g_host_jit.full_rejects >= 32U && jit_win_instrs >= 16000000ULL) ||
                (g_host_jit.warm_hot_cnt >= 160U && jit_win_instrs >= hot_win);
            int trig_wf = (g_host_jit.warm_full_slices >= 12U && jit_win_instrs >= wf_win);
            if (trig_hot || trig_wf) {
                mvpu_jit_repack(&g_host_jit, ram, ram_size);
                jit_win_instrs = 0ULL;
                jit_wf_streak = trig_hot ? 0U : (jit_wf_streak + 1U);
            }
            for (uint32_t h = 0; h < num_harts; h++)
                ctrls[h]->jit_hot_pages = g_host_jit.hot_pages;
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
        if (smp_mode && (do_blk || do_net || do_mdla || do_stop)) {
            int any_dirty = 0;
            for (uint32_t h = 0; h < num_harts; h++) {
                uint32_t fl = ctrls[h]->vlm_l2_flags;
                ctrls[h]->vlm_l2_flags = fl & ~1024U;
                if ((fl & 128U) && (do_mdla || do_stop || !(fl & 1024U)))
                    any_dirty = 1;
            }
            if (any_dirty) {
                for (uint32_t h = 0; h < num_harts; h++) {
                    if (ctrls[h]->vlm_l2_flags & 128U)
                        ctrls[h]->vlm_l2_flags = (ctrls[h]->vlm_l2_flags & ~(8U | 16U)) | 256U;
                    else
                        ctrls[h]->vlm_l2_flags = (ctrls[h]->vlm_l2_flags & ~8U) | 16U;
                }
                uint32_t fl_us = 0, fl_cores = 0;
#ifndef HOST_SIM
                mvpu_runner_step(&mr, &fl_us, &fl_cores);
#else
                for (uint32_t h = 0; h < num_harts; h++)
                    mvpu_rv64_run_slice_host_smp(ctrls[h], ram, smp);
                (void)fl_cores;
#endif
                tot_ip_us += fl_us;
                for (uint32_t h = 0; h < num_harts; h++) {
                    tot_wbs += ctrls[h]->cache_writebacks;
                    ctrls[h]->vlm_l2_flags &= ~(16U | 256U);
                }
            }
        }
        if (do_blk)
            handle_virtio_blk(vblk_p, plic_p, ram, ram_size, disk_fd, &io_reads, &io_writes, ctrls, num_harts);
        if (do_net) {
            handle_virtio_net_tx(vnet_p, plic_p, ram, ram_size, tap_fd, &net_tx, ctrls, num_harts);
            rx_wait_kick = (handle_virtio_net_rx(vnet_p, plic_p, ram, ram_size, tap_fd, &net_rx, ctrls, num_harts) < 0) ? 1 : 0;
        }
        if (do_mdla) {
            if (use_mdla) {
#ifndef HOST_SIM
                handle_mdla(&mr, mdla_p, ram, ram_size, &mdla_calls);
#else
                handle_mdla(mdla_p, ram, ram_size, &mdla_calls);
#endif
                mdla_last_us = mdla_p->ip_us;
                if (smp_mode) {
                    uint64_t out_sz = (mdla_p->op == 1U || mdla_p->op == 2U) ?
                        (uint64_t)mdla_p->dim_m * (uint64_t)mdla_p->dim_n : 0ULL;
                    if (out_sz > 0ULL && out_sz <= 512U * 1024U) {
                        dma_inv_add(ctrls, num_harts, mdla_p->dst_gpa, (uint32_t)out_sz, ram_size);
                    } else {
                        for (uint32_t h = 0; h < num_harts; h++)
                            ctrls[h]->vlm_l2_flags |= 64U;
                    }
                }
            } else {
                mdla_p->status = 1U;
                mdla_p->ip_us = 0U;
                mdla_p->cores = 0U;
            }
        }
        if (do_stop)
            break;
        prev_up_done = max_done;
        if (smp_mode && !all_wfi) {
            uint64_t vdt = (max_done / 200U) ? (uint64_t)(max_done / 200U) : 50ULL;
            if (vdt > 2500ULL) vdt = 2500ULL;
            smp_vtime_us += vdt;
        }
        if (do_blk || do_net || do_mdla)
            continue;
        if (all_wfi) {
wait_wfi:
            prev_all_wfi = 1;
            uint64_t next_timer_us = 10000ULL;
            for (uint32_t h = 0; h < num_harts; h++) {
                if (smp_mode && !smp->hsm_state[h])
                    continue;
                struct mvpu_rv64_ctrl *ch = ctrls[h];
                if ((ch->cpu.sie & (1ULL << 5)) && ch->cpu.stimecmp != 0ULL && ch->cpu.stimecmp != ~0ULL) {
                    uint64_t cur_t = smp_mode ? smp_vtime_us : ch->cpu.timer;
                    uint64_t rem = (ch->cpu.stimecmp > cur_t) ? (ch->cpu.stimecmp - cur_t) : 0ULL;
                    if (rem < next_timer_us)
                        next_timer_us = rem;
                }
            }
            if (next_timer_us > 0ULL) {
                struct pollfd pfds[16];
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
                } else if (!ctrl_port && !demo_mode && !auto_cmd) {
                    pfds[nfds].fd = STDIN_FILENO;
                    pfds[nfds].events = POLLIN;
                    nfds++;
                }
                if (tap_fd >= 0 && vnet_p->q[0].ready && !rx_wait_kick) {
                    pfds[nfds].fd = tap_fd;
                    pfds[nfds].events = POLLIN;
                    nfds++;
                }
                if (ctrl_port)
                    ctrl_srv_fill_pollfds(pfds, &nfds, 16);
                if (nfds > 0) {
                    int wait_ms = (int)((next_timer_us + 999ULL) / 1000ULL);
                    if (wait_ms < 1) wait_ms = 1;
                    if (wait_ms > 10) wait_ms = 10;
                    poll(pfds, nfds, wait_ms);
                } else {
                    uint64_t sleep_us = (next_timer_us < 1000ULL) ? next_timer_us : 1000ULL;
                    struct timespec ts = { 0, (long)(sleep_us * 1000ULL) };
                    nanosleep(&ts, NULL);
                }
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
    uint32_t jit_blocks = 0, jit_bytes = 0, jit_wf = 0;
#ifndef HOST_SIM
    jit_blocks = mr.jit.blocks;
    jit_bytes = mr.jit.code_len;
    jit_wf = mr.jit.warm_full_slices;
#elif defined(HOST_JIT_SIM)
    jit_blocks = g_host_jit.blocks;
    jit_bytes = g_host_jit.code_len;
    jit_wf = g_host_jit.warm_full_slices;
    mvpu_jit_sim_print_stats(tot_instrs, tot_jit_instrs, tot_misses, tot_wbs, tot_l2_hits);
#endif
    if (ctrl_port) {
        if (ctrl_srv_has_stats()) {
            double jit_pct = tot_instrs ? (100.0 * (double)tot_jit_instrs / (double)tot_instrs) : 0.0;
            char jbuf[768];
            int jn = snprintf(jbuf, sizeof(jbuf),
                "{\"ts\":%" PRId64 ",\"state\":\"stopped\",\"smp\":%u,\"ram_mb\":%u,\"vlm_l2\":%u,\"jit\":%u,\"mdla_en\":%u,"
                "\"wall_s\":%.2f,\"npu_ip_s\":%.2f,\"host_cpu_s\":%.2f,\"slices\":%u,\"solo\":%u,\"cores\":%u,"
                "\"mips_inst\":0.00,\"mips_avg\":%.2f,\"jit_pct\":%.1f,\"jit_blocks\":%u,\"jit_code_b\":%u,"
                "\"jit_hits\":%" PRIu64 ",\"jit_wf\":%u,\"l1_pct\":%.2f,\"l2_pct\":%.1f,\"tlb_pct\":%.2f,"
                "\"wb\":%" PRIu64 ",\"fmem\":%" PRIu64 ",\"blk_r\":%" PRIu64 ",\"blk_w\":%" PRIu64 ","
                "\"net_tx\":%" PRIu64 ",\"net_rx\":%" PRIu64 ",\"mdla_calls\":%" PRIu64 ",\"mdla_last_us\":%u}\n",
                (int64_t)time(NULL), num_harts, ram_mb,
                use_vlm_l2 ? 1U : 0U, use_jit ? 1U : 0U, use_mdla ? 1U : 0U,
                wall_s, npu_s, host_cpu_s, slices, solo_slices, core_mask,
                guest_mips, jit_pct, jit_blocks, jit_bytes, tot_jit_hits, jit_wf,
                hit_rate, l2_rate, tlb_rate, tot_wbs, tot_fmem, io_reads, io_writes,
                net_tx, net_rx, mdla_calls, mdla_last_us);
            if (jn > 0 && (size_t)jn < sizeof(jbuf))
                ctrl_srv_emit_stats(jbuf, (size_t)jn);
        }
        ctrl_srv_close();
    }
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
