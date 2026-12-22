# ADCMT 7470 replacement controller

**Active development · Source only · Experimental hardware**

An independent controller for the ADCMT 7470 analogue assembly. A modified Antminer S9 controller (Ctrl41) serves as the development board. The custom controller PCB and complete STM32 display firmware are future work.

## What did the measurements change?

The original switching sequence gave us a starting point. Measuring the same short, resistor or voltage tap through different paths showed where that sequence needed work. You can [replay the experiments](docs/observations.md) on a PC with no instrument, vendor tools or firmware image.

* [Current source settling](docs/research/settling.md) — a relay made the early readings settle faster. The effect depended on the current and on the preceding steps.
* [Zero calibration](docs/research/zero.md) — redistributing ten milliseconds helped most ranges. Sharing the normal measurement cycle also exposed a first-reading effect.
* [Range agreement and ADC nonlinearity](docs/research/closure.md) — a candidate curve reduced a discrepancy on the internal ladder. Some external checks got worse.

## Why a replacement controller?

The project keeps the original ADCMT 7470 analogue hardware and extends what the instrument can do.

- **Use capabilities that the original firmware leaves unused.** The replacement controller supports offset-compensated resistance measurements (OCOMP) in both two-wire and four-wire modes. It measures the voltage with the test current on and off to cancel steady offsets such as thermal EMFs.
- **Study errors in the converter and in calibration transfer.** An experimental switch applies an ADC integral nonlinearity (INL) curve to each conversion and recalibrates the instrument. No individual curve is supplied. DCV Transfer and OHM Transfer address a different question, how accurately each range inherits the reference value. Both need independent checks against external standards.
- **Add new ways to operate and study the instrument.** The web panel, remote measurement over LAN, calibration history and internal reference measurements help users automate tests and track drift.

## Architecture

The Zynq programmable logic handles switching, ADC timing and result capture. CPU1 runs the measurement state machines. Linux on CPU0 provides the network interfaces and web panel. The instrument can operate without a front panel. The [front panel preview](hardware/front_panel/preview.html) is a browser model for a 960 × 320 display.

| Start here | What you will find |
| --- | --- |
| [Hardware and PL](docs/antminer-afe-pl.md) | Modified memory configuration, wiring, Vivado build, simulation and startup checks |
| [Owner build and operation](docs/operation.md) | SDK prerequisites, repeatability, personalisation and calibration status |
| [SCPI command reference](docs/scpi-commands.en.md) | Syntax, parameters and responses. See also [parser examples](docs/scpi.md). |
| [Research notes and numerical data](docs/observations.md) | Bench methods, controls, plots, limitations and a Python replay tool |
| [Contributing](CONTRIBUTING.md) | Offline tests and reporting |
| [Licences](LICENSE.md) and [external dependencies](THIRD_PARTY.md) | File-specific terms and excluded materials |

Supported development paths include DC voltage, two- and four-wire resistance, offset compensation, internal reference measurements and calibration. The standalone GPIB RTL is included for development. The Ctrl41 workflow uses LAN.

Start with offline simulation. No ready-to-flash image, prebuilt SDK or installation package is supplied. The prototype has no published safety rating or guaranteed accuracy. Keep external sources disconnected during commissioning.
