#include <stdint.h>

#define SYS_DIE 93
#define SYS_WRITE 64
#define SYS_YIELD 124
#define SYS_SET_AFFINITY 122
#define SYS_GET_AFFINITY 123
#define SYS_GETPID 172
#define SYS_WAIT4 260

#define L1_WORDS (8U * 1024U / sizeof(uint64_t))
#define L2_WORDS (256U * 1024U / sizeof(uint64_t))
#define COPY_WORDS (2U * 1024U * 1024U)
#define ATOMIC_ITERS 524288U

enum workload { INTEGER, COPY_L1, COPY_L2, ATOMIC, SYSCALL, WORKLOADS };

struct sample {
    uint64_t start_us;
    uint64_t end_us;
    uint64_t instrs;
    uint64_t result;
    int error;
};

static _Alignas(256) struct sample samples[2];
static _Alignas(256) uint64_t input[2][L2_WORDS];
static _Alignas(256) uint64_t output[2][L2_WORDS];
static _Alignas(16) uint8_t child_stack[16384];
static _Alignas(256) uint32_t spinlock;
static _Alignas(256) uint32_t increments;
static uint32_t locked_increments;
static uint32_t ready;
static uint32_t start;
static enum workload job;

static inline long sys4(long n, long x, long y, long z, long w)
{
    register long a0 __asm__("a0") = x;
    register long a1 __asm__("a1") = y;
    register long a2 __asm__("a2") = z;
    register long a3 __asm__("a3") = w;
    register long a7 __asm__("a7") = n;
    __asm__ volatile("ecall" : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3), "r"(a7) : "memory");
    return a0;
}

static inline uint64_t wall_us(void)
{
    uint64_t n;
    __asm__ volatile("csrr %0, 0xcc0" : "=r"(n) :: "memory");
    return n;
}

static inline uint64_t instret(void)
{
    uint64_t n;
    __asm__ volatile("rdinstret %0" : "=r"(n) :: "memory");
    return n;
}

static void say(const char *s)
{
    unsigned n = 0;
    while (s[n]) n++;
    sys4(SYS_WRITE, 1, (long)s, n, 0);
}

static void number(uint64_t n, unsigned digits)
{
    char buf[24];
    unsigned end = sizeof(buf);
    unsigned i = end;
    do {
        buf[--i] = (char)('0' + n % 10U);
        n /= 10U;
    } while (n || end - i < digits);
    sys4(SYS_WRITE, 1, (long)(buf + i), end - i, 0);
}

static uint64_t copy_work(unsigned id, unsigned words)
{
    uint64_t *src = input[id];
    uint64_t *dst = output[id];
    unsigned rounds = COPY_WORDS / words;
    uint64_t sum = 0;
    for (unsigned r = 0; r < rounds; r++) {
        for (unsigned i = 0; i < words; i += 4U) {
            dst[i] = src[i];
            dst[i + 1U] = src[i + 1U];
            dst[i + 2U] = src[i + 2U];
            dst[i + 3U] = src[i + 3U];
        }
        __asm__ volatile("" ::: "memory");
        sum += dst[(r * 127U) & (words - 1U)];
    }
    return sum;
}

static uint64_t work(unsigned id)
{
    uint64_t acc = id + 1U;
    switch (job) {
    case INTEGER:
        for (unsigned i = 0; i < 1048576U; i++) {
            acc = (acc ^ (acc >> 13)) + i;
            acc = (acc << 7) ^ (acc >> 11);
            __asm__ volatile("" : "+r"(acc));
        }
        break;
    case COPY_L1: return copy_work(id, L1_WORDS);
    case COPY_L2: return copy_work(id, L2_WORDS);
    case ATOMIC:
        for (unsigned i = 0; i < ATOMIC_ITERS; i++) {
            __atomic_fetch_add(&increments, 1U, __ATOMIC_RELAXED);
            while (__atomic_exchange_n(&spinlock, 1U, __ATOMIC_ACQUIRE)) {
                while (__atomic_load_n(&spinlock, __ATOMIC_RELAXED))
                    __asm__ volatile("" ::: "memory");
            }
            locked_increments++;
            __atomic_store_n(&spinlock, 0U, __ATOMIC_RELEASE);
        }
        break;
    case SYSCALL:
        for (unsigned i = 0; i < 32768U; i++)
            acc += (uint64_t)sys4(SYS_GETPID, 0, 0, 0, 0);
        break;
    case WORKLOADS: break;
    }
    return acc;
}

static void prepare(unsigned id, unsigned long cpu)
{
    samples[id].error = sys4(SYS_SET_AFFINITY, 0, sizeof(cpu), (long)&cpu, 0) < 0;
    if (job == COPY_L1 || job == COPY_L2) {
        unsigned words = job == COPY_L1 ? L1_WORDS : L2_WORDS;
        for (unsigned i = 0; i < words; i++) {
            input[id][i] = i + id + 1U;
            output[id][i] = 0;
        }
    }
}

