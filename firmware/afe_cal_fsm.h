#ifndef ADC7470_AFE_CAL_FSM_H
#define ADC7470_AFE_CAL_FSM_H
#include "afe_cal.h"

enum cal_job { CAL_ZERO_FRONT, CAL_ZERO_REAR, CAL_ICALDC, CAL_ICALOH,
               CAL_ICAL, CAL_DC, CAL_OH, CAL_XPOL };
enum cal_state { CAL_IDLE, CAL_PREPARE, CAL_ROUTE, CAL_SAMPLE, CAL_RESTORE,
                 CAL_REVIEW, CAL_VERIFY, CAL_DONE, CAL_ABORT, CAL_FAULT };
enum cal_error { CAL_OK, CAL_CANCELLED, CAL_IO, CAL_WINDOW, CAL_MATH,
                 CAL_CONFLICT, CAL_READBACK };
// Append-only extension of the v2 S9 snapshot. D7..D16 are normalized
// ON-OFF observations, independent of the absolute DC voltage reference.
typedef struct {
    uint64_t generation;
    double d[10], g10, g100;
    uint64_t sum[2]; // sum of eight raw (P8 - P9), 600000 ticks at 3 MHz
    uint64_t tick[12]; // PL midpoint of start, C7..16 in CID order, end
} cal_relative;
// Bit 63 is outside the possible eight-pair sum. Keep the v2 storage size.
#define CAL_K6_TAG (UINT64_C(1)<<63)
static inline int cal_is_k6(const cal_relative *r) { return !!(r->sum[0]&CAL_K6_TAG); }
static inline uint64_t cal_begin_sum(const cal_relative *r) { return r->sum[0]&~CAL_K6_TAG; }
typedef struct {
    uint64_t generation, external, dc, ohm;
    afl2_factors factors;
    double zero[2][3][7], temperature[2];
    uint64_t zero_generation[2];
    // C16 / C7 / additional OFF profiles 0B49, 0B69 and 0B89. Same generation as ohm.
    afl2_slot off[5][2];  // P3, P8 after trimming
    cal_relative relative;
} cal_bank;
int cal_relative_import(cal_bank *);
int cal_relative_valid(const cal_bank *);
int cal_relative_refresh(cal_bank *);
int cal_ohm_view(const cal_bank *,afl2_factors *);
// Existing zero windows, with an ordinary 10 PLC code normalized to 200 ms.
int cal_zero_in_window(unsigned cid,unsigned phase,uint32_t ticks_3mhz,uint32_t code);
enum { CAL_ZERO_ROWS=19, CAL_ZERO_MIN=8, CAL_ZERO_MAX=16, CAL_SD_V1=0x3144535a };
// Sample SD of paired differences, in primary 200 ms counts. Never a weight.
typedef struct {
    uint32_t magic;
    uint8_t kept,skip,hz,count; // hz=0 for fixed 200 ms reference blocks
    double sd[CAL_ZERO_ROWS];
} cal_scatter;
typedef struct {
    uint64_t bank;
    unsigned rear,hz,kept;
    uint32_t raw[CAL_ZERO_ROWS][CAL_ZERO_MAX+1][2];
} cal_zero_input;
int cal_zero_estimate(const cal_zero_input *,unsigned row,double *value,double *sd);
int cal_zero_profile(const cal_zero_input *,unsigned,const afl2_inl *,double *,double *);

