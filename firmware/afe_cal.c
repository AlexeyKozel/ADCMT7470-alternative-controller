#include "afe_cal.h"
#include "afe_inl.h"
#include <stddef.h>
#include <math.h>

static int present(const afl2_factors *f, unsigned id)
{
    return (f->present & (UINT64_C(1)<<id)) && isfinite(f->cid[id]);
}

static int ratio(double a, double b, double c, double limit, double *out)
{
    if (!isfinite(a) || !isfinite(b) || !isfinite(c) ||
        (b < 0 ? -b : b) <= limit) return 0;
    double result = (a/b)*c;
    if (!isfinite(result)) return 0;
    *out = result;
    return 1;
}

// Each sum is < 2^47. Differences of four sums still fit exactly in int64_t.
static int compatible(const afl2_slot *slots, unsigned count)
{
    if (!slots || !count || !slots->samples || slots->samples>32767 ||
        (slots->domain!=AFL2_NATIVE_SLOT && slots->domain!=AFL2_HALF_EXACT)) return 0;
    for (unsigned i=0;i<count;++i)
        if (slots[i].samples!=slots->samples || slots[i].domain!=slots->domain ||
            slots[i].sum>(uint64_t)UINT32_MAX*slots->samples) return 0;
    return 1;
}

int afl2_cal_zero(enum afl2_mode mode, const afl2_slot slots[2], double *out)
{
    if (!out || (unsigned)mode>AFL2_OHM4 || !compatible(slots,2)) return 0;
    int64_t delta=(int64_t)slots[0].sum-(int64_t)slots[1].sum;
    if (mode==AFL2_OHM4) delta=-delta;
    *out=(double)delta/(slots->samples*slots->domain);
    return 1;
}

int afl2_transfer_valid(const afl2_transfer *t)
{
    if (!t) return 0;
    if (t->kind==AFL2_TRANSFER_NONE) return !t->present && !t->source_generation;
    uint32_t allowed;
    if (t->kind==AFL2_TRANSFER_STAGE) allowed=0x1fff8u; // C3..C16
    else if (t->kind==AFL2_TRANSFER_RANGE) allowed=(1u<<AFL2_TRANSFER_ROWS)-1;
    else return 0;
    if (!t->source_generation || !t->present || (t->present & ~allowed)) return 0;
    for (unsigned j=0;j<AFL2_TRANSFER_ROWS;j++)
        if ((t->present & (1u<<j)) && (!isfinite(t->factor[j]) || t->factor[j]<=0))
            return 0;
    return 1;
}

int afl2_transfer_row(enum afl2_mode mode, unsigned index, unsigned *slot)
{
    if (!slot || (unsigned)mode>AFL2_OHM4 || index>=(mode==AFL2_DCV ? 5u : 7u))
        return 0;
    *slot=(mode==AFL2_DCV ? 0u : mode==AFL2_OHM2 ? 5u : 12u)+index;
    return 1;
}

// Reserved before the candidate is used by dependent calibration steps.
// Keep the original value even when an experimental factor is present.
static int transfer_stage(const afl2_transfer *t, unsigned cid, double input, double *out)
{
    if (!afl2_transfer_valid(t) || cid<3 || cid>16 || !isfinite(input)) return 0;
    *out=input;
    return 1;
}

// Existing A01 compatibility input remains explicit. The new bank is BYPASS.
static int transfer_range(const afl2_transfer *t, const afl2_cal_row *r, double *x)
{
    unsigned slot;
    if (!afl2_transfer_valid(t) || !afl2_transfer_row(r->mode,r->index,&slot)) return 0;
    *x=r->key==1 ? r->transfer : 1;
    return 1;
}

