# Why zero calibration uses the ordinary read cycle

[Research index](../observations.md) · [Current settling](settling.md) · [Range agreement](closure.md)

A four-wire short on three ranges gave three very different readings in ohms. Multiplying each reading by its nominal test current exposed almost the same offset in volts. That changed the question from “which resistance scale is wrong?” to “does calibration observe the same zero as a normal reading?”

| FRONT range | Current | Earlier short residual, v75 | After the revised ZCAL and OHM ACAL, v78 |
| --- | ---: | ---: | ---: |
| 10 kΩ | 1 mA | −2.623 µV | −0.018 µV |
| 100 kΩ | 100 µA | −2.717 µV | +0.236 µV |
| 1 MΩ | 10 µA | −2.710 µV | +0.118 µV |

These are separate bench sessions on one unit. The table shows what a user would have read. To isolate causes we also tested alternate schedules in the same session, without committing candidate zeros.

## Can one timing change account for the offset?

A normal four-wire reading used a 5 ms settling delay on each of the P5 and P4 phases. The earlier zero procedure followed the reference schedule of 10 ms and 0 ms. Programmable delays exclude command overhead. In the v76 sequence, median selection-to-trigger delays were about 10.47/0.17 ms for the old zero routine and 5.47/5.17 ms for the trial.

We shorted INPUT and SENSE together on FRONT, with no external source. The line frequency was 50 Hz, the integration aperture 10 PLC per phase (200 ms), autozero on and offset compensation off. The order was old zero, trial zero, normal readings up and down the seven ranges, trial zero, old zero. Each routine kept the same total programmed delay. The ordinary series held the source setting. The separate zero routine repeated drive and routing commands. Repeating an enable command does not prove that the current went to zero.

![Four-wire residual in microvolts by range. The earlier and redistributed schedules show different errors. Bracketing the ordinary measurement with the shared cycle leaves a smaller discrepancy.](zeros.svg)

In the left plot, subtract the mean of the two zero estimates of each type from the mean ordinary reading before applying the previous stored zero. Include all ten ordinary pairs per range and direction. The 10 kΩ result went from −0.996 to +0.500 µV. **Matching the delays did not match the whole cycle.** At 1 kΩ the magnitude actually increased from 0.046 to 0.114 µV.

The first short readings in v75 also differed from a fresh estimate with the earlier schedule. A single comparison with an old stored value therefore cannot assign the entire 2.7 µV to timing, temperature or drift.

## Does sharing the cycle help?

In v77 we used the ordinary measurement engine twice to estimate the zero, bracketing an independent run of 21 ordinary pairs on every range. Let Z1 and Z2 denote the changes from the previous zero. Let F be the mean of ordinary pairs 2–21, expressed in input microvolts using the nominal current. Each diagnostic zero used ten pairs, after one extra checked pair on the four ×1 ranges.

```text
residual = F − (Z1 + Z2) / 2
```

The right plot shows this comparison. The largest absolute residual was 0.092 µV, at 10 kΩ. The two surrounding runs were not equally distant in time on every range. The half-sum is a practical control for drift. The two panels reflect different sessions and estimators. Their difference cannot be attributed to one code change alone.

The [seven range summaries](zeros.csv) give the two v76 residuals followed by the v77 quantities Z1, F, Z2, residual and sample standard deviation of individual ordinary pairs. Rounding the inputs to 0.001 µV can change the last displayed digit.

### The first pair

On ×1, compare the first ordinary pair to the average of the next ten. The differences were +1.311, +1.411, +0.516 and +0.929 µV on 10 kΩ through 10 MΩ, respectively. All eight earlier v76 ordinary series on these ranges had the same sign. Inside the consecutive v77 zero runs the sign varied. The interval since the preceding conversion was about 7 ms inside a zero run and 1.25–1.33 s between ordinary series.

This supports testing the first pair separately. It leaves the mechanism open. ADC history, amplifier settling and switching could all contribute. We have no evidence that every range needs the same discard count.

## What the controller now does

Since v78, the [measurement engine](../../firmware/cpu1.c) estimates each terminal zero from complete readings. It checks and discards one initial pair on each range and uses the next 8–16 pairs, ten by default. A run covers five DC voltage ranges, seven four-wire ranges and seven two-wire ranges. The operator can review the means and sample standard deviations before saving. Ordinary reads still return the requested number of readings. They do not measure a new series of terminal zeros.

The v78 check in the first table used a full FRONT ZCAL, then OHM ACAL. For the check we selected 100 PLC. Each reading accumulated ten physical pairs. We averaged readings 5–12 of twelve to compare against the earlier run. The same three ranges no longer shared a −2.7 µV residual. A [comparison with external resistors](closure.md) still showed a low-level discrepancy.

## A tempting correction that failed a direct check

Using only two external resistors, 10 kΩ and 100 kΩ, a straight line between the 100 kΩ and 1 MΩ ranges gives an apparent intercept of −0.320386 Ω. The independently measured short gives **+0.009476 Ω** for that range difference. The sign and size disagree. We did not store the extrapolated intercept as a zero correction.
