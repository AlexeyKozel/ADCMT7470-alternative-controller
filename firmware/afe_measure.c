#include "afe_measure.h"
#include <math.h>

int afl2_valid_request(const afl2_request *r)
{
    if (!r || (unsigned)r->mode > AFL2_OHM4 || r->az > 1 || r->automatic > 1 ||
        r->index >= (r->mode == AFL2_DCV ? 5u : 7u)) return 0;
    uint32_t t=r->ticks_3mhz;
    if (t==600000 || t==500000) return r->groups==1 || r->groups==10;
    return r->groups==1 && (t==3000 || t==60000 || t==50000 || t==300000 || t==250000);
}

int64_t afl2_difference(uint32_t b, uint32_t a)
{
    uint32_t d = b - a;
    return d <= INT32_MAX ? (int64_t)d : (int64_t)d - INT64_C(4294967296);
}

int afl2_reduce(const afl2_request *r, const afl2_plan *p, const uint32_t *samples,
                unsigned count, afl2_raw *out)
{
    static const unsigned dcv[] = {1,2,4,2,4}, ohm[] = {1,2,2,4,4,4,4};
    if (!out) return 0;
    *out = (afl2_raw){0};
    if (!afl2_valid_request(r) || !p || !samples || count != p->count ||
        p->minimum != (r->ticks_3mhz * 50 + 2)/3) return 0;
    unsigned four = r->mode == AFL2_OHM4;
    unsigned gain = (r->mode == AFL2_DCV ? dcv : ohm)[r->index];
    unsigned pin = four ? 5 : (r->mode == AFL2_DCV && r->index >= 3 ? 11 : 7);
    if (p->vref_input) {
        if (r->mode!=AFL2_DCV || r->index!=2 || r->automatic || !r->az) return 0;
        pin=9;
    }
    int paired=!four && r->az && count==2*r->groups;
    if (p->off_gain && (four || r->az || p->off_gain!=gain)) return 0;
    unsigned i = four || paired || p->off_gain ? 0 : 3;
    if (count != i + r->groups * ((four || r->az) ? 2 : 1)) return 0;
    uint32_t zero = p->off_code;
    for (unsigned j=0; j<i; ++j) {
        unsigned g = 4u >> j;
        if ((p->phase[j] & 255) != (g<<4 | 8)) return 0;
        if (gain == g) zero = samples[j];
    }
    int64_t sum = 0;
    while (i < count) {
        if ((p->phase[i] & 255) != (gain<<4 | pin)) return 0;
        uint32_t first = samples[i++];
        if (four || r->az) {
            if ((p->phase[i] & 255) != (gain<<4 | (four ? 4u : 8u))) return 0;
            zero = samples[i++]; // HI in 4W, paired zero otherwise
        }
        sum += afl2_difference(zero,first);
    }
    *out = (afl2_raw){sum,r->groups};
    return 1;
}

afl2_reading afl2_classify(const afl2_request *r, double value)
{
    static const double dcv[] = {.11999999,1.1999999,11.999999,119.99999,1099.9999};
    static const double ohm[] = {11.999999,119.99999,1199.9999,11999.999,
                                 119999.99,1199999.9,11999999.0};
    static const double down[] = {.01,.1,1,10,100,1000,10000,100000,1000000};
    if (!afl2_valid_request(r) || !isfinite(value)) return (afl2_reading){0};
    unsigned j = r->index;
    double y = value < 0 ? -value : value;
    int volts = r->mode == AFL2_DCV;
    if (y > (volts ? dcv : ohm)[j]) {
        if (r->automatic && j < (volts ? 4u : 6u))
            return (afl2_reading){AFL2_CHANGE,j+1,0};
        return (afl2_reading){AFL2_OVERLOAD,j,0};
    }
    double lower = down[j + (volts ? 0 : 2)];
    if (r->automatic && j && y < lower)
        return (afl2_reading){AFL2_CHANGE,j - ((j>1 && y<lower/10) ? 2 : 1),0};
    return (afl2_reading){AFL2_ELIGIBLE,j,value};
}

int afl2_measure(afl2_service *s, const afl2_request *r, const afl2_plan *p,
                 const afl2_event *events, unsigned n, int owned, unsigned retries_left,
                 afl2_estimate estimate, void *context, afl2_reading *out)
{
    if (!out) return 0;
    *out = (afl2_reading){0};
    if (!s || !s->log.initialized) return -1;
    if (!estimate || owned != 1 || !afl2_check_events(s,p,events,n)) return 0;
    uint32_t samples[AFL2_SEQ_MAX];
    for (unsigned i=0; i<p->count; ++i) samples[i] = events[afl2_sample_at(p,i)].data;
    afl2_raw raw;
    double value = NAN;
    if (!afl2_reduce(r,p,samples,p->count,&raw) || estimate(context,r,raw,&value)!=1)
        return 0;
    afl2_reading result = afl2_classify(r,value);
    int change = result.outcome == AFL2_CHANGE;
    if (!result.outcome || (change && !retries_left)) return 0;
    int rc = afl2_result(s,p,events,n,change ? AFL2_RERANGE : AFL2_FINISH,owned);
    if (rc == 1) *out = result;
    return rc;
}
