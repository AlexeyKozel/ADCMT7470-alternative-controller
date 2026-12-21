#include "cpu1.h"
_Static_assert((int)CAL_LONG_ROWS<=(int)C1_ICAL_ROWS,"C7 trace capacity");
#include "cpu1_boot.h"
#include <string.h>
#include <math.h>

#define RD(reg,v) rd(x,AFL2_REG_##reg,&(v))
#define WR(reg,v) wr(x,AFL2_REG_##reg,(v))
#define REQUIRE(test) do { if (!(test)) return cpu1_fail(x,__func__,__LINE__); } while (0)
#define CMD(op,arg) WR(CMD, ((uint32_t)AFL2_OP_##op<<28)|(arg))
#define A (x->cal.action)
#define SLOT (x->shared->slots[x->current.slot])

int cpu1_fail(cpu1 *x,const char *reason,unsigned line)
{
    if (!x->failure.reason) {
        x->failure.reason=reason;
        x->failure.line=line;
        x->failure.state=x->state;
        x->failure.ms=x->now;
        x->failure.deadline=x->expires;
        x->failure.used=x->used;
        x->failure.snapshot=x->last_snapshot;
    }
    return -1;
}

static int rd(cpu1 *x,unsigned reg,uint32_t *v)
{
    return !x->svc.log.read(x->hal.io.context,reg,v);
}
static int wr(cpu1 *x,unsigned reg,uint32_t value)
{
    return !x->svc.log.write(x->hal.io.context,reg,value);
}

int cpu1_post(c1_shared *s,unsigned slot,unsigned id,enum c1_kind kind)
{
    if (!s || slot>=C1_SLOTS || !id || kind<C1_READ || kind>C1_CAPTURE) return 0;
    unsigned g=atomic_load_explicit(&s->bus.requested,memory_order_acquire);
    ps_message m={.generation=g,.request=id,.kind=kind,.slot=slot};
    return ps_current(&s->bus,g) && ps_push(&s->bus.command,&m);
}

int cpu1_take(c1_shared *s,ps_message *m)
{
    while (ps_pop(&s->bus.reply,m))
        if (ps_current(&s->bus,m->generation)) return 1;
    return 0;
}

static int respond(cpu1 *x,ps_message m,unsigned kind,unsigned length,unsigned flags)
{
    m.kind=kind; m.length=length; m.flags=flags;
    x->reply=m;
    x->unsent=!ps_push(&x->shared->bus.reply,&m);
    return 1;
}

static int finish(cpu1 *x,unsigned kind)
{
    x->active=0;
    x->state=C1_IDLE;
    return respond(x,x->current,kind,kind==C1_DONE ? x->completed : 0,
                   x->calibrating ? x->cal.error : 0);
}

static int quiescent(cpu1 *x)
{
    uint32_t ctrl,status,report,levels,action,fault,drops,logs,loss;
    return afl2_service_open(&x->svc) && RD(CTRL,ctrl) && ctrl==AFL2_ENABLE &&
           RD(STATUS,status) && (status&0xe7ff)==0x40 && RD(FAULT,fault) && !fault &&
           RD(SEQ_CTRL,report) && !report && RD(LEVELS,levels) && !levels &&
           RD(DROP_COUNT,drops) && !drops && RD(LOG_DROPS,loss) && !loss &&
           RD(LOG_LEVEL,logs) && !logs && RD(TR_ACTION,action) && !(action&0x7f) &&
           !(x->applied.reg[12]&63) && !(x->applied.reg[10]&4) &&
           x->hal.confirm(x->hal.io.context,&x->applied)==1;
}

int cpu1_open(cpu1 *x,c1_shared *s,c1_hal h,const cal_bank *bank,
              const cal_shadow *initial,int inhibit)
{
    if (!x || !s || !bank || !bank->generation || !initial || !h.confirm || !h.recover ||
        !!h.prepare_dma!=!!h.collect_dma)
        return 0;
    *x=(cpu1){.shared=s,.hal=h,.bank=*bank,.applied=*initial,.inhibit=!!inhibit};
    x->svc.log=h.io;
    x->state=C1_HALTED;
    if (!quiescent(x)) return 0;
    x->state=C1_IDLE;
    return 1;
}

static int valid_layer(c1_layer a)
{
    return a.count && a.count<=65535 && a.source<=AFL2_TR_LINE &&
           !(a.delay>>40) && !(a.period>>40) && (a.source!=AFL2_TR_TIM || a.period);
}

static int filter_valid(uint32_t f)
{
    return !f || (!(f>>18) && (f&65535) && (f>>16));
}

static int start_read(cpu1 *x)
{
    c1_request *c=&x->cfg;
    c1_layer a=c->arm,b=c->trig;
    if (c->ocomp && (!c->measure.mode || c->measure.automatic || c->measure.index>3))
        return finish(x,C1_REJECT);
    if ((c->vref_input && (c->measure.mode!=AFL2_DCV || c->measure.index!=2 ||
        !c->measure.az || c->measure.automatic || c->ocomp)) ||
        !afl2_valid_request(&c->measure) || !valid_layer(a) || !valid_layer(b) ||
        !filter_valid(c->ext_filter) || !filter_valid(c->line_filter) ||
        c->rear>1 || !x->bank.dc || (c->measure.mode && (x->inhibit || !x->bank.ohm)) ||
        c->settle>=1u<<24 || c->gap>=1u<<24 || !SLOT.points ||
        a.count*b.count>C1_LIMIT || a.count*b.count>SLOT.capacity ||
        c->deadline<=(c->measure.ticks_3mhz*50+2)/3) return finish(x,C1_REJECT);
    unsigned hi=(a.delay>>32)|((b.delay>>32)<<8)|((a.period>>32)<<16)|((b.period>>32)<<24);
    REQUIRE(WR(EXT_FILTER,c->ext_filter ? c->ext_filter : 0x10032) &&
            WR(LINE_FILTER,c->line_filter ? c->line_filter : 0x10032) &&
            WR(TR_MODE,a.source|(b.source<<3)) && WR(ARM_COUNT,a.count) &&
            WR(TRIG_COUNT,b.count) && WR(TIME_HIGH_BYTES,hi) &&
            WR(ARM_DELAY,(uint32_t)a.delay) && WR(TRIG_DELAY,(uint32_t)b.delay) &&
            WR(ARM_PERIOD,(uint32_t)a.period) && WR(TRIG_PERIOD,(uint32_t)b.period) &&
            WR(TR_ACTION,AFL2_TR_LOAD) && RD(TR_EPOCH,x->epoch) && RD(TR_SERIAL,x->serial));
    x->state=C1_FILTER;
    x->expires=x->now+1000;
    return 1;
}

