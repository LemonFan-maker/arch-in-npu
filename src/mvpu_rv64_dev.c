#include "mvpu_rv64_internal.h"

_Static_assert(offsetof(struct mvpu_virtio_blk_state, queue_used_hi) ==
    offsetof(struct mvpu_virtio_blk_state, queue_desc_lo) + 20U, "virtio-blk queue address layout");
_Static_assert(offsetof(struct mvpu_virtio_vq, used_hi) ==
    offsetof(struct mvpu_virtio_vq, desc_lo) + 20U, "virtio-net queue address layout");
_Static_assert(offsetof(struct mvpu_mdla_mmio_state, op) ==
    offsetof(struct mvpu_mdla_mmio_state, status) + 12U, "mdla header layout");
_Static_assert(offsetof(struct mvpu_mdla_mmio_state, dst_gpa) ==
    offsetof(struct mvpu_mdla_mmio_state, src_gpa) + 16U, "mdla gpa layout");
_Static_assert(offsetof(struct mvpu_mdla_mmio_state, doorbell) ==
    offsetof(struct mvpu_mdla_mmio_state, dim_m) + 20U, "mdla dims layout");

static COLD_FN void mmio_smp_enter(struct vm64_ctx *v, uint32_t a)
{
#ifdef HOST_SIM
    if (a >= 0x10001000U && a < 0x10021000U) {
        smp_wb_flush_all(v);
        smp_wb_flush_peer(v, 1U);
    }
#else
    (void)a;
#endif
    smp_pub_flush(v);
    smp_amo_release(v);
    smp_dev_lock(v->vlm_locks, v->hart_id);
}

