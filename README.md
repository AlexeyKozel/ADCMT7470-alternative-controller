# ADCMT 7470 replacement controller

**Active development · Source only · Experimental hardware**

An independent controller for the ADCMT 7470 analogue assembly. A modified Antminer S9 controller (Ctrl41) serves as the development board. The custom controller PCB and complete STM32 display firmware are future work.

The Zynq programmable logic handles switching, ADC timing and result capture. CPU1 runs the measurement state machines. Linux on CPU0 provides the network interfaces and web panel. The instrument can operate without a front panel. The [front panel preview](hardware/front_panel/preview.html) is a browser model for a 960 × 320 display.

| Start here | What you will find |
| --- | --- |
| [Hardware and PL](docs/antminer-afe-pl.md) | Modified memory configuration, wiring, Vivado build, simulation and startup checks |
| [Owner build and operation](docs/operation.md) | SDK prerequisites, repeatability, personalisation and calibration status |
| [SCPI command reference](docs/scpi-commands.en.md) | Syntax, parameters and responses. See also [parser examples](docs/scpi.md). |
| [Research notes](docs/observations.md) | Measurement evidence and unresolved questions |
| [Contributing](CONTRIBUTING.md) | Offline tests and reporting |
| [Licences](LICENSE.md) and [external dependencies](THIRD_PARTY.md) | File-specific terms and excluded materials |

Supported development paths include DC voltage, two- and four-wire resistance, offset compensation, internal reference measurements and calibration. The standalone GPIB RTL is included for development. The Ctrl41 workflow uses LAN.

Start with offline simulation. No ready-to-flash image, prebuilt SDK or installation package is supplied. The prototype has no published safety rating or guaranteed accuracy. Keep external sources disconnected during commissioning.