static int expect(cpu1 *x,unsigned type,uint32_t data)
{
    REQUIRE(x->expected<64);
    x->echo[x->expected++]=(afl2_event){.type_flags_seq=type,.data=data};
    return 1;
}

static int words(cpu1 *x,const uint16_t *w,unsigned n)
{
    for (unsigned i=0;i<n;i++) {
        unsigned v=w[i],family=v>>8;
        if (family==8 && (v&60)) {
            unsigned pair=i+2<n && (v==0x804 || v==0x808) && w[i+1]==(v|(v>>2&3));
            REQUIRE(i+1+pair<n && w[i+1+pair]==(pair ? (w[i+1]&0x803) : (v&0x803)));
            REQUIRE(CMD(RELAY,v|(pair<<24)) && expect(x,AFL2_EV_CMDT,v)>0);
            if (pair) {
                i++;
                REQUIRE(CMD(RELAY2,w[i]) && expect(x,AFL2_EV_CMDT,w[i])>0);
            }
            unsigned desired=w[i];
            i++;
            REQUIRE(expect(x,AFL2_EV_RELAY,(w[i]<<16)|v)>0);
            x->next.reg[8]=(v&0x30) ? ((x->next.reg[8]&~48u)|(v&48)) :
                           (pair ? desired : v);
        } else {
            REQUIRE(CMD(CMDT,v) && expect(x,AFL2_EV_CMDT,v)>0);
            if (family<32) x->next.reg[family]=v;
        }
        // ICAL_DCV/OHM: ~63 us idle, including after relay release (0800).
        if (i+1<n) REQUIRE(CMD(WAIT,3200));
    }
    return 1;
}

static int barrier(cpu1 *x,enum c1_state state,uint64_t ticks)
{
    x->expires=x->now+1000+ticks/50000;
    while (ticks) {
        uint32_t d=ticks>0xffffff ? 0xffffff : (uint32_t)ticks;
        REQUIRE(CMD(WAIT,d));
        ticks-=d;
    }
    REQUIRE(CMD(MARK,state) && expect(x,AFL2_EV_MARK,state)>0);
    x->state=state;
    return 0;
}

static unsigned terminal(cpu1 *x,unsigned rear,uint16_t *out)
{
    unsigned v=rear ? 0x80a : 0x805;
    if ((x->applied.reg[8]&15)==(v&15)) return 0;
    out[0]=v&0x80c; out[1]=v; out[2]=v&0x803;
    return 3;
}

static int route(cpu1 *x)
{
    static const unsigned vg[]={1,2,4,2,4},rg[]={1,2,2,4,4,4,4};
    static const unsigned decade[]={4,4,3,3,2,1,0},drive[]={0x27,0x26,0x25,8,16};
    afl2_request r=x->cfg.measure;
    unsigned j=r.index,ohm=r.mode!=AFL2_DCV,four=r.mode==AFL2_OHM4;
    unsigned pin=x->cfg.vref_input ? 9 : four ? 5 : ohm || j<3 ? 7 : 11,gain=ohm ? rg[j] : vg[j];
    uint16_t w[28];
    unsigned n=0;
    const uint16_t *old=x->applied.reg;
    unsigned sel=0xa00|(four ? 5 : ohm ? 13 : j>=3 ? 2 : 1);
    unsigned bias=ohm ? 0xb09|(decade[j]<<5) : 0;
    unsigned current=ohm ? 0xc00|drive[decade[j]] : 0xc00;
    if (x->cfg.ocomp && x->attempts) current=0xc00;
    unsigned side=(old[8]&15)!=(x->cfg.rear ? 10u : 5u);
    unsigned change=side || old[10]!=sel || old[9]!=0x900 || (ohm && old[11]!=bias);
    unsigned path=old[10],source=old[12];
    if ((change || source!=current) && source!=0xc00) w[n++]=source=0xc00;
    // Keep the common direct path. Break before changing terminals or divider.
    if (change) {
        unsigned neutral=!side && (path&1) && (sel&1) ? 0xa01 : 0xa00;
        if (path!=neutral) w[n++]=path=neutral;
        if (old[9]!=0x900) w[n++]=0x900;
        n+=terminal(x,x->cfg.rear,w+n);
    }
    unsigned t=r.ticks_3mhz;
    if (change || !x->programmed_ticks) {
        w[n++]=0x1200|(old[18]&0xf8);
        w[n++]=0x1000; w[n++]=0x1180;
        w[n++]=pin==5 ? 0x1010 : pin==7 ? 0x1040 : 0x1000;
        w[n++]=pin==5 ? 0x11a0 : pin==7 ? 0x1190 : pin==9 ? 0x1191 : 0x11a4;
        w[n++]=0x1300|gain|(old[19]&0xf8);
    }
    if (path!=sel) w[n++]=sel;
    if (x->restore_timing) {
        w[n++]=0x3400; w[n++]=0x36c4; w[n++]=0x240f; w[n++]=0x2527;
        w[n++]=0x2700; w[n++]=0x2600; w[n++]=0x2700; w[n++]=0x2700;
    }
    if (t!=x->programmed_ticks) {
        c1_aperture_words(t,w+n);
        n+=4;
    }
    if (ohm && old[11]!=bias) w[n++]=bias;
    if (source!=current) w[n++]=current;
    x->tag=x->tag%65535+1;
    x->plan=(afl2_plan){.vref_input=x->cfg.vref_input,.epoch=x->epoch,.serial=x->serial,.tag=x->tag,
        .deadline=x->cfg.deadline,.gap=x->cfg.gap,.minimum=(t*50+2)/3};
    afl2_plan *p=&x->plan;
    p->restore=!four && r.az;
    p->early=p->restore && !x->cfg.az_late;
    // Only the confirmed, unchanged signal path may omit its first U1 list.
    p->reuse=p->restore && x->primed && !n &&
        old[16]==(pin==7 ? 0x1040 : 0x1000) &&
        old[17]==(pin==7 ? 0x1190 : pin==9 ? 0x1191 : 0x11a4) &&
        old[19]==(0x1300|gain);
    // DCV and 2W AZ pairs measure their own P8 at the actual gain, including RETRY.
    if (!four && !r.az && x->zero.gain==gain) {
        p->off_gain=gain;
        p->off_code=x->zero.code[zero_index(gain)];
    }
    const c1_az *az=&x->cfg.az;
    if (!four && !x->primed && !p->off_gain)
        for (unsigned g=4;g;g>>=1) {
            unsigned wait=az->enabled ? az_ticks(az,ohm,j,t,g,0) : x->cfg.settle;
            REQUIRE(afl2_phase(8,g,wait,&p->phase[p->count++]));
        }
    unsigned signal=x->cfg.settle,zero=x->cfg.settle;
    if (!four && az->enabled) {
        signal=az_ticks(az,ohm,j,t,gain,1);
        zero=az_ticks(az,ohm,j,t,gain,0);
    }
    for (unsigned i=0;i<r.groups;i++) {
        REQUIRE(afl2_phase(pin,gain,signal,&p->phase[p->count++]));
        if (four || r.az)
            REQUIRE(afl2_phase(four ? 4 : 8,gain,zero,&p->phase[p->count++]));
    }
    x->next=x->applied;
    REQUIRE(words(x,w,n)>0);
    return barrier(x,C1_ROUTE,x->cfg.ocomp ? 5000000 : 0);
}

