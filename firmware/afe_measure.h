#ifndef ADC7470_AFE_MEASURE_H
#define ADC7470_AFE_MEASURE_H
#include "afe_result.h"

enum afl2_mode { AFL2_DCV, AFL2_OHM2, AFL2_OHM4 };
enum afl2_outcome { AFL2_INVALID, AFL2_ELIGIBLE, AFL2_CHANGE, AFL2_OVERLOAD };

typedef struct {
    enum afl2_mode mode;
    unsigned index, az, automatic;
    uint32_t ticks_3mhz;  // one conversion, not the whole reading
    unsigned groups;
} afl2_request;

typedef struct {
    int64_t sum;
    unsigned groups;
} afl2_raw;

typedef struct {
    enum afl2_outcome outcome;
    unsigned index; // requested next range for CHANGE
    double value;   // meaningful only for ELIGIBLE
} afl2_reading;

// Pure estimation callback. Reject if calibration, stability or status is unknown.
typedef int (*afl2_estimate)(void *, const afl2_request *, afl2_raw, double *);

int afl2_valid_request(const afl2_request *);
int64_t afl2_difference(uint32_t b, uint32_t a);
int afl2_reduce(const afl2_request *, const afl2_plan *, const uint32_t *samples,
                unsigned count, afl2_raw *);
afl2_reading afl2_classify(const afl2_request *, double value);
// Same return convention as afl2_result. No reading on rejection or bus error.
int afl2_measure(afl2_service *, const afl2_request *, const afl2_plan *,
                 const afl2_event *, unsigned n, int owned, unsigned retries_left,
                 afl2_estimate, void *context, afl2_reading *);
#endif
