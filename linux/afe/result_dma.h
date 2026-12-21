// SPDX-License-Identifier: GPL-2.0-only
// One outstanding simple-mode S2MM transaction. No physical addresses in the UAPI.
#ifdef __KERNEL__
#include <linux/dmaengine.h>
#include <linux/dma-mapping.h>
#include <linux/iopoll.h>
#include <linux/completion.h>
#endif

#define RESULT_SLOTS 32
#define RESULT_STRIDE 4096
#define RESULT_SPACE (RESULT_SLOTS * RESULT_STRIDE)
struct result_dma {
    struct dma_chan *chan;
    struct completion done;
    void *mem;
    dma_addr_t addr;
    dma_cookie_t cookie;
    u32 count, slot, before, expected_bank;
    bool active, broken, delivered;
    int error;
    struct afe_packet packet;
};

static void result_callback(void *arg, const struct dmaengine_result *result)
{
    struct result_dma *d = arg;

    d->error = !result || result->result != DMA_TRANS_NOERROR || result->residue ? -EIO : 0;
    complete(&d->done);
}

static int result_open(struct result_dma *d, struct device *dev, struct afe_port *p)
{
    struct device *owner;
    int rc = -ENOMEM;

    if (!device_property_present(dev, "dmas"))
        return 0;
    if (gp_read(p, AFL2_REG_DMA_CAP) != 0x44530101)
        return -ENODEV;
    d->chan = dma_request_chan(dev, "results");
    if (IS_ERR(d->chan)) {
        rc = PTR_ERR(d->chan);
        d->chan = NULL;
        return rc;
    }
    owner = dmaengine_get_dma_device(d->chan);
    if (dma_get_mask(owner) < DMA_BIT_MASK(28)) {
        rc = -ERANGE;
        goto release;
    }
    d->mem = dma_alloc_coherent(owner, RESULT_SPACE, &d->addr, GFP_KERNEL);
    if (!d->mem)
        goto release;
    if (!IS_ALIGNED(d->addr, RESULT_STRIDE) || d->addr > SZ_256M - RESULT_SPACE) {
        dma_free_coherent(owner, RESULT_SPACE, d->mem, d->addr);
        rc = -ERANGE;
        goto release;
    }
    init_completion(&d->done);
    return 0;
release:
    dma_release_channel(d->chan);
    d->chan = NULL;
    return rc;
}

static int result_cancel(struct result_dma *d, struct afe_port *p)
{
    u32 status;
    int rc;

    if (!d->chan || !d->active)
        return d->broken ? -EIO : 0;
    rc = dmaengine_terminate_sync(d->chan);
    /* This BSP can return zero even after a channel stop error.
     * Require the independent S2MM reset observed by the PL banks. */
    if (!rc)
        rc = read_poll_timeout(gp_read, status, !status, 10, 20000, false,
                               p, AFL2_REG_DMA_CTRL);
    d->broken = !!rc;
    d->active = false;
    return rc;
}

static void result_release(struct result_dma *d)
{
    if (!d->chan)
        return;
    if (!d->broken)
        dma_free_coherent(dmaengine_get_dma_device(d->chan), RESULT_SPACE, d->mem, d->addr);
    else
        pr_err("adc7470: uncertain DMA stop, quarantined coherent ring\n");
    dma_release_channel(d->chan);
    d->chan = NULL;
}

static int result_begin(struct result_dma *d, struct afe_port *p, u32 count)
{
    struct dma_async_tx_descriptor *tx;
    unsigned int offset = d->slot * RESULT_STRIDE;
    u32 state;
    int rc;

    if (!d->chan || d->broken)
        return -ENODEV;
    if (!count || count > AFL2_SEQ_MAX || d->active)
        return -EINVAL;
    state = gp_read(p, AFL2_REG_DMA_CTRL);
    if (state & 0x3f || gp_read(p, AFL2_REG_SEQ_CTRL) & AFL2_SEQ_BUSY)
        return -EBUSY;
    d->before = gp_read(p, AFL2_REG_DMA_RECEIPT) >> 16;
    d->expected_bank = (state >> 6) & 1;
    reinit_completion(&d->done);
    memset(d->mem + offset, 0, count * 32);
    dma_wmb();
    tx = dmaengine_prep_slave_single(d->chan, d->addr + offset, count * 32,
                                     DMA_DEV_TO_MEM, DMA_PREP_INTERRUPT | DMA_CTRL_ACK);
    if (!tx)
        return -ENOMEM;
    tx->callback_result = result_callback;
    tx->callback_param = d;
    d->cookie = dmaengine_submit(tx);
    if (dma_submit_error(d->cookie))
        return -EIO;
    d->active = true;
    d->delivered = false;
    d->count = count;
    dma_async_issue_pending(d->chan);
    rc = gp_write(p, AFL2_REG_DMA_CTRL, 1);
    if (rc || !(gp_read(p, AFL2_REG_DMA_CTRL) & 1)) {
        result_cancel(d, p);
        return -EIO;
    }
    return 0;
}

static int result_take(struct result_dma *d, struct afe_port *p, void __user *user)
{
    u32 status, receipt;
    struct afe_packet *packet = &d->packet;

    if (!d->active || d->delivered)
        return -EINVAL;
    if (!try_wait_for_completion(&d->done))
        return -EAGAIN;
    status = gp_read(p, AFL2_REG_DMA_CTRL);
    receipt = gp_read(p, AFL2_REG_DMA_RECEIPT);
    if (d->error || dma_async_is_tx_complete(d->chan, d->cookie, NULL, NULL) != DMA_COMPLETE ||
        (status & 63) != 1 || (receipt >> 16) != ((d->before + 1) & 65535) ||
        (receipt & 127) != d->count || ((receipt >> 7) & 1) != d->expected_bank)
        return -EIO;
    dma_rmb();
    memset(packet, 0, sizeof(*packet));
    packet->count = d->count;
    packet->receipt = receipt;
    packet->slot = d->slot;
    memcpy(packet->sample, d->mem + d->slot * RESULT_STRIDE, d->count * 32);
    if (copy_to_user(user, packet, sizeof(*packet)))
        return -EFAULT;
    d->delivered = true;
    return 0;
}

/* Once TR_RESULT clears OWNED, the ordinary SEQ clear releases the DMA slot. */
static int result_batch(struct result_dma *d, struct afe_port *p, struct afe_batch *b)
{
    unsigned int i;
    bool release = false;

    if (!d->active || b->count > AFE_MAX)
        return gp_batch(p, b);
    b->done = 0;
    for (i = 0; i < b->count; i++) {
        struct afe_op *op = &b->op[i];
        if (!op->write)
            continue;
        if (op->offset == AFL2_REG_TR_RESULT && !d->delivered)
            return -EBUSY;
        if (op->offset == AFL2_REG_SEQ_CTRL && d->delivered)
            release = true;
        if (op->offset == AFL2_REG_ARM_PLAN &&
            (d->delivered || ((op->value >> 16) & 31) != d->count))
            return -EINVAL;
    }
    {
        int rc = gp_batch(p, b);
        if (rc || !release)
            return rc;
    }
    if (gp_write(p, AFL2_REG_DMA_CTRL, 0))
        return -EIO;
    d->slot = (d->slot + 1) % RESULT_SLOTS;
    d->active = false;
    return 0;
}