static int launch(cpu1 *x)
{
    uint32_t lo,hi,start;
    afl2_plan *p=&x->plan;
    REQUIRE(RD(TIME_LO,lo) && RD(TIME_HI,hi));
    p->earliest=((uint64_t)hi<<32)|lo;
    REQUIRE(WR(ADDT_DL,p->deadline) && WR(SEQ_GAP,p->gap) && WR(SEQ_MIN,p->minimum));
    for (unsigned i=0;i<p->count;i++) REQUIRE(WR(SEQ_PHASE,p->phase[i]));
    if (x->hal.prepare_dma)
        REQUIRE(x->hal.prepare_dma(x->hal.io.context,p)==1);
    REQUIRE(afl2_start(p->tag,p->count,&start) && !ps_pending(&x->shared->bus) &&
            WR(ARM_PLAN,start|(p->restore<<21)|(p->reuse<<22)|(p->early<<23)));
    x->state=C1_BLOCK;
    x->irq_level=0; // ARM_PLAN removes PENDING. Adapter rechecks the physical level.
    uint64_t budget=0;
    for (unsigned i=0;i<p->count;i++) budget+=(uint64_t)(p->phase[i]>>8)+p->gap+p->deadline+30000;
    x->expires=x->now+1000+budget/50000;
    return 0;
}

static int release_source(cpu1 *x,enum c1_state target)
{
    uint16_t w[6]={0xc00,0xa00,0x900};
    x->next=x->applied;
    unsigned n=0;
    if (target==C1_RESTORE) {
        n=3;
        n+=terminal(x,0,w+n);
    } else if (x->applied.reg[12]!=0xc00) {
        // Only a bounded, uninterrupted IMM burst may keep excitation active.
        const c1_layer *t=&x->cfg.trig;
        if (x->point.reading.outcome!=AFL2_ELIGIBLE ||
            t->source!=AFL2_TR_IMM || t->delay || (x->completed+1)%t->count==0) n=1;
    }
    REQUIRE(words(x,w,n)>0);
    return barrier(x,target,0);
}

static int estimate(void *arg,const afl2_request *r,afl2_raw raw,double *value)
{
    cpu1 *x=arg;
    double z=x->cfg.vref_input ? 0 : x->bank.zero[x->cfg.rear][r->mode][r->index];
    afl2_factors relative;
    const afl2_factors *f=&x->bank.factors;
    if (r->mode && x->bank.relative.generation) {
        if (!cal_ohm_view(&x->bank,&relative)) return 0;
        f=&relative;
    }
    if (x->cfg.ocomp) {
        if (x->attempts!=1 || x->on.groups!=raw.groups) return 0;
        double on,off;
        if (!afl2_diagnostic_profile(f,r,x->on,0,1,0,0,&on) ||
            !afl2_diagnostic_profile(f,r,raw,0,1,0,0,&off)) return 0;
        x->point.first=x->on_first;
        x->point.on=x->on;
        x->point.off=raw;
        // Do not turn two overrange observations into an apparently valid zero.
        if (afl2_classify(r,on).outcome==AFL2_OVERLOAD ||
            afl2_classify(r,off).outcome==AFL2_OVERLOAD) {
            *value=fabs(on)>fabs(off)?on:off;
            return 1;
        }
        raw.sum=x->on.sum-raw.sum;
        z=0; // the common voltage offset cancels, C10/C12 already represent delta I
    }
    x->point.raw=raw;
    return afl2_diagnostic_profile(f,r,raw,z,1,0,0,value);
}

static uint64_t stamp(afl2_event e)
{
    return ((uint64_t)e.time_hi<<32)|e.time_lo;
}

