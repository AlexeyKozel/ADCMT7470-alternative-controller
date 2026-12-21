"""Cross-check the S9D kit without XSDB, board access or external packages."""
from hashlib import sha256
import json
import re
import struct
import zlib

from s9_rootfs import parse


def check(ok, label):
    if not ok:
        raise ValueError(label)


def gzip_streams(blob):
    for match in re.finditer(b"\x1f\x8b\x08", blob):
        try:
            yield zlib.decompress(blob[match.start():], 31)
        except zlib.error:
            continue


def tree(blob):
    magic, size, pos, names = struct.unpack_from(">4I", blob)
    check(magic == 0xd00dfeed and size == len(blob) <= 0x80000, "FDT size")
    stack, nodes = [], {}
    while True:
        op, = struct.unpack_from(">I", blob, pos)
        pos += 4
        if op == 1:
            end = blob.index(0, pos)
            stack.append(blob[pos:end].decode())
            pos = (end+4) & ~3
            path = "/".join(stack)
            check(path not in nodes, path)
            nodes[path] = {}
        elif op == 2:
            stack.pop()
        elif op == 3:
            n, offset = struct.unpack_from(">II", blob, pos)
            pos += 8
            start = names+offset
            key = blob[start:blob.index(0, start)].decode()
            fields = nodes["/".join(stack)]
            check(key not in fields, key)
            fields[key] = blob[pos:pos+n]
            pos = (pos+n+3) & ~3
        elif op == 9:
            check(not stack, "FDT nesting")
            return nodes
        elif op != 4:
            raise ValueError("FDT token")


def cells(*v):
    return struct.pack(">"+str(len(v))+"I", *v)


def verify_dtb(blob, ready):
    nodes = tree(blob)
    state = b"okay\0" if ready else b"disabled\0"
    afe = nodes["/axi/afe@43c00000"]
    dma = nodes["/axi/dma@40400000"]
    rx = nodes["/axi/dma@40400000/dma-channel"]
    gic = nodes["/axi/interrupt-controller@f8f01000"]
    clock = nodes["/axi/slcr@f8000000/clkc@100"]
    eth = nodes["/axi/ethernet@e000b000"]
    phy = nodes["/axi/ethernet@e000b000/mdio/ethernet-phy@1"]
    check(nodes["/memory@0"]["reg"] == cells(0, 0x10000000), "DDR")
    check(nodes["/chosen"].get("adcmt,start") == (b"serve\0" if ready else None), "launch mode")
    check(nodes["/chosen"]["bootargs"] == b"console=ttyPS0,115200 earlycon\0" and
          nodes["/aliases"]["serial0"] == b"/axi/serial@e0001000\0" and
          nodes["/axi/serial@e0001000"]["status"] == b"okay\0", "UART")
    check(eth["status"] == b"okay\0" and eth["phy-mode"] == b"rgmii-id\0" and
          eth["local-mac-address"] == bytes.fromhex("020074700001") and
          eth["phy-handle"] == phy["phandle"] and phy["reg"] == cells(1), "GEM0")
    for node in ("memory-controller@e000e000", "memory-controller@e000e000/nand-controller@0,0",
                 "spi@e0006000"):
        check(nodes["/axi/"+node]["status"] == b"disabled\0", node)
    check(not any(p.endswith(("/nand@0","/fram@0")) for p in nodes), "nonvolatile memory")
    check(afe["status"] == dma["status"] == state, "PL device status")
    check(afe["compatible"] == b"adcmt,7470-afe-gp0-v1\0" and
          afe["reg"] == cells(0x43c00000, 4096), "GP0")
    check(gic["compatible"] == b"arm,cortex-a9-gic\0" and
          afe["interrupt-parent"] == rx["interrupt-parent"] == gic["phandle"] and
          afe["interrupts"] == cells(0,29,4) and rx["interrupts"] == cells(0,30,4), "GIC")
    check(clock["fclk-enable"] == cells(1) and clock["ps-clk-frequency"] == cells(33333333)
          and dma["clocks"] == (clock["phandle"]+cells(15))*2, "FCLK0")
    check(dma["reg"] == cells(0x40400000,65536) and dma["compatible"] == b"xlnx,axi-dma-1.00.a\0"
          and dma["xlnx,sg-length-width"] == cells(16) and rx["xlnx,datawidth"] == cells(64)
          and rx["compatible"] == b"xlnx,axi-dma-s2mm-channel\0"
          and afe["dmas"] == dma["phandle"]+cells(1) and afe["dma-names"] == b"results\0", "S2MM")
    nodes["/chosen"].pop("adcmt,start",None)
    afe.pop("status")
    dma.pop("status")
    return nodes


