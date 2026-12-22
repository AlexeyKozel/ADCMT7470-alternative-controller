# Controller source licences

Copyright © 2026 ADCMT7470_new contributors. The following grants cover our original contributions to the controller source distribution. Each file is available under the licence assigned to it in the distribution's `REUSE.toml`. Keep that file, inline notices and [licence texts](LICENSES/) with the sources. The research workspace contains additional material outside this grant.

| Work | Licence |
| --- | --- |
| Gateware including the sequencer, GPIB core, triggers, FIFOs, HDL tests, constraints, hardware Tcl, pin tables and hardware reproduction guide | [CERN-OHL-S-2.0](LICENSES/CERN-OHL-S-2.0.txt) |
| Zynq applications, web UI, front panel model, SPI implementation, build utilities, software tests, command catalogue and application guides | [GPL-3.0-or-later](LICENSES/GPL-3.0-or-later.txt) |
| Generated shared register interface `firmware/afe_link_v2.h` | [MIT](LICENSES/MIT.txt) |
| Linux driver, device tree includes in `linux/afe` and `hardware/antminer_s9/nand/{s9_pl.c,layout.dtsi}` | [GPL-2.0-only](LICENSES/GPL-2.0-only.txt) |
| Linux user interface `linux/afe/afe_gp0.h` | GPL-2.0-only WITH [Linux-syscall-note](LICENSES/Linux-syscall-note.txt) |
| U-Boot command `hardware/antminer_s9/uboot/s9boot.c` | [GPL-2.0-or-later](LICENSES/GPL-2.0-or-later.txt) |
| Independent reports, plots and numerical supplements in `docs/observations.md` and `docs/research/` | [CC-BY-SA-4.0](LICENSES/CC-BY-SA-4.0.txt) |

The MIT grant covers the generated header including its inline functions. The Python generator remains GPL-3.0-or-later. The distribution spells legacy GPL-2.0 and GPL-2.0+ notices as GPL-2.0-only and GPL-2.0-or-later respectively. The syscall exception is preserved.

The hardware design and executable applications have separate build paths. For conveyance of hardware, identify the exact revision and supply Complete Source or the required Source Location, including configuration and interface information. Review the actual product against [CERN OHL S §§1, 3 and 4](https://spdx.org/licenses/CERN-OHL-S-2.0.html). For software binaries, assess Corresponding Source and applicable Installation Information under [GPLv3 §6](https://www.gnu.org/licenses/gpl-3.0.en.html#section6) and each included component's terms. This distribution contains source only.

See [third-party components](THIRD_PARTY.md) for exclusions. Project and instrument names identify compatibility. No endorsement or certification is implied.