static int measured(cpu1 *x)
{
    c1_request *c=&x->cfg;
    if (x->hal.collect_dma) {
        int rc=x->hal.collect_dma(x->hal.io.context,&x->plan,x->events,x->used);
        if (rc<=0) return rc; // no RESULT until S2MM and the full EVT block agree
    }
    // The final analog state can differ from the final conversion.
    unsigned phase=x->plan.phase[x->plan.count-1-x->plan.restore],pin=phase&15;
    x->applied.reg[16]=0x1000|((1u<<(pin-1))&255);
    x->applied.reg[17]=0x1180|(pin==4 || pin==5 || pin==11 ? 32 : 16)|((1u<<(pin-1))>>8);
    x->applied.reg[19]=0x1300|((phase>>4)&15);
    REQUIRE(x->used && x->hal.confirm(x->hal.io.context,&x->applied)==1);
    x->point=(c1_point){.epoch=x->epoch,.serial=x->serial,.index=c->measure.index,
        .attempts=x->attempts+1,.bank=x->bank.generation,
        .first=stamp(x->events[0]),.last=stamp(x->events[afl2_sample_at(&x->plan,x->plan.count-1)])};
    REQUIRE(!ps_pending(&x->shared->bus));
    if (c->ocomp && !x->attempts) {
        // RETRY retains the trigger and its serial. No point is visible yet.
        REQUIRE(x->applied.reg[12]!=0x0c00 &&
                afl2_check_events(&x->svc,&x->plan,x->events,x->used));
        uint32_t samples[AFL2_SEQ_MAX];
        for (unsigned j=0;j<x->plan.count;j++) samples[j]=x->events[afl2_sample_at(&x->plan,j)].data;
        REQUIRE(afl2_reduce(&c->measure,&x->plan,samples,x->plan.count,&x->on));
        REQUIRE(afl2_result(&x->svc,&x->plan,x->events,x->used,AFL2_RERANGE,1)==1);
        x->on_first=x->point.first;
        x->used=x->irq_level=0;
        x->attempts=1;
        x->state=C1_TRIGGER;
        x->expires=x->now+1000;
        return 1;
    }
    if (c->ocomp) REQUIRE(x->applied.reg[12]==0x0c00);
    REQUIRE(afl2_measure(&x->svc,&c->measure,&x->plan,x->events,x->used,1,
                         7-x->attempts,estimate,x,&x->point.reading)==1);
    x->point.terminal=x->applied.reg[8];
    x->point.phases=x->plan.count;
    for (unsigned i=0;i<x->plan.count;i++) {
        const afl2_event *e=x->events+afl2_mark_at(&x->plan,i);
        const afl2_event *rx=x->events+afl2_rx_at(&x->plan,i);
        unsigned shifted=i && afl2_edge(&x->plan,i-1);
        unsigned skip=!i && x->plan.reuse;
        uint64_t step=skip ? 0 : UINT64_MAX;
        for (unsigned j=2;!skip && j<=5;j++) {
            uint64_t dt=stamp(e[j-shifted])-stamp(shifted && j==2 ? e[-2] : e[j-1-shifted]);
            if (dt<step) step=dt;
        }
        x->point.adc[i].phase=x->plan.phase[i];
        const afl2_event *end=x->events+afl2_sample_at(&x->plan,i);
        x->point.adc[i].code=end->data;
        x->point.adc[i].step=step;
        x->point.adc[i].settle=stamp(rx[-1])-stamp(skip ? *e : rx[-3]);
        x->point.adc[i].conversion=stamp(*end)-stamp(rx[-1]);
        if (x->plan.restore && i && (x->plan.phase[i]&15)==8 && (x->plan.phase[i-1]&15)!=8) {
            const afl2_event *cmd=x->plan.early ? rx+1 : end+(i+1==x->plan.count ? 1 : 2);
            x->point.returns++;
            x->point.cmd_from_start=stamp(*cmd)-stamp(*rx);
            x->point.cmd_from_end=x->plan.early ? -(int32_t)(stamp(*end)-stamp(*cmd)) :
                (int32_t)(stamp(*cmd)-stamp(*end));
        }
    }
    if (!c->measure.az && c->measure.mode!=AFL2_OHM4) {
        c1_zero *z=&x->point.zero;
        if (x->plan.off_gain) *z=x->zero;
        else {
            z->gain=(x->plan.phase[3]>>4)&15;
            for (unsigned j=0;j<3;j++) z->code[j]=x->point.adc[j].code;
            z->tick=stamp(x->events[10*zero_index(z->gain)+9]);
        }
    }
    x->used=0;
    x->irq_level=0;
    // Confirm the retained path or OFF commands before publication.
    return release_source(x,C1_RELEASE);
}

static int reject_external(cpu1 *x)
{
    cal_cancel(&x->cal,A.ticket);
    return finish(x,C1_REJECT);
}

