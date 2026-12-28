// SPDX-License-Identifier: GPL-2.0-only OR MIT
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "uapi_mdla_virt.h"

#define MDLA_MAX_BUFS 64
#define MDLA_GUEST_RAM_BASE 0x80000000ULL

struct mdla_buf {
    void *cpu_addr;
    dma_addr_t dma_addr;
    size_t size;
    u32 in_flight;
};

struct mdla_file_ctx {
    struct mdla_dev *mdev;
    struct mutex lock;
    struct mdla_buf bufs[MDLA_MAX_BUFS];
};

struct mdla_dev {
    struct device *dev;
    void __iomem *base;
    struct mutex hw_lock;
    struct miscdevice miscdev;
    u32 magic;
    u32 version;
    u32 ram_iova;
};

static struct mdla_dev *g_mdla;

static int mdla_open(struct inode *inode, struct file *filp)
{
    struct mdla_file_ctx *fctx;

    if (!g_mdla)
        return -ENODEV;
    fctx = kzalloc(sizeof(*fctx), GFP_KERNEL);
    if (!fctx)
        return -ENOMEM;
    fctx->mdev = g_mdla;
    mutex_init(&fctx->lock);
    filp->private_data = fctx;
    return 0;
}

static int mdla_release(struct inode *inode, struct file *filp)
{
    struct mdla_file_ctx *fctx = filp->private_data;
    int i;

    if (!fctx)
        return 0;
    mutex_lock(&fctx->lock);
    for (i = 0; i < MDLA_MAX_BUFS; i++) {
        if (fctx->bufs[i].cpu_addr) {
            dma_free_coherent(fctx->mdev->dev, fctx->bufs[i].size,
                fctx->bufs[i].cpu_addr, fctx->bufs[i].dma_addr);
            fctx->bufs[i].cpu_addr = NULL;
        }
    }
    mutex_unlock(&fctx->lock);
    kfree(fctx);
    return 0;
}

static int mdla_mmap(struct file *filp, struct vm_area_struct *vma)
{
    struct mdla_file_ctx *fctx = filp->private_data;
    unsigned long handle = vma->vm_pgoff;
    unsigned long req_size = vma->vm_end - vma->vm_start;
    struct mdla_buf *b;
    int ret;

    if (handle >= MDLA_MAX_BUFS)
        return -EINVAL;
    mutex_lock(&fctx->lock);
    b = &fctx->bufs[handle];
    if (!b->cpu_addr || req_size > b->size) {
        mutex_unlock(&fctx->lock);
        return -EINVAL;
    }
    vma->vm_pgoff = 0;
    ret = dma_mmap_coherent(fctx->mdev->dev, vma, b->cpu_addr, b->dma_addr, req_size);
    mutex_unlock(&fctx->lock);
    return ret;
}

static int mdla_lookup_gpa(struct mdla_file_ctx *fctx, u32 handle, u64 off, u64 need, u64 *gpa_out)
{
    struct mdla_buf *b;

    if (handle >= MDLA_MAX_BUFS)
        return -EINVAL;
    b = &fctx->bufs[handle];
    if (!b->cpu_addr || off > b->size || need > b->size - off)
        return -EINVAL;
    *gpa_out = (u64)b->dma_addr + off;
    return 0;
}

