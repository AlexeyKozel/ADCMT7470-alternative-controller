#ifndef ADC7470_AFE_CAL_H
#define ADC7470_AFE_CAL_H
#include "afe_measure.h"

// A tagged phase profile can only be activated with its matching bank.
enum { AFL2_INL_CAPACITY = 32 }; // provisional per-curve budget
typedef struct {
    uint64_t source_generation;
    unsigned count;
    struct { double x, correction; } point[AFL2_INL_CAPACITY];
} afl2_inl;

int afl2_inl_valid(const afl2_inl *);
int afl2_inl_apply(const afl2_inl *, const afl2_request *, afl2_raw,
                   double input, double *output);

// Alternative descriptions of one error. No activation flag or storage ABI.
// STAGE uses bit n for Cn (3..16). RANGE uses 0..4, 5..11 and 12..18.
enum afl2_transfer_kind { AFL2_TRANSFER_NONE, AFL2_TRANSFER_STAGE, AFL2_TRANSFER_RANGE };
enum { AFL2_TRANSFER_ROWS=19 };
typedef struct {
    uint64_t source_generation;
    enum afl2_transfer_kind kind;
    uint32_t present;
    double factor[AFL2_TRANSFER_ROWS];
} afl2_transfer;

int afl2_transfer_valid(const afl2_transfer *);
int afl2_transfer_row(enum afl2_mode mode, unsigned index, unsigned *slot);

typedef struct {
    double cid[34];
    uint64_t present;
    afl2_inl inl;
    afl2_transfer transfer;
} afl2_factors;

typedef struct {
    enum afl2_mode mode;
    unsigned index;
    double zero;       // selected FRONT or REAR primary zero
    double transfer;
    unsigned key;
    double operand;    // native P
    double scale;      // native S_k
    double min_divisor;
} afl2_cal_row;

typedef struct { double gain, offset; } afl2_affine;

// Exact phase mean = sum / (samples * domain). samples excludes trimmed extrema.
// A common count and domain are required within one calibration operation.
enum afl2_domain { AFL2_NATIVE_SLOT=1, AFL2_HALF_EXACT=2 };
typedef struct {
    uint64_t sum;
    unsigned samples;
    enum afl2_domain domain;
} afl2_slot;

// S0-S1 for DCV and 2W, S1-S0 for 4W. No conversion to integer codes.
int afl2_cal_zero(enum afl2_mode mode, const afl2_slot slots[2], double *out);
// Result is a candidate only. Caller controls dependencies and staging order.
int afl2_cal_step(const afl2_factors *, unsigned destination, const afl2_slot *slots,
                  unsigned count, double min_denominator, double *candidate);
int afl2_cal_corrected(const afl2_factors *, unsigned, const afl2_slot *, const double *,
                       unsigned, double, double *);
int afl2_materialize(const afl2_factors *, const afl2_cal_row *, afl2_affine *);
// Normal primary branch only. Input must already be in the transform's domain.
int afl2_transform(const afl2_affine *, double input, double *output);
// Virtual ordinary profiles, both mains frequencies. Caller selects terminal zero.
int afl2_diagnostic_profile(const afl2_factors *, const afl2_request *, afl2_raw,
                            double primary_zero, double transfer, unsigned key,
                            double min_divisor, double *value);
// Diagnostic ITP10 hypothesis only. No activation or result acknowledgement.
int afl2_diagnostic_itp10(const afl2_factors *, const afl2_request *, afl2_raw,
                         double primary_zero, double transfer, unsigned key,
                         double min_divisor, double *value);
// DCV 10 V diagnostic, 50 Hz profiles only. ITP100 is an extrapolation.
int afl2_diagnostic_dcv10(const afl2_factors *, const afl2_request *, afl2_raw,
                         double primary_zero, double transfer, unsigned key, double *value);

// Phase samples already in the unsigned calibration domain. No implicit shift.
// Window check precedes rejection of extrema. Output unchanged on failure.
int afl2_cal_slot(const uint32_t *samples, unsigned n, unsigned trim,
                  uint32_t center, uint32_t tolerance, afl2_slot *out);
// Diagnostic ADDT scale 1/2 is explicit and retains odd numerators.
int afl2_cal_slot_domain(const uint32_t *samples, unsigned n, unsigned trim,
                         uint32_t center, uint32_t tolerance,
                         enum afl2_domain domain, afl2_slot *out);
#endif
