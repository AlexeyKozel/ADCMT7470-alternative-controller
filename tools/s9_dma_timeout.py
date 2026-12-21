"""Apply bounded polling only to the pinned S9 kernel build copy."""
from hashlib import sha256
from pathlib import Path
import sys


def patch(root):
    driver = root/"drivers/dma/xilinx/xilinx_dma.c"
    header = root/"include/linux/iopoll.h"
    if (sha256(driver.read_bytes()).hexdigest() !=
            "96a14d028699bee184349abaab24b5a6a9b2eb489bcd66d35436a1a21c364d23" or
            sha256(header.read_bytes()).hexdigest() !=
            "ae14ea5396f486ab5be2c364fe9ce10226c7088dbc1d798c6a6d8b88854b1558"):
        raise ValueError("review changed S9 DMA provider / atomic timeout semantics")
    code = driver.read_text()
    for function in ("xilinx_dma_stop_transfer","xilinx_dma_start","xilinx_dma_reset"):
        pos = code.index(function+"(struct xilinx_dma_chan *chan)\n{")
        end = code.index("\n}",pos)
        section = code[pos:end]
        if section.count("XILINX_DMA_LOOP_COUNT);")!=1 or section.count(", 0,\n")!=1:
            raise ValueError(function)
        # With delay=0, read_poll_timeout_atomic decrements by ONE ns per AXI read.
        # With 2 us the loop executes at most 5,001 times plus the last read.
        new = section.replace(", 0,\n",", 2,\n").replace("XILINX_DMA_LOOP_COUNT);","10000);")
        code = code[:pos]+new+code[end:]
    old = "\txilinx_dma_chan_reset(chan);\n\t/* Remove and free all of the descriptors"
    if code.count(old)!=1:
        raise ValueError("terminate_all")
    code = code.replace(old,"\terr = xilinx_dma_chan_reset(chan);\n\tif (err)\n\t\treturn err;\n\t/* Remove and free all of the descriptors")
    code = code.replace("Return: '0' always.\n */\nstatic int xilinx_dma_terminate_all",
                        "Return: reset status.\n */\nstatic int xilinx_dma_terminate_all")
    driver.write_text(code)
    print("S9 AXI DMA bounded poll + reset status",sha256(driver.read_bytes()).hexdigest())


if __name__=="__main__":
    path = Path(sys.argv[1]).resolve()
    if not path.is_relative_to(Path("/tmp")) or not path.name.startswith("s9nand."):
        raise ValueError("only a temporary S9 build tree may be patched")
    patch(path)
