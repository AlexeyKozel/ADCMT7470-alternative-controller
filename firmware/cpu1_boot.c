// S9 cold start. Command synthesis from A01 semantics. No capture reader.
#include "cpu1_boot.h"
#include "afe_inl.h"
#include "afe_7470_route.h"
#include <math.h>
#include <stddef.h>
#include <string.h>

#include "cpu1_post_table.h"

const struct post_case *cpu1_boot_case(unsigned diag)
{
    return diag>=11 && diag<=74 ? &cases[diag] : NULL;
}

enum step {
    LONG, INIT_A, INIT_B, DC_INIT, ZERO, BACK, ECHO_START, ECHO_SET, ECHO_DATA,
    ECHO_END, ECHO_RESET, RATIO_START, RATIO_SETUP, RATIO_READ, RATIO_END,
    LINE_RESET, LINE_SET, LINE_BUSY, LINE_END, ANALOG_RESET, ANALOG_ROUTE,
    ANALOG_READ, ANALOG_CHECK, FINAL_RESET, FINAL_ROUTE, START_CAL, WARM,
    RETURN_FRONT, START_READ, HOLD_P8, READ_P8, RETURN_P7, FLUSH_P7, END_SERIES, PAIR_INIT, PAIR_READ, PAIR_OFF,
    TAP_SETUP, PROBE_FIRST, PROBE_SECOND, PROBE_DONE, TAP_STEP, TAP_REPEAT
};

#define REG(r) AFL2_REG_##r
#define WRITE(r,v) (b->hal.io.write(b->hal.io.context,REG(r),(v))==0)
#define OP(op,v) (((uint32_t)AFL2_OP_##op<<28)|(v))
#define REQUIRE(e) do { if (!(e)) return 0; } while (0)
#define SEND(...) do { const uint16_t w_[]={__VA_ARGS__}; REQUIRE(words(b,w_,sizeof w_/sizeof *w_)); } while (0)
#define P7 0x1000,0x1180,0x1040,0x1190,0x1304
#define DC 0x1200,P7,0x0a01,0x0900
#define PAIR 0x2057,0x2132,0x22e7,0x2303,0x3400,0x36c4
#define ADJUST 0x240f,0x2527,0x2700
#define CLEAR 0x2600,0x2700,0x2700

static int equal(cpu1_boot *b,uint32_t reg,uint32_t expected)
{
    uint32_t v;
    return !b->hal.io.read(b->hal.io.context,reg,&v) && v==expected;
}

static int expect(cpu1_boot *b,unsigned type,unsigned flags,uint32_t value)
{
    REQUIRE(b->count<64);
    b->expected[b->count++]=(afl2_event){.type_flags_seq=type<<24|flags<<16,.data=value};
    return 1;
}

static int delay(cpu1_boot *b,uint32_t ticks)
{
    while (ticks) {
        uint32_t part=ticks>0xffffff ? 0xffffff : ticks;
        REQUIRE(WRITE(CMD,OP(WAIT,part)));
        ticks-=part;
    }
    return 1;
}

static int words(cpu1_boot *b,const uint16_t *w,unsigned n)
{
    for (unsigned i=0;i<n;i++) {
        unsigned v=w[i],family=v>>8;
        if (family==8 && (v&60)) {
            unsigned pair=v==0x804 && i+1<n && w[i+1]==0x805;
            REQUIRE(i+1+pair<n && w[i+1+pair]==(pair ? 0x801 : (v&0x803)));
            REQUIRE(WRITE(CMD,OP(RELAY,v|(pair<<24))) && expect(b,AFL2_EV_CMDT,16,v));
            if (pair) {
                i++;
                REQUIRE(WRITE(CMD,OP(RELAY2,w[i])) && expect(b,AFL2_EV_CMDT,16,w[i]));
                b->next.reg[8]=w[i];
            }
            i++;
            REQUIRE(expect(b,AFL2_EV_RELAY,0,((uint32_t)w[i]<<16)|v));
        } else {
            REQUIRE(WRITE(CMD,OP(CMDT,v)) && expect(b,AFL2_EV_CMDT,0,v));
            if (family<32 && family!=8) b->next.reg[family]=v;
        }
        REQUIRE(delay(b,2500));
    }
    return 1;
}

static int query_status(cpu1_boot *b,unsigned query,unsigned wanted)
{
    return WRITE(CMD,OP(CMDT,AFL2_WAIT_STDT|query)) &&
           expect(b,AFL2_EV_CMDT,2,query) && expect(b,AFL2_EV_STDT,0,wanted);
}

static int status(cpu1_boot *b,unsigned query,unsigned wanted)
{
    return query_status(b,query,wanted) && WRITE(CMD,OP(WAITRX,0)) && delay(b,3000);
}

static int reset_afe(cpu1_boot *b,int pending)
{
    b->first=1;
    return WRITE(CMD,OP(ADRST,470)) && expect(b,AFL2_EV_ADRST,pending,470) &&
           delay(b,2500) && status(b,0x6000,0x8003);
}

static int sample(cpu1_boot *b,unsigned ratio,unsigned minimum)
{
    b->minimum=minimum;
    if (ratio) {
        REQUIRE(WRITE(CMD,OP(CMDT,AFL2_WAIT_ADDT|ratio)) && expect(b,AFL2_EV_CMDT,1,ratio));
    } else {
        SEND(0x7000);
        REQUIRE(WRITE(CMD,OP(ADTRG,28)) && expect(b,AFL2_EV_ADTRG,0,28));
    }
    REQUIRE(expect(b,AFL2_EV_ADDT,b->first<<1,0) && WRITE(CMD,OP(WAITRX,0)));
    b->first=0;
    return 1;
}

static int off(cpu1_boot *b)
{
    return !(b->applied.reg[12]&63) && !(b->applied.reg[10]&4) &&
           b->hal.confirm(b->hal.io.context,&b->applied)==1;
}