static void measure(unsigned id)
{
    struct sample *s = &samples[id];
    s->start_us = wall_us();
    uint64_t first = instret();
    s->result = work(id);
    s->instrs = instret() - first;
    s->end_us = wall_us();
}

__attribute__((used, noreturn)) static void child_main(unsigned long cpu)
{
    prepare(1, cpu);
    __atomic_store_n(&ready, 1U, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&start, __ATOMIC_ACQUIRE))
        sys4(SYS_YIELD, 0, 0, 0, 0);
    if (!samples[1].error)
        measure(1);
    sys4(SYS_DIE, samples[1].error, 0, 0, 0);
    __builtin_unreachable();
}

long start_child(void *stack, unsigned long cpu);
__asm__(
    ".pushsection .text\n"
    ".globl start_child\n"
    "start_child:\n"
    "    mv t1, a1\n"
    "    mv a1, a0\n"
    "    li a0, 273\n" // CLONE_VM | SIGCHLD
    "    li a2, 0\n"
    "    li a3, 0\n"
    "    li a4, 0\n"
    "    li a7, 220\n"
    "    ecall\n"
    "    bnez a0, 1f\n"
    "    mv a0, t1\n"
    "    tail child_main\n"
    "1:  ret\n"
    ".popsection\n");

static int report(unsigned threads, const char *name, unsigned long cpu0, unsigned long cpu1)
{
    ready = start = spinlock = increments = locked_increments = 0U;
    prepare(0, cpu0);
    if (samples[0].error)
        return 1;
    long child = 0;
    if (threads == 2) {
        child = start_child(child_stack + sizeof(child_stack), cpu1);
        if (child < 0)
            return 1;
        while (!__atomic_load_n(&ready, __ATOMIC_ACQUIRE))
            sys4(SYS_YIELD, 0, 0, 0, 0);
        __atomic_store_n(&start, 1U, __ATOMIC_RELEASE);
    }
    measure(0);

    uint64_t first = samples[0].start_us;
    uint64_t last = samples[0].end_us;
    uint64_t instrs = samples[0].instrs;
    if (child) {
        int rc;
        long ret;
        do {
            ret = sys4(SYS_WAIT4, child, (long)&rc, 0, 0);
        } while (ret == -4);
        if (ret != child || rc)
            return 1;
        if (samples[1].start_us < first) first = samples[1].start_us;
        if (samples[1].end_us > last) last = samples[1].end_us;
        instrs += samples[1].instrs;
    }
    if (last <= first || (job == ATOMIC &&
        (increments != threads * ATOMIC_ITERS || locked_increments != increments)))
        return 1;
    if (job == COPY_L1 || job == COPY_L2) {
        unsigned words = job == COPY_L1 ? L1_WORDS : L2_WORDS;
        unsigned rounds = COPY_WORDS / words;
        uint64_t sum = 0;
        for (unsigned r = 0; r < rounds; r++)
            sum += ((r * 127U) & (words - 1U)) + 1U;
        if (samples[0].result != sum || (child && samples[1].result != sum + rounds))
            return 1;
    }
    uint64_t us = last - first;
    uint64_t rate = instrs * 100U / us;
    say("bench_mips ");
    say(threads == 1 ? "UP " : "SMP-2 ");
    say(name);
    say(" ");
    number(rate / 100U, 1);
    say(".");
    number(rate % 100U, 2);
    say(" MIPS instrs=");
    number(instrs, 1);
    say(" wall_us=");
    number(us, 1);
    say("\n");
    return 0;
}

__attribute__((noreturn)) void _start(void)
{
    static const char *const names[] = { "integer", "copy_l1", "copy_l2", "atomic_lock", "getpid" };
    unsigned long available = 0;
    int error = sys4(SYS_GET_AFFINITY, 0, sizeof(available), (long)&available, 0) <= 0 || !available;
    if (!error) {
        unsigned long cpu0 = available & -available;
        available ^= cpu0;
        unsigned long cpu1 = available & -available;
        for (unsigned threads = 1; threads <= (cpu1 ? 2U : 1U); threads++) {
            for (job = INTEGER; job < WORKLOADS; job++) {
                if (report(threads, names[job], cpu0, cpu1)) {
                    say("bench_mips failed ");
                    say(names[job]);
                    say("\n");
                    error = 1;
                }
            }
        }
    } else {
        say("bench_mips failed affinity\n");
    }
    sys4(SYS_DIE, error, 0, 0, 0);
    __builtin_unreachable();
}