def verify(root, manifest):
    def get(name):
        return (root/name).read_bytes()

    base = json.loads(get("sta-s9d.json"))
    for name in ("s9_afe.bit","system.xsa","guarded.rpt","timing.rpt"):
        check(base["sha256"][name] == manifest[name], "s9d "+name)
    check(verify_dtb(get("antminer-dma.dtb"),False) ==
          verify_dtb(get("antminer-dma-ready.dtb"),True), "unexpected DTB difference")
    kernel, = gzip_streams(get("zImage"))
    images = list(gzip_streams(kernel))
    config = get("linux.config")
    check(config in images and len(kernel)<0x02000000-0x8000, "linked kernel configuration/size")
    for key in ("ARM_GIC","SMP","XILINX_DMA","MACB","BROADCOM_PHY","DEVTMPFS",
                "SERIAL_XILINX_PS_UART","BLK_DEV_INITRD","BINFMT_SCRIPT","INET"):
        check(("CONFIG_"+key+"=y").encode() in config.splitlines(), key)
    symbols = get("drivers.txt").decode().split()
    for symbol in ("afe_probe","afe_irq","afe_ioctl","xilinx_dma_probe","xilinx_dma_irq_handler",
                   "macb_probe","gic_of_init","bcm54xx_config_init"):
        check(symbol in symbols, symbol)
    fs, = (parse(part) for part in images if part.startswith(b"070701"))
    check({n:[oct(m),sha256(data).hexdigest()] for n,(m,data) in fs.items()} ==
          json.loads(get("rootfs.json")), "embedded files")
    check(fs["usr/bin/s9-post"] == (0o100755,get("s9-post")) and
          b"--serve\0" in get("s9-post") and b"/lib/ld-linux-armhf.so.3" in get("s9-post"), "app")
    for name in ("init","etc/rcS","etc/dhcp","etc/start-7470"):
        check(fs[name][0]==0o100755 and fs[name][1].startswith(b"#!/bin/sh\n"), name)
    check(b"::once:/etc/start-7470" in fs["etc/inittab"][1] and
          b"udhcpc -f -i eth0" in fs["etc/rcS"][1], "network/launch")
    profile = get("references.s9p")
    meta = json.loads(get("references.json"))
    check(fs["etc/references.s9p"] == (0o100600,profile) and
          struct.unpack(">8sI32sddI",profile) == (meta["format"].encode() if meta.get("format") in ("S9D7470I","S9D7470N","S9D7470V","S9D7470R") else b"S9D7470B",meta["serial"],
              bytes.fromhex(meta["source_sha256"]),meta["vref_V"]["value"],
              meta["ohm_ref_Ohm"]["value"],zlib.crc32(profile[:60])), "C0/C1")
    launch = fs["etc/start-7470"][1]
    command = b"exec /usr/bin/s9-post --serve /etc/references.s9p %09d " % meta["serial"]
    check(launch.endswith((command+b"50\n",command+b"60\n")), "serial/mains")
    print("S9D verified: GP0, IRQ 61/62, S2MM, GEM0 DHCP, %09d, %s Hz, %d RAM entries" %
          (meta["serial"], launch[-3:-1].decode(), len(fs)))
