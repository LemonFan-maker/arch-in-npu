#include <stdint.h>

#define AT_FDCWD (-100L)
#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR 2
#define O_CREAT 0100
#define O_TRUNC 01000
#define AF_INET 2
#define SOCK_DGRAM 2
#define IFF_UP 0x1
#define IFF_RUNNING 0x40
#define RTF_UP 0x1
#define RTF_GATEWAY 0x2
#define SIGCHLD 17

#define SIOCADDRT 0x890bUL
#define SIOCGIFFLAGS 0x8913UL
#define SIOCSIFFLAGS 0x8914UL
#define SIOCSIFADDR 0x8916UL
#define SIOCSIFNETMASK 0x891cUL
#define TIOCSCTTY 0x540eUL

static inline long sc6(long n, long a0, long a1, long a2, long a3, long a4, long a5)
{
    register long x10 __asm__("a0") = a0;
    register long x11 __asm__("a1") = a1;
    register long x12 __asm__("a2") = a2;
    register long x13 __asm__("a3") = a3;
    register long x14 __asm__("a4") = a4;
    register long x15 __asm__("a5") = a5;
    register long x17 __asm__("a7") = n;
    __asm__ volatile("ecall"
        : "+r"(x10)
        : "r"(x11), "r"(x12), "r"(x13), "r"(x14), "r"(x15), "r"(x17)
        : "memory");
    return x10;
}

static inline long sys_mount(const char *src, const char *tgt, const char *fstype, unsigned long flags)
{
    return sc6(40, (long)src, (long)tgt, (long)fstype, (long)flags, 0, 0);
}

static inline long sys_mkdir(const char *path, int mode)
{
    return sc6(34, AT_FDCWD, (long)path, mode, 0, 0, 0);
}

static inline long sys_open(const char *path, int flags, int mode)
{
    return sc6(56, AT_FDCWD, (long)path, flags, mode, 0, 0);
}

static inline long sys_close(long fd)
{
    return sc6(57, fd, 0, 0, 0, 0, 0);
}

static inline long sys_write(long fd, const void *buf, long len)
{
    return sc6(64, fd, (long)buf, len, 0, 0, 0);
}

static inline long sys_ioctl(long fd, unsigned long req, void *arg)
{
    return sc6(29, fd, (long)req, (long)arg, 0, 0, 0);
}

static inline long sys_dup3(long o, long n)
{
    return sc6(24, o, n, 0, 0, 0, 0);
}

static inline long sys_chdir(const char *p)
{
    return sc6(49, (long)p, 0, 0, 0, 0, 0);
}

static inline long sys_setsid(void)
{
    return sc6(157, 0, 0, 0, 0, 0, 0);
}

static inline long sys_sethostname(const char *name, long len)
{
    return sc6(161, (long)name, len, 0, 0, 0, 0);
}

static inline long sys_socket(int dom, int type, int proto)
{
    return sc6(198, dom, type, proto, 0, 0, 0);
}

static inline long sys_clone_fork(void)
{
    return sc6(220, SIGCHLD, 0, 0, 0, 0, 0);
}

static inline long sys_execve(const char *p, char *const *av, char *const *ev)
{
    return sc6(221, (long)p, (long)av, (long)ev, 0, 0, 0);
}

static inline long sys_finit_module(long fd, const char *params, int flags)
{
    return sc6(273, fd, (long)params, flags, 0, 0, 0);
}

static inline long sys_access(const char *p, int mode)
{
    return sc6(48, AT_FDCWD, (long)p, mode, 0, 0, 0);
}

static inline void sys_exit(int code)
{
    sc6(93, code, 0, 0, 0, 0, 0);
    for (;;) {}
}

struct sockaddr_in_min {
    uint16_t sin_family;
    uint16_t sin_port;
    uint32_t sin_addr;
    uint8_t zero[8];
};

struct ifreq_min {
    char name[16];
    union {
        struct sockaddr_in_min addr;
        int16_t flags;
        uint8_t pad[24];
    } u;
};

struct rtentry_min {
    uint64_t pad1;
    struct sockaddr_in_min dst;
    struct sockaddr_in_min gw;
    struct sockaddr_in_min genmask;
    uint16_t flags;
    int16_t pad2;
    uint64_t pad3;
    void *pad4;
    int16_t metric;
    char *dev;
    uint64_t mtu;
    uint64_t window;
    uint16_t irtt;
};

static void zero_mem(void *p, long n)
{
    uint8_t *b = (uint8_t *)p;
    for (long i = 0; i < n; i++) b[i] = 0;
}

static void copy_str(char *d, const char *s, long maxn)
{
    long i = 0;
    for (; i + 1 < maxn && s[i]; i++) d[i] = s[i];
    d[i] = '\0';
}

static void write_file(const char *path, const char *data, long len)
{
    long fd = sys_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        sys_write(fd, data, len);
        sys_close(fd);
    }
}

