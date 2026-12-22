#ifndef ADC7470_CPU1_H
#define ADC7470_CPU1_H
#include "ps_channel.h"
#include "afe_cal_fsm.h"
#include "afe_ram.h"
#include "afe_7470_route.h"

// CPU0 lends a slot until terminal reply or successful recovery.
// Only one CPU0 dispatcher and one CPU1 owner. Never share user pointers with PL.
enum { C1_SLOTS=8, C1_LIMIT=10000 };
enum c1_kind { C1_READ=1,C1_CAL,C1_BUS,C1_MAN,C1_DISCARD,C1_COMMIT,C1_CAPTURE,
               C1_DONE,C1_REVIEW,C1_REJECT,C1_FAULT,C1_IGNORED };
enum c1_state { C1_IDLE,C1_FILTER,C1_TRIGGER,C1_ROUTE,C1_BLOCK,C1_RELEASE,
                C1_PREPARE,C1_CAL_ROUTE,C1_SAMPLE,C1_RESTORE,C1_DECIDE,C1_DRAIN,C1_HALTED,C1_RECORD,
                C1_C7_WAIT,C1_COIL };
// Physical aperture at 3 MHz. 100 PLC is grouped by the caller.
static inline void c1_aperture_words(unsigned t,uint16_t w[4])
{
    unsigned quantum=t==3000 ? 300 : t%60000 ? 500 : 600;
    unsigned scale=(t==3000 ? 0x5000 : 0x3000)|(quantum-1),count=t/quantum-1;
    w[0]=0x2000|(scale&255); w[1]=0x2100|(scale>>8);
    w[2]=0x2200|(count&255); w[3]=0x2300|(count>>8);
}
typedef struct {
    unsigned source,count;
    uint64_t delay,period; // PL ticks
} c1_layer;
typedef struct {
    uint64_t tick;
    uint32_t code[3]; // raw P8 x1, x10, x100
    unsigned gain; // 4,2,1 respectively, 0 invalid
} c1_zero;
static inline unsigned zero_index(unsigned gain) { return gain==4 ? 0 : gain==2 ? 1 : 2; }
typedef struct {
    c1_zero zero;
    afl2_reading reading;
    afl2_raw raw,on,off;
    uint64_t bank,first,last;
    uint64_t end_mono_ns,bridge_error_ns; // optional local clock at last ADDT
    // First ADTRG in the retained phase list and previous completed SEQ sample.
    // previous_phase=0 means unknown, including after non-measurement activity.
    uint64_t trigger,previous_trigger,previous_end;
    uint32_t previous_phase,reused,first_after_reset;
    afe_7470_history path;
    uint32_t epoch,serial,index,attempts;
    uint16_t terminal, phases;
    uint32_t returns, cmd_from_start;
    int32_t cmd_from_end;
    struct {
        uint32_t phase, code, step, settle, conversion;
    } adc[AFL2_SEQ_MAX];
} c1_point;
typedef struct {
    unsigned us1[3][2]; // x1, x10, x100; P8 then signal. Zero=AUTO, else us+1.
    unsigned enabled;
} c1_az;

// U17 A01 14A066, columns 202232 and 202236. Input is a single aperture.
static inline unsigned az_ticks(const c1_az *az,unsigned ohm,unsigned index,
                                unsigned ticks,unsigned gain,unsigned signal)
{
    unsigned override=az->us1[zero_index(gain)][signal];
    if (override) return (override-1)*50;
    unsigned cls=!index || ticks<33000 ? 2 : ticks>=500000 ? 0 : 1;
    static const unsigned p8[]={50,10,5},dc[]={25,0,0};
    static const unsigned res[][3]={{180,980,980},{80,480,980},{30,180,980}};
    unsigned units=!signal ? p8[cls] : !ohm ? dc[cls] : res[cls][index<5 ? 0 : index-4];
    return units*5000;
}

typedef struct {
    afl2_request measure;
    c1_az az;
    c1_layer arm,trig;
    unsigned rear,zero_epoch,vref_input,az_late;
    uint32_t settle,gap,deadline;
    uint32_t ext_filter,line_filter; // 0 selects 50 ticks, rising edge
    enum cal_job job;
    unsigned probes,ocomp,external_s9,anchors;
    double reference;
} c1_request;
typedef struct {
    c1_request config;
    c1_point *points;
    unsigned capacity;
    unsigned restore_after; // release the route after the last result of a diagnostic sweep
    atomic_uint *published; // immutable prefix for web previews only
    cal_bank candidate,readback;
    const cal_bank *profile_base; // immutable through the full switching ACAL
    uint64_t ticket;
    unsigned verified, required;
    struct adc_series *series;
    struct c1_cal_diag *dry_cal;
    const cal_zero_input *zero_input;
    cal_scatter scatter;
    double off_inc[5];
} c1_slot;
typedef struct {
    ps_channel bus;
    c1_slot slots[C1_SLOTS];
} c1_shared;

