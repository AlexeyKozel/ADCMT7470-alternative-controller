# Reproducing the Ctrl41 gateware

The prototype uses a modified Antminer S9 controller (Ctrl41) as a development board. U4 was removed. U3 alone provides 256 MiB of DDR3 on a 16-bit bus. This tests the memory arrangement planned for simpler PCB routing. Verify your board schematic and population before applying this configuration. Stock controllers can differ.

## Hardware inputs

Target XC7Z010CLG400-1. Review [PS7 configuration](../hardware/antminer_s9/ps7.tcl) for the DDR interface, clocks and peripheral mapping. MIO 40–45 are allocated to SPI0 in place of SD0. Verify any existing SD circuitry. [The signal list](../hardware/antminer-signals-j6.csv) records verification status per pin. The J6 variant uses the following connections, viewed from the controller.

| Signal | Connector | FPGA | Direction |
| --- | --- | --- | --- |
| CMDT | J7.11 | V20 | out |
| ADRST | J6.11 | U18 | out |
| ADTRG | J7.15 | U20 | out |
| ADDT | J6.3 | W19 | in |
| STDT | J7.4 | W18 | in |

These signals idle high. The constraints use LVCMOS33. ADDT shares an SDA1 connection on this board. Check isolation, levels, grounds, pull-ups and idle states independently before connecting an analogue board. EXT and LINE remain open in this pin map.

## Offline build

Install Vivado 2026.1 with the Zynq device support described in [dependencies](../THIRD_PARTY.md). Use a fresh build name and run from the project root. Supply `-Vivado` to the first script and `-Bin` to the simulators if the installation differs.

```powershell
.\tools\run_s9_pl.ps1 -J6 -Name ownerpl
.\tools\run_gp0_sim.ps1 -S9 ownerpl
.\tools\run_dma_sim.ps1 -S9 ownerpl
python tools/s9_afe_sta.py build/ownerpl
```

[Board Tcl](../hardware/antminer_s9/build.tcl) builds the PS7 design, AFE and I/O wrapper. [DMA Tcl](../rtl/afe_dma.tcl) connects the stream to DDR via HP0 and wires interrupts. The simulations exercise GP0 and DMA without a measurement application or a physical instrument. Keep the bitstream, XSA, reports, audit.json and simulation logs together. Review setup, hold, recovery, removal, routing, DRC and coverage. The owner checks require 100 ps margin on hold and removal. A passing run characterises the selected implementation only.

## Linux handoff

The PS must have initialised DDR and clocks before Linux. The bitstream conversion in [s9_bitstream.py](../tools/s9_bitstream.py) prepares the PCAP payload in 32-bit word order. Review [the loader](../hardware/antminer_s9/nand/s9_pl.c) and [kernel integration](../tools/s9_kernel.sh) together. Linux holds FCLK0 at 50 MHz before PCAP, waits for DONE and checks GP0 before publishing DMA and AFE devices. Preserve the fabric reset wiring and this ordering when adapting the design.

Expect the kernel log sequence FCLK0 held, PCAP DONE, GP0 ABI 2.4 DMA idle with a running counter, then DMA and AFE published. GP0 occupies 4 KiB at 0x43C00000. DMA control occupies 64 KiB at 0x40400000. The [register header](../firmware/afe_link_v2.h) describes the ABI. A successful handoff checks the digital interface only. POST and analogue validation are separate.