static void fail(cpu1_boot *b,enum boot_error error)
{
    b->reading=(c1_point){0};
    b->failed_stage=b->stage;
    b->error=error;
    if (b->diag && b->check[b->diag].result==POST_BLOCKED)
        b->check[b->diag].result=POST_FAIL;
    b->stage=BOOT_FAULT;
    b->off_confirmed=0;
    if (!b->enabled) return;
    cpu1 *x=b->worker;
    x->inhibit=1;
    // A worker fault already went through drain. Do not retry an uncertain command.
    if (x->state==C1_HALTED && x->turns) {
        b->applied=x->applied;
        b->off_confirmed=x->drained;
        return;
    }
    if (b->worker->state!=C1_DRAIN) {
        (void)WRITE(CTRL,AFL2_ENABLE|AFL2_ABORT);
        if (b->worker->calibrating && b->worker->active)
            (void)cal_cancel(&b->worker->cal,b->worker->cal.action.ticket);
    }
    b->stage=BOOT_STOPPING;
    b->stop_deadline=b->now+2000;
}

void cpu1_boot_io_error(cpu1_boot *b)
{
    if (b && b->enabled && b->stage!=BOOT_STOPPING && b->stage!=BOOT_FAULT)
        fail(b,BOOT_IO);
}

static int finish_check(cpu1_boot *b,double value,double center,double tol,int valid)
{
    boot_check *d=&b->check[b->diag];
    d->mode=b->diag<=15 ? 5 : cases[b->diag].count ? cases[b->diag].mode : 4;
    d->value=value; d->center=center; d->tolerance=tol;
    if (!valid || !isfinite(value)) { fail(b,BOOT_WINDOW); return 0; }
    d->result=POST_PASS;
    return 1;
}

static int analog_check(cpu1_boot *b,const struct post_case *r)
{
    if (!r->count) {
        for (unsigned j=0;j<4;j++) REQUIRE(b->slots&(1u<<r->ref[j]));
        double den=b->saved[r->ref[1]]-b->saved[r->ref[3]];
        if (!den) { fail(b,BOOT_WINDOW); return 0; }
        double v=(b->saved[r->ref[0]]-b->saved[r->ref[2]])/den;
        return finish_check(b,v,r->center,r->center*r->tol,
                            v>r->center*(1-r->tol) && v<r->center*(1+r->tol));
    }
    double v=b->sample*0.5;
    b->check[b->diag].raw[0]=b->sample;
    if (r->slot>=0) {
        b->saved[r->slot]=v;
        b->slots|=1u<<r->slot;
    }
    return finish_check(b,v,r->center,r->tol,r->mode==1 ? v<=r->center :
                        r->mode==2 ? v>=r->center : fabs(v-r->center)<=r->tol);
}

static int issue(cpu1_boot *b);

static int start_cal(cpu1_boot *b)
{
    cpu1 *x=b->worker;
    cal_bank seed={.generation=1,.external=1,.factors={.present=3,
                   .cid={b->config.vref,b->config.ohm_ref}}};
    REQUIRE(b->slots==0x1ffff && b->samples==61);
    if (!off(b)) {fail(b,BOOT_UNCONFIRMED); return 0;}
    b->post_ok=1;
    b->stage=BOOT_ACAL;
    b->diag=0;
    if (b->config.has_zeros) {
        memcpy(seed.zero,b->config.zero,sizeof seed.zero);
        seed.zero_generation[0]=seed.zero_generation[1]=1;
    }
    if (b->config.restored && afl2_inl_active(&b->config.restored->factors.inl)) {
        const cal_bank *r=b->config.restored;
        REQUIRE(b->config.mains==50 && r->dc && r->ohm && cal_relative_valid(r) &&
                afl2_inl_global_valid(&r->factors.inl));
        // Never fill missing INL zeros from the BYPASS boot configuration.
        seed=*r;
    } else if (b->config.restored) {
        const cal_bank *r=b->config.restored;
        REQUIRE(r->dc && r->ohm && r->factors.cid[0]==b->config.vref &&
                r->factors.cid[1]==b->config.ohm_ref);
        for (unsigned side=0;side<2;side++) if (r->zero_generation[side]) {
            memcpy(seed.zero[side],r->zero[side],sizeof seed.zero[side]);
            seed.zero_generation[side]=r->zero_generation[side];
            seed.temperature[side]=r->temperature[side];
        }
        seed.external=r->external; seed.generation=r->generation; seed.dc=r->dc; seed.ohm=r->ohm;
        seed.factors=r->factors;
        seed.relative=r->relative;
        memcpy(seed.off,r->off,sizeof seed.off);
    }
    REQUIRE(cpu1_open(x,b->shared,b->hal,&seed,&b->applied,0));
    if (b->config.restored || b->config.initial_setup) {
        b->ram_ok=b->config.restored!=NULL;
        b->stage=BOOT_RESTORE;
        b->pc=WARM;
        return issue(b);
    }
    x->svc=b->svc; x->trace=&b->trace;
    b->shared->slots[0].config=(c1_request){.job=CAL_ICAL};
    b->deadline=b->now+600000;
    return cpu1_post(b->shared,0,1,C1_CAL);
}

static int start_read(cpu1_boot *b)
{
    cpu1 *x=b->worker;
    REQUIRE(off(b));
    x->svc=b->svc; x->applied=b->applied;
    if (b->config.initial_setup && (!b->ram_ok || !b->config.has_zeros)) {
        b->off_confirmed=1;
        b->stage=BOOT_READY;
        return 1;
    }
    c1_slot *slot=&b->shared->slots[0];
    slot->points=&b->reading; slot->capacity=1;
    slot->config=(c1_request){.measure={AFL2_DCV,2,1,0,b->config.mains==50 ? 600000:500000,1},
        .arm={.count=1},.trig={.count=1},.az.enabled=1,.settle=250000,.gap=3000,.deadline=15000000};
    b->stage=BOOT_DCV;
    b->deadline=b->now+10000;
    return cpu1_post(b->shared,0,2,C1_READ);
}

// Selector 900 is the normal P9 path. P10 levels are diagnostic, never overdrive.
static const struct { unsigned tap,gain; } internal[]={
    {0,1},{1,1},{2,1},{2,10},{4,1},{4,10},{4,100}
};
// One word at each boundary with P8 selected. Never use x100 at -1 V.
static const unsigned ladder_gain[ADC_LEGS]={903,905,906,905,903};
static const unsigned ladder_x10[ADC_LEGS]={903,905,905,905,903};

static int pair_trigger(cpu1_boot *b,unsigned wait)
{
    return delay(b,wait) && WRITE(CMD,OP(CMDT,0x7000)) &&
           expect(b,AFL2_EV_CMDT,0,0x7000) && delay(b,3000) &&
           WRITE(CMD,OP(ADTRG,28)) && expect(b,AFL2_EV_ADTRG,0,28);
}

