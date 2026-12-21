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

// Additional virtual records, outside the A01 CID and terminal-zero numbers.
enum { CAL_OFF_100UA=54, CAL_OFF_1MA=55, CAL_OFF_10MA=56 };
enum { CAL_REF_BEGIN=57, CAL_REF_END=58, CAL_REF_PAIRS=8 };
enum { CAL_HYB_L=59, CAL_HYB_X=60, CAL_HYB_STAGES=15, CAL_HYB_ROWS=532,
       CAL_HYB_C7=2, CAL_C7_PAIRS=30, CAL_C7_ROWS=CAL_HYB_ROWS+4*(CAL_C7_PAIRS-10),
       CAL_HYB_LONG=3, CAL_LONG_ON=200, CAL_LONG_ROWS=CAL_C7_ROWS+2*(CAL_LONG_ON-CAL_C7_PAIRS),
       CAL_HIST60=4, CAL_HIST180, CAL_HIST_LOW, CAL_HIST_ALT, CAL_HIST_B, CAL_HIST_C, CAL_HIST_D, CAL_HIST_HOLD,
       CAL_M3, CAL_M4, CAL_M5, CAL_M6, CAL_M7, CAL_ALT_ON=12*16 };

static inline int cal_alt(unsigned h)
{
    return h==CAL_HIST_ALT || h==CAL_HIST_HOLD;
}
static inline int cal_matrix(unsigned h)
{
    return h>=CAL_M3 && h<=CAL_M7;
}
static inline int cal_hold(unsigned h)
{
    return cal_matrix(h) || h==CAL_HIST_B || h==CAL_HIST_D || h==CAL_HIST_HOLD;
}
static inline unsigned cal_diag_rows(unsigned hybrid)
{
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
    cal_record log[22];
    uint64_t first_tick;
    unsigned anchors, hybrid;
    unsigned completed, length;
    uint32_t raw[2][10];
} cal_fsm;

// Zero-initialize once. One owner serializes events and active-bank changes.
int cal_start(cal_fsm *, const cal_bank *, enum cal_job, enum afl2_domain, double reference);
// Optional host experiment. Standard A01 plans remain unchanged by default.
int cal_add_off_probes(cal_fsm *, uint64_t ticket);
int cal_add_anchors(cal_fsm *, uint64_t ticket);
int cal_add_hybrid(cal_fsm *, uint64_t ticket);
int cal_compare_hybrid(const cal_fsm *, cal_comparison *);
int cal_stamp(cal_fsm *,uint64_t start,uint64_t end);
// S9 only: full volatile ICAL, no storage attestation.
int cal_publish_ram(cal_fsm *,uint64_t,cal_bank *,const cal_bank *);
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