// read/write use the register contract of afl2_log (zero on success).
// confirm: 1 for the evidence required by this board profile. On S9 this
// verifies digital routing and link status only. No relay contact telemetry.
// recover: nonblocking, 0 pending, 1 drained + DMA idle + OFF + known shadow, -1 failed.
// Must remain usable after an ambiguous MMIO error. Never resubmit TR_RESULT/POP.
typedef struct {
    afl2_log io;
    int (*fetch)(afl2_service *,afl2_snapshot *,afl2_event *,unsigned,
                 afl2_log_record *,unsigned);
    int (*prepare_dma)(void *,const afl2_plan *);
    int (*collect_dma)(void *,const afl2_plan *,afl2_event *,unsigned);
    int (*confirm)(void *,const cal_shadow *);
    int (*recover)(void *,cal_shadow *);
    void (*observe)(void *,const afl2_log_record *,unsigned);
    uint64_t (*mono_ns)(void);
} c1_hal;

// Boot-owned journal. Capture validated PL events before cal_ack changes action.
enum { C1_ICAL_ROWS=CAL_LONG_ROWS, C1_ICAL_WORDS=32 };
typedef struct {
    uint64_t route_tick, trigger, done, min_interval;
    uint32_t raw;
    double center, tolerance;
    uint16_t words[C1_ICAL_WORDS], reg[9];
    unsigned count,id,slot,repeat,domain,flags,settle;
    enum cal_error error;
} c1_cal_row;
typedef struct {
    unsigned used, prep_count;
    uint16_t prep[C1_ICAL_WORDS];
    c1_cal_row rows[C1_ICAL_ROWS];
} c1_cal_trace;

// Volatile diagnostic storage. CPU0 may read only after the terminal reply.
typedef struct c1_cal_diag {
    ram_program program;
    ram_cursor cursor;
    unsigned ram_rows,wait_us;
    c1_cal_trace trace;
    uint64_t ticks[CAL_LONG_ROWS][C1_ICAL_WORDS],mark[CAL_LONG_ROWS];
    unsigned hybrid,valid;
    uint64_t off_target;
    cal_comparison comparison;
    afl2_event prep[40],restore[40];
    unsigned nprep,nrestore,side,completed,error,p5_us,p4_us;
    uint64_t bank;
    cal_record log[20];
} c1_cal_diag;

typedef struct {
    c1_cal_trace *trace;
    c1_shared *shared;
    c1_hal hal;
    afl2_service svc;
    cal_bank bank;
    cal_fsm cal;
    cal_shadow applied,next;
    enum c1_state state;
    ps_message current,reply;
    unsigned drained,unsent,active,calibrating,inhibit,used,expected,attempts,completed;
    uint32_t tag,epoch,serial,irq_level;
    uint64_t expires,now,heartbeat;
    c1_request cfg;
    c1_zero zero;
    unsigned restore_timing;
    unsigned programmed_ticks; // 20..23, invalidated on recovery/calibration
    afe_7470_history path;
    uint64_t previous_trigger,previous_end;
    uint32_t previous_phase;
    unsigned primed; // DCV/2W AZ pair validated, no cached ADC value
    uint64_t mono_before,mono_after;
    afl2_plan plan;
    afl2_event events[240],echo[64];
    c1_point point;
    afl2_raw on;
    double on_inc;
    uint64_t on_first;
    uint64_t turns,irq_count,samples,logs;
    struct {
        const char *reason;
        unsigned line,state,used;
        uint64_t ms,deadline;
        afl2_snapshot snapshot;
    } failure;
    afl2_snapshot last_snapshot;
    unsigned drain_state;
} cpu1;

int cpu1_fail(cpu1 *,const char *,unsigned);

int cpu1_open(cpu1 *,c1_shared *,c1_hal,const cal_bank *,const cal_shadow *,int inhibit);
// Monotonic milliseconds. >0 schedule another turn, 0 wait for IRQ/command/timer, -1 fault.
int cpu1_step(cpu1 *,uint64_t ms,int irq);
int cpu1_record(cpu1 *,struct adc_series *,int);
int cpu1_post(c1_shared *,unsigned slot,unsigned id,enum c1_kind);
int cpu1_take(c1_shared *,ps_message *);
#endif