static int issue(cpu1_boot *b)
{
    static const unsigned echo[]={0,0x5555,0x2aaa,0x7fff};
    static const unsigned n[][2]={{4,9},{1,3},{7,7},{31,31},{31,31}};
    static const unsigned ticks[]={12500,50000,200000,800000,800000};
    b->count=b->received=0;
    b->next=b->applied;
    b->deadline=b->now+4000;
    unsigned pc=b->pc++;
    const struct post_case *r=&cases[b->diag];
    switch (pc) {
    case LONG:
        b->first=1;
        REQUIRE(WRITE(CMD,OP(LONG_RESET,19446000)) && expect(b,AFL2_EV_ADRST,4,19446000));
        break;
    case INIT_A:
        SEND(0x36c4,0x3400,0x2151,0x202b,0x2300,0x2204,0x2513,0x2487,0x2740,0x2600,
             0x0810,0x0800,0x0804,0x0800,0x0900,0x0a00,0x1000,0x1180,0x1200,0x1300,0x0801);
        REQUIRE(delay(b,400000));
        break;
    case INIT_B:
        SEND(0x0801,0x0b00,0x0c00,0x0804,0x0805,0x0801,0x0804,0x0800);
        REQUIRE(status(b,0x6000,0x8003));
        break;
    case DC_INIT:
        REQUIRE(delay(b,19500000));
        SEND(DC,PAIR,0x24e8,0x2503,0x2700);
        REQUIRE(delay(b,10200000));
        break;
    case ZERO:
        SEND(0x1000,0x1180,0x1080,0x1190,0x1300|(4u>>b->side));
        REQUIRE(delay(b,250000) && sample(b,0,10000000));
        if (++b->side<3) b->pc=ZERO;
        else b->side=0;
        break;
    case BACK:
        SEND(P7,ADJUST,ADJUST,CLEAR,0x0804,0x0805,0x0801,0x0811,0x0801,0x0804,0x0800);
        // A01 runs digital POST here. OP(RELAY) already timed the pulse.
        REQUIRE(status(b,0x6000,0x8003));
        break;
    case ECHO_START:
        b->stage=BOOT_ECHO;
        if (!b->diag) b->diag=5;
        if (b->diag!=5) REQUIRE(status(b,0x6000,0x8003));
        break;
    case ECHO_SET:
        REQUIRE(reset_afe(b,0));
        break;
    case ECHO_DATA:
        SEND(0x36c6);
        REQUIRE(status(b,echo[b->diag-5],echo[b->diag-5]));
        break;
    case ECHO_END:
        REQUIRE(status(b,0x36c4,0x36c4));
        break;
    case ECHO_RESET:
        REQUIRE(reset_afe(b,0));
        break;
    case RATIO_START:
        if (b->diag<9) {
            b->check[b->diag].result=POST_PASS;
            if (++b->diag<9) { b->pc=ECHO_START; break; }
            b->diag=11;
        }
        b->stage=BOOT_RATIO;
        SEND(0x202b,0x2151,0x2213,0x2300,0x3400,0x36c4,0x241f,0x254e,0x2700);
        REQUIRE(reset_afe(b,0));
        break;
    case RATIO_SETUP: {
        unsigned j=b->diag-11;
        unsigned q=!j ? 0xb01d : j>=2 && b->side ? 0x5257 : 0x512b;
        SEND(0x2200+n[j][b->side],0x2300,0x2000|(q&255),0x2100|(q>>8),0x3400,0x36c4,0x36c4);
        REQUIRE(reset_afe(b,0));
        break;
    }
    case RATIO_READ:
        SEND(CLEAR,0x3400);
        REQUIRE(sample(b,0x3500|(1u<<(b->diag-11)),(ticks[b->diag-11]<<b->side)*99/100));
        break;
    case RATIO_END:
        b->check[b->diag].raw[b->side]=b->sample;
        SEND(CLEAR);
        REQUIRE(reset_afe(b,0));
        break;
    case LINE_RESET:
        if (b->diag<=15) {
            if (!b->side) { b->side=1; b->pc=RATIO_SETUP; break; }
            b->side=0;
            uint32_t *p=b->check[b->diag].raw;
            double v=((double)p[1]-p[0])*0.5;
            REQUIRE(finish_check(b,v,r->center,r->center*r->tol,fabs(v-r->center)<=r->center*r->tol));
            if (++b->diag<=15) { b->pc=RATIO_START; break; }
        }
        b->stage=BOOT_LINES;
        REQUIRE(reset_afe(b,0));
        break;
    case LINE_SET:
        SEND(PAIR,ADJUST,CLEAR);
        if (b->diag==16) REQUIRE(status(b,0x6000,0x8003));
        break;
    case LINE_BUSY:
        if (b->diag==16) {
            SEND(0x7000);
            REQUIRE(WRITE(CMD,OP(ADTRG,28)) && expect(b,AFL2_EV_ADTRG,0,28));
        } else { SEND(0x4000); }
        // U17 139554/13967E: poll busy after ~10 ms. WAITRX would
        // also wait for ADDT, defeating the deliberate cancellation.
        // Queue through ADRST without a CPU scheduling gap. Allow the
        // full STDT deadline plus margin; validate B003 before ADRST event.
        REQUIRE(delay(b,500000) && query_status(b,0x6000,0xb003) && delay(b,6000));
        if (b->diag==16) { SEND(0x7000); }
        b->first=1;
        REQUIRE(WRITE(CMD,OP(ADRST,470)) && expect(b,AFL2_EV_ADRST,b->diag==16,470));
        REQUIRE(delay(b,b->diag==17 ? 500000 : 2500));
        break;
    case LINE_END:
        // U17 139730..139772: a still busy 017 restarts at ADRST,
        // never at CMDT 4000. The first reset was already queued above.
        if (b->diag==17 && b->check[17].raw[1]) {
            b->first=1;
            REQUIRE(WRITE(CMD,OP(ADRST,470)) && expect(b,AFL2_EV_ADRST,0,470));
            REQUIRE(delay(b,500000));
        }
        b->check[b->diag].raw[1]++;
        REQUIRE(status(b,0x6000,0x8003));
        break;
    case ANALOG_RESET:
        if (b->diag<=17) {
            b->check[b->diag].result=POST_PASS;
            if (++b->diag==17) { b->pc=LINE_RESET; break; }
        }
        b->stage=BOOT_ANALOG;
        while (b->diag<=74 && !cases[b->diag].count) {
            REQUIRE(analog_check(b,&cases[b->diag]));
            b->diag++;
        }
        if (b->diag>74) { b->diag=0; b->pc=FINAL_RESET; break; }
        REQUIRE(reset_afe(b,0));
        break;
    case ANALOG_ROUTE: {
        unsigned count=r->ms*5-1;
        SEND(0x2057,0x2132,0x2200|(count&255),0x2300|(count>>8),0x3400,0x36c4,ADJUST);
        REQUIRE(words(b,r->route,r->count) && delay(b,r->ms*50000) && reset_afe(b,0));
        break;
    }
    case ANALOG_READ:
        SEND(CLEAR,0x3400);
        REQUIRE(sample(b,0,r->ms*50000));
        break;
    case ANALOG_CHECK:
        REQUIRE(analog_check(b,r));
        SEND(CLEAR);
        if (b->diag==74) b->diag=0;
        else { b->diag++; b->pc=ANALOG_RESET; }
        break;
    case FINAL_RESET:
        REQUIRE(reset_afe(b,0));
        break;
    case FINAL_ROUTE:
        SEND(0x0804,0x0805,0x0801,0x0900,0x0a01,0x1000,0x1180,0x1040,0x1190,
             0x1200,0x1304,0x0b00,0x0c00,PAIR,ADJUST);
        REQUIRE(reset_afe(b,0));
        break;
    case START_CAL:
        return start_cal(b);
    case WARM:
        SEND(DC,PAIR,ADJUST);
        REQUIRE(delay(b,2700000));
        b->pc=ZERO;
        break;
    case RETURN_FRONT:
        SEND(P7,ADJUST,ADJUST,CLEAR,0x0811,0x0801);
        // 25 ms from 0801 to CLEAR, including the 50 us gap in words().
        // A01 spends most of this interval displaying PASS and its version.
        REQUIRE(delay(b,1250000u-2500u));
        SEND(CLEAR);
        break;
    case START_READ:
        return start_read(b);
    case PAIR_INIT:
        SEND(PAIR,ADJUST,CLEAR,0x1200);
        REQUIRE(reset_afe(b,0));
        if (adc_probe(b->again)) b->pc=PROBE_FIRST;
        else if (b->again>906) {
            uint16_t profile,drive;
            REQUIRE(afe_7470_source(10000,1,&profile,&drive));
            SEND(profile,drive,0x0a05);
            REQUIRE(delay(b,500000));
        } else b->pc=TAP_SETUP;
        break;
    case PROBE_FIRST: {
        // Test a single U1 bit at unity gain. The other channel is always disabled.
        unsigned kind=(b->again-950)/3, mode=(b->again-950)%3;
        static const uint16_t probe[]={0x1000,0x1190,0x1191,0x1080};
        unsigned w=probe[kind];
        b->launch=0;
        afe_u1 zero,ref;
        REQUIRE(afe_7470_u1(8,&zero) && afe_7470_u1(9,&ref));
        SEND(0x1000,0x1180,kind==0 ? zero.low : ref.low,kind==1 ? ref.high : zero.high,0x1300|afe_gain_code(1));
        REQUIRE(delay(b,250000));
        if (mode==2) {
            SEND(0x7000);
            REQUIRE(WRITE(CMD,OP(ADTRG,28)) && expect(b,AFL2_EV_ADTRG,0,28) &&
                    WRITE(CMD,OP(PROBE,w)) && expect(b,AFL2_EV_ADDT_START,0,0) &&
                    expect(b,AFL2_EV_CMDT,0,w) && expect(b,AFL2_EV_ADDT,b->first<<1,0) &&
                    WRITE(CMD,OP(WAITRX,0)));
            b->minimum=10000000;
            b->first=0;
            b->next.reg[w>>8]=w;
        } else {
            REQUIRE(sample(b,0,10000000));
            if (mode==1) SEND(w);
        }
        break;
    }
    case PROBE_SECOND:
        // No U1 writes between probe and witness.
        REQUIRE(delay(b,250000) && sample(b,0,10000000));
        break;
    case TAP_SETUP: {
        uint16_t mux[4];
        REQUIRE(afe_mux_list(8,mux));
        // Select the tap once with P8 and unity gain. Keep 12xx fixed during AZ.
        SEND(mux[0],mux[1],mux[2],mux[3],0x1300|afe_gain_code(1));
        if (b->again!=ADC_REF) {
            SEND(0x1200|internal[b->again-ADC_REF].tap,0x0a10);
        }
        REQUIRE(delay(b,2500000));
        b->pc=PAIR_READ;
        break;
    }
    case TAP_REPEAT:
    case TAP_STEP: {
        afe_u1 zero;
        REQUIRE(afe_7470_u1(8,&zero) && !b->side &&
                b->applied.reg[16]==zero.low && b->applied.reg[17]==zero.high &&
                b->applied.reg[9]==0x0900 && b->applied.reg[10]==0x0a10 &&
                b->applied.reg[12]==0x0c00);
        unsigned tap=b->applied.reg[18],gain=b->applied.reg[19];
        unsigned next_tap=0x1200|internal[b->again-ADC_REF].tap;
        unsigned next_gain=0x1300|afe_gain_code(internal[b->again-ADC_REF].gain);
        if (pc==TAP_REPEAT) {
            // Same CMDT and wait count as the gain excursion, with x10 on both sides.
            REQUIRE(b->again==905 && tap==0x1204 && tap==next_tap &&
                    gain==0x1302 && gain==next_gain);
            SEND(next_gain);
        } else if (tap!=next_tap) {
            REQUIRE(gain==0x1302 && next_gain==gain &&
                    ((tap==0x1202 && next_tap==0x1204) || (tap==0x1204 && next_tap==0x1202)));
            SEND(next_tap);
        } else {
            REQUIRE(tap==0x1204 && ((gain==0x1302 && next_gain==0x1301) ||
                                    (gain==0x1301 && next_gain==0x1302)));
            SEND(next_gain);
        }
        b->pc=PAIR_READ;
        break;
    }
    case PAIR_READ: {
        // Keep the source and K5 unchanged until both phases of the final row.
        static const unsigned us[]={0,500,2500,5000,10000,20000};
        unsigned sel=b->again,hi=b->side,ref=sel<=906;
        unsigned gain=ref ? afe_gain_code(internal[sel-ADC_REF].gain) : afe_gain_code(sel<930 ? 100 : 10);
        unsigned short_hi=!ref && hi && (sel/10)%2;
        unsigned wait=ref ? b->pair_wait[hi] : (hi ? us[sel%10] : 5000)*50;
        unsigned pin=ref ? (hi ? 8 : sel==ADC_REF ? 9 : 10) : (hi ? 4 : 5);
        uint16_t w[5];
        REQUIRE(afe_mux_list(pin,w));
        w[4]=0x1300|gain;
        if (short_hi) w[1]=w[2];
        unsigned n=short_hi ? 2 : 5;
        b->launch=0;
        // Keep P10 selected. Both MUX lists and their settling times stay unchanged.
        if (hi && b->pre_zero_ticks) REQUIRE(delay(b,b->pre_zero_ticks));
        if (b->tap_reuse && !hi) n=0;
        for (unsigned i=0;i<n;i++) {
            if (i) REQUIRE(delay(b,3200));
            REQUIRE(WRITE(CMD,OP(CMDT,w[i])) && expect(b,AFL2_EV_CMDT,0,w[i]));
            b->next.reg[w[i]>>8]=w[i];
        }
        REQUIRE(pair_trigger(b,wait));
        if (hi && b->tap_early) {
            REQUIRE(WRITE(CMD,OP(PROBE,0x1000)) && expect(b,AFL2_EV_ADDT_START,0,0) &&
                    expect(b,AFL2_EV_CMDT,0,0x1000) && delay(b,3200));
        }
        REQUIRE(expect(b,AFL2_EV_ADDT,b->first<<1,0) && WRITE(CMD,OP(WAITRX,0)));
        if (hi && b->tap_return) {
            uint16_t route[5];
            REQUIRE(afe_mux_list(10,route));
            route[4]=0x1300|gain;
            for (unsigned i=b->tap_early;i<5;i++) {
                if (i && !(i==1 && b->tap_early)) REQUIRE(delay(b,3200));
                REQUIRE(WRITE(CMD,OP(CMDT,route[i])) && expect(b,AFL2_EV_CMDT,0,route[i]));
                b->next.reg[route[i]>>8]=route[i];
            }
            // Same FIFO suffix as the first P10. No IRQ between 13xx and ADTRG.
            if (b->chain_signal) {
                REQUIRE(pair_trigger(b,b->pair_wait[0]) &&
                        expect(b,AFL2_EV_ADDT,0,0) && WRITE(CMD,OP(WAITRX,0)));
            }
        }
        b->first=0;
        b->minimum=10000000;
        break;
    }
    case PAIR_OFF:
        if (b->again>906 && !adc_probe(b->again)) {
            SEND(0x0c00,0x0a01,0x0b00);
            REQUIRE(delay(b,500000));
        } else {
            uint16_t mux[4];
            REQUIRE(afe_mux_list(8,mux));
            SEND(mux[0],mux[1],mux[2],mux[3],0x1300|afe_gain_code(1),0x1200,0x0a01);
            REQUIRE(delay(b,250000));
        }
        b->pc=RETURN_P7;
        break;
    case HOLD_P8: {
        uint16_t mux[4];
        REQUIRE(afe_mux_list(b->hold_pin ? b->hold_pin : 8,mux));
        if (b->hold_pin) {
            uint16_t aperture[4];
            // After ABOR the board has confirmed FRONT, 0900, 0A00 and 0C00.
            if (b->applied.reg[10]==0xa00) SEND(0x0a01);
            c1_aperture_words(b->hold_ticks,aperture);
            REQUIRE(words(b,aperture,4));
            SEND(0x3400,0x36c4,ADJUST,CLEAR,0x1200,mux[0],mux[1],mux[2],mux[3],
                 0x1300|b->hold_gain);
        } else {
            SEND(PAIR,ADJUST,CLEAR,0x1200,mux[0],mux[1],mux[2],mux[3],0x1300|b->side);
        }
        REQUIRE(reset_afe(b,0) && delay(b,250000));
        break;
    }
    case READ_P8:
        if (b->step_gain) SEND(0x1300|b->step_gain);
        REQUIRE(delay(b,b->step_wait));
        REQUIRE(sample(b,0,b->hold_pin ? (b->hold_ticks*50+2)/3 : 10000000));
        break;
    case RETURN_P7:
        SEND(PAIR,ADJUST,CLEAR,0x1200,P7);
        REQUIRE(reset_afe(b,0) && delay(b,250000));
        break;
    case FLUSH_P7:
        REQUIRE(sample(b,0,10000000));
        break;
    default: return 0;
    }
    if (b->stage==BOOT_RESTORE && b->pc==BACK) b->pc=RETURN_FRONT;
    b->marks++;
    return expect(b,AFL2_EV_MARK,0,b->marks) && WRITE(CMD,OP(MARK,b->marks));
}