static long mdla_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
    struct mdla_file_ctx *fctx = filp->private_data;
    struct mdla_dev *mdev = fctx->mdev;

    switch (cmd) {
    case MDLA_IOCTL_INFO: {
        struct mdla_info_arg info = {
            .magic = mdev->magic,
            .version = mdev->version,
            .ram_iova = mdev->ram_iova,
            .ram_base = MDLA_GUEST_RAM_BASE,
        };
        if (copy_to_user((void __user *)arg, &info, sizeof(info)))
            return -EFAULT;
        return 0;
    }
    case MDLA_IOCTL_ALLOC: {
        struct mdla_alloc_arg req;
        size_t sz;
        int slot = -1, i;
        void *cpu;
        dma_addr_t dma;

        if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
            return -EFAULT;
        sz = PAGE_ALIGN((size_t)req.size);
        if (!sz || sz > (24UL * 1024UL * 1024UL))
            return -EINVAL;

        mutex_lock(&fctx->lock);
        for (i = 0; i < MDLA_MAX_BUFS; i++) {
            if (!fctx->bufs[i].cpu_addr) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            mutex_unlock(&fctx->lock);
            return -ENOSPC;
        }
        cpu = dma_alloc_coherent(mdev->dev, sz, &dma, GFP_KERNEL);
        if (!cpu) {
            mutex_unlock(&fctx->lock);
            return -ENOMEM;
        }
        fctx->bufs[slot].cpu_addr = cpu;
        fctx->bufs[slot].dma_addr = dma;
        fctx->bufs[slot].size = sz;
        fctx->bufs[slot].in_flight = 0;
        mutex_unlock(&fctx->lock);

        req.size = sz;
        req.handle = (u32)slot;
        req.gpa = (u64)dma;
        req.iova = (u64)mdev->ram_iova + ((u64)dma - MDLA_GUEST_RAM_BASE);
        req.mmap_off = (u64)slot * PAGE_SIZE;
        if (copy_to_user((void __user *)arg, &req, sizeof(req))) {
            mutex_lock(&fctx->lock);
            if (fctx->bufs[slot].cpu_addr == cpu && !fctx->bufs[slot].in_flight) {
                dma_free_coherent(mdev->dev, sz, cpu, dma);
                fctx->bufs[slot].cpu_addr = NULL;
                fctx->bufs[slot].dma_addr = 0;
                fctx->bufs[slot].size = 0;
            }
            mutex_unlock(&fctx->lock);
            return -EFAULT;
        }
        return 0;
    }
    case MDLA_IOCTL_FREE: {
        struct mdla_free_arg req;
        int ret = 0;
        if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
            return -EFAULT;
        if (req.handle >= MDLA_MAX_BUFS)
            return -EINVAL;
        mutex_lock(&fctx->lock);
        if (fctx->bufs[req.handle].cpu_addr) {
            if (fctx->bufs[req.handle].in_flight) {
                ret = -EBUSY;
            } else {
                dma_free_coherent(mdev->dev, fctx->bufs[req.handle].size,
                    fctx->bufs[req.handle].cpu_addr, fctx->bufs[req.handle].dma_addr);
                fctx->bufs[req.handle].cpu_addr = NULL;
                fctx->bufs[req.handle].dma_addr = 0;
                fctx->bufs[req.handle].size = 0;
            }
        }
        mutex_unlock(&fctx->lock);
        return ret;
    }
    case MDLA_IOCTL_GEMM_I8: {
        struct mdla_gemm_arg req;
        u64 src_gpa, wt_gpa, dst_gpa;
        int ret;

        if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
            return -EFAULT;
        if (req.op != 1 && req.op != 2)
            return -EINVAL;

        mutex_lock(&fctx->lock);
        ret = mdla_lookup_gpa(fctx, req.src_handle, req.src_off,
            (u64)req.dim_m * req.dim_k, &src_gpa);
        if (!ret)
            ret = mdla_lookup_gpa(fctx, req.wt_handle, req.wt_off,
                (u64)req.dim_n * req.dim_k, &wt_gpa);
        if (!ret)
            ret = mdla_lookup_gpa(fctx, req.dst_handle, req.dst_off,
                (u64)req.dim_m * req.dim_n, &dst_gpa);
        if (!ret) {
            fctx->bufs[req.src_handle].in_flight++;
            fctx->bufs[req.wt_handle].in_flight++;
            fctx->bufs[req.dst_handle].in_flight++;
        }
        mutex_unlock(&fctx->lock);
        if (ret)
            return ret;

        mutex_lock(&mdev->hw_lock);
        writel(req.op, mdev->base + 0x18);
        writel((u32)src_gpa, mdev->base + 0x20);
        writel((u32)(src_gpa >> 32), mdev->base + 0x24);
        writel((u32)wt_gpa, mdev->base + 0x28);
        writel((u32)(wt_gpa >> 32), mdev->base + 0x2c);
        writel((u32)dst_gpa, mdev->base + 0x30);
        writel((u32)(dst_gpa >> 32), mdev->base + 0x34);
        writel(req.dim_m, mdev->base + 0x38);
        writel(req.dim_k, mdev->base + 0x3c);
        writel(req.dim_n, mdev->base + 0x40);
        writel(req.shift, mdev->base + 0x44);
        writel(req.mult, mdev->base + 0x48);
        wmb();
        writel(1U, mdev->base + 0x4c);
        rmb();
        req.status = readl(mdev->base + 0x0c);
        req.ip_us = readl(mdev->base + 0x10);
        req.cores = readl(mdev->base + 0x14);
        mutex_unlock(&mdev->hw_lock);

        mutex_lock(&fctx->lock);
        fctx->bufs[req.src_handle].in_flight--;
        fctx->bufs[req.wt_handle].in_flight--;
        fctx->bufs[req.dst_handle].in_flight--;
        mutex_unlock(&fctx->lock);

        if (copy_to_user((void __user *)arg, &req, sizeof(req)))
            return -EFAULT;
        return 0;
    }
    case MDLA_IOCTL_RAW_CMD: {
        struct mdla_raw_cmd_arg req;
        u64 cmd_gpa;
        int ret;

        if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
            return -EFAULT;
        mutex_lock(&fctx->lock);
        ret = mdla_lookup_gpa(fctx, req.cmd_handle, req.cmd_off, req.cmd_bytes, &cmd_gpa);
        if (!ret)
            fctx->bufs[req.cmd_handle].in_flight++;
        mutex_unlock(&fctx->lock);
        if (ret)
            return ret;

        mutex_lock(&mdev->hw_lock);
        writel(3U, mdev->base + 0x18);
        writel((u32)cmd_gpa, mdev->base + 0x20);
        writel((u32)(cmd_gpa >> 32), mdev->base + 0x24);
        writel(req.cmd_bytes, mdev->base + 0x38);
        wmb();
        writel(1U, mdev->base + 0x4c);
        rmb();
        req.status = readl(mdev->base + 0x0c);
        req.ip_us = readl(mdev->base + 0x10);
        req.cores = readl(mdev->base + 0x14);
        mutex_unlock(&mdev->hw_lock);

        mutex_lock(&fctx->lock);
        fctx->bufs[req.cmd_handle].in_flight--;
        mutex_unlock(&fctx->lock);

        if (copy_to_user((void __user *)arg, &req, sizeof(req)))
            return -EFAULT;
        return 0;
    }
    default:
        return -ENOTTY;
    }
}