static void setup_net(void)
{
    long sk = sys_socket(AF_INET, SOCK_DGRAM, 0);
    if (sk < 0) return;

    struct ifreq_min ifr;
    zero_mem(&ifr, sizeof(ifr));
    copy_str(ifr.name, "lo", 16);
    if (sys_ioctl(sk, SIOCGIFFLAGS, &ifr) == 0) {
        ifr.u.flags |= IFF_UP | IFF_RUNNING;
        sys_ioctl(sk, SIOCSIFFLAGS, &ifr);
    }

    zero_mem(&ifr, sizeof(ifr));
    copy_str(ifr.name, "eth0", 16);
    if (sys_ioctl(sk, SIOCGIFFLAGS, &ifr) == 0) {
        write_file("/proc/sys/net/ipv6/conf/eth0/disable_ipv6", "1\n", 2);
        ifr.u.flags |= IFF_UP | IFF_RUNNING;
        sys_ioctl(sk, SIOCSIFFLAGS, &ifr);

        zero_mem(&ifr, sizeof(ifr));
        copy_str(ifr.name, "eth0", 16);
        ifr.u.addr.sin_family = AF_INET;
        ifr.u.addr.sin_addr = 0x02001dacU; // 172.29.0.2
        sys_ioctl(sk, SIOCSIFADDR, &ifr);

        ifr.u.addr.sin_addr = 0x00ffffffU; // 255.255.255.0
        sys_ioctl(sk, SIOCSIFNETMASK, &ifr);

        struct rtentry_min rt;
        zero_mem(&rt, sizeof(rt));
        rt.dst.sin_family = AF_INET;
        rt.genmask.sin_family = AF_INET;
        rt.gw.sin_family = AF_INET;
        rt.gw.sin_addr = 0x01001dacU; // 172.29.0.1
        rt.flags = RTF_UP | RTF_GATEWAY;
        rt.dev = (char *)"eth0";
        sys_ioctl(sk, SIOCADDRT, &rt);

        static const char dns[] = "nameserver 223.5.5.5\nnameserver 8.8.8.8\n";
        write_file("/etc/resolv.conf", dns, sizeof(dns) - 1);
    }
    sys_close(sk);
}

void _start(void)
{
    sys_mount("proc", "/proc", "proc", 0);
    sys_mount("sysfs", "/sys", "sysfs", 0);
    sys_mount("devtmpfs", "/dev", "devtmpfs", 0);
    sys_mkdir("/dev/pts", 0755);
    sys_mkdir("/dev/shm", 0755);
    sys_mkdir("/run", 0755);
    sys_mkdir("/var", 0755);
    sys_mkdir("/var/empty", 0755);
    sys_mount("devpts", "/dev/pts", "devpts", 0);
    sys_mount("tmpfs", "/dev/shm", "tmpfs", 0);
    sys_mount("tmpfs", "/tmp", "tmpfs", 0);
    sys_mount("tmpfs", "/run", "tmpfs", 0);
    sys_mkdir("/run/sshd", 0755);
    sys_sethostname("arch-mvpu", 9);

    if (sys_access("/dev/mdla0", 0) != 0) {
        long mfd = sys_open("/lib/modules/7.4.0/mtk_mdla_virt.ko", O_RDONLY, 0);
        if (mfd >= 0) {
            sys_finit_module(mfd, "", 0);
            sys_close(mfd);
        }
    }

    setup_net();

    static char *const envp[] = {
        "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
        "HOME=/root",
        "TERM=xterm-256color",
        "PS1=[root@arch-mvpu \\W]# ",
        0
    };

    if (sys_access("/usr/bin/sshd", 1) == 0 &&
        sys_access("/etc/ssh/ssh_host_ed25519_key", 4) == 0) {
        long pid = sys_clone_fork();
        if (pid == 0) {
            long devnull = sys_open("/dev/null", O_RDWR, 0);
            if (devnull >= 0) {
                sys_dup3(devnull, 0);
                sys_dup3(devnull, 1);
                sys_dup3(devnull, 2);
                if (devnull > 2) sys_close(devnull);
            }
            static char *const ssh_av[] = { "/usr/bin/sshd", "-E", "/run/sshd.log", 0 };
            const struct { long sec, nsec; } delay = { 0, 300000000 };
            sc6(101, (long)&delay, 0, 0, 0, 0, 0);
            sys_execve("/usr/bin/sshd", ssh_av, envp);
            sys_exit(1);
        }
    }

    sys_setsid();
    long tty = sys_open("/dev/ttyS0", O_RDWR, 0);
    if (tty >= 0) {
        sys_ioctl(tty, TIOCSCTTY, (void *)1L);
        if (tty != 0) sys_dup3(tty, 0);
        if (tty != 1) sys_dup3(tty, 1);
        if (tty != 2) sys_dup3(tty, 2);
        if (tty > 2) sys_close(tty);
    }
    sys_chdir("/root");
    static char *const bash_av[] = { "/bin/bash", "-i", 0 };
    sys_execve("/bin/bash", bash_av, envp);
    sys_exit(1);
}
