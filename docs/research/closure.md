# A range mismatch that survived zero calibration

[Research index](../observations.md) · [Current settling](settling.md) · [Zero calibration](zero.md)

After revising the zero procedure, we could measure a short much more consistently. But a 10 kΩ standard still appeared about 0.306 Ω lower when moving from the 100 kΩ range to the 1 MΩ range. Should we adjust the resistance transfer coefficients? We first looked for the same effect with the resistance path out of the measurement.

## The clue was the voltage level

In v78, with four-wire sensing, autozero on and offset compensation off, we measured each resistor on several fixed ranges. Use 100 PLC at 50 Hz and average readings 5–12. For a range change A → B, report one million times (B/A − 1). The voltage column gives approximate magnitudes before amplification.

| Resistor | Range change | Voltage | Relative difference |
| ---: | --- | --- | ---: |
| 1 kΩ | 10 kΩ → 100 kΩ | 1 → 0.1 V | −26.363 ppm |
| 10 kΩ | 100 kΩ → 1 MΩ | 1 → 0.1 V | −30.565 ppm |
| 10 kΩ | 10 kΩ → 100 kΩ | 10 → 1 V | −0.666 ppm |
| 100 kΩ | 100 kΩ → 1 MΩ | 10 → 1 V | −1.730 ppm |

All four comparisons kept the amplifier at ×1. For the 1 kΩ resistor the run was 1 → 10 → 100 → 10 → 1 kΩ. We interpolated the repeated ranges to the time of the middle run. The first step also provided a different control. With the current fixed at 1 mA, the change from ×10 to ×1 gave −0.515 ppm after interpolation.

For the 10 kΩ standard the readings were 9999.940356, 9999.933692 and 9999.628040 Ω. The last difference corresponds to −3.057 µV at 10 µA, or **−0.306 ppm of the 1 MΩ range**. The large ppm-of-reading value is partly a consequence of using just 1% of the range. Subtracting the [measured short residuals](zero.md) changed −30.565 to −31.513 ppm. A further zero correction would have missed the cause.

## Remove fixed gain factors algebraically

Take the same high and low levels H and L through two gains g and h. For each observation form a signed, zero-subtracted response D. Predict the low response at g via the other three observations.

```text
predicted = D(H,g) × D(L,h) / D(H,h)
E = 1,000,000 × (D(L,g) / predicted − 1)
```

If D(V,g) = a(g) × V, both gain coefficients and the voltage ratio cancel. Even a wrong but constant gain ratio gives zero closure error. A nonzero value can reflect additive errors, changing gains, amplifier nonlinearity, ADC nonlinearity, switching history or source drift. This is a detector of disagreement. It cannot identify a unique INL curve.

On the internal P10 taps we used H ≈ −1 V, L ≈ −0.1 V, g = 1 and h = 10. The normal transfer determines the low tap through ×10, so the ADC sees about −1 V there. The extra direct measurement through ×1 puts only about −0.1 V on the ADC. A 24 ppm discrepancy at this point corresponds to about 2.4 µV, or 0.24 ppm of 10 V.

### Did a gain switch leave a memory?

Longer waits reduced a discrepancy involving ×100, but the ×1/×10 level dependence persisted. To test switching history, we ran five continuous sections of 17 pairs each in v81. Both variants began at −1 V ×10, moved to −0.1 V ×10, stayed at the low tap for the middle section, and returned by the same path. Only the middle gain differed. A selected ×100 and B retained ×10. Both paths wrote gain commands. We kept pairs 2–17 in each section.

The return shift is the second −0.1 V ×10 reading minus the first. The A minus B contrast was −20.8 ± 43.3 nV in A–B–B–A and +129.0 ± 42.1 nV in B–A–A–B. Errors here are standard errors from the accepted pairs only. The observations did not establish a fixed shift from selecting ×100. Order, elapsed time and earlier activity remain confounded.

## A separate test with an external resistor

A 34411A in resistance mode supplied nominal currents of 1 mA and 100 µA to the same 100 Ω resistor. Offset compensation was off. The 7470 sensed the resulting voltages at its external voltage input P7. We reversed only the source leads and repeated. No calibrated current ratio is needed. Actual voltages must still remain stable between gain settings.

For each polarity the order was zero, high, low, low, high, zero. For the first two levels we used gains 1, 10, 100, 10, 1. For the reverse pass we used 100, 10, 1, 10, 100. We used 10 PLC, 50 Hz, autozero and 100 ms settling on each phase. We interpolated repeated gains to the middle of the section, then subtracted a zero interpolated between the two zero runs. We compared the mean of the low readings to the mean of the two predictions. Reversal also changes the source common connection and occurs later in time.

### What the optional curve represents

