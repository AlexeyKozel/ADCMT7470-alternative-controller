/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared by the Linux driver and the register-level host test. */
#ifndef ADC7470_ENGINE
#define ADC7470_ENGINE
#include "afe_gp0.h"
#include "afe_link_v2.h"

struct afe_port {
    void *base;
    __u32 (*read)(void *, __u32);
    void (*write)(void *, __u32, __u32);
    __u32 serial;
};

static __u32 gp_read(struct afe_port *p, __u32 r)
{
    return p->read(p->base, r);
}

static int gp_attach(struct afe_port *p)
{
    if (gp_read(p, AFL2_REG_ID) != AFL2_ID ||
        gp_read(p, AFL2_REG_VERSION) != AFL2_VERSION ||
        gp_read(p, AFL2_REG_HZ) != 50000000 ||
        gp_read(p, AFL2_REG_GP0_CAP) != AFE_CAP)
        return -ENODEV;
    p->serial = gp_read(p, AFL2_REG_GP0_ACK) & 65535;
    return 0;
}

/* Never retry a write, including a FIFO pop, after a failed receipt. */
static int gp_write(struct afe_port *p, __u32 r, __u32 v)
{
    __u32 ack;

    p->write(p->base, 0x800 + r, v);
    ack = gp_read(p, AFL2_REG_GP0_ACK);
    p->serial = (p->serial + 1) & 65535;
    if ((ack & 0x7fffffff) != ((r << 16) | p->serial))
        return -EIO;
    return ack >> 31 ? -EREMOTEIO : 0;
}

static int gp_allowed(const struct afe_op *op)
{
    __u32 r = op->offset;

    if ((r & 3) || op->write > 1)
        return 0;
    if (!op->write)
        return (r <= 0x34 && r != 0x14) ||
               (r >= 0x60 && r <= 0x94 && r != 0x74 && r != 0x84) ||
               (r >= 0x100 && r <= 0x14c && r != 0x138);
    /* POP belongs exclusively to FETCH. START through ARM_PLAN only. */
    return r == AFL2_REG_CTRL || r == AFL2_REG_CMD ||
           (r >= 0x20 && r <= 0x2c) || r == AFL2_REG_WD_LIMIT ||
           r == AFL2_REG_WD_KICK || (r == AFL2_REG_SEQ_CTRL && !op->value) ||
           (r >= 0x84 && r <= 0x8c) || (r >= 0x100 && r <= 0x13c);
}

static int gp_batch(struct afe_port *p, struct afe_batch *b)
{
    unsigned int i;

    b->done = 0;
    if (!b->count || b->count > AFE_MAX)
        return -EINVAL;
    for (i = 0; i < b->count; i++)
        if (!gp_allowed(&b->op[i]))
            return -EINVAL;
    for (i = 0; i < b->count; i++) {
        struct afe_op *op = &b->op[i];
        if (op->write) {
            int rc = gp_write(p, op->offset, op->value);
            if (rc)
                return rc;
        } else {
            op->value = gp_read(p, op->offset);
        }
        b->done++;
    }
    return 0;
}

static int gp_fetch(struct afe_port *p, struct afe_fetch *f)
{
    unsigned int i, level;
    int rc;

    f->events = f->records = 0;
    if (f->capacity > 32 || f->limit > 16)
        return -EINVAL;
    while (f->events < f->capacity) {
        level = gp_read(p, AFL2_REG_LEVELS) >> 16;
        if (level > 256)
            return -EIO;
        if (!level)
            break;
        for (i = 0; i < 4; i++)
            f->evt[f->events][i] = gp_read(p, AFL2_REG_EVT0 + i * 4);
        rc = gp_write(p, AFL2_REG_POP, 1);
        if (rc)
            return rc;
        f->events++;
    }
    while (f->records < f->limit) {
        level = gp_read(p, AFL2_REG_LOG_LEVEL);
        if (level > 256)
            return -EIO;
        if (!level)
            break;
        for (i = 0; i < 6; i++)
            f->log[f->records][i] = gp_read(p, AFL2_REG_LOG_FLAGS + i * 4);
        rc = gp_write(p, AFL2_REG_LOG_POP, 1);
        if (rc)
            return rc;
        f->records++;
    }
    f->log_level = gp_read(p, AFL2_REG_LOG_LEVEL);
    f->log_drops = gp_read(p, AFL2_REG_LOG_DROPS);
    f->drops = gp_read(p, AFL2_REG_DROP_COUNT);
    f->status = gp_read(p, AFL2_REG_STATUS);
    f->fault = gp_read(p, AFL2_REG_FAULT);
    f->report = gp_read(p, AFL2_REG_SEQ_CTRL);
    f->action = gp_read(p, AFL2_REG_TR_ACTION);
    f->levels = gp_read(p, AFL2_REG_LEVELS);
    return f->log_level > 256 || f->levels >> 16 > 256 ? -EIO : 0;
}

static int gp_level(struct afe_port *p)
{
    return (gp_read(p, AFL2_REG_LEVELS) >> 16) ||
           (gp_read(p, AFL2_REG_FAULT) & 255) ||
           (gp_read(p, AFL2_REG_SEQ_CTRL) & (AFL2_SEQ_DONE | AFL2_SEQ_FAILED)) ||
           (gp_read(p, AFL2_REG_TR_ACTION) & AFL2_TR_PENDING);
}
#endif