static int calibration(cpu1 *x)
{
    uint16_t w[40];
    unsigned n=0;
    x->next=x->applied;
    switch (A.state) {
    case CAL_PREPARE: {
        static const uint16_t timing[]={0x2057,0x2132,0x22e7,0x2303,0x3400,
                                        0x36c4,0x240f,0x2527,0x2700};
        REQUIRE(WR(ADDT_DL,15000000) && WR(SEQ_MIN,0));
        w[n++]=0xc00; w[n++]=0xa00; w[n++]=0x900;
        n+=terminal(x,0,w+n);
        if (A.floating) {
            w[n++]=0x811; w[n++]=0x801;
            if (A.rear) { w[n++]=0x808; w[n++]=0x80a; w[n++]=0x802; }
        }
        for (unsigned i=0;i<9;i++) w[n++]=A.count ? A.op[i].word : timing[i];
        REQUIRE(words(x,w,n)>0);
        return barrier(x,C1_PREPARE,A.wait_ms*50000ull);
    }
    case CAL_ROUTE: {
        cal_shadow target=x->applied;
        n=cal_expand(&A,&target,w);
        if (SLOT.dry_cal && A.id>=39 && A.id<=45 && A.slot==1) {
            // Same WAIT path as ordinary calibration. Delay units are 100 us.
            REQUIRE(n==2 && w[0]==0x1000 && w[1]==0x1008);
            A.delay+=SLOT.dry_cal->p4_us/100;
        }
        if ((A.id==7 || A.id==22) && cal_matrix(x->cal.hybrid) && !A.slot && !A.repeat) {
            REQUIRE(SLOT.dry_cal && x->applied.reg[12]==0xc00);
            if (A.id==7 && x->cal.hybrid!=CAL_M7) {
                // Change shunt while still on P8, 50 ms before enabling drive.
                const uint16_t k14=0x90a;
                REQUIRE(x->applied.reg[16]==0x1080 && x->applied.reg[19]==0x1304 &&
                        target.reg[9]==k14 && target.reg[16]==0x1002);
                REQUIRE(words(x,&k14,1)>0 && CMD(WAIT,2500000));
            } else if (A.id==22) {
                // Return to the ordinary C7 exit profile before selecting P10.
                const uint16_t back[]={0x1304,0xb09,0x906};
                REQUIRE(words(x,back,3)>0 && CMD(WAIT,2500000));
                target.reg[9]=0x906;
                target.reg[11]=0xb09;
            }
        }
        if (A.id==7 && cal_hold(x->cal.hybrid) && (A.slot || A.repeat)) {
            // v56 signal period 912178 us. Replace the missing P8 phase by
            // a PL wait measured from the preceding P3 trigger, not ADDT.
            c1_cal_diag *d=SLOT.dry_cal;
            REQUIRE(d && d->trace.used && n>=10 && !(A.slot&1));
            const c1_cal_row *prev=&d->trace.rows[d->trace.used-1];
            uint64_t dt=prev->done-prev->trigger;
            REQUIRE(prev->id==7 && dt<20550000 && CMD(WAIT,20550000-dt));
            unsigned count=0;
            if (A.slot && !A.repeat) {
                REQUIRE(w[1]==0xc00);
                w[count++]=0xc00;
            } else if (cal_alt(d->hybrid) && !A.slot && !(A.repeat%8)) {
                REQUIRE(w[0]==0xc00 && (w[1]==0xb09 || w[1]==0xb29) &&
                        (w[2]==0xc26 || w[2]==0xc27));
                count=3;
            }
            cal_shadow actual=x->applied;
            for (unsigned j=0;j<count;j++) actual.reg[w[j]>>8]=w[j];
            for (unsigned j=0;j<32;j++) REQUIRE(actual.reg[j]==target.reg[j]);
            if (count) REQUIRE(words(x,w,count)>0);
            x->next=actual;
            // Allow ~300 us for CPU1 completions, 7000 and ADTRG.
            return barrier(x,C1_CAL_ROUTE,25043900-(count ? 557+(count-1)*3757 : 0));
        }
        REQUIRE(n && words(x,w,n)>0);
        x->next=target;
        return barrier(x,C1_CAL_ROUTE,((uint64_t)A.cew+A.delay)*5000);
    }
    case CAL_SAMPLE:
        REQUIRE(cal_expand(&A,&x->next,w)==1 && words(x,w,1)>0);
        REQUIRE(CMD(WAIT,3000) && CMD(ADTRG,0) && expect(x,AFL2_EV_ADTRG,0)>0 &&
                expect(x,AFL2_EV_ADDT,0)>0);
        x->expires=x->now+1000;
        x->state=C1_SAMPLE;
        return 0;
    case CAL_RESTORE:
        return release_source(x,C1_RESTORE);
    case CAL_REVIEW:
        if (SLOT.dry_cal) {
            // End before C1_DECIDE. No candidate, ticket or storage request leaves CPU1.
            c1_cal_diag *d=SLOT.dry_cal;
            REQUIRE(d->trace.used==cal_diag_rows(d->hybrid) &&
                    x->cal.completed==(d->hybrid ? CAL_HYB_STAGES : 20));
            if (d->hybrid && d->hybrid<CAL_HIST60 && !cal_compare_hybrid(&x->cal,&d->comparison)) {
                d->error=CAL_MATH;
                REQUIRE(cal_cancel(&x->cal,A.ticket));
                return finish(x,C1_REJECT);
            }
            REQUIRE(cal_cancel(&x->cal,A.ticket));
            x->completed=x->cal.completed;
            d->valid=1;
            x->calibrating=0;
            return finish(x,C1_DONE);
        }
        if (x->cfg.external_s9 && x->cfg.job==CAL_DC) {
            cal_bank *b=&x->cal.candidate;
            b->relative=x->bank.relative;
            b->ohm=x->bank.ohm;
            if (!cal_relative_refresh(b)) return reject_external(x);
            b->factors.present|=x->bank.factors.present&(UINT64_C(1)<<22);
            memcpy(b->off,x->bank.off,sizeof b->off);
        }
        if (x->cfg.job==CAL_ICALDC && x->cal.candidate.relative.generation &&
            !cal_relative_refresh(&x->cal.candidate)) return reject_external(x);
        SLOT.candidate=x->cal.candidate;
        SLOT.ticket=A.ticket;
        SLOT.verified=0;
        SLOT.required=cal_requirements(&x->cal.candidate);
        x->state=C1_DECIDE;
        x->expires=0;
        return respond(x,x->current,C1_REVIEW,x->cal.completed,0);
    case CAL_ABORT:
        return finish(x,C1_REJECT);
    default: return -1;
    }
}

static int log_cal(cpu1 *x,unsigned n,c1_cal_row **saved)
{
    c1_cal_diag *d=SLOT.dry_cal;
    c1_cal_trace *t=d ? &d->trace : x->trace;
    if (!t || !x->calibrating) return 1;
    if (d) {
        if (x->state==C1_PREPARE || x->state==C1_RESTORE) {
            REQUIRE(n<=40);
            if (x->state==C1_PREPARE) d->nprep=n;
            else d->nrestore=n;
            memcpy(x->state==C1_PREPARE ? d->prep : d->restore,x->events,n*sizeof(afl2_event));
        } else {
            REQUIRE(t->used<cal_diag_rows(d->hybrid) && n);
            if (x->state==C1_CAL_ROUTE) d->mark[t->used]=stamp(x->events[n-1]);
        }
    }
    if (x->state==C1_PREPARE || x->state==C1_CAL_ROUTE) {
        REQUIRE(t->used<C1_ICAL_ROWS);
        c1_cal_row *r=&t->rows[t->used];
        unsigned prep=x->state==C1_PREPARE;
        unsigned *count=prep ? &t->prep_count : &r->count;
        uint16_t *words=prep ? t->prep : r->words;
        for (unsigned i=0;i<n;i++) {
            afl2_event e=x->events[i];
            unsigned kind=e.type_flags_seq>>24;
            if (kind!=AFL2_EV_CMDT && kind!=AFL2_EV_RELAY) continue;
            REQUIRE(*count<C1_ICAL_WORDS);
            if (d && !prep) d->ticks[t->used][*count]=stamp(e);
            words[(*count)++]=(uint16_t)(kind==AFL2_EV_RELAY ? e.data>>16 : e.data);
            if (!prep) {
                uint64_t delta=stamp(e)-r->route_tick;
                if (*count>1 && (!r->min_interval || delta<r->min_interval))
                    r->min_interval=delta;
                r->route_tick=stamp(e);
            }
        }
        if (!prep) r->settle=A.cew+A.delay;
    } else if (x->state==C1_SAMPLE) {
        REQUIRE(t->used<C1_ICAL_ROWS && n==3);
        c1_cal_row *r=&t->rows[t->used++];
        REQUIRE(r->count<C1_ICAL_WORDS);
        if (d) d->ticks[t->used-1][r->count]=stamp(x->events[0]);
        r->words[r->count++]=(uint16_t)x->events[0].data;
        r->trigger=stamp(x->events[1]); r->done=stamp(x->events[2]);
        r->raw=x->events[2].data; r->flags=(x->events[2].type_flags_seq>>16)&255;
        r->id=A.id; r->slot=A.slot; r->repeat=A.repeat; r->domain=x->cal.domain;
        r->center=A.center; r->tolerance=A.tolerance;
        for (unsigned i=0;i<9;i++) r->reg[i]=x->applied.reg[i<5 ? 8+i : 11+i];
        *saved=r;
    }
    return 1;
}