// A01 factor dependencies at 15A17E..15A863, full resolution operands.
static int cal_base_step(const afl2_factors *f, unsigned dest, const afl2_slot *slots,
                  const double *inc,unsigned count, double limit, double *out)
{
    if (!f || !out || (count && !slots) || count>8 || !isfinite(limit) || limit<0)
        return 0;
    if (count && !compatible(slots,count)) return 0;
    int64_t s[8]={0};
    for (unsigned i=0;i<count;++i) s[i]=(int64_t)slots[i].sum;
    double div=count ? slots->samples*slots->domain : 1;
    double delta[4];
    for (unsigned i=0;i<8;i+=2)
        delta[i/2]=(double)(s[i]-s[i+1])+(inc && i+1<count ? inc[i]-inc[i+1] : 0);
    double ab=delta[0], cd=delta[1], ef=delta[2], gh=delta[3];
    switch (dest) {
    case 0:
        return count==4 && present(f,25) && present(f,23) &&
            ratio(cd/div,ab/div-f->cid[25],f->cid[23],limit,out);
    case 1:
        return count==8 && present(f,24) &&
            ratio(ef-gh,ab-cd,f->cid[24],limit*div,out);
    case 2:
        return count==2 && present(f,0) && ratio(f->cid[0],ab/div,1,limit,out);
    case 3: case 4:
        return count==4 && present(f,dest-1) && ratio(ab,cd,f->cid[dest-1],limit*div,out);
    case 6:
        return count==8 && present(f,2) &&
            ratio(cd-ab,gh-ef,f->cid[2],limit*div,out);
    case 5:
        return !count && present(f,6) && present(f,3) && present(f,2) &&
            ratio(f->cid[6],f->cid[3],f->cid[2],limit,out);
    case 19: case 20: case 21: case 22: case 33:
        return count==2 && present(f,3) && ratio(ab/div,0.01,f->cid[3],limit,out);
    case 32:
        return count==2 && present(f,30) && present(f,25) &&
            ratio(f->cid[30],ab/div-f->cid[25],1,limit,out);
    default: {
        // Indexed by C7..C16. Evaluation order follows the ROM list, not CID.
        static const unsigned divisor[]={16,15,1,1,14,13,11,10,9,8};
        static const unsigned factor[]= { 3, 3,3,2, 2, 3, 3, 3,2,2};
        if (dest<7 || dest>16 || count!=4) return 0;
        unsigned b=divisor[dest-7], c=factor[dest-7];
        return present(f,b) && present(f,c) &&
            ratio((ab-cd)/div,f->cid[b],f->cid[c],limit,out);
    }
    }
}

int afl2_cal_step(const afl2_factors *f, unsigned dest, const afl2_slot *slots,
                  unsigned count, double limit, double *out)
{
    return afl2_cal_corrected(f,dest,slots,NULL,count,limit,out);
}

int afl2_cal_corrected(const afl2_factors *f, unsigned dest, const afl2_slot *slots,
                  const double *inc,unsigned count, double limit, double *out)
{
    double base;
    if (!out || !cal_base_step(f,dest,slots,inc,count,limit,&base)) return 0;
    if (dest>=3 && dest<=16) return transfer_stage(&f->transfer,dest,base,out);
    *out=base;
    return 1;
}

int afl2_materialize(const afl2_factors *f, const afl2_cal_row *r, afl2_affine *out)
{
    static const unsigned dcv[]={4,3,2,6,5};
    static const unsigned ohm[]={4,3,3,2,2,2,2}, divisor[]={12,12,10,10,9,8,7};
    if (!f || !r || !out || (unsigned)r->mode>AFL2_OHM4 ||
        !isfinite(r->operand) || r->operand<=0 || !isfinite(r->scale) || r->scale<=0 ||
        !isfinite(r->min_divisor) || r->min_divisor<0 || !isfinite(r->zero)) return 0;
    unsigned j=r->index;
    int volts=r->mode==AFL2_DCV;
    if (j>=(volts ? 5u : 7u)) return 0;
    unsigned a=volts ? dcv[j] : ohm[j];
    if (!present(f,a)) return 0;
    double x;
    if (!transfer_range(&f->transfer,r,&x)) return 0;
    double g=(f->cid[a]*(0.2/r->operand))*x;
    double o=(f->cid[a]*r->zero)*x;
    if (!volts) {
        unsigned b=divisor[j];
        if (!present(f,b)) return 0;
        double d=f->cid[b];
        if ((d<0 ? -d : d)<=r->min_divisor) return 0;
        g/=d;
        o/=d;
    }
    g*=r->scale;
    if (!isfinite(g) || !isfinite(o) || g==0) return 0;
    *out=(afl2_affine){g,o};
    return 1;
}

int afl2_transform(const afl2_affine *row, double input, double *output)
{
    if (!row || !output || row->gain==0 || !isfinite(input)) return 0;
    double result=input*row->gain-row->offset;
    if (!isfinite(result)) return 0;
    *output=result;
    return 1;
}

int afl2_inl_valid(const afl2_inl *curve)
{
    if (afl2_inl_active(curve)) return afl2_inl_global_valid(curve);
    if (!curve || curve->count>AFL2_INL_CAPACITY ||
        (!!curve->count != !!curve->source_generation)) return 0;
    for (unsigned i=0;i<curve->count;i++)
        if (!isfinite(curve->point[i].x) || !isfinite(curve->point[i].correction)) return 0;
    return 1;
}

