# Why we changed two steps of resistance calibration

[Research index](../observations.md) · [Zero calibration](zero.md) · [Range agreement](closure.md)

The result that changed the design was a comparison at **1 µA into the internal 1 MΩ resistor**. Within one experiment the first ten pairs differed from a late reference by 26.29 ppm when the controller enabled the source by command. Connecting an already enabled source through K6 reduced the difference to 8.46 ppm. We then repeated the comparison in the actual calibration sequence before choosing how many pairs to keep.

## Follow the transfer from 10 kΩ

External calibration assigns the value of the internal 10 kΩ resistor. Automatic calibration (ACAL) transfers it along the internal ladder. For the same current and gain, the ratio of two offset-subtracted responses estimates the resistance ratio. Reusing the same resistor at the next current links the two current settings. This assumes sufficient stability between observations and negligible load dependence.

The original captures give the following order if the two rows marked **added** are omitted. Each original step took ten pairs under excitation and ten with the source disabled by command. A pair alternates the tap and the P8 zero channel. The gain column describes the amplifier in front of the ADC.

| Step | Internal resistor | Current | Gain | Purpose |
| --- | ---: | ---: | ---: | --- |
| C10 | 10 kΩ | 1 mA | ×1 | Start at the reference |
| C14 | 1 kΩ | 1 mA | ×10 | Transfer down |
| X **added** | 1 kΩ | 100 µA | ×100 | Link ×100 |
| C11 | 1 kΩ | 2 mA | ×1 | Bridge current |
| C13 | 100 Ω | 2 mA | ×10 | Transfer to 100 Ω |
| C12 | 100 Ω | 10 mA | ×10 | Determine the highest test current |
| L **added** | 100 Ω | 10 mA | ×1 | Link ×1 and ×10 |
| C9 | 10 kΩ | 100 µA | ×10 | Return to the reference |
| C15 | 100 kΩ | 100 µA | ×1 | Transfer up |
| C8 | 100 kΩ | 10 µA | ×10 | Determine the 1 MΩ range scale |
| C16 | 1 MΩ | 10 µA | ×1 | Transfer to 1 MΩ |
| C7 | 1 MΩ | 1 µA | ×10 | Determine the 10 MΩ range scale |

Let D be the signed response after subtraction of the unloaded measurement, in a common code convention. The two inverse gain ratios are

```text
g10  = L / D12
g100 = g10² × D14 × D9 / (D10 × X)
```

For example, L and D12 share the resistor and current. In the second expression the 1 kΩ, 10 kΩ, 1 mA and 100 µA terms each occur once above and below the fraction. This gives the resistance path its own gain ratios. A later voltage ACAL can update the voltage scale while preserving these ratios. The identities alone cannot remove drift, nonlinear response or transients.

## Two effects that initially looked related

With no periodic autozero switching, three ×10 runs gave nearly the same first-to-second drop when expressed as current. We used the nominal resistance to convert the voltage magnitude. Each row represents one run on the same board, across v57 and v58. The first aperture started about 0.5 s after enabling the current, with about 0.91 s between readings.

| Load | Setting | Voltage drop | Equivalent current drop |
| ---: | ---: | ---: | ---: |
| 1 MΩ | 1 µA | 66.03 µV | 66.03 pA |
| 100 kΩ | 1 µA | 6.50 µV | 65.01 pA |
| 100 kΩ | 10 µA | 6.71 µV | 67.11 pA |

**Test of a steady leakage explanation.** K13 selected the same 1 MΩ resistor throughout. A coil check confirmed that K6 could release while K13 stayed energised. In v66 the source remained disabled for four consecutive blocks of 100 pairs. A connects its output branch with K6, B disconnects it. The two B blocks are continuous. Compute (A1 + A2 − B1 − B2)/2. This suppresses linear drift for evenly spaced blocks.

| Selected profile, output disabled | A − B, pA | A − B excluding the first ten pairs per block, pA |
| ---: | ---: | ---: |
| 1 µA | +3.123 | +3.035 |
| 10 µA | +2.458 | +2.427 |
| 100 µA | +2.477 | +2.432 |