// Leave the C16 OFF/P8 route intact. Limit each batch to six WAITs and
// a MARK. Recompute the remainder from PL timestamps after every batch.
static int c7_wait(cpu1 *x,uint64_t now)
{
    uint64_t end=SLOT.dry_cal->off_target;
    REQUIRE(end && A.state==CAL_ROUTE && A.id==7 && !A.slot && !A.repeat &&
            x->applied.reg[12]==0xc00 && x->applied.reg[16]==0x1080);
    if (now>=end) return calibration(x);
    return barrier(x,C1_C7_WAIT,end-now>100000000 ? 100000000 : end-now);
}

static int complete_io(cpu1 *x)
{
    for (unsigned i=0;i<x->expected;i++) {
        afl2_event e=x->events[i],want=x->echo[i];
        unsigned type=want.type_flags_seq,flags=(e.type_flags_seq>>16)&255;
        REQUIRE((e.type_flags_seq>>24)==type && (!i || stamp(e)>stamp(x->events[i-1])));
        if (type==AFL2_EV_ADDT) {
            REQUIRE(i && !(flags&~2u));
            uint64_t dt=stamp(e)-stamp(x->events[i-1]);
            REQUIRE(dt>=10000000 && dt<=15000001);
        } else {
            REQUIRE(e.data==want.data && flags==
                    (type==AFL2_EV_CMDT && (want.data>>8)==8 ? 16u : 0u));
        }
    }
    unsigned n=x->expected;
    x->applied=x->next;
    x->expected=x->used=0;
    if (x->state==C1_C7_WAIT) {
        REQUIRE(n==1 && SLOT.dry_cal && x->calibrating);
        return c7_wait(x,stamp(x->events[0]));
    }
    REQUIRE(x->hal.confirm(x->hal.io.context,&x->applied)==1);
    if (x->state==C1_ROUTE) {
        x->restore_timing=0;
        x->programmed_ticks=x->cfg.measure.ticks_3mhz;
        return launch(x);
    }
    if (x->state==C1_RELEASE) {
        // Only AZ OFF needs a fresh scan on rerange. AZ ON measures P8 in every pair.
        x->zero=x->point.reading.outcome==AFL2_ELIGIBLE ? x->point.zero : (c1_zero){0};
        x->primed=x->cfg.measure.mode!=AFL2_OHM4 && x->cfg.measure.az &&
                  (x->point.reading.outcome==AFL2_ELIGIBLE ||
                   x->point.reading.outcome==AFL2_CHANGE);
        if (x->point.reading.outcome==AFL2_CHANGE) {
            x->cfg.measure.index=x->point.reading.index;
            x->attempts++;
        } else {
            SLOT.points[x->completed++]=x->point;
            if (SLOT.published)
                atomic_store_explicit(SLOT.published,x->completed,memory_order_release);
            x->attempts=0;
            if (x->completed==x->cfg.arm.count*x->cfg.trig.count) return finish(x,C1_DONE);
        }
        x->expires=0;
        x->state=C1_TRIGGER;
        return 1;
    }
    REQUIRE(x->calibrating);
    c1_cal_row *saved=NULL;
    REQUIRE(log_cal(x,n,&saved)>0);
    if (x->state==C1_SAMPLE) {
        REQUIRE(cal_stamp(&x->cal,stamp(x->events[1]),stamp(x->events[2])));
        x->samples++;
        if (SLOT.published) atomic_fetch_add_explicit(SLOT.published,1,memory_order_release);
    }
    REQUIRE(cal_ack(&x->cal,A.ticket,1,x->state==C1_SAMPLE ? x->events[2].data : 0));
    if (saved) saved->error=x->cal.error;
    if (SLOT.dry_cal) {
        c1_cal_diag *d=SLOT.dry_cal;
        d->error=x->cal.error;
        if (saved && d->hybrid>=CAL_HIST60 && !cal_alt(d->hybrid) &&
            saved->id==16 && saved->slot==2 && !saved->repeat) {
            REQUIRE(saved->count>=2 && saved->words[1]==0xc00);
            d->off_target=d->ticks[d->trace.used-1][1]+
                          (d->hybrid==CAL_HIST180 ? 180 : 60)*50000000ull;
            if (cal_matrix(d->hybrid) && d->hybrid!=CAL_M7) d->off_target-=2500000;
        }
        if (d->completed<x->cal.completed) {
            REQUIRE(x->cal.completed<=20 && x->cal.completed==d->completed+1);
            d->log[d->completed]=x->cal.log[d->completed];
            d->completed++;
        }
        if (saved && d->off_target && A.state==CAL_ROUTE && A.id==7 && !A.slot && !A.repeat)
            return c7_wait(x,saved->done);
    }
    return calibration(x);
}