COLD_FN
uint64_t mmio_read(struct vm64_ctx *v, uint64_t addr, uint32_t size)
{
    if ((uint32_t)(addr >> 32) != 0U)
        return 0ULL;
    uint32_t a = (uint32_t)addr;
    uint64_t res = 0ULL;
    if (v->smp_mode)
        mmio_smp_enter(v, a);
    if (a >= 0x0c000000U && a < 0x10000000U) {
        struct mvpu_plic_state *pl = v->plic;
        uint32_t off = a - 0x0c000000U;
        if (off < 0x80U) res = pl->prio[off >> 2];
        else if (off == 0x1000U) res = pl->pending;
        else if (off == 0x2080U) res = pl->enable; // s-mode ctx1
        else if (off == 0x2180U) res = pl->enable1; // s-mode ctx3
        else if (off == 0x201000U) res = pl->threshold;
        else if (off == 0x203000U) res = pl->threshold1;
        else if (off == 0x201004U) {
            uint32_t active = pl->pending & pl->enable & ~pl->claimed;
            uint32_t best_irq = 0U, best_prio = pl->threshold;
            for (uint32_t irq = 1; irq < 32; irq++) {
                if ((active & (1U << irq)) && pl->prio[irq] > best_prio) {
                    best_prio = pl->prio[irq];
                    best_irq = irq;
                }
            }
            if (best_irq) {
                pl->pending &= ~(1U << best_irq);
                pl->claimed |= (1U << best_irq);
                plic_update_seip(v);
            }
            res = best_irq;
        }
        goto out;
    }

    if (a >= 0x10000000U && a < 0x10000100U) {
        struct mvpu_uart_state *u = v->uart;
        uint32_t reg = a & 7U;
        if (u->lcr & 0x80U) {
            if (reg == 0U) { res = u->dll; goto out; }
            if (reg == 1U) { res = u->dlm; goto out; }
        }
        switch (reg) {
        case 0:
            if (v->rx_head != v->rx_tail) {
                uint8_t ch = v->ctrl->rx_buf[v->rx_tail];
                v->rx_tail = (v->rx_tail + 1U) & MVPU64_RX_MASK;
                plic_update_seip(v);
                res = ch;
            }
            break;
        case 1: res = u->ier; break;
        case 2:
            if (v->rx_head != v->rx_tail && (u->ier & 1U)) res = 0x04ULL;
            else if (u->ier & 2U) res = 0x02ULL;
            else res = 0x01ULL;
            break;
        case 3: res = u->lcr; break;
        case 4: res = u->mcr; break;
        case 5: res = 0x60ULL | ((v->rx_head != v->rx_tail) ? 1ULL : 0ULL); break;
        case 6: res = 0xb0ULL; break;
        case 7: res = u->scr; break;
        }
        goto out;
    }

    if (a >= 0x10001000U && a < 0x10003000U) {
        struct mvpu_virtio_blk_state *b = v->vblk;
        struct mvpu_virtio_net_state *n = v->vnet;
        int net = a >= 0x10002000U;
        uint32_t off = a & 0xfffU;
        uint32_t qs = net ? n->queue_sel : b->queue_sel;
        uint32_t max_q = net ? 2U : 1U;
        switch (off) {
        case 0x000: res = 0x74726976ULL; break;
        case 0x004: res = 2ULL; break;
        case 0x008: res = net ? 1ULL : 2ULL; break;
        case 0x00c: res = 0x4d565055ULL; break;
        case 0x010: {
            uint32_t sel = net ? n->device_features_sel : b->device_features_sel;
            if (sel == 1U) res = 1ULL;
            else if (net && sel == 0U) res = 0x00010020ULL;
            break;
        }
        case 0x034:
            if (qs < max_q) res = 128ULL;
            break;
        case 0x044:
            if (qs < max_q) res = net ? n->q[qs].ready : b->queue_ready;
            break;
        case 0x060: res = net ? n->interrupt_status : b->interrupt_status; break;
        case 0x070: res = net ? n->status : b->status; break;
        default:
            if (off >= 0x100U && off < 0x108U) {
                uint64_t cfg = net ?
                    (uint64_t)n->mac[0] | ((uint64_t)n->mac[1] << 8) |
                    ((uint64_t)n->mac[2] << 16) | ((uint64_t)n->mac[3] << 24) |
                    ((uint64_t)n->mac[4] << 32) | ((uint64_t)n->mac[5] << 40) |
                    ((uint64_t)n->link_status << 48) : b->disk_sectors;
                res = cfg >> ((off - 0x100U) * 8U);
            }
            break;
        }
        goto out;
    }

    if (a >= 0x10020000U && a < 0x10021000U) {
        struct mvpu_mdla_mmio_state *m = v->mdla;
        uint32_t off = a - 0x10020000U;
        if (off >= 0x20U && off < 0x38U) {
            uint64_t gv = (&m->src_gpa)[(off - 0x20U) >> 3];
            res = (off & 4U) ? (uint32_t)(gv >> 32) : ((size == 8U) ? gv : (uint32_t)gv);
        } else if (off >= 0x0cU && off <= 0x18U && !(off & 3U)) {
            res = ((uint32_t *)&m->status)[(off - 0x0cU) >> 2];
        } else if (off >= 0x38U && off <= 0x48U && !(off & 3U)) {
            res = ((uint32_t *)&m->dim_m)[(off - 0x38U) >> 2];
        } else if (off == 0x00U) {
            res = 0x4d444c41ULL;
        } else if (off == 0x04U) {
            res = 0x00050001ULL;
        } else if (off == 0x08U) {
            res = v->ram_iova;
        }
    }
out:
    if (v->smp_mode) {
        smp_dev_unlock(v->vlm_locks, v->hart_id);
        smp_sync_peer(v);
    }
    return res;
}

