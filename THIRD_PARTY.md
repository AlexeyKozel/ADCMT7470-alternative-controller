# Dependencies and provenance

This source distribution excludes vendor products, generated IP, firmware images, proprietary manuals, original instrument ROMs, disassembly, private captures, production keys and personalised calibration banks.

## Gateware

The project authors identify the earlier AFE RTL and GPIB implementation, including the inherited AXI work, as their own designs. The S9 scripts target [AMD Vivado](https://www.amd.com/en/products/software/adaptive-socs-and-fpgas/vivado.html) 2026.1 with Zynq-7000 support. Obtain tools and any required entitlements from AMD.

* [Board design](hardware/antminer_s9/build.tcl) selects processing_system7, xlconstant and connection automation. [PS configuration](hardware/antminer_s9/ps7.tcl) defines DDR, clocks and MIO.
* [DMA design](rtl/afe_dma.tcl) configures axi_dma 7.1, axi_interconnect 2.1 and xlconcat 2.1. Vivado resolves supporting IP and simulation libraries. Recreate these locally.

We treat vendor IP as Available Components where each core meets [CERN-OHL-S-2.0 §§1.7–1.8](https://spdx.org/licenses/CERN-OHL-S-2.0.html) at first conveyance. AMD/Xilinx terms continue to apply. Check each core, including generated dependencies, before distributing generated output. No vendor IP licence is granted here.

## Software

| External input | Role and upstream terms to check |
| --- | --- |
| [Buildroot](https://buildroot.org/) and ARM toolchain | Host build and target libraries. Use the actual configuration and package notices. |
| [Linux Xilinx](https://github.com/Xilinx/linux-xlnx) 6.12, [BusyBox](https://busybox.net/) 1.37.0 | Kernel and separate userland utilities, GPL-2.0-only with file-specific notices |
| [U-Boot](https://source.denx.de/u-boot/u-boot) 2025.01 | Separate bootloader, GPLv2 with individual file terms |
| [OpenSSL](https://openssl-library.org/) 3.6.2 | TLS and verification, Apache-2.0 |
| glibc, GCC runtime, Dropbear | Runtime libraries and SSH. Retain the package-specific licences, exceptions and notices of the actual SDK. |
| Python, Node.js, Playwright and Chrome | External build or test tools under their own terms |

Before any binary distribution, collect exact sources, build instructions, configuration, patches, licence texts and the Buildroot `make legal-info` output. Check omitted packages and inputs built outside Buildroot separately. The table is a dependency guide, not a binary licence inventory.

The owner build omits the LXI Consortium XSD and its local schema advertisement. XML identification remains available. No LXI compliance claim is made.

The controller implements observed instrument behaviour. Analysis of the original instrument informed development. The public calibration and POST generators work without a vendor ROM. The authors retained diagnostic policy values for compatibility. Their experimental limits are discussed in the research notes. This is not a clean-room claim.