static int command(cpu1 *x,ps_message m)
{
    if (!ps_current(&x->shared->bus,m.generation)) return 1;
    if (m.slot>=C1_SLOTS || !m.request) return respond(x,m,C1_REJECT,0,0);
    if (m.kind==C1_CAPTURE) {
        if (x->state!=C1_IDLE || x->active || !x->shared->slots[m.slot].series ||
            (x->applied.reg[8]&15)!=5 || (x->applied.reg[10]!=0xa01 &&
             !(adc_hold(x->shared->slots[m.slot].series->selector) && x->applied.reg[10]==0xa00)) ||
            x->applied.reg[12]!=0xc00 || x->applied.reg[9]!=0x900)
            return respond(x,m,C1_REJECT,0,0);
        x->current=m;
        x->active=1;
        x->state=C1_RECORD;
        x->calibrating=x->primed=x->zero.gain=x->programmed_ticks=0;
        x->restore_timing=1;
        REQUIRE(WR(ADDT_DL,15000000) && WR(SEQ_MIN,(adc_probe(SLOT.series->selector) ||
                adc_tap_return(SLOT.series->selector)) ? 10000000 : 0)
                && cpu1_record(x,SLOT.series,1)==1);
        return 0;
    }
    if (x->active && m.slot==x->current.slot &&
        (m.kind==C1_READ || m.kind==C1_CAL || m.request!=x->current.request))
        return respond(x,m,C1_IGNORED,0,0);
    if (x->state==C1_IDLE && (m.kind==C1_READ || m.kind==C1_CAL)) {
        x->current=m;
        if (m.kind==C1_CAL) x->programmed_ticks=0;
        const afl2_request *prev=&x->cfg.measure,*next=&SLOT.config.measure;
        int changed=m.kind!=C1_READ || x->cfg.vref_input!=SLOT.config.vref_input || prev->mode!=next->mode || prev->az!=next->az ||
            prev->ticks_3mhz!=next->ticks_3mhz || prev->groups!=next->groups ||
            x->cfg.rear!=SLOT.config.rear || x->cfg.settle!=SLOT.config.settle ||
            x->cfg.zero_epoch!=SLOT.config.zero_epoch || x->point.bank!=x->bank.generation;
        if (changed || next->mode==AFL2_OHM4 || !next->az) x->primed=0;
        if (changed || next->az || next->mode==AFL2_OHM4 ||
            prev->automatic!=next->automatic || prev->index!=next->index) x->zero.gain=0;
        x->cfg=SLOT.config;
        x->active=1;
        x->completed=x->attempts=0;
        x->calibrating=m.kind==C1_CAL;
        if (!x->calibrating) return start_read(x);
        enum cal_job j=x->cfg.job;
        if (SLOT.dry_cal && SLOT.dry_cal->hybrid) {
            if (SLOT.dry_cal->hybrid>CAL_M7 || j!=CAL_ICALOH || x->cfg.probes || !x->cfg.anchors || x->cfg.external_s9 ||
                x->bank.factors.transfer.present || x->bank.factors.inl.count)
                return finish(x,C1_REJECT);
            SLOT.dry_cal->bank=x->bank.generation;
        } else if (SLOT.dry_cal) {
            if (j!=CAL_ZERO_FRONT && j!=CAL_ZERO_REAR) return finish(x,C1_REJECT);
            unsigned us=SLOT.dry_cal->p4_us;
            if (us && us!=500 && us!=5000 && us!=10000 && us!=20000 && us!=50000)
                return finish(x,C1_REJECT);
            SLOT.dry_cal->side=j;
            SLOT.dry_cal->bank=x->bank.generation;
        }
        if (x->cfg.external_s9 && j==CAL_DC) {
            if (!x->bank.zero_generation[0]) return finish(x,C1_REJECT);
            // Supply FRONT 10 V zero without changing the live bank on a rejected pass.
            cal_bank base=x->bank;
            base.factors.cid[25]=base.zero[0][AFL2_DCV][2];
            base.factors.present|=UINT64_C(1)<<25;
            if (x->inhibit || !cal_start(&x->cal,&base,j,AFL2_HALF_EXACT,x->cfg.reference))
                return finish(x,C1_REJECT);
            return calibration(x);
        }
        if ((x->inhibit && j!=CAL_ICALDC) ||
            (x->cfg.probes && j!=CAL_ICAL && j!=CAL_ICALOH && j!=CAL_OH) ||
            !cal_start(&x->cal,&x->bank,j,AFL2_HALF_EXACT,x->cfg.reference))
            return finish(x,C1_REJECT);
        if (x->cfg.probes) REQUIRE(cal_add_off_probes(&x->cal,A.ticket));
        if (SLOT.dry_cal && SLOT.dry_cal->hybrid) {
            REQUIRE(cal_add_hybrid(&x->cal,A.ticket));
            x->cal.hybrid=SLOT.dry_cal->hybrid;
        }
        else if (x->cfg.anchors) REQUIRE(cal_add_anchors(&x->cal,A.ticket));
        return calibration(x);
    }
    if (x->active && m.request==x->current.request && m.slot==x->current.slot) {
        if ((m.kind==C1_DISCARD || m.kind==C1_COMMIT) && x->state!=C1_DECIDE)
            return respond(x,m,C1_IGNORED,0,0);
        if (x->state==C1_DECIDE && (m.kind==C1_DISCARD || m.kind==C1_COMMIT)) {
            if (SLOT.ticket!=A.ticket) return respond(x,m,C1_IGNORED,0,0);
            REQUIRE(cal_ack(&x->cal,A.ticket,m.kind==C1_COMMIT,0));
            if (m.kind==C1_DISCARD) return finish(x,C1_DONE);
            int ok=cal_publish(&x->cal,A.ticket,&x->bank,&SLOT.readback,SLOT.verified);
            return finish(x,ok ? C1_DONE : C1_REJECT);
        }
        if ((m.kind==C1_BUS || m.kind==C1_MAN) && x->state==C1_TRIGGER) {
            uint32_t action;
            REQUIRE(RD(TR_ACTION,action));
            unsigned src=m.kind==C1_BUS ? AFL2_TR_BUS : AFL2_TR_MAN;
            unsigned state=action&7;
            if ((state==1 && x->cfg.arm.source==src) || (state==3 && x->cfg.trig.source==src)) {
                REQUIRE(WR(TR_EPOCH,x->epoch) &&
                        WR(TR_ACTION,m.kind==C1_BUS ? AFL2_TR_BUS_EVENT : AFL2_TR_MAN_EVENT));
                return 1;
            }
        }
    }
    return respond(x,m,m.kind==C1_BUS || m.kind==C1_MAN ? C1_IGNORED : C1_REJECT,0,0);
}