We used the shape of the transfer error in the [xDevs ADCMT 7480T study](https://xdevs.com/pow/adcmt7480t/) as a hypothesis. That experiment includes the complete voltage path on other instruments. We compared a broad curve A from pages 8 and 9 with a curve B that uses the central detail from page 7 after aligning linear terms. On a grid of eleven weights we minimised the worst absolute residual over four earlier comparisons.

| Selection data, ppm | Raw | A | B | 0.4 A + 0.6 B |
| --- | ---: | ---: | ---: | ---: |
| Internal taps v80 | −25.497 | −2.034 | +3.839 | +1.489 |
| Internal taps v82 | −23.344 | +0.118 | +5.990 | +3.641 |
| External 1 kΩ, v78 | −26.363 | −2.964 | +2.885 | +0.545 |
| External 10 kΩ, v78 | −30.565 | −7.163 | −1.311 | −3.652 |

These four rows influenced the choice of profile 8306. The resistance rows predict the change in scale from earlier calibration data while retaining the previous zeros. They are **not independent validation**. The following [external voltage comparisons](controls.csv) were held out of the weight selection. Their corrected column is an offline replay.

| Low level | Gain pair | Raw ± standard error, ppm | Replay, ppm |
| --- | --- | ---: | ---: |
| −10 mV | ×1 and ×10 | +58.33 ± 9.42 | +8.10 |
| −10 mV | ×10 and ×100 | −23.50 ± 4.08 | +3.10 |
| +10 mV | ×1 and ×10 | +4.87 ± 11.02 | +5.97 |
| +10 mV | ×10 and ×100 | +2.20 ± 4.12 | +4.64 |

Both negative comparisons improved. Both positive point estimates moved farther from zero. The positive changes are small compared with the raw scatter. These data do not establish that the correction makes positive readings worse in general.

![The candidate reduces the negative internal discrepancy, while both positive external point estimates move away from zero.](closure.svg)

## A prospective check on v83

We captured a new ladder run in BYPASS, selected profile 8306, ran a full automatic calibration (200 DC voltage and 584 resistance conversions), then calibrated all 19 FRONT zeros and captured another ladder run. The amplifier settings and delays were the same in both runs. The order was 901 → 902 → 903 → 905 → 904 → 905 → 903 → 902 → 901.

| Selector | Tap | Gain |
| --- | ---: | ---: |
| 901 | −10 V | ×1 |
| 902 | −1 V | ×1 |
| 903 | −1 V | ×10 |
| 905 | −0.1 V | ×10 |
| 904 | −0.1 V | ×1 |

The −10 V endpoints preserve history and provide a control. They cancel from the ratio. Each step contains 41 pairs. Exclude the first, use a 200 ms delay and 200 ms physical aperture on each phase, and interpolate repeated steps to the mean time of step 904. The [pair data](ladder.csv) contain elapsed seconds at the pair midpoint. For each pair compute D = signal − zero. For replay add correction_delta = δ(signal) − δ(zero) before averaging. Then E = 10⁶ × (D904 × D903 / (D902 × D905) − 1).

| Physical capture | Raw E | E with 8306 | Standard error of E |
| --- | ---: | ---: | ---: |
| Before ACAL, bank 16 | −24.830 ppm | +2.155 ppm | 0.921 ppm |
| After ACAL and FRONT ZCAL, bank 18 | −23.735 ppm | +3.251 ppm | 0.870 ppm |

The PAIR diagnostic always returns raw codes. **Each row uses the same samples twice.** The 7.30-fold reduction in the second row measures the effect of applying the curve to that record. Its residual has the opposite sign. The calculation propagates the standard errors of group means assuming independent pairs. Shared references, serial correlation and model uncertainty are outside that estimate. Four successive ten-pair windows of the second replay gave +1.96, +6.90, +2.18 and +1.96 ppm. We retained all four.

### Was the controller applying the correction?

After a power cycle the controller restored the 31 knots, coefficients and FRONT zeros without another ACAL. An independent calculation from the first ordinary internal reference reading at 10 PLC gave 7.156075006443 V using the same scale without the curve. Applying −2.819100 µV yielded 7.156072187343 V, matching the instrument output. These digits check the arithmetic. They do not specify the accuracy of the reference.

The [interpolator](../../firmware/afe_inl.h) acts on each raw conversion at the supported physical aperture before subtraction and averaging. At 50 Hz both 10 and 100 PLC use 200 ms conversions. The latter averages ten groups. [Operation and persistence](../operation.md) describe how the controller keeps calibration profiles separate. The CSV includes per-pair increments for replay. It contains no installable table or third-party plot.

## What would change the conclusion?

Measure independent voltage ratios between −10 and −100 mV at the ADC, especially near −60 mV where the two candidate shapes differ by about 1.57 µV. Repeat the external four-wire comparisons after fresh profile-specific zeros. Separating ADC behaviour from amplifier behaviour also requires independent information at the amplifier output. We left the transfer coefficients alone.
