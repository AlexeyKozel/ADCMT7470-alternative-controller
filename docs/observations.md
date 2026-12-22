# Measurement studies on the ADCMT 7470

The same instrument can test an explanation for a discrepancy even when a better standard is unavailable. The key is to change one condition, keep the others visible and predict which terms should cancel. These studies used one analogue assembly and the replacement controller. Version numbers identify bench runs. They are independent of Git tags.

| Question | Control | Design decision |
| --- | --- | --- |
| [Does the source really turn off?](research/settling.md) | Keep the disable command asserted and switch the physical connection. Then compare two ways to start a loaded interval. | Use relay K6 on two internal steps. Choose the averaging window separately for each. |
| [Why does a short still read several microvolts?](research/zero.md) | Change the split of a fixed delay, then bracket ordinary readings with zero runs. | Use the ordinary measurement engine to estimate each zero. Retain the sample standard deviation. |
| [Can a fixed gain error explain a 30 ppm discrepancy?](research/closure.md) | Measure the same two voltages through two gains. Repeat on an external resistor with both polarities. | Correct individual ADC conversions in an optional profile. Leave transfer adjustments undetermined. |

![Separate control experiments show why a lower internal error does not guarantee better performance on both polarities.](research/closure.svg)

## Replay without hardware

Run the first command with Python 3.11 or later. It reads only the five included CSV files. The second command also draws the figures and needs Matplotlib. The data and figures are independent of the build.

```sh
python3 -B tools/replay_metrology.py
python3 -B tools/replay_metrology.py --plots build/figures
```

The [replay code](../tools/replay_metrology.py) checks sequence order, recalculates settling and closure, and checks the rounded zero summaries. In the following table, “summary” means the individual readings or fit inputs needed for a fresh estimate are outside this distribution.

| File | Contents | What can be reproduced |
| --- | --- | --- |
| [switching.csv](research/switching.csv) | v67, 1,600 short conversions or long pairs with time relative to the command | First levels, late means and sliding windows |
| [windows.csv](research/windows.csv) | v69, 42 overlapping window summaries for C16 and C7 | Choice of starting pair and sensitivity of the 10 MΩ scale |
| [zeros.csv](research/zeros.csv) | v76 and v77, seven range summaries | Residuals on a four-wire short |
| [ladder.csv](research/ladder.csv) | v83, 738 P10/P8 pairs with elapsed time, two raw codes and the net fractional correction in counts | Both calculations on each capture, interpolation and random scatter |
| [controls.csv](research/controls.csv) | v81, four external comparisons, summary before and after replay | Signs, relative magnitudes and plot of the held-out results |

## How the baseline was established

**Protocol and measurement evidence.** The [ADCMT 7470 research repository](https://github.com/AlexeyKozel/ADCMT7470-reverse-and-upgrade) documents the [five-wire interface](https://github.com/AlexeyKozel/ADCMT7470-reverse-and-upgrade/blob/main/docs/FIVE_WIRE_INTERFACE.md) and compares [startup and calibration sequences with logic analyser captures](https://github.com/AlexeyKozel/ADCMT7470-reverse-and-upgrade/blob/main/docs/STARTUP_AND_CALIBRATION.md).

**Observed.** Comparing internal DC voltage and resistance calibration against logic analyser recordings gave agreement on 6,005 CMDT words and the order of 626 ADC conversions. These totals describe the reference sequence. They do not measure timing error or analogue settling. Raw captures are outside this source distribution.

**Implementation.** The controller derives phases from its own model. The calibration and power-on self-test generators run without reading an instrument ROM. The retained diagnostic centres, tolerances and masks are compatibility choices. Agreement with a trace cannot establish the physical function of a bit that stayed constant throughout the trace.

The observed command order belongs to the original instrument. We ran the numerical comparisons on the replacement controller. A difference between two of our firmware versions does not establish an error of the same size in an original instrument. The function of register 0x11 bit 7 remains open.

## Evidence limits

We separate algebraic cancellation, electrical observations on one instrument and verification against independent laboratory standards. These reports cover the first two. No traceable uncertainty budget, guaranteed accuracy or population estimate follows from them. Unless explicitly marked as full scale, ppm refers to the reading or stated ratio. Sample standard deviation and standard error describe different quantities. A repeated observation can expose a systematic effect even when the reported scatter is small.
