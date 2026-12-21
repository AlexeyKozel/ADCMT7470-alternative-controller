// SPDX-License-Identifier: GPL-2.0-only
#include <linux/compat.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/irq.h>
#include <linux/kref.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/reset.h>
#include "engine.h"
#include "result_dma.h"

struct adc7470 {
    struct reset_control *fabric;
    struct miscdevice misc;
    struct kref refs;
    struct mutex lock;
    struct afe_port port;
    struct result_dma dma;
    void __iomem *regs;
    wait_queue_head_t wait;
    atomic_t state;
    int irq;
    bool opened, dead, poisoned;
};

static __u32 gp_rd(void *ctx, __u32 r)
{
    struct adc7470 *a = ctx;

    return readl(a->regs + r);
}

static void gp_wr(void *ctx, __u32 r, __u32 v)
{
    struct adc7470 *a = ctx;

    writel(v, a->regs + r);
}

static void drop(struct kref *k)
{
    kfree(container_of(k, struct adc7470, refs));
}

#include "irq_state.h"

static void stop(struct adc7470 *a)
{
    mask_and_sync(a);
    /* Abort once. Only the board adapter can attest analogue shutdown. */
    if (gp_read(&a->port, AFL2_REG_CTRL) == AFL2_ENABLE &&
        gp_write(&a->port, AFL2_REG_CTRL, AFL2_ENABLE | AFL2_ABORT))
        dev_warn(a->misc.parent, "AFE abort receipt unavailable\n");
    if (result_cancel(&a->dma, &a->port))
        dev_err(a->misc.parent, "S2MM stop unconfirmed\n");
    a->opened = false;
}

static int afe_open(struct inode *inode, struct file *file)
{
    struct adc7470 *a = container_of(file->private_data, struct adc7470, misc);
    int rc;

    mutex_lock(&a->lock);
    rc = a->dead || a->dma.broken ? -ENODEV : a->opened ? -EBUSY : gp_attach(&a->port);
    if (!rc) {
        kref_get(&a->refs);
        file->private_data = a;
        a->opened = true;
        a->poisoned = false;
        arm(a);
    }
    mutex_unlock(&a->lock);
    return rc;
}

static int afe_release(struct inode *inode, struct file *file)
{
    struct adc7470 *a = file->private_data;

    mutex_lock(&a->lock);
    if (!a->dead && !a->poisoned)
        stop(a);
    a->opened = false;
    mutex_unlock(&a->lock);
    kref_put(&a->refs, drop);
    return 0;
}

static __poll_t afe_poll(struct file *file, poll_table *table)
{
    struct adc7470 *a = file->private_data;

    poll_wait(file, &a->wait, table);
    if (READ_ONCE(a->dead))
        return EPOLLERR | EPOLLHUP;
    if (READ_ONCE(a->poisoned))
        return EPOLLERR;
    return atomic_read(&a->state) == PENDING ? EPOLLIN | EPOLLRDNORM : 0;
}

/* S9: GP0 and the only HP0 producer share FCLK_RESET0_N. No MMIO
 * between assert and release. Keep the same coherent ring and IRQ owner. */
static int restart_fabric(struct adc7470 *a)
{
    struct result_dma *d = &a->dma;
    int rc;

    if (!a->fabric || !d->chan)
        return -EOPNOTSUPP;
    mask_and_sync(a);
    a->poisoned = true;
    rc = dmaengine_terminate_sync(d->chan);
    if (rc)
        return rc;
    d->active = d->delivered = false;
    rc = reset_control_assert(a->fabric);
    if (rc)
        return rc;
    usleep_range(1000, 2000);
    rc = reset_control_deassert(a->fabric);
    if (rc)
        return rc;
    msleep(20);
    if (reset_control_status(a->fabric))
        return -EIO;
    /* BSP terminate_all resets S2MM and restores its interrupt enables. */
    if (dmaengine_terminate_sync(d->chan) || gp_attach(&a->port) ||
        gp_read(&a->port, AFL2_REG_DMA_CTRL) || gp_read(&a->port, AFL2_REG_CTRL) ||
        gp_read(&a->port, AFL2_REG_STATUS) || gp_read(&a->port, AFL2_REG_FAULT))
        return -EIO;
    d->broken = false;
    d->slot = 0;
    a->poisoned = false;
    arm(a);
    return 0;
}