// Aggregate-only interface. Never apply a phase table to an averaged code.
int afl2_inl_apply(const afl2_inl *curve, const afl2_request *r, afl2_raw raw,
                   double input, double *output)
{
    if (!output || !r || !raw.groups || raw.groups!=r->groups ||
        !isfinite(input) || afl2_inl_active(curve) || !afl2_inl_valid(curve)) return 0;
    *output=input;
    return 1;
}

static int diagnostic_result(const afl2_factors *f, const afl2_request *r,
                             afl2_raw raw, const afl2_cal_row *row, double *value)
{
    afl2_affine coeff;
    double input=(double)raw.sum/raw.groups, corrected;
    if (r->mode!=AFL2_OHM4) input=-input;
    return afl2_materialize(f,row,&coeff) &&
           afl2_inl_apply(&f->inl,r,raw,input,&corrected) &&
           afl2_transform(&coeff,corrected,value);
}

int afl2_diagnostic_profile(const afl2_factors *f, const afl2_request *r, afl2_raw raw,
                            double zero, double transfer, unsigned key,
                            double min_divisor, double *value)
{
    if (!afl2_valid_request(r) || raw.groups!=r->groups ||
        raw.sum<(int64_t)INT32_MIN*raw.groups || raw.sum>(int64_t)INT32_MAX*raw.groups)
        return 0;
    // Effective scale 300000/ticks on the mean of signed wire differences.
    // The primary zero is already in its calibration domain.
    afl2_cal_row row={r->mode,r->index,zero,transfer,key,r->ticks_3mhz/1500000.0,1,min_divisor};
    return diagnostic_result(f,r,raw,&row,value);
}

int afl2_diagnostic_itp10(const afl2_factors *f, const afl2_request *r, afl2_raw raw,
                         double zero, double transfer, unsigned key,
                         double min_divisor, double *value)
{
    if (!r || r->ticks_3mhz!=600000 || r->groups!=1 || raw.groups!=1 ||
        raw.sum<INT32_MIN || raw.sum>INT32_MAX) return 0;
    // Q*S = 0.5 is the observed effective scale, not a recovered P/k pair.
    return afl2_diagnostic_profile(f,r,raw,zero,transfer,key,min_divisor,value);
}

int afl2_diagnostic_dcv10(const afl2_factors *f, const afl2_request *r, afl2_raw raw,
                         double zero, double transfer, unsigned key, double *value)
{
    if (!r || r->mode!=AFL2_DCV || r->index!=2 || r->az!=1 ||
        raw.groups!=r->groups) return 0;
    uint32_t t=r->ticks_3mhz;
    if (t!=3000 && t!=60000 && t!=300000 && t!=600000) return 0;
    return afl2_diagnostic_profile(f,r,raw,zero,transfer,key,0,value);
}

int afl2_cal_slot(const uint32_t *samples, unsigned n, unsigned trim,
                  uint32_t center, uint32_t tolerance, afl2_slot *out)
{
    return afl2_cal_slot_domain(samples,n,trim,center,tolerance,AFL2_NATIVE_SLOT,out);
}

int afl2_cal_slot_domain(const uint32_t *samples, unsigned n, unsigned trim,
                         uint32_t center, uint32_t tolerance,
                         enum afl2_domain domain, afl2_slot *out)
{
    if ((domain!=AFL2_NATIVE_SLOT && domain!=AFL2_HALF_EXACT) ||
        !samples || !out || !n || n>32767 || trim>1 || (trim && n<3) ||
        tolerance>center || tolerance>UINT32_MAX-center) return 0;
    uint64_t lower=(uint64_t)(center-tolerance)*domain;
    uint64_t upper=(uint64_t)(center+tolerance)*domain;
    uint32_t low=UINT32_MAX, high=0;
    uint64_t sum=0;
    for (unsigned i=0;i<n;++i) {
        uint32_t x=samples[i];
        if (domain==AFL2_HALF_EXACT && x>INT32_MAX) return 0; // observed cohort
        if (x<lower || x>upper) return 0;
        if (x<low) low=x;
        if (x>high) high=x;
        sum+=x;
    }
    if (trim) {
        sum-=low;
        sum-=high;
        n-=2;
    }
    *out=(afl2_slot){sum,n,domain};
    return 1;
}
