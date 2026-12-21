// SPDX-License-Identifier: GPL-2.0-only
enum { OFF, ARMED, PENDING, HELD };

/* The hard IRQ never touches GP0, drains queues or takes the process lock. */
static irqreturn_t afe_irq(int irq, void *ctx)
{
    struct adc7470 *a = ctx;

    if (atomic_cmpxchg(&a->state, ARMED, PENDING) == ARMED) {
        disable_irq_nosync(irq);
        wake_up_interruptible(&a->wait);
    }
    return IRQ_HANDLED;
}

static void arm(struct adc7470 *a)
{
    if (gp_level(&a->port)) {
        atomic_set(&a->state, PENDING);
        wake_up_interruptible(&a->wait);
    } else {
        atomic_set(&a->state, ARMED);
        enable_irq(a->irq);
        /* A level rising across enable is latched by the GIC. */
        if (gp_level(&a->port))
            afe_irq(a->irq, a);
    }
}

static void mask_and_sync(struct adc7470 *a)
{
    if (atomic_xchg(&a->state, OFF) == ARMED)
        disable_irq(a->irq);
    else
        synchronize_irq(a->irq);
}

static int irq_control(struct adc7470 *a, unsigned int cmd)
{
    int rc = 0;

    switch (cmd) {
    case AFE_CONSUME:
        if (atomic_cmpxchg(&a->state, PENDING, HELD) != PENDING)
            rc = -EAGAIN;
        else
            synchronize_irq(a->irq);
        break;
    case AFE_REARM:
        if (atomic_read(&a->state) != HELD)
            rc = -EINVAL;
        else
            arm(a);
        break;
    default:
        rc = -ENOTTY;
    }
    return rc;
}