// Additional virtual records, outside the A01 CID and terminal-zero numbers.
enum { CAL_OFF_100UA=54, CAL_OFF_1MA=55, CAL_OFF_10MA=56 };
enum { CAL_REF_BEGIN=57, CAL_REF_END=58, CAL_REF_PAIRS=8 };
enum { CAL_HYB_L=59, CAL_HYB_X=60, CAL_HYB_STAGES=15, CAL_HYB_ROWS=532, CAL_ZSZ_SKIP=6,
       CAL_HYB_C7=2, CAL_C7_PAIRS=30, CAL_C7_ROWS=CAL_HYB_ROWS+4*(CAL_C7_PAIRS-10),
       CAL_HYB_LONG=3, CAL_LONG_ON=200, CAL_LONG_ROWS=CAL_C7_ROWS+2*(CAL_LONG_ON-CAL_C7_PAIRS),
       CAL_HIST60=4, CAL_HIST180, CAL_HIST_LOW, CAL_HIST_ALT, CAL_HIST_B, CAL_HIST_C, CAL_HIST_D, CAL_HIST_HOLD,
       CAL_M3, CAL_M4, CAL_M5, CAL_M6, CAL_M7, CAL_OFF1, CAL_KEEP1, CAL_OFF10, CAL_KEEP10,
       CAL_FAST1, CAL_BASE1, CAL_FAST10, CAL_BASE10,
       CAL_KFAST1, CAL_KBASE1, CAL_KFAST10, CAL_KBASE10, CAL_COIL,
       CAL_ISO, CAL_ISO_LAST=CAL_ISO+23, CAL_ABBA1, CAL_ABBA10, CAL_ABBA100,
       CAL_JOIN, CAL_JOIN_LAST=CAL_JOIN+7, CAL_ZSZ, CAL_RAM,
       CAL_KOFF=110, CAL_ALT_ON=12*16 };

// Six groups of four: A/B/C for fast then slow, 1/10 uA, AZ off/on.
static inline int cal_iso(unsigned h) { return h>=CAL_ISO && h<=CAL_ISO_LAST; }

static inline int cal_abba(unsigned h) { return h>=CAL_ABBA1 && h<=CAL_ABBA100; }
// F/S, command/relay, 1/10 uA. Only the diagnostic worker handles these.
static inline int cal_join(unsigned h) { return h>=CAL_JOIN && h<=CAL_JOIN_LAST; }
static inline int cal_k6_job(unsigned h) { return cal_iso(h) || cal_abba(h) || cal_join(h); }
enum { CAL_ABBA_BLOCK=100, CAL_ABBA_ROWS=8*CAL_ABBA_BLOCK };

static inline int cal_alt(unsigned h)
{
    return h==CAL_HIST_ALT || h==CAL_HIST_HOLD;
}
static inline int cal_matrix(unsigned h)
{
    return h>=CAL_M3 && h<=CAL_M7;
}
static inline int cal_edges(unsigned h)
{
    return h>=CAL_OFF1 && h<=CAL_KEEP10;
}
static inline int cal_k14_fast(unsigned h)
{
    return h>=CAL_KFAST1 && h<=CAL_KBASE10;
}
static inline int cal_fast_base(unsigned h)
{
    return h==CAL_BASE1 || h==CAL_BASE10 || h==CAL_KBASE1 || h==CAL_KBASE10;
}
static inline int cal_fast_ten(unsigned h)
{
    return h==CAL_FAST10 || h==CAL_BASE10 || h==CAL_KFAST10 || h==CAL_KBASE10;
}
static inline int cal_fast(unsigned h)
{
    return (cal_join(h) && h<CAL_JOIN+4) || (h>=CAL_FAST1 && h<=CAL_KBASE10) || (cal_iso(h) && h<CAL_ISO+12);
}
static inline int cal_hold(unsigned h)
{
    return cal_fast(h) || cal_edges(h) || cal_matrix(h) || h==CAL_HIST_B || h==CAL_HIST_D || h==CAL_HIST_HOLD;
}
static inline unsigned cal_diag_rows(unsigned hybrid)
{
    if (hybrid==CAL_ZSZ) return CAL_HYB_ROWS+40+2*CAL_ZSZ_SKIP;
    if (cal_join(hybrid)) return cal_fast(hybrid) ? 200 : 400;
    if (cal_abba(hybrid)) return CAL_ABBA_ROWS;
    if (hybrid==CAL_COIL) return 0;
    if (cal_iso(hybrid)) return (4+(cal_fast(hybrid) ? 34 : 200))*(1+((hybrid-CAL_ISO)&1));
    if (cal_k14_fast(hybrid)) return CAL_LONG_ROWS-CAL_LONG_ON-2*CAL_C7_PAIRS+CAL_KOFF;
    if (cal_hold(hybrid)) return CAL_LONG_ROWS-2*CAL_LONG_ON-CAL_C7_PAIRS+
                                 (cal_alt(hybrid) ? CAL_ALT_ON : CAL_LONG_ON);
    if (cal_alt(hybrid)) return CAL_LONG_ROWS-2*(CAL_LONG_ON-CAL_ALT_ON);
    if (hybrid>=CAL_HYB_LONG) return CAL_LONG_ROWS;
    return hybrid==CAL_HYB_C7 ? CAL_C7_ROWS : hybrid ? CAL_HYB_ROWS : 400;
}
typedef struct {
    double rref, l, x, ref[2];
    // Both views use inverse gain ratios and ohms per HALF_EXACT code at 200 ms.
    struct { double g10,g100,k[7],r[4]; } view[2];
} cal_comparison;
const afl2_slot *cal_off_slots(const cal_bank *, unsigned id);
// Returns signed voltage and equivalent path current in A01 scale.
int cal_off_read(const cal_bank *, unsigned cid, double *volts, double *amps);
int cal_off_corrected(const cal_bank *,unsigned,double,double *,double *);

