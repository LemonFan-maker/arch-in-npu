// SPDX-License-Identifier: (GPL-2.0-only WITH Linux-syscall-note) OR MIT
#ifndef UAPI_MDLA_VIRT_H
#define UAPI_MDLA_VIRT_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <stdint.h>
#include <sys/ioctl.h>
typedef uint32_t __u32;
typedef uint64_t __u64;
#endif

#define MDLA_IOC_MAGIC 'M'

struct mdla_info_arg {
    __u32 magic;
    __u32 version;
    __u32 ram_iova;
    __u32 pad;
    __u64 ram_base;
};

struct mdla_alloc_arg {
    __u64 size;
    __u32 handle;
    __u32 pad;
    __u64 gpa;
    __u64 iova;
    __u64 mmap_off;
};

struct mdla_free_arg {
    __u32 handle;
    __u32 pad;
};

struct mdla_gemm_arg {
    __u32 op; // 1=zero-copy, 2=pack
    __u32 dim_m;
    __u32 dim_k;
    __u32 dim_n;
    __u32 shift;
    __u32 mult;
    __u32 src_handle;
    __u32 wt_handle;
    __u32 dst_handle;
    __u32 status;
    __u32 ip_us;
    __u32 cores;
    __u64 src_off;
    __u64 wt_off;
    __u64 dst_off;
};

struct mdla_raw_cmd_arg {
    __u32 cmd_handle;
    __u32 cmd_bytes;
    __u64 cmd_off;
    __u32 status;
    __u32 ip_us;
    __u32 cores;
    __u32 pad;
};

#define MDLA_IOCTL_INFO _IOR(MDLA_IOC_MAGIC, 0x01, struct mdla_info_arg)
#define MDLA_IOCTL_ALLOC _IOWR(MDLA_IOC_MAGIC, 0x02, struct mdla_alloc_arg)
#define MDLA_IOCTL_FREE _IOW(MDLA_IOC_MAGIC, 0x03, struct mdla_free_arg)
#define MDLA_IOCTL_GEMM_I8 _IOWR(MDLA_IOC_MAGIC, 0x04, struct mdla_gemm_arg)
#define MDLA_IOCTL_RAW_CMD _IOWR(MDLA_IOC_MAGIC, 0x05, struct mdla_raw_cmd_arg)

#endif