COLD_FN
void mmio_write(struct vm64_ctx *v, uint64_t addr, uint64_t val, uint32_t size)
{
    if ((uint32_t)(addr >> 32) != 0U)
        return;
    uint32_t a = (uint32_t)addr;
    if (v->smp_mode)
        mmio_smp_enter(v, a);
    if (a >= 0x0c000000U && a < 0x10000000U) {
        struct mvpu_plic_state *pl = v->plic;
        uint32_t off = a - 0x0c000000U;
        uint32_t v32 = (uint32_t)val;
        if (off < 0x80U) pl->prio[off >> 2] = v32 & 7U;
        else if (off == 0x2080U) pl->enable = v32;
        else if (off == 0x2180U) pl->enable1 = v32;
        else if (off == 0x201000U) pl->threshold = v32 & 7U;
        else if (off == 0x203000U) pl->threshold1 = v32 & 7U;
        else if (off == 0x201004U && v32 < 32U) pl->claimed &= ~(1U << v32);
        plic_update_seip(v);
        goto out;
    }

    if (a >= 0x10000000U && a < 0x10000100U) {
        struct mvpu_uart_state *u = v->uart;
        uint32_t reg = a & 7U;
        uint8_t b8 = (uint8_t)val;
        if (u->lcr & 0x80U) {
            if (reg == 0U) { u->dll = b8; goto out; }
            if (reg == 1U) { u->dlm = b8; goto out; }
        }
        switch (reg) {
        case 0: uart_putc(v, b8); break;
        case 1: u->ier = b8; plic_update_seip(v); break;
        case 3: u->lcr = b8; break;
        case 4: u->mcr = b8; break;
        case 7: u->scr = b8; break;
        }
        goto out;
    }

    if (a >= 0x10001000U && a < 0x10003000U) {
        struct mvpu_virtio_blk_state *b = v->vblk;
        struct mvpu_virtio_net_state *n = v->vnet;
        int net = a >= 0x10002000U;
        uint32_t off = a & 0xfffU;
        uint32_t value = (uint32_t)val;
        uint32_t qs = net ? n->queue_sel : b->queue_sel;
        uint32_t max_q = net ? 2U : 1U;
        uint32_t *isr = net ? &n->interrupt_status : &b->interrupt_status;
        switch (off) {
        case 0x014: *(net ? &n->device_features_sel : &b->device_features_sel) = value; break;
        case 0x020: {
            uint32_t sel = net ? n->driver_features_sel : b->driver_features_sel;
            if (sel < 2U)
                (net ? n->driver_features : b->driver_features)[sel] = value;
            break;
        }
        case 0x024: *(net ? &n->driver_features_sel : &b->driver_features_sel) = value; break;
        case 0x030: *(net ? &n->queue_sel : &b->queue_sel) = value; break;
        case 0x038:
            if (qs < max_q) *(net ? &n->q[qs].num : &b->queue_num) = value;
            break;
        case 0x044:
            if (qs < max_q) *(net ? &n->q[qs].ready : &b->queue_ready) = value;
            break;
        case 0x050:
            if (!net) {
                b->notify_pending = 1U;
                v->exit_code = MVPU64_EXIT_VIRTIO_BLK;
            } else if (value < 2U) {
                n->notify_mask |= 1U << value;
                if (value == 1U) v->exit_code = MVPU64_EXIT_VIRTIO_NET;
            }
            break;
        case 0x064:
            *isr &= ~value;
            if (!*isr) goto clear_virtio_irq;
            break;
        case 0x070:
            *(net ? &n->status : &b->status) = value;
            if (val == 0ULL) {
                if (net) {
                    n->q[0].ready = n->q[1].ready = 0U;
                    n->q[0].last_avail_idx = n->q[1].last_avail_idx = 0U;
                    n->notify_mask = 0U;
                } else {
                    b->queue_ready = 0U;
                    b->last_avail_idx = 0U;
                }
                *isr = 0U;
                goto clear_virtio_irq;
            }
            break;
        case 0x080: case 0x084: case 0x090: case 0x094: case 0x0a0: case 0x0a4:
            if (qs < max_q) {
                uint32_t word_off = ((off - 0x80U) >> 4) * 8U + (off & 4U);
                uint8_t *queue = net ?
                    (uint8_t *)&n->q[qs] + offsetof(struct mvpu_virtio_vq, desc_lo) :
                    (uint8_t *)b + offsetof(struct mvpu_virtio_blk_state, queue_desc_lo);
                *(uint32_t *)(queue + word_off) = value;
            }
            break;
        }
        goto out;
clear_virtio_irq:
        v->plic->pending &= ~(net ? (1U << 2) : (1U << 1));
        plic_update_seip(v);
        goto out;
    }

    if (a >= 0x10020000U && a < 0x10021000U) {
        struct mvpu_mdla_mmio_state *m = v->mdla;
        uint32_t off = a - 0x10020000U;
        if (off >= 0x20U && off < 0x38U) {
            uint64_t *gp = &(&m->src_gpa)[(off - 0x20U) >> 3];
            if (off & 4U) *gp = (*gp & 0xffffffffULL) | (val << 32);
            else *gp = (size == 8U) ? val : ((*gp & 0xffffffff00000000ULL) | (uint32_t)val);
        } else if (off == 0x18U) {
            m->op = (uint32_t)val;
        } else if (off >= 0x38U && off <= 0x4cU && !(off & 3U)) {
            ((uint32_t *)&m->dim_m)[(off - 0x38U) >> 2] = (uint32_t)val;
            if (off == 0x4cU)
                v->exit_code = MVPU64_EXIT_MDLA;
        }
    }
out:
    if (v->smp_mode) smp_dev_unlock(v->vlm_locks, v->hart_id);
}