The branch contributes a few picoamperes under these conditions. It cannot explain the entire early drop as a constant offset. The observation includes the relay and connected circuitry. The leakage of any individual component remains unknown.

## Two ways of making the connection

In v67 we held the 1 MΩ load, P3 and ×1 gain fixed. C means waiting 10 s with the source disabled and K6 closed, then enabling it. R means waiting 10 s with the source enabled and K6 open, then closing K6. There was one run per current, method and aperture. The short and long records are separate starts.

![The command and relay paths differ during the first milliseconds and the later settling interval.](switching.svg)

In [switching.csv](switching.csv), time is the start of the P3 aperture relative to the digital command. For 1 ms, autozero is off. Subtract the nominal zero code 6144000 and divide by −409600 counts/V. The first averages at 1 µA correspond to −13.106 V for C and −6.170 V for R. Neither gives the instantaneous peak or the open-circuit voltage. The relay contact time was not measured.

For 200 ms, subtract the measured P8 code from P3. Divide by 81.92 counts/pA on a nominal 1 MΩ load. Positive current corresponds to a more negative tap voltage. Reference each run to the mean of pairs 151–200. For ten-pair windows, trim the highest and lowest differences. A qualifying window and all subsequent windows ending by pair 150 must stay within ±5 ppm of that reference.

| Current | Method | First pair above tail, pA | First window, ppm | First qualifying window starts, s |
| ---: | :---: | ---: | ---: | ---: |
| 1 µA | C | 117.80 | 26.29 | 31.52 |
| 1 µA | R | 29.74 | 8.46 | 4.15 |
| 10 µA | C | 105.96 | 2.24 | 0.50 |
| 10 µA | R | 23.06 | 1.09 | 0.50 |

The time column excludes acquisition of the window itself. The 10 µA series both passed at the first opportunity. At pairs 41–60 their mean offsets differed by just 0.19 pA relative to their own tails. K6 reduced the early transient. A later drift remained.

## Choosing the window in the full calibration sequence

The C7 gain is ×10 and its preceding step is C16. The v67 times therefore cannot set the C7 delay directly. In v69 we ran the full sequence twice. Each of C16 and C7 used ten disconnected zero pairs, thirty loaded pairs and another ten disconnected zero pairs. The current stayed enabled during each three-part sequence.

![Sliding ten-pair estimates in both runs show different settling requirements at C16 and C7.](windows.svg)

For this calibration estimator, discard the highest and lowest codes **separately for P3 and P8** in each ten-pair window. Subtract the two trimmed means, then subtract the average of the two disconnected zeros. [windows.csv](windows.csv) contains these D16 and D7 results and the time of the first accepted trigger in each window. Each plotted difference uses pairs 21–30 of its own run as reference. Neighbouring windows overlap.

* C16 met the 2 ppm working target immediately. Keep pairs 1–10.
* C7 started at +5.055 and +4.792 ppm. Pairs 7–16 gave +1.770 and +1.492 ppm. Verify the first six pairs against the diagnostic limits and exclude them from the estimate.
* Holding the other steps fixed, the 10 MΩ scale is proportional to D16/D7. Relative to the two late windows, the original early choice gave −4.290 and −3.841 ppm. The new choice gave −1.005 and −0.541 ppm.

The shorter v70 sequence reproduced the direction and size of the change in two runs. Keeping C7 pairs 7–16 instead of 1–10 shifted the calculated 10 MΩ coefficient by +3.357 and +3.315 ppm. The first accepted aperture started about 5.97 s after the command. The [calibration state machine](../../firmware/afe_cal_fsm.c) adopted this method in v71. It changes only these two switching steps. The 1 MΩ measurement range still takes its scale from C8.

The late window is a repeatable comparison point. Establishing absolute accuracy requires an independent resistance standard. Further work could separate source recovery, stored charge and loading by recording the voltage on the source side of K6 during the open interval.
