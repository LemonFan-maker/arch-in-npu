#define _POSIX_C_SOURCE 200809L
#include "uapi_mdla_virt.h"

#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static void pack_weights_i8(const int8_t *b_nk, int8_t *dst, uint32_t n, uint32_t k)
{
    uint32_t k_blks = k >> 4;
    uint32_t nbanks = n >> 4;
    for (uint32_t co = 0; co < n; co++) {
        uint32_t bank = co >> 4;
        uint32_t quad = (co >> 2) & 3U;
        uint32_t lane = co & 3U;
        uint32_t grp = quad * nbanks + bank;
        for (uint32_t cib = 0; cib < k_blks; cib++) {
            uint32_t chunk = grp * (k_blks * 4U) + cib * 4U + lane;
            memcpy(dst + (size_t)chunk * 16U, b_nk + (size_t)co * k + (size_t)cib * 16U, 16U);
        }
    }
}

static int8_t requant_i8(int32_t acc, int32_t mult, uint32_t shift)
{
    int64_t ab = (int64_t)acc * (int64_t)mult;
    int64_t nudge = (ab >= 0) ? (1LL << 30) : (1LL - (1LL << 30));
    int64_t s1 = (ab + nudge) / (1LL << 31);
    int64_t s2 = s1;
    if (shift) {
        int64_t mask = (1LL << shift) - 1;
        int64_t rem = s1 & mask;
        int64_t thr = (mask >> 1) + (s1 < 0 ? 1 : 0);
        s2 = (s1 >> shift) + (rem > thr ? 1 : 0);
    }
    if (s2 > 127) s2 = 127;
    if (s2 < -128) s2 = -128;
    return (int8_t)s2;
}

static uint32_t xorshift32(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static int run_gemm(int fd, uint32_t m, uint32_t k, uint32_t n, uint32_t mult, uint32_t shift)
{
    struct mdla_alloc_arg aa = { .size = (uint64_t)m * k };
    struct mdla_alloc_arg ab = { .size = (uint64_t)n * k };
    struct mdla_alloc_arg ac = { .size = (uint64_t)m * n };
    if (ioctl(fd, MDLA_IOCTL_ALLOC, &aa) < 0 ||
        ioctl(fd, MDLA_IOCTL_ALLOC, &ab) < 0 ||
        ioctl(fd, MDLA_IOCTL_ALLOC, &ac) < 0) {
        perror("MDLA_IOCTL_ALLOC");
        return -1;
    }

    int8_t *a = mmap(NULL, aa.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)aa.mmap_off);
    int8_t *b_packed = mmap(NULL, ab.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)ab.mmap_off);
    int8_t *c = mmap(NULL, ac.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)ac.mmap_off);
    int8_t *b_raw = malloc((size_t)n * k);
    if (a == MAP_FAILED || b_packed == MAP_FAILED || c == MAP_FAILED || !b_raw) {
        perror("mmap");
        return -1;
    }

    uint32_t seed = 0x13572468U ^ m ^ n;
    for (uint32_t i = 0; i < m * k; i++) a[i] = (int8_t)((xorshift32(&seed) & 31U) - 16);
    for (uint32_t i = 0; i < n * k; i++) b_raw[i] = (int8_t)((xorshift32(&seed) & 31U) - 16);
    pack_weights_i8(b_raw, b_packed, n, k);
    memset(c, 0x55, (size_t)m * n);

    struct mdla_gemm_arg g;
    memset(&g, 0, sizeof(g));
    g.op = 1U;
    g.dim_m = m;
    g.dim_k = k;
    g.dim_n = n;
    g.shift = shift;
    g.mult = mult;
    g.src_handle = aa.handle;
    g.wt_handle = ab.handle;
    g.dst_handle = ac.handle;
    if (ioctl(fd, MDLA_IOCTL_GEMM_I8, &g) < 0) {
        perror("MDLA_IOCTL_GEMM_I8");
        return -1;
    }

    uint32_t errs = 0;
    for (uint32_t r = 0; r < m; r++) {
        for (uint32_t col = 0; col < n; col++) {
            int32_t acc = 0;
            for (uint32_t j = 0; j < k; j++)
                acc += (int32_t)a[r * k + j] * (int32_t)b_raw[col * k + j];
            if (c[r * n + col] != requant_i8(acc, (int32_t)mult, shift))
                errs++;
        }
    }

    double gops = (2.0 * (double)m * k * n) / ((double)(g.ip_us ? g.ip_us : 1U) * 1e3);
    printf("/dev/mdla0 gemm [%ux%u]x[%ux%u] cma zero-copy (iova=0x%" PRIx64 "): status=%u ip=%uus cores=0x%x (%.1f GOPS) match=%u/%u\n",
        m, k, k, n, (uint64_t)aa.iova, g.status, g.ip_us, g.cores, gops, m * n - errs, m * n);

    free(b_raw);
    munmap(a, aa.size);
    munmap(b_packed, ab.size);
    munmap(c, ac.size);
    struct mdla_free_arg fa = { .handle = aa.handle };
    struct mdla_free_arg fb = { .handle = ab.handle };
    struct mdla_free_arg fc = { .handle = ac.handle };
    ioctl(fd, MDLA_IOCTL_FREE, &fa);
    ioctl(fd, MDLA_IOCTL_FREE, &fb);
    ioctl(fd, MDLA_IOCTL_FREE, &fc);
    return (g.status == 0 && errs == 0) ? 0 : -1;
}

int main(void)
{
    int fd = open("/dev/mdla0", O_RDWR);
    if (fd < 0) {
        perror("open /dev/mdla0");
        return 1;
    }

    struct mdla_info_arg info;
    if (ioctl(fd, MDLA_IOCTL_INFO, &info) < 0) {
        perror("MDLA_IOCTL_INFO");
        close(fd);
        return 1;
    }
    printf("/dev/mdla0 info: magic=0x%08x ver=0x%08x ram_iova=0x%08x\n",
        info.magic, info.version, info.ram_iova);

    int r0 = run_gemm(fd, 64, 64, 64, 0x40000000U, 7U);
    int r1 = run_gemm(fd, 128, 64, 128, 0x40000000U, 8U);
    close(fd);
    return (r0 == 0 && r1 == 0) ? 0 : 1;
}