int cpu1_boot_begin(cpu1_boot *b,cpu1 *x,c1_shared *s,c1_hal h,boot_config cfg,uint64_t ms)
{
    if (!b || !x || !s || !h.io.read || !h.io.write || !h.confirm || !h.recover ||
        !!h.prepare_dma!=!!h.collect_dma) return 0;
    *b=(cpu1_boot){.worker=x,.shared=s,.hal=h,.config=cfg,.now=ms,.heartbeat=ms,
                   .stage=BOOT_FAULT,.error=BOOT_CONFIG,.svc.log=h.io};
    for (unsigned i=5;i<=74;i++) if (i!=9 && i!=10) b->check[i].result=POST_BLOCKED;
    REQUIRE(cfg.serial && cfg.serial<=999999999 && cfg.serial==cfg.reference_serial &&
            cfg.vref>6 && cfg.vref<8 && cfg.ohm_ref>9000 && cfg.ohm_ref<11000 &&
            (cfg.mains==50 || cfg.mains==60));
    REQUIRE(afl2_service_open(&b->svc) && equal(b,REG(CTRL),0) && equal(b,REG(STATUS),0) &&
            equal(b,REG(FAULT),0) && equal(b,REG(LEVELS),0) && equal(b,REG(SEQ_CTRL),0) &&
            equal(b,REG(LOG_LEVEL),0) && equal(b,REG(DROP_COUNT),0) && equal(b,REG(LOG_DROPS),0) &&
            equal(b,REG(WD_LIMIT),100000000) && equal(b,REG(RELAY_HOLD),550000) &&
            equal(b,REG(RELAY_STEP),101500));
    *x=(cpu1){.state=C1_IDLE,.inhibit=1};
    ps_init(&s->bus);
    s->slots[0]=(c1_slot){0};
    b->stage=BOOT_INITIALIZE;
    b->error=BOOT_OK;
    b->enabled=1;
    if (!WRITE(CTRL,AFL2_ENABLE) || !WRITE(ADDT_DL,15000000) ||
        !WRITE(STDT_DL,5000) || !WRITE(SEQ_MIN,0) || !issue(b)) {
        fail(b,BOOT_IO);
    }
    return 1;
}