static long afe_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    struct adc7470 *a = file->private_data;
    void __user *user = (void __user *)arg;
    union { struct afe_batch b; struct afe_fetch f; } u;
    int rc = 0, error;

    mutex_lock(&a->lock);
    if (!a->dead && cmd == AFE_RESTART) {
        rc = restart_fabric(a);
        goto out;
    }
    if (a->dead || a->poisoned) {
        rc = a->dead ? -ENODEV : -EIO;
        goto out;
    }
    switch (cmd) {
    case AFE_DMA_BEGIN:
        if (get_user(u.b.count, (u32 __user *)user))
            rc = -EFAULT;
        else
            rc = result_begin(&a->dma, &a->port, u.b.count);
        break;
    case AFE_DMA_TAKE:
        rc = result_take(&a->dma, &a->port, user);
        if (rc && rc != -EAGAIN)
            result_cancel(&a->dma, &a->port);
        break;
    case AFE_DMA_CANCEL: {
        bool active = a->dma.active;
        u32 before = gp_read(&a->port, AFL2_REG_DMA_CTRL);
        ktime_t start = ktime_get();
        rc = result_cancel(&a->dma, &a->port);
        if (active || rc)
            pr_info("adc7470: cancel active=%d dma=%x -> %x rc=%d us=%lld status=%x action=%x\n",
                    active, before, gp_read(&a->port, AFL2_REG_DMA_CTRL), rc,
                    (long long)ktime_us_delta(ktime_get(), start),
                    gp_read(&a->port, AFL2_REG_STATUS), gp_read(&a->port, AFL2_REG_TR_ACTION));
        break;
    }
    case AFE_CONSUME:
    case AFE_REARM:
        rc = irq_control(a, cmd);
        break;
    case AFE_IO:
    case AFE_FETCH:
        if (copy_from_user(&u, user, _IOC_SIZE(cmd))) {
            rc = -EFAULT;
            break;
        }
        if (cmd == AFE_IO)
            error = u.b.error = result_batch(&a->dma, &a->port, &u.b);
        else
            error = u.f.error = gp_fetch(&a->port, &u.f);
        /* The caller receives the committed prefix even on device error. */
        if (copy_to_user(user, &u, _IOC_SIZE(cmd)))
            rc = -EFAULT;
        if (rc || error == -EIO) {
            WRITE_ONCE(a->poisoned, true);
            stop(a);
            a->opened = true; /* exclusive until final close */
            wake_up_interruptible(&a->wait);
        }
        break;
    default:
        rc = -ENOTTY;
    }
out:
    mutex_unlock(&a->lock);
    return rc;
}

static const struct file_operations afe_ops = {
    .owner = THIS_MODULE, .open = afe_open, .release = afe_release,
    .poll = afe_poll, .unlocked_ioctl = afe_ioctl,
#ifdef CONFIG_COMPAT
    .compat_ioctl = compat_ptr_ioctl,
#endif
};

static int afe_probe(struct platform_device *pdev)
{
    struct device *dev = &pdev->dev;
    struct adc7470 *a;
    struct resource *res;
    int rc;

    a = kzalloc(sizeof(*a), GFP_KERNEL);
    if (!a)
        return -ENOMEM;
    kref_init(&a->refs);
    mutex_init(&a->lock);
    init_waitqueue_head(&a->wait);
    a->regs = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
    if (IS_ERR(a->regs)) {
        rc = PTR_ERR(a->regs);
        goto fail;
    }
    if (resource_size(res) < 4096 || (res->start & 4095)) {
        rc = -EINVAL;
        goto fail;
    }
    a->port = (struct afe_port){ .base = a, .read = gp_rd, .write = gp_wr };
    a->fabric = devm_reset_control_get_optional_exclusive(dev, NULL);
    if (IS_ERR(a->fabric)) {
        rc = PTR_ERR(a->fabric);
        goto fail;
    }
    rc = gp_attach(&a->port);
    if (rc)
        goto fail;
    a->irq = platform_get_irq(pdev, 0);
    if (a->irq < 0) {
        rc = a->irq;
        goto fail;
    }
    if (irq_get_trigger_type(a->irq) != IRQ_TYPE_LEVEL_HIGH) {
        rc = -EINVAL;
        goto fail;
    }
    rc = result_open(&a->dma, dev, &a->port);
    if (rc)
        goto fail;
    rc = request_irq(a->irq, afe_irq, IRQF_NO_AUTOEN, "adc7470-afe", a);
    if (rc)
        goto fail;
    if (num_possible_cpus() > 1 && cpu_online(1) &&
        irq_set_affinity(a->irq, cpumask_of(1)))
        dev_warn(dev, "check CPU1 IRQ affinity\n");
    a->misc = (struct miscdevice){ .minor = MISC_DYNAMIC_MINOR,
        .name = "adc7470-afe", .fops = &afe_ops, .parent = dev, .mode = 0600 };
    rc = misc_register(&a->misc);
    if (rc) {
        free_irq(a->irq, a);
        goto fail;
    }
    platform_set_drvdata(pdev, a);
    dev_info(dev, "AFL2 checked GP0, IRQ %d\n", a->irq);
    return 0;
fail:
    result_release(&a->dma);
    kref_put(&a->refs, drop);
    return rc;
}

static void afe_remove(struct platform_device *pdev)
{
    struct adc7470 *a = platform_get_drvdata(pdev);

    misc_deregister(&a->misc);
    mutex_lock(&a->lock);
    WRITE_ONCE(a->dead, true);
    if (a->opened && !a->poisoned)
        stop(a);
    free_irq(a->irq, a);
    result_release(&a->dma);
    mutex_unlock(&a->lock);
    wake_up_interruptible(&a->wait);
    kref_put(&a->refs, drop);
}

static const struct of_device_id afe_match[] = {
    { .compatible = "adcmt,7470-afe-gp0-v1" }, {}
};
MODULE_DEVICE_TABLE(of, afe_match);
static struct platform_driver afe_driver = {
    .probe = afe_probe, .remove = afe_remove,
    .driver = { .name = "adc7470-afe", .of_match_table = afe_match },
};
module_platform_driver(afe_driver);
MODULE_LICENSE("GPL");
