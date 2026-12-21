# Research note — calibration sequence validation

**Scope.** One ADCMT 7470 analogue assembly. This report describes prior engineering checks. It is independent of the files needed to build the controller.

**Protocol and measurement evidence.** The [ADCMT 7470 research repository](https://github.com/AlexeyKozel/ADCMT7470-reverse-and-upgrade) documents the [five-wire interface](https://github.com/AlexeyKozel/ADCMT7470-reverse-and-upgrade/blob/main/docs/FIVE_WIRE_INTERFACE.md) and compares [startup and calibration sequences with logic analyser captures](https://github.com/AlexeyKozel/ADCMT7470-reverse-and-upgrade/blob/main/docs/STARTUP_AND_CALIBRATION.md).

**Observed.** Comparing internal DC voltage and resistance calibration against logic analyser recordings gave agreement on 6,005 CMDT words and the order of 626 ADC conversions. These totals describe the reference sequence. They do not measure timing error or analogue settling. Raw captures are outside this source distribution.

**Implementation.** The controller derives phases from its own model. The calibration and power-on self-test generators run without reading an instrument ROM. The retained diagnostic centres, tolerances and masks are compatibility choices. Agreement with a trace cannot establish the physical function of a bit that stayed constant throughout the trace.

**Open questions.** The purpose of register 0x11 bit 7 requires further multiplexer work. Low-current settling should be assessed against preceding ladder voltage and elapsed time before choosing a sample rejection rule. No multi-unit tolerance study or independent laboratory uncertainty evaluation is claimed.