static const struct file_operations mdla_fops = {
    .owner = THIS_MODULE,
    .open = mdla_open,
    .release = mdla_release,
    .mmap = mdla_mmap,
    .unlocked_ioctl = mdla_ioctl,
};

static int mtk_mdla_probe(struct platform_device *pdev)
{
    struct mdla_dev *mdev;
    int ret;

    mdev = devm_kzalloc(&pdev->dev, sizeof(*mdev), GFP_KERNEL);
    if (!mdev)
        return -ENOMEM;

    mdev->dev = &pdev->dev;
    mutex_init(&mdev->hw_lock);
    mdev->base = devm_platform_ioremap_resource(pdev, 0);
    if (IS_ERR(mdev->base))
        return PTR_ERR(mdev->base);

    mdev->magic = readl(mdev->base + 0x00);
    mdev->version = readl(mdev->base + 0x04);
    mdev->ram_iova = readl(mdev->base + 0x08);
    if (mdev->magic != 0x4d444c41U) {
        dev_err(&pdev->dev, "bad mdla magic: 0x%08x\n", mdev->magic);
        return -ENODEV;
    }

    ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
    if (ret)
        return ret;

    if (of_property_present(pdev->dev.of_node, "memory-region")) {
        ret = devm_of_reserved_mem_device_init(&pdev->dev);
        if (ret)
            return dev_err_probe(&pdev->dev, ret, "cannot attach DMA pool\n");
    }

    mdev->miscdev.minor = MISC_DYNAMIC_MINOR;
    mdev->miscdev.name = "mdla0";
    mdev->miscdev.fops = &mdla_fops;
    mdev->miscdev.mode = 0666;

    ret = misc_register(&mdev->miscdev);
    if (ret)
        return ret;

    g_mdla = mdev;
    platform_set_drvdata(pdev, mdev);
    dev_info(&pdev->dev, "MT6989 MDLA 5.1 NPU /dev/mdla0 ready (ver=0x%08x ram_iova=0x%08x)\n",
        mdev->version, mdev->ram_iova);
    return 0;
}

static void mtk_mdla_remove(struct platform_device *pdev)
{
    struct mdla_dev *mdev = platform_get_drvdata(pdev);
    g_mdla = NULL;
    misc_deregister(&mdev->miscdev);
}

static const struct of_device_id mtk_mdla_of_match[] = {
    { .compatible = "mediatek,mt6989-mdla5-virt" },
    { }
};
MODULE_DEVICE_TABLE(of, mtk_mdla_of_match);

static struct platform_driver mtk_mdla_driver = {
    .probe = mtk_mdla_probe,
    .remove = mtk_mdla_remove,
    .driver = {
        .name = "mtk-mdla-virt",
        .of_match_table = mtk_mdla_of_match,
    },
};

module_platform_driver(mtk_mdla_driver);
MODULE_LICENSE("Dual MIT/GPL");
MODULE_DESCRIPTION("MediaTek MT6989 MDLA 5.1 Virtual NPU Driver (/dev/mdla0)");
