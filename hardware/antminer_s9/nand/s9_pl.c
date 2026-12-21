// SPDX-License-Identifier: GPL-2.0-only
/* One full PCAP load per Linux boot. Neither AXI device probes before DONE. */
#include <linux/clk.h>
#include <linux/firmware.h>
#include <linux/fpga/fpga-mgr.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/of.h>
#include <linux/of_platform.h>

static int __init s9_check(void)
{
    void __iomem *p = ioremap(0x43c00000, SZ_4K);
    u32 t, ticks;
    u64 ns;
    int err = -EIO;

    if (!p)
        return -ENOMEM;
    if (readl(p) != 0x41464c02 || readl(p+4) != 0x20004 ||
        readl(p+0x90) != 0x47503001 || readl(p+0xa0) != 0x44530101 ||
        readl(p+0x1c) != 50000000 || readl(p+8) || readl(p+0x10) ||
        readl(p+0x98) || readl(p+0x18))
        goto out;
    ns = ktime_get_ns();
    t = readl(p+0x30);
    msleep(50);
    ticks = readl(p+0x30) - t;
    ns = ktime_get_ns() - ns;
    pr_info("s9pl: GP0 ABI 2.4 DMA idle TIME %u ticks in %llu ns\n", ticks, ns);
    if (ns >= 45000000 && ns < 2000000000 &&
        ticks*1000ULL >= ns*49 && ticks*1000ULL <= ns*51)
        err = 0;
out:
    iounmap(p);
    return err;
}

static int __init s9_load(void)
{
    struct device_node *cfg = of_find_node_by_path("/axi/devcfg@f8007000");
    struct fpga_manager *mgr;
    struct fpga_image_info *info;
    const struct firmware *fw;
    struct clk *clk;
    unsigned long hz;
    int err;

    if (!cfg)
        return -ENODEV;
    clk = of_clk_get_by_name(cfg, "fclk0");
    mgr = of_fpga_mgr_get(cfg);
    of_node_put(cfg);
    if (IS_ERR(mgr)) {
        if (!IS_ERR(clk))
            clk_put(clk);
        return PTR_ERR(mgr);
    }
    if (IS_ERR(clk)) {
        err = PTR_ERR(clk);
        goto put;
    }
    err = clk_prepare_enable(clk);
    if (err) {
        clk_put(clk);
        goto put;
    }
    /* Permanent consumer. Keep the clock through probe failures as well. */
    hz = clk_get_rate(clk);
    pr_info("s9pl: FCLK0 held %lu Hz before PCAP\n", hz);
    err = -ERANGE;
    if (hz < 49999000 || hz > 50001000)
        goto put;
    err = request_firmware_direct(&fw, "s9d.bin", &mgr->dev);
    if (err)
        goto put;
    info = fpga_image_info_alloc(&mgr->dev);
    if (!info) {
        err = -ENOMEM;
        goto release;
    }
    info->buf = fw->data;
    info->count = fw->size;
    err = fpga_mgr_lock(mgr);
    if (!err) {
        err = fpga_mgr_load(mgr, info);
        fpga_mgr_unlock(mgr);
    }
    fpga_image_info_free(info);
release:
    release_firmware(fw);
put:
    fpga_mgr_put(mgr);
    return err;
}

static int __init s9_init(void)
{
    static struct property status[2] = {
        { .name = "status", .value = "okay", .length = 5 },
        { .name = "status", .value = "okay", .length = 5 }
    };
    const char *path[] = { "/axi/dma@40400000", "/axi/afe@43c00000" };
    struct device_node *np[2];
    int i, err = -EINVAL;

    for (i = 0; i < 2; i++) {
        np[i] = of_find_node_by_path(path[i]);
        if (!np[i] || of_device_is_available(np[i]))
            goto fail;
    }
    err = s9_load();
    if (err)
        goto fail;
    pr_info("s9pl: PCAP DONE\n");
    msleep(2);
    err = s9_check();
    if (err)
        goto fail;
    for (i = 0; i < 2; i++) {
        err = of_update_property(np[i], &status[i]);
        if (err)
            goto fail;
        if (!of_node_check_flag(np[i], OF_POPULATED) &&
            !of_platform_device_create(np[i], NULL, NULL)) {
            err = -ENODEV;
            goto fail;
        }
        of_node_put(np[i]);
    }
    pr_info("s9pl: DMA and AFE published\n");
    return 0;
fail:
    pr_err("s9pl: failed %d, keep LAN diagnostics\n", err);
    return err;
}
late_initcall_sync(s9_init);
