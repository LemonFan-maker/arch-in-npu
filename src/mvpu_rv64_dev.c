#include "mvpu_rv64_internal.h"

_Static_assert(offsetof(struct mvpu_virtio_blk_state, queue_used_hi) ==
    offsetof(struct mvpu_virtio_blk_state, queue_desc_lo) + 20U, "virtio-blk queue address layout");
_Static_assert(offsetof(struct mvpu_virtio_vq, used_hi) ==
    offsetof(struct mvpu_virtio_vq, desc_lo) + 20U, "virtio-net queue address layout");

COLD_FN
uint64_t mmio_read(struct vm64_ctx *v, uint64_t addr, uint32_t size)
{
    uint64_t res = 0ULL;
    if (v->smp_mode) {
#ifdef HOST_SIM
        if (addr >= 0x10001000ULL && addr < 0x10021000ULL) {
            smp_wb_flush_all(v);
            smp_wb_flush_peer(v, 1U);
        }
#endif
        smp_pub_flush(v);
        smp_amo_release(v);
        smp_dev_lock(v->vlm_locks, v->hart_id);
    }
    if (addr >= 0x0c000000ULL && addr < 0x10000000ULL) {
        struct mvpu_plic_state *pl = v->plic;
        uint32_t off = (uint32_t)(addr - 0x0c000000ULL);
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

    if (addr >= 0x10000000ULL && addr < 0x10000100ULL) {
        struct mvpu_uart_state *u = v->uart;
        uint32_t reg = (uint32_t)(addr & 7U);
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

    if (addr >= 0x10001000ULL && addr < 0x10003000ULL) {
        struct mvpu_virtio_blk_state *b = v->vblk;
        struct mvpu_virtio_net_state *n = v->vnet;
        int net = addr >= 0x10002000ULL;
        uint32_t off = (uint32_t)addr & 0xfffU;
        uint32_t qs = net ? n->queue_sel : b->queue_sel;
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
            if (qs < (net ? 2U : 1U)) res = net ? 64ULL : 128ULL;
            break;
        case 0x044:
            if (qs < (net ? 2U : 1U)) res = net ? n->q[qs].ready : b->queue_ready;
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

    if (addr >= 0x10020000ULL && addr < 0x10021000ULL) {
        struct mvpu_mdla_mmio_state *m = v->mdla;
        uint32_t off = (uint32_t)(addr - 0x10020000ULL);
        uint64_t *gpas[3] = { &m->src_gpa, &m->wt_gpa, &m->dst_gpa };
        if (off >= 0x20U && off < 0x38U) {
            uint64_t gv = *gpas[(off - 0x20U) >> 3];
            res = (off & 4U) ? (uint32_t)(gv >> 32) : ((size == 8U) ? gv : (uint32_t)gv);
        } else switch (off) {
        case 0x00: res = 0x4d444c41ULL; break;
        case 0x04: res = 0x00050001ULL; break;
        case 0x08: res = v->ram_iova; break;
        case 0x0c: res = m->status; break;
        case 0x10: res = m->ip_us; break;
        case 0x14: res = m->cores; break;
        case 0x18: res = m->op; break;
        case 0x38: res = m->dim_m; break;
        case 0x3c: res = m->dim_k; break;
        case 0x40: res = m->dim_n; break;
        case 0x44: res = m->shift; break;
        case 0x48: res = m->mult; break;
        default: break;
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
    if (v->smp_mode) {
#ifdef HOST_SIM
        if (addr >= 0x10001000ULL && addr < 0x10021000ULL) {
            smp_wb_flush_all(v);
            smp_wb_flush_peer(v, 1U);
        }
#endif
        smp_pub_flush(v);
        smp_amo_release(v);
        smp_dev_lock(v->vlm_locks, v->hart_id);
    }
    if (addr >= 0x0c000000ULL && addr < 0x10000000ULL) {
        struct mvpu_plic_state *pl = v->plic;
        uint32_t off = (uint32_t)(addr - 0x0c000000ULL);
        if (off < 0x80U) pl->prio[off >> 2] = (uint32_t)val & 7U;
        else if (off == 0x2080U) pl->enable = (uint32_t)val;
        else if (off == 0x2180U) pl->enable1 = (uint32_t)val;
        else if (off == 0x201000U) pl->threshold = (uint32_t)val & 7U;
        else if (off == 0x203000U) pl->threshold1 = (uint32_t)val & 7U;
        else if (off == 0x201004U) {
            uint32_t irq = (uint32_t)val;
            if (irq < 32U) pl->claimed &= ~(1U << irq);
        }
        plic_update_seip(v);
        goto out;
    }

    if (addr >= 0x10000000ULL && addr < 0x10000100ULL) {
        struct mvpu_uart_state *u = v->uart;
        uint32_t reg = (uint32_t)(addr & 7U);
        if (u->lcr & 0x80U) {
            if (reg == 0U) { u->dll = (uint8_t)val; goto out; }
            if (reg == 1U) { u->dlm = (uint8_t)val; goto out; }
        }
        switch (reg) {
        case 0: uart_putc(v, (uint8_t)val); break;
        case 1: u->ier = (uint8_t)val; plic_update_seip(v); break;
        case 3: u->lcr = (uint8_t)val; break;
        case 4: u->mcr = (uint8_t)val; break;
        case 7: u->scr = (uint8_t)val; break;
        }
        goto out;
    }

    if (addr >= 0x10001000ULL && addr < 0x10003000ULL) {
        struct mvpu_virtio_blk_state *b = v->vblk;
        struct mvpu_virtio_net_state *n = v->vnet;
        int net = addr >= 0x10002000ULL;
        uint32_t off = (uint32_t)addr & 0xfffU;
        uint32_t value = (uint32_t)val;
        uint32_t qs = net ? n->queue_sel : b->queue_sel;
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
            if (qs < (net ? 2U : 1U)) *(net ? &n->q[qs].num : &b->queue_num) = value;
            break;
        case 0x044:
            if (qs < (net ? 2U : 1U)) *(net ? &n->q[qs].ready : &b->queue_ready) = value;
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
            if (!net || qs < 2U) {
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

    if (addr >= 0x10020000ULL && addr < 0x10021000ULL) {
        struct mvpu_mdla_mmio_state *m = v->mdla;
        uint32_t off = (uint32_t)(addr - 0x10020000ULL);
        uint64_t *gpas[3] = { &m->src_gpa, &m->wt_gpa, &m->dst_gpa };
        if (off >= 0x20U && off < 0x38U) {
            uint64_t *gp = gpas[(off - 0x20U) >> 3];
            if (off & 4U) *gp = (*gp & 0xffffffffULL) | (val << 32);
            else *gp = (size == 8U) ? val : ((*gp & 0xffffffff00000000ULL) | (uint32_t)val);
        } else switch (off) {
        case 0x18: m->op = (uint32_t)val; break;
        case 0x38: m->dim_m = (uint32_t)val; break;
        case 0x3c: m->dim_k = (uint32_t)val; break;
        case 0x40: m->dim_n = (uint32_t)val; break;
        case 0x44: m->shift = (uint32_t)val; break;
        case 0x48: m->mult = (uint32_t)val; break;
        case 0x4c:
            m->doorbell = (uint32_t)val;
            v->exit_code = MVPU64_EXIT_MDLA;
            break;
        }
    }
out:
    if (v->smp_mode) smp_dev_unlock(v->vlm_locks, v->hart_id);
}

COLD_FN

void handle_sbi(struct vm64_ctx *v)
{
    struct mvpu_rv64_cpu *c = &v->s->cpu;
    uint64_t eid = c->x[17];
    uint64_t fid = c->x[16];
    uint64_t a0 = c->x[10];

    if (eid == 0x00ULL) {
        c->stimecmp = a0;
        c->sip &= ~(1ULL << 5);
        c->x[10] = 0ULL;
        return;
    }
    if (eid == 0x01ULL) {
        uart_putc(v, (uint8_t)a0);
        c->x[10] = 0ULL;
        return;
    }
    if (eid == 0x02ULL) {
        if (v->rx_head != v->rx_tail) {
            c->x[10] = v->ctrl->rx_buf[v->rx_tail];
            v->rx_tail = (v->rx_tail + 1U) & MVPU64_RX_MASK;
        } else {
            c->x[10] = ~0ULL;
        }
        return;
    }
    if (eid == 0x08ULL) {
        v->exit_code = MVPU64_EXIT_POWEROFF;
        return;
    }
    if (eid >= 0x03ULL && eid <= 0x07ULL) {
        tlb_flush(v);
        c->x[10] = 0ULL;
        return;
    }
    if (eid == 0x10ULL) {
        c->x[10] = 0ULL;
        if (fid == 0ULL) c->x[11] = 0x00000002ULL;
        else if (fid == 1ULL) c->x[11] = 0x4d565055ULL;
        else if (fid == 2ULL) c->x[11] = 1ULL;
        else if (fid == 3ULL) {
            if (a0 == 0x10ULL || a0 == 0x54494d45ULL || a0 == 0x53525354ULL ||
                a0 == 0x52464e43ULL || a0 == 0x48534dULL || a0 == 0x735049ULL || a0 <= 0x08ULL)
                c->x[11] = 1ULL;
            else
                c->x[11] = 0ULL;
        } else {
            c->x[11] = 0ULL;
        }
        return;
    }
    if (eid == 0x54494d45ULL) {
        c->stimecmp = a0;
        c->sip &= ~(1ULL << 5);
        c->x[10] = 0ULL;
        c->x[11] = 0ULL;
        return;
    }
    if (eid == 0x53525354ULL) {
        v->exit_code = (a0 == 0ULL) ? MVPU64_EXIT_POWEROFF : MVPU64_EXIT_REBOOT;
        c->x[10] = 0ULL;
        c->x[11] = 0ULL;
        return;
    }
    if (eid == 0x52464e43ULL) {
        tlb_flush(v);
        if (v->smp_guest && v->vlm_locks) {
            if (v->smp_mode) {
                if (fid == 0ULL) {
                    smp_wb_flush_all(v);
                    smp_inv_l1(v);
                }
                smp_pub_flush(v);
                smp_amo_release(v);
                smp_dev_lock(v->vlm_locks, v->hart_id);
                if (fid == 0ULL) {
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
                tlb_flush(v);
                uint32_t ng = v->vlm_locks->rfence_gen + 1U;
                v->vlm_locks->rfence_gen = ng;
                v->ctrl->rfence_gen = ng;
            }
        }
        c->x[10] = 0ULL;
        c->x[11] = 0ULL;
        return;
    }
    if (eid == 0x735049ULL) {
        if (fid == 0ULL) {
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
            c->x[10] = 0ULL;
            c->x[11] = 0ULL;
            return;
        }
        c->x[10] = (uint64_t)-2LL;
        c->x[11] = 0ULL;
        return;
    }
    if (eid == 0x48534dULL) {
        if (fid == 0ULL) {
            if (v->smp_guest && v->amo_lock && a0 < MVPU64_MAX_HARTS) {
                v->ctrl->sbi_req_hart = (uint32_t)a0;
                v->ctrl->sbi_req_a0 = c->x[11];
                v->ctrl->sbi_req_a1 = c->x[12];
                v->exit_code = MVPU64_EXIT_SBI_HSM;
                c->x[10] = 0ULL;
                c->x[11] = 0ULL;
            } else {
                c->x[10] = (uint64_t)-3LL;
                c->x[11] = 0ULL;
            }
            return;
        }
        if (fid == 1ULL) {
            if (v->smp_guest && v->amo_lock) {
                v->amo_lock->hsm_state[v->hart_id] = 0U;
                v->exit_code = MVPU64_EXIT_SBI_HSM;
                c->x[10] = 0ULL;
                c->x[11] = 0ULL;
            } else {
                c->x[10] = (uint64_t)-2LL;
                c->x[11] = 0ULL;
            }
            return;
        }
        if (fid == 2ULL) {
            if (a0 >= MVPU64_MAX_HARTS || (!v->smp_guest && a0 != 0ULL)) {
                c->x[10] = (uint64_t)-3LL;
                c->x[11] = 0ULL;
            } else if (v->smp_guest && v->amo_lock) {
                c->x[10] = 0ULL;
                c->x[11] = v->amo_lock->hsm_state[a0] ? 0ULL : 1ULL; // STARTED=0 STOPPED=1
            } else {
                c->x[10] = 0ULL;
                c->x[11] = 0ULL;
            }
            return;
        }
        c->x[10] = (uint64_t)-2LL;
        c->x[11] = 0ULL;
        return;
    }
    c->x[10] = (uint64_t)-2LL;
    c->x[11] = 0ULL;
}
