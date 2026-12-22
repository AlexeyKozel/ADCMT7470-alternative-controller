#ifndef ADC7470_CPU1_BOOT_H
#define ADC7470_CPU1_BOOT_H
#include "cpu1.h"

// S9 boot owns CPU1, the bus and slot 0 exclusively until READY or FAULT.
// Times supplied by caller: monotonic ms. Invoke on IRQ and at least every 10 ms.
enum boot_stage { BOOT_OFF, BOOT_INITIALIZE, BOOT_ECHO, BOOT_RATIO, BOOT_LINES,
                  BOOT_ANALOG, BOOT_ACAL, BOOT_RESTORE, BOOT_DCV, BOOT_READY,
                  BOOT_STOPPING, BOOT_FAULT };
enum boot_error { BOOT_OK, BOOT_CONFIG, BOOT_IO, BOOT_TIMEOUT, BOOT_NO_STDT,
                  BOOT_PROTOCOL, BOOT_WINDOW, BOOT_CAL_ERROR, BOOT_UNCONFIRMED,
                  BOOT_CANCELLED, BOOT_MEASURE_ERROR };
struct post_case {
    double center,tol;
    int slot;
    unsigned mode,ms,count,ref[4];
    uint16_t route[10];
};
const struct post_case *cpu1_boot_case(unsigned diag);
enum boot_result { POST_NA, POST_BLOCKED, POST_PASS, POST_FAIL };
typedef struct {
    double vref, ohm_ref;
    unsigned serial, reference_serial; // original and source of C0/C1
    unsigned mains; // manual 50 or 60 Hz for first reading
    const cal_bank *restored;
    unsigned has_zeros;
    unsigned initial_setup, nominal_mask, calibrated_mask; // bit 0 VREF, bit 1 RREF
    double zero[2][3][7];
} boot_config;
typedef struct {
    enum boot_result result;
    unsigned mode; // <=, >=, symmetric, ratio, delta
    uint32_t raw[2];
    uint64_t start,end;
    double value, center, tolerance;
} boot_check;
typedef struct {
    cpu1 *worker;
    c1_shared *shared;
    c1_hal hal;
    afl2_service svc;
    cal_shadow applied, next;
    boot_config config;
    enum boot_stage stage, failed_stage;
    enum boot_error error;
    unsigned diag, pc, side, count, received, first, orphans, marks, samples;
    unsigned again, post_ok, ram_ok, off_confirmed, enabled;
    uint64_t now, heartbeat, deadline, stop_deadline, last_tick, launch, minimum;
    uint64_t query_tick;
    unsigned pair_wait[2];
    unsigned tap_return, tap_early, tap_reuse, chain_signal, pre_zero_ticks;
    unsigned hold_pin,hold_ticks;
    unsigned hold_gain,step_gain,step_wait;
    unsigned query, events, replies;
    afl2_snapshot snapshot; // POST/restore, before any recovery
    uint32_t sample, slots, status, fault;
    double saved[17];
    boot_check check[79]; // one-based A01 numbers
    afl2_event expected[64], last;
    c1_point reading;
    c1_cal_trace trace;
} cpu1_boot;

enum { ADC_ROWS=200, ADC_REF=900, ADC_LADDER=907, ADC_LADDER_X10=908, ADC_LEGS=5 };
static inline int adc_ladder(unsigned sel) { return sel==ADC_LADDER || sel==ADC_LADDER_X10; }
static inline int adc_internal_pair(unsigned sel) { return (sel>=ADC_REF && sel<=906) || adc_ladder(sel); }
static inline int adc_hold(unsigned sel) { return sel==8 || sel==9; }
static inline int adc_probe(unsigned sel) { return sel>=950 && sel<=961; }
static inline int adc_fixed_tap(unsigned sel) { return sel==981 || sel==983 || sel==986; }
static inline int adc_tap_return(unsigned sel) { return sel==971 || sel==973 || sel==976 || adc_fixed_tap(sel); }
static inline int adc_pair(unsigned sel)
{
    return adc_tap_return(sel) || adc_probe(sel) || adc_internal_pair(sel) || (sel>=910 && sel<=945 && sel%10<=5);
}
typedef struct adc_series {
    cpu1_boot engine; // independent of immutable POST and calibration report
    unsigned selector,limit,rows,late,pre_zero_us;
    unsigned hold_plc,hold_hz;
    unsigned gain_a,gain_b,extra_us;
    struct { uint64_t rx,disconnect,mux,gain; } ret[16];
    struct { uint64_t tick; unsigned word; } change[ADC_LEGS]; // PL CMDT at each leg entry
    c1_az az;
    struct { uint64_t start,end,mux,last; uint32_t raw; } data[ADC_ROWS][2];
} adc_series;

// 0 rejected before enabling. On 1 always step to a terminal state.
int cpu1_boot_begin(cpu1_boot *, cpu1 *, c1_shared *, c1_hal, boot_config, uint64_t ms);
// Notification or IRQ transport failed during startup, including final rearm.
void cpu1_boot_io_error(cpu1_boot *);
// 1 READY (continue servicing worker), 0 pending, -1 terminal error.
// Keep stepping during STOPPING. No published point before READY.
int cpu1_boot_step(cpu1_boot *, uint64_t ms, int irq, int cancel);
#endif