static int receive(cpu1_boot *b,afl2_event e)
{
    uint64_t t=((uint64_t)e.time_hi<<32)|e.time_lo;
    unsigned type=e.type_flags_seq>>24, flags=(e.type_flags_seq>>16)&255;
    b->last=e;
    b->events++;
    if (b->diag && b->diag<=74 && b->check[b->diag].result==POST_BLOCKED) {
        boot_check *c=b->check+b->diag;
        if (!c->start) c->start=t;
        c->end=t;
    }
    REQUIRE(t>b->last_tick);
    b->last_tick=t;
    if (type==AFL2_EV_STDT_TMO) {
        REQUIRE(b->received<b->count && b->expected[b->received].type_flags_seq==(AFL2_EV_STDT<<24));
        int missing=b->stage==BOOT_INITIALIZE && b->pc==DC_INIT && b->query==0x6000 &&
                    !b->replies && !flags && !b->fault && (b->status&AFL2_DESYNC) &&
                    t-b->query_tick==5001;
        fail(b,missing ? BOOT_NO_STDT : BOOT_TIMEOUT);
        return 0;
    }
    if (type==AFL2_EV_ADDT_TMO) { fail(b,BOOT_TIMEOUT); return 0; }
    if (type==AFL2_EV_ADDT && flags==1 && !e.data && b->diag==6 && b->pc==ECHO_END && !b->orphans) {
        b->orphans++;
        return 1;
    }
    REQUIRE(b->received<b->count);
    afl2_event wanted=b->expected[b->received++];
    REQUIRE((e.type_flags_seq&0xffff0000u)==wanted.type_flags_seq);
    if (type==AFL2_EV_ADDT) {
        REQUIRE(t>b->launch && t-b->launch>=b->minimum && t-b->launch<=15000001);
        b->sample=e.data;
        b->samples++;
    } else {
        if (b->stage==BOOT_LINES && b->diag==17 && b->pc==ANALOG_RESET &&
            type==AFL2_EV_STDT && wanted.data==0x8003 && e.data==0xb003 &&
            b->check[17].raw[1]<3) {
            b->pc=LINE_END; // wait for this batch's MARK before reissuing
        } else {
            REQUIRE(e.data==wanted.data);
        }
        if (type==AFL2_EV_CMDT && flags==2) { b->query=e.data; b->query_tick=t; }
        if (type==AFL2_EV_STDT) {
            b->replies++;
            if (b->diag>=5 && b->diag<=8 && b->pc==ECHO_END)
                b->check[b->diag].raw[0]=e.data;
            if ((b->diag==16 || b->diag==17) && e.data==0xb003)
                b->check[b->diag].raw[0]=e.data;
        }
        if (type==AFL2_EV_ADTRG || (type==AFL2_EV_CMDT && flags==1)) b->launch=t;
    }
    return 1;
}

