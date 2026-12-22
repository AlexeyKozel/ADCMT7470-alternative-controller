#ifndef ADC7470_AFE_INL_H
#define ADC7470_AFE_INL_H
#include "afe_cal.h"
#include <math.h>

// Legacy banks reserve this structure without activating a correction.
// The upper word identifies per-phase 200 ms profiles with matching ACAL.
#define AFL2_INL_200MS (UINT64_C(0x494e4c31)<<32)
static inline int afl2_inl_active(const afl2_inl *t)
{
    return t && (t->source_generation>>32)==(AFL2_INL_200MS>>32);
}

// Return a fractional wire-code increment, leaving the measured uint32_t intact.
// This experiment covers a single conversion aperture, not a PLC group.
static inline int afl2_inl_phase_delta(const afl2_inl *curve, uint32_t ticks_3mhz, uint32_t raw, double *out)
{
    if (!curve || !out || curve->count > AFL2_INL_CAPACITY ||
        (!!curve->source_generation != !!curve->count)) return 0;
    if (!curve->count) {
        *out = 0;
        return 1;
    }
    if (ticks_3mhz != 600000 || curve->count < 2) return 0;
    double previous = -1, corrected = -1;
    for (unsigned i = 0; i < curve->count; ++i) {
        double x = curve->point[i].x, y = curve->point[i].correction;
        if (!isfinite(x) || !isfinite(y) || x < 0 || x > UINT32_MAX ||
            x+y < 0 || x+y > UINT32_MAX || x <= previous || x+y <= corrected) return 0;
        previous = x;
        corrected = x+y;
    }
    if (raw < curve->point[0].x || raw > previous) return 0;
    unsigned k = 1;
    while (curve->point[k].x < raw) ++k;
    if (curve->point[k].x == raw) {
        *out=curve->point[k].correction;
        return 1;
    }
    double x = curve->point[k-1].x, y = curve->point[k-1].correction;
    *out = y + (curve->point[k].correction-y)*(raw-x)/(curve->point[k].x-x);
    return 1;
}

// The global profile must also cover overrange and autoranging conversions.
// Require explicit guard knots, no extrapolation and no rail displacement.
static inline int afl2_inl_global_valid(const afl2_inl *t)
{
    double v;
    if (!afl2_inl_active(t) || !(uint32_t)t->source_generation ||
        !afl2_inl_phase_delta(t,600000,0,&v) || v ||
        !afl2_inl_phase_delta(t,600000,UINT32_MAX,&v) || v) return 0;
    for (unsigned i=0;i<t->count;i++)
        if (fabs(t->point[i].correction)>8192) return 0;
    return 1;
}

static inline int afl2_inl_pair(const afl2_inl *t,unsigned ticks,uint32_t a,uint32_t b,double *d)
{
    double da,db;
    if (!afl2_inl_phase_delta(t,ticks,a,&da) || !afl2_inl_phase_delta(t,ticks,b,&db)) return 0;
    *d=da-db;
    return 1;
}
#endif