COLD_FN
void handle_sbi(struct vm64_ctx *v)
{
    struct mvpu_rv64_cpu *c = &v->s->cpu;
    uint64_t a0 = c->x[10];
    int64_t err = 0;
    uint64_t val = 0ULL;
    if ((uint32_t)(c->x[17] >> 32) != 0U)
        goto unsup;
    uint32_t eid = (uint32_t)c->x[17];
    uint32_t fid = ((uint32_t)(c->x[16] >> 32) != 0U) ? 0xffffffffU : (uint32_t)c->x[16];

    if (eid == 0U || eid == 0x54494d45U) {
        c->stimecmp = a0;
        c->sip &= ~(1ULL << 5);
        c->x[10] = 0ULL;
        if (eid) c->x[11] = 0ULL;
        return;
    }
    if (eid == 0x01U) {
        uart_putc(v, (uint8_t)a0);
        c->x[10] = 0ULL;
        return;
    }
    if (eid == 0x02U) {
        if (v->rx_head != v->rx_tail) {
            c->x[10] = v->ctrl->rx_buf[v->rx_tail];
            v->rx_tail = (v->rx_tail + 1U) & MVPU64_RX_MASK;
        } else {
            c->x[10] = ~0ULL;
        }
        return;
    }
    if (eid == 0x08U) {
        v->exit_code = MVPU64_EXIT_POWEROFF;
        return;
    }
    if (eid >= 0x03U && eid <= 0x07U) {
        tlb_flush(v);
        c->x[10] = 0ULL;
        return;
    }
    if (eid == 0x10U) {
        if (fid == 0U) val = 0x00000002ULL;
        else if (fid == 1U) val = 0x4d565055ULL;
        else if (fid == 2U) val = 1ULL;
        else if (fid == 3U && (uint32_t)(a0 >> 32) == 0U) {
            uint32_t p = (uint32_t)a0;
            if (p <= 0x08U || p == 0x10U || p == 0x54494d45U || p == 0x53525354U ||
                p == 0x52464e43U || p == 0x48534dU || p == 0x735049U)
                val = 1ULL;
        }
        goto ret_sbi;
    }
    if (eid == 0x53525354U) {
        v->exit_code = (a0 == 0ULL) ? MVPU64_EXIT_POWEROFF : MVPU64_EXIT_REBOOT;
        goto ret_sbi;
    }
    if (eid == 0x52464e43U) {
        if (fid == 0U)
            v->ctrl->vlm_l2_flags |= 32U;
        tlb_flush(v);
        if (v->smp_guest && v->vlm_locks) {
            if (v->smp_mode) {
                if (fid == 0U) {
                    smp_wb_flush_all(v);
                    smp_inv_l1(v);
                }
                smp_pub_flush(v);
                smp_amo_release(v);
                smp_dev_lock(v->vlm_locks, v->hart_id);
                if (fid == 0U) {
                    v->vlm_locks->ifence_gen++;
                    v->ifence_gen = v->vlm_locks->ifence_gen;
                }
                uint32_t ng = v->vlm_locks->rfence_gen + 1U;
                v->vlm_locks->rfence_gen = ng;
                smp_dev_unlock(v->vlm_locks, v->hart_id);
                v->ctrl->rfence_gen = ng;
                v->vlm_locks->rfence_ack[v->hart_id] = ng;
#ifndef HOST_SIM
                __asm__ volatile("fence rw,rw" ::: "memory");
#else
                __sync_synchronize();
#endif
                uint32_t other = v->hart_id ^ 1U;
                while (v->vlm_locks->hart_active[other] &&
                    (int32_t)(v->vlm_locks->rfence_ack[other] - ng) < 0) {
                    if (v->vlm_locks->wb_req[v->hart_id])
                        smp_wb_service_req(v);
                    uint32_t cur_rg = v->vlm_locks->rfence_gen;
                    if (cur_rg != v->ctrl->rfence_gen) {
                        tlb_flush(v);
                        smp_inv_l1(v);
                        v->ctrl->rfence_gen = cur_rg;
                        v->vlm_locks->rfence_ack[v->hart_id] = cur_rg;
                        v->peer_inv_tail = v->vlm_locks->inv_head[other];
                    }
#ifdef HOST_SIM
                    sched_yield();
#endif
                }
                v->peer_inv_tail = v->vlm_locks->inv_head[other];
            } else {
                uint32_t ng = v->vlm_locks->rfence_gen + 1U;
                v->vlm_locks->rfence_gen = ng;
                v->ctrl->rfence_gen = ng;
            }
        }
        goto ret_sbi;
    }
    if (eid == 0x735049U) {
        if (fid != 0U)
            goto unsup;
        uint64_t a1 = c->x[11];
        uint32_t mask = (a1 == ~0ULL) ? ((1U << MVPU64_MAX_HARTS) - 1U) :
            ((a1 < 32ULL) ? (uint32_t)(a0 << a1) & ((1U << MVPU64_MAX_HARTS) - 1U) : 0U);
        if (v->smp_guest && v->vlm_locks) {
            if (v->smp_mode) { smp_pub_flush(v); smp_amo_release(v); }
            int need_exit = !v->smp_mode;
            for (uint32_t h = 0; h < MVPU64_MAX_HARTS; h++) {
                if (mask & (1U << h))
                    v->vlm_locks->ipi_pending[h] = 1U;
            }
#ifndef HOST_SIM
            __asm__ volatile("fence rw,rw" ::: "memory");
#else
            __sync_synchronize();
#endif
            for (uint32_t h = 0; h < MVPU64_MAX_HARTS; h++) {
                if ((mask & (1U << h)) && h != v->hart_id && !v->vlm_locks->hart_active[h])
                    need_exit = 1;
            }
            if (need_exit) {
                v->ctrl->sbi_req_mask = mask;
                v->exit_code = MVPU64_EXIT_SBI_IPI;
            }
        }
        if (mask & (1U << v->hart_id))
            c->sip |= (1ULL << 1);
        goto ret_sbi;
    }
    if (eid == 0x48534dU) {
        if (fid == 0U) {
            if (v->smp_guest && v->amo_lock && a0 < MVPU64_MAX_HARTS) {
                v->ctrl->sbi_req_hart = (uint32_t)a0;
                v->ctrl->sbi_req_a0 = c->x[11];
                v->ctrl->sbi_req_a1 = c->x[12];
                v->exit_code = MVPU64_EXIT_SBI_HSM;
            } else {
                err = -3;
            }
            goto ret_sbi;
        }
        if (fid == 1U) {
            if (v->smp_guest && v->amo_lock) {
                v->amo_lock->hsm_state[v->hart_id] = 0U;
                v->exit_code = MVPU64_EXIT_SBI_HSM;
            } else {
                err = -2;
            }
            goto ret_sbi;
        }
        if (fid == 2U) {
            if (a0 >= MVPU64_MAX_HARTS || (!v->smp_guest && a0 != 0ULL))
                err = -3;
            else if (v->smp_guest && v->amo_lock)
                val = v->amo_lock->hsm_state[a0] ? 0ULL : 1ULL; // STARTED=0 STOPPED=1
            goto ret_sbi;
        }
    }
unsup:
    err = -2;
ret_sbi:
    c->x[10] = (uint64_t)err;
    c->x[11] = val;
}