// Called only by the CPU1 event loop. Share POST synthesis, timing and echo
// checks. RATIO_END has issued CLEAR and ADRST before we advance to side B.
int cpu1_record(cpu1 *x,adc_series *s,int first)
{
    cpu1_boot *b=&s->engine;
    unsigned tap=adc_tap_return(s->selector);
    unsigned fixed=adc_fixed_tap(s->selector);
    unsigned sel=fixed ? s->selector-80 : tap ? s->selector-70 : s->selector;
    int pair=adc_pair(sel),ratio=sel>=11 && sel<=15;
    int scan=adc_ladder(sel);
    const unsigned *ladder=sel==ADC_LADDER_X10 ? ladder_x10 : ladder_gain;
    unsigned per_leg=s->limit/ADC_LEGS;
    if (first) {
        REQUIRE(s->limit && s->limit<=ADC_ROWS && ((pair && s->limit<=100) || ratio ||
                adc_hold(sel) || sel==1 || sel==10 || sel==100));
        REQUIRE(!(adc_probe(sel) || tap) || s->limit<=16);
        REQUIRE(!s->pre_zero_us || (fixed && s->pre_zero_us<=500000));
        if (scan) {
            REQUIRE(per_leg && !(s->limit%ADC_LEGS));
            for (unsigned i=0;i<2;i++)
                REQUIRE(s->az.us1[1][i] && s->az.us1[1][i]==s->az.us1[2][i]);
            memset(s->change,0,sizeof s->change);
        }
        s->rows=0;
        memset(b,0,sizeof *b);
        b->hal=x->hal;
        b->applied=x->applied;
        b->stage=ratio ? BOOT_RATIO : BOOT_ANALOG;
        b->diag=ratio ? sel : 0;
        b->side=ratio ? 0 : sel==1 ? 4 : sel==10 ? 2 : 1;
        b->pc=ratio ? RATIO_START : HOLD_P8;
        if (adc_hold(sel)) {
            unsigned p=s->hold_plc,hz=s->hold_hz;
            REQUIRE((hz==50 || hz==60) && (!p || p==1 || p==5 || p==10 || (p==100 && !(s->limit%10))));
            b->hold_pin=sel;
            unsigned a=s->gain_a,g=s->gain_b;
            REQUIRE((!a && !g && !s->extra_us) ||
                    ((a==1 || a==10 || a==100) && (!g || g==1 || g==10 || g==100) &&
                     p!=100 && !(s->limit%12) && s->extra_us<=50000 &&
                     (sel==8 || (a==1 && g<=1))));
            b->hold_gain=afe_gain_code(a ? a : 1);
            if (a) memset(s->data,0,sizeof s->data);
            b->hold_ticks=p ? (p>10 ? 10 : p)*3000000/hz : 3000;
        }
        if (pair) {
            memset(s->data,0,sizeof s->data);
            b->again=scan ? ladder[0] : sel;
            b->tap_return=tap;
            b->pre_zero_ticks=s->pre_zero_us*50;
            b->tap_early=tap && !s->late;
            memset(s->ret,0,sizeof s->ret);
            if (b->again<=906) {
                unsigned gain=afe_gain_code(internal[b->again-ADC_REF].gain);
                unsigned index=gain==4 ? 2 : gain==2 ? 1 : 0;
                for (unsigned i=0;i<2;i++) {
                    REQUIRE(s->az.us1[zero_index(gain)][!i]<=500001);
                    b->pair_wait[i]=az_ticks(&s->az,0,index,600000,gain,!i);
                }
            }
            b->side=0;
            b->pc=PAIR_INIT;
        }
    } else {
        for (unsigned i=0;i<x->used;i++) {
            afl2_event e=x->events[i];
            REQUIRE(receive(b,e));
            if (scan && b->pc==PAIR_READ && (e.type_flags_seq>>24)==AFL2_EV_CMDT &&
                (s->rows || e.data==0x1202)) {
                unsigned leg=s->rows/per_leg;
                REQUIRE(leg<ADC_LEGS && !s->change[leg].tick && !(s->rows%per_leg));
                s->change[leg].word=e.data;
                s->change[leg].tick=b->last_tick;
            }
            if (b->hold_pin && s->gain_a && (e.type_flags_seq>>24)==AFL2_EV_CMDT &&
                (e.data>>8)==0x13 && b->pc!=FLUSH_P7) {
                REQUIRE(s->rows<s->limit && !(s->rows%6));
                s->data[s->rows][0].mux=b->last_tick;
                s->data[s->rows][0].last=e.data;
            }
            if (adc_probe(sel) && b->pc==PROBE_SECOND && b->launch &&
                s->rows<s->limit && b->last_tick>b->launch) {
                if ((e.type_flags_seq>>24)==AFL2_EV_ADDT_START)
                    s->data[s->rows][0].mux=b->last_tick;
                if ((e.type_flags_seq>>24)==AFL2_EV_CMDT && e.data!=0x7000)
                    s->data[s->rows][0].last=b->last_tick;
            }
            if (tap && b->pc==PAIR_OFF && b->side && b->launch && b->last_tick>b->launch) {
                unsigned i=s->rows;
                REQUIRE(i<s->limit);
                if ((e.type_flags_seq>>24)==AFL2_EV_ADDT_START) s->ret[i].rx=b->last_tick;
                if ((e.type_flags_seq>>24)==AFL2_EV_CMDT) {
                    if (!s->ret[i].disconnect) s->ret[i].disconnect=b->last_tick;
                    if (e.data==0x1192) s->ret[i].mux=b->last_tick;
                    if ((e.data>>8)==0x13) s->ret[i].gain=b->last_tick;
                }
            } else if (pair && b->pc==PAIR_OFF && (e.type_flags_seq>>24)==AFL2_EV_CMDT &&
                e.data!=0x7000) {
                REQUIRE(s->rows<s->limit && b->side<2);
                if (e.data==0x1010 || e.data==0x1008 || e.data==0x1191 || e.data==0x1192 || e.data==0x1080)
                    s->data[s->rows][b->side].mux=b->last_tick;
                s->data[s->rows][b->side].last=b->last_tick;
            }
            if ((e.type_flags_seq>>24)==AFL2_EV_ADDT && b->pc!=END_SERIES) {
                unsigned k=ratio || pair ? b->side : 0;
                unsigned row=s->rows;
                REQUIRE(row<s->limit);
                if (b->chain_signal && b->pc==PAIR_OFF && s->ret[row].gain) {
                    ++row;
                    k=0;
                }
                REQUIRE(row<s->limit && k<=1);
                s->data[row][k].start=b->launch;
                s->data[row][k].end=b->last_tick;
                s->data[row][k].raw=e.data;
            }
        }
        REQUIRE(b->received==b->count);
        x->used=x->expected=0;
        x->applied=b->applied=b->next;
        if (adc_probe(sel) && b->pc==PROBE_SECOND) {
            REQUIRE(off(b));
            b->side=1;
        } else if (adc_probe(sel) && b->pc==PROBE_DONE) {
            REQUIRE(off(b));
            b->side=0;
            b->pc=++s->rows<s->limit ? PROBE_FIRST : PAIR_OFF;
        } else if (pair && (b->pc==PAIR_READ || b->pc==PAIR_OFF)) {
            if (sel<=906 || scan) REQUIRE(off(b));
            else REQUIRE(b->applied.reg[12]==0xc10 && b->applied.reg[10]==0xa05 &&
                         b->hal.confirm(b->hal.io.context,&b->applied)==1);
            if (scan) {
                unsigned leg=s->rows/per_leg;
                REQUIRE(leg<ADC_LEGS && s->change[leg].tick && b->again==ladder[leg] &&
                        b->applied.reg[18]==(0x1200|internal[b->again-ADC_REF].tap) &&
                        b->applied.reg[10]==0x0a10 && b->applied.reg[9]==0x0900);
                if (b->pc==PAIR_OFF || leg)
                    REQUIRE(b->applied.reg[19]==(0x1300|afe_gain_code(internal[b->again-ADC_REF].gain)));
            }
            if (b->pc==PAIR_OFF) {
                if (tap && b->side) {
                    unsigned i=s->rows;
                    uint64_t end=s->data[i][1].end,tx=s->ret[i].disconnect;
                    REQUIRE(b->tap_early ? (s->ret[i].rx>s->data[i][1].start &&
                            s->ret[i].rx<tx && tx<end) : (!s->ret[i].rx && end<tx));
                    REQUIRE(tx<s->ret[i].mux && s->ret[i].mux<s->ret[i].gain);
                    b->tap_reuse=1;
                    if (i+1<s->limit) {
                        s->data[i+1][0].mux=s->ret[i].mux;
                        s->data[i+1][0].last=s->ret[i].gain;
                        if (fixed) {
                            REQUIRE(b->chain_signal && s->data[i+1][0].start>s->ret[i].gain &&
                                    s->data[i+1][0].start-s->ret[i].gain==
                                    s->data[0][0].start-s->data[0][0].last);
                        }
                    }
                }
                REQUIRE(s->data[s->rows][b->side].mux &&
                        s->data[s->rows][b->side].last<s->data[s->rows][b->side].start);
                b->side^=1;
                if (b->side || ++s->rows<s->limit) b->pc=PAIR_READ;
                if (scan && !b->side && s->rows<s->limit && !(s->rows%per_leg)) {
                    unsigned leg=s->rows/per_leg;
                    b->again=ladder[leg];
                    b->pc=sel==ADC_LADDER_X10 && (leg==2 || leg==3) ? TAP_REPEAT : TAP_STEP;
                }
                if (fixed && b->pc==PAIR_READ) b->side=1;
            }
        } else REQUIRE(off(b));
        if (b->pc==END_SERIES) return 2;
        if (b->pc==LINE_RESET) {
            if (!b->side) { b->side=1; b->pc=RATIO_SETUP; }
            else {
                b->side=0;
                b->pc=++s->rows<s->limit ? RATIO_START : RETURN_P7;
            }
        } else if (!pair && b->pc==RETURN_P7 && ++s->rows<s->limit) b->pc=READ_P8;
    }
    if (b->hold_pin && s->gain_a && b->pc==READ_P8) {
        b->step_gain=b->step_wait=0;
        if (s->rows && !(s->rows%6)) {
            unsigned g=s->rows%12 ? s->gain_b : s->gain_a;
            if (s->gain_b) b->step_gain=afe_gain_code(g);
            b->step_wait=s->extra_us*50;
        }
    }
    b->chain_signal=fixed && b->pc==PAIR_READ && b->side && s->rows+1<s->limit;
    b->now=x->now;
    REQUIRE(issue(b));
    x->expected=b->count;
    x->expires=b->deadline;
    return 1;
}