typedef struct {
    unsigned id, count;
    afl2_slot slot[8];
    double value;
} cal_record;

typedef struct {
    uint64_t ticket;
    enum cal_state state;
    unsigned id, slot, repeat;
    unsigned required;
    unsigned rear, floating, wait_ms, cew, delay, count;
    struct { uint16_t kind, word, mask; } op[16];
    double center, tolerance;
} cal_action;

typedef struct {
    cal_action action;
    enum cal_error error;
    enum cal_job job;
    enum afl2_domain domain;
    uint64_t base;
    cal_bank candidate;
    cal_record log[24];
    uint64_t first_tick;
    unsigned anchors, hybrid, zsz;
    unsigned completed, length;
    uint32_t raw[2][10];
    double phase_inc[8]; // fractional additions for the current stage only
    double off_inc[5];
    cal_scatter scatter;
} cal_fsm;
int cal_use_zeros(cal_fsm *,const cal_zero_input *);

// Zero-initialize once. One owner serializes events and active-bank changes.
int cal_start(cal_fsm *, const cal_bank *, enum cal_job, enum afl2_domain, double reference);
// Optional host experiment. Standard A01 plans remain unchanged by default.
int cal_add_off_probes(cal_fsm *, uint64_t ticket);
int cal_add_anchors(cal_fsm *, uint64_t ticket);
int cal_add_k6(cal_fsm *, uint64_t ticket);
int cal_add_hybrid(cal_fsm *, uint64_t ticket);
int cal_compare_hybrid(const cal_fsm *, cal_comparison *);
int cal_compare_observations(const cal_relative *,const cal_comparison *,cal_comparison *);
int cal_stamp(cal_fsm *,uint64_t start,uint64_t end);
// S9 only: full volatile ICAL, no storage attestation.
int cal_publish_ram(cal_fsm *,uint64_t,cal_bank *,const cal_bank *);
int cal_publish_profile(cal_fsm *,uint64_t,cal_bank *,const cal_bank *);
unsigned cal_requirements(const cal_bank *);
int cal_ack(cal_fsm *, uint64_t ticket, int ok, uint32_t sample);
int cal_cancel(cal_fsm *, uint64_t ticket);
// Attestations by the trusted storage adapter. No device I/O.
enum cal_check { CAL_BOUND=1, CAL_FRAM=2, CAL_NAND_A=4, CAL_NAND_B=8,
                 CAL_INHERITED=16, CAL_COMPATIBLE=32, CAL_S9_ACAL=64, CAL_S9_EXTERNAL=128 };
int cal_publish(cal_fsm *, uint64_t ticket, cal_bank *active, const cal_bank *readback,
                unsigned verified);
// Only for ROUTE/SAMPLE. The adapter commits the shadow after successful I/O.
typedef struct { uint16_t reg[32]; } cal_shadow;
unsigned cal_expand(const cal_action *,cal_shadow *,uint16_t out[32]);
#endif