static int turn(cpu1 *x)
{
    if (x->now>=x->heartbeat) {
        REQUIRE(WR(WD_KICK,AFL2_WD_KEY));
        x->heartbeat=x->now+250;
    }
    if (x->active && x->expires && x->now>=x->expires) return cpu1_fail(x,"deadline",__LINE__);
    afl2_snapshot snap;
    afl2_log_record log[16];
    unsigned room=240-x->used;
    REQUIRE((x->hal.fetch ? x->hal.fetch : afl2_poll)(&x->svc,&snap,x->events+x->used,room>32 ? 32 : room,log,16)==1);
    x->last_snapshot=snap;
    x->irq_level=snap.causes;
    x->logs+=snap.records;
    if (snap.records && x->hal.observe) x->hal.observe(x->hal.io.context,log,snap.records);
    REQUIRE(!x->svc.loss && !x->svc.log.loss && !snap.fault &&
            !(snap.status&(AFL2_DESYNC|AFL2_HALTED)) && !(snap.report&AFL2_SEQ_FAILED) &&
            (snap.action&7)!=6 && (snap.status&0x40));
    x->used+=snap.events;
    REQUIRE(x->used<=(x->state==C1_BLOCK ? afl2_events(&x->plan) : x->expected));
    if (snap.levels>>16) { REQUIRE(x->used<240); return 1; }
    if (ps_pending(&x->shared->bus)) return 1;
    if (x->unsent) {
        if (!ps_push(&x->shared->bus.reply,&x->reply)) return 0;
        x->unsent=0;
    }
    if (x->state==C1_FILTER && (snap.action&AFL2_TR_READY)) {
        uint32_t action;
        REQUIRE(WR(TR_ACTION,AFL2_TR_INIT_PS) && RD(TR_ACTION,action) &&
                (action&AFL2_TR_CONFIGURED) && (action&7) && (action&7)<=5);
        x->state=C1_TRIGGER;
        x->expires=0;
        return 1;
    }
    if (x->state==C1_TRIGGER) REQUIRE((snap.action&AFL2_TR_CONFIGURED) && (snap.action&7));
    if (x->state==C1_TRIGGER && (snap.action&AFL2_TR_PENDING)) {
        uint32_t g,s;
        REQUIRE(RD(TR_EPOCH,g) && RD(TR_SERIAL,s) && g==x->epoch &&
                s==x->serial+(x->attempts==0));
        x->serial=s;
        return route(x);
    }
    if (x->state==C1_BLOCK && (snap.report&AFL2_SEQ_DONE) &&
        x->used==afl2_events(&x->plan)) return measured(x);
    if (x->expected && x->used==x->expected) {
        if (x->state!=C1_RECORD) return complete_io(x);
        int rc=cpu1_record(x,SLOT.series,0);
        REQUIRE(rc>0);
        if (rc==1) return 0;
        x->restore_timing=0;
        x->expires=0;
        x->completed=1;
        return finish(x,C1_DONE);
    }
    ps_message m;
    ps_queue *q=&x->shared->bus.reply;
    unsigned depth=atomic_load_explicit(&q->write_pos,memory_order_relaxed)-
                   atomic_load_explicit(&q->read_pos,memory_order_acquire);
    if (depth<PS_DEPTH && x->state!=C1_FILTER && ps_pop(&x->shared->bus.command,&m)) return command(x,m);
    return snap.log_level!=0;
}

static int drain(cpu1 *x,unsigned generation)
{
    x->primed=x->programmed_ticks=0;
    x->zero.gain=0;
    if (x->state!=C1_DRAIN) {
        x->drain_state=x->state;
        x->drained=0;
        if (x->svc.log.initialized) (void)afl2_cancel(&x->svc);
        if (x->active && x->calibrating) (void)cal_cancel(&x->cal,A.ticket);
        x->state=C1_DRAIN;
        x->expires=x->now+2000;
    }
    int rc=x->hal.recover(x->hal.io.context,&x->applied);
    if (!rc && x->now<x->expires) return 0;
    if (rc!=1 || !quiescent(x)) {
        cpu1_fail(x,!rc?"drain_timeout":rc!=1?"recover":"quiescent",__LINE__);
        x->state=C1_HALTED;
        return -1;
    }
    if (x->active && x->calibrating && A.state==CAL_RESTORE)
        (void)cal_ack(&x->cal,A.ticket,1,0);
    x->used=x->expected=x->unsent=x->irq_level=0;
    if (!generation) {
        x->drained=1;
        if (x->active) respond(x,x->current,C1_FAULT,0,0);
        x->active=0;
        x->state=C1_HALTED;
        return -1;
    }
    x->active=0;
    x->state=C1_IDLE;
    if (!ps_recovered(&x->shared->bus,generation,1,1))
        return cpu1_fail(x,"generation",__LINE__);
    x->failure.reason=NULL;
    return 1;
}

int cpu1_step(cpu1 *x,uint64_t ms,int irq)
{
    if (x->state==C1_HALTED) return -1;
    x->turns++;
    if (irq) x->irq_count++;
    if (ms<x->now) { cpu1_fail(x,"clock",__LINE__); x->inhibit=1; return drain(x,0); }
    x->now=ms;
    unsigned cancel=ps_pending(&x->shared->bus);
    if (cancel || x->state==C1_DRAIN) return drain(x,cancel);
    int rc=turn(x);
    if (rc>=0) return rc;
    cancel=ps_pending(&x->shared->bus);
    if (cancel) return drain(x,cancel);
    cpu1_fail(x,"turn",__LINE__);
    x->inhibit=1;
    return drain(x,0);
}