static int service(cpu1_boot *b)
{
    if (b->now>=b->heartbeat) {
        REQUIRE(WRITE(WD_KICK,AFL2_WD_KEY));
        b->heartbeat=b->now+250;
    }
    afl2_event events[32];
    afl2_snapshot snap;
    REQUIRE((b->hal.fetch ? b->hal.fetch : afl2_poll)(&b->svc,&snap,events,32,NULL,0)==1);
    b->snapshot=snap; b->status=snap.status; b->fault=snap.fault;
    REQUIRE(!b->svc.loss && !b->svc.log.loss && !snap.drops && !snap.log_level);
    for (unsigned i=0;i<snap.events;i++) {
        if (!receive(b,events[i])) {
            if (!b->error) fail(b,BOOT_PROTOCOL);
            return 0;
        }
    }
    // A timeout may already have set DESYNC while its event is still in the pipeline.
    REQUIRE(!snap.fault && !(snap.status&AFL2_HALTED) && (snap.status&0x40));
    if (b->received!=b->count) return 1;
    REQUIRE(!(snap.status&AFL2_DESYNC) && !snap.levels);
    b->applied=b->next;
    return issue(b);
}

static int worker_step(cpu1_boot *b,int irq)
{
    cpu1 *x=b->worker;
    int rc=cpu1_step(x,b->now,irq);
    b->again=rc>0;
    ps_message m;
    if (rc<0) {
        fail(b,b->stage==BOOT_ACAL ? BOOT_CAL_ERROR : BOOT_MEASURE_ERROR);
        return 0;
    }
    if (!cpu1_take(b->shared,&m)) return 1;
    REQUIRE(m.slot==0 && !ps_pending(&b->shared->bus));
    b->applied=x->applied;
    if (!off(b)) {fail(b,BOOT_UNCONFIRMED); return 0;}
    if (b->stage==BOOT_ACAL) {
        c1_slot *slot=&b->shared->slots[0];
        if (m.kind!=C1_REVIEW || m.request!=1 || x->state!=C1_DECIDE || x->samples!=620 ||
            !cal_publish_ram(&x->cal,slot->ticket,&x->bank,&slot->candidate)) {
            fail(b,BOOT_CAL_ERROR);
            return 0;
        }
        x->active=x->calibrating=0; x->state=C1_IDLE;
        b->first=0; // The first ACAL sample consumed FIRST_AFTER_RST in the shared PL.
        b->ram_ok=1;
        b->svc=x->svc;
        b->heartbeat=b->now;
        b->stage=BOOT_RESTORE; b->pc=WARM;
        return issue(b);
    }
    if (m.kind!=C1_DONE || m.request!=2 || m.length!=1 || x->state!=C1_IDLE ||
        b->reading.reading.outcome!=AFL2_ELIGIBLE || b->reading.index!=2 ||
        b->reading.bank!=x->bank.generation || !isfinite(b->reading.reading.value)) {
        fail(b,BOOT_MEASURE_ERROR);
        return 0;
    }
    b->shared->slots[0]=(c1_slot){0};
    b->off_confirmed=1;
    x->trace=NULL;
    b->stage=BOOT_READY;
    return 1;
}

int cpu1_boot_step(cpu1_boot *b,uint64_t ms,int irq,int cancel)
{
    if (!b || b->stage==BOOT_OFF || b->stage==BOOT_FAULT) return -1;
    if (b->stage==BOOT_READY) return 1;
    if (b->stage==BOOT_STOPPING) {
        int ok=b->hal.recover(b->hal.io.context,&b->applied);
        if (!ok && ms<b->stop_deadline && ms>=b->now) return 0;
        b->off_confirmed=ok==1 && off(b);
        b->stage=BOOT_FAULT;
        return -1;
    }
    if (cancel || ps_pending(&b->shared->bus)) fail(b,BOOT_CANCELLED);
    else if (ms<b->now || ms>=b->deadline) fail(b,BOOT_TIMEOUT);
    else {
        b->now=ms;
        b->again=0;
        int worker=b->stage==BOOT_ACAL || b->stage==BOOT_DCV;
        if (!(worker ? worker_step(b,irq) : service(b)) && !b->error) fail(b,BOOT_IO);
    }
    return b->stage==BOOT_READY ? 1 : b->stage==BOOT_FAULT ? -1 : 0;
}
