// Digital evidence at the five-wire boundary. No contact readback on S9.
#include "s9_board.h"
#include <stddef.h>

#define R(x) AFL2_REG_##x
#define W(x,v) (d->io.write(d->io.context,R(x),(v))==0)
#define Q(x,v) (d->io.read(d->io.context,R(x),&(v))==0)
#define CMD(x,v) W(CMD,(AFL2_OP_##x<<28)|(v))
#define MUST(c) do { if (!(c)) { b->failed_line=__LINE__; goto failed; } } while (0)
#define END(v) CMD(MARK,v)

static void events(void *arg,const afl2_event *e,unsigned n)
{
    s9_board *b=arg;
    if (!n) return;
    c1_monitor *monitor=b->gp->monitor;
    if (monitor) atomic_fetch_add(&monitor->revision,1);
    for (;n;n--,e++) {
        unsigned type=e->type_flags_seq>>24,flags=(e->type_flags_seq>>16)&255;
        unsigned word=e->data,reg=word>>8;
        if (monitor && (type==AFL2_EV_STDT_ERR || type==AFL2_EV_ADDT_ERR))
            atomic_fetch_add(&monitor->frame_errors,1);
        b->last=*e;
        b->events++;
        if (type==AFL2_EV_STDT && !flags) {
            b->status=word;
            if (word==0x8003 && b->last_word==0x6000) b->linked=1;
        }
        if (type==AFL2_EV_STDT_TMO || type==AFL2_EV_STDT_ERR) b->status=0;
        if (type==AFL2_EV_ADRST) b->status=0;
        if (type==AFL2_EV_CMDT) {
            b->last_word=word;
            if (monitor && reg>=8 && reg<=12) {
                atomic_fetch_add(&monitor->writes[reg-8],1);
                if (reg==10) atomic_store(&monitor->analog_path,word);
            }
            if (reg==8 && flags==16) {
                if (!b->pulse) b->pulse=word;
                else if (b->second || !((b->pulse==0x804 && word==0x805) ||
                                        (b->pulse==0x808 && word==0x80a))) b->bad=1;
                else b->second=word;
            } else if (reg>=9 && reg<=19 && !flags) b->seen.reg[reg]=word;
        }
        if (type==AFL2_EV_RELAY) {
            unsigned v=b->second ? b->second:b->pulse;
            if (flags || !b->pulse || word!=(((v&0x803)<<16)|b->pulse)) b->bad=1;
            if (v&12) b->seen.reg[8]=v;
            b->pulse=b->second=0;
        }
    }
    if (monitor) {
        atomic_store(&monitor->route,((uint32_t)b->seen.reg[11]<<16)|b->seen.reg[12]);
        atomic_store(&monitor->tick,((uint64_t)b->last.time_hi<<32)|b->last.time_lo);
        atomic_fetch_add(&monitor->revision,1);
    }
}

static int confirm(void *arg,const cal_shadow *a)
{
    s9_board *b=arg;
    c1_hal *d=&b->hal;
    uint32_t status,fault,levels,wd,drops,lost,report,action,ctrl;
    if (b->stage!=S9_IDLE || !a || !b->linked || b->bad || b->pulse || b->status!=0x8003 ||
        b->gp->last_error || b->gp->batch.count || !b->seen.reg[8] ||
        ((b->seen.reg[8]^a->reg[8])&15)) return 0;
    for (unsigned i=9;i<=19;i++) {
        if (i>=13 && i<16) continue;
        if (!b->seen.reg[i] || b->seen.reg[i]!=a->reg[i]) return 0;
    }
    if (!Q(CTRL,ctrl) || ctrl!=1 || !Q(STATUS,status) || (status&~0x1800u)!=0x40 ||
        !Q(FAULT,fault) || fault || !Q(WD_STATUS,wd) || wd!=AFL2_WD_ARMED ||
        !Q(LEVELS,levels) || levels || !Q(DROP_COUNT,drops) || drops ||
        !Q(LOG_DROPS,lost) || lost || !Q(SEQ_CTRL,report) || (report&5) ||
        !Q(TR_ACTION,action) || (action&7)==6) return 0;
    b->confirmations++;
    return 1;
}

// Exact completion sequences. Discard old events only before the OFF barrier.
// No unverified late frame can become the response to a new conversion.
typedef struct { unsigned type,flags,data; } expected;
static const expected off[]={{1,0,0xc00},{5,0,0xf000},{1,0,0xa00},{1,0,0x900},{5,0,0xf001}};
static const expected reset[]={{3,0,470},{5,0,0xf002}};
static const expected clear[]={{0x31,0,0}};
static const expected status[]={{1,2,0x6000},{0x20,0,0x8003},{5,0,0xf003}};
static const expected front[]={
    {1,16,0x804},{1,16,0x805},{6,0,0x08010804},
    {1,0,0xb00},{1,0,0x1000},{1,0,0x1180},{1,0,0x1200},{1,0,0x1300},{5,0,0xf004}
};
#define LIST(x) {x,sizeof(x)/sizeof(*(x))}
static const struct { const expected *v; unsigned n; } proof[]={
    [S9_OFF]=LIST(off),[S9_RESET]=LIST(reset),[S9_CLEAR]=LIST(clear),
    [S9_STATUS]=LIST(status),[S9_FRONT]=LIST(front),[S9_STOP]={NULL,0}
};

static int recover(void *arg,cal_shadow *a)
{
    s9_board *b=arg;
    c1_hal *d=&b->hal;
    afl2_event e[32];
    afl2_log_record log[16];
    afl2_snapshot *s=&b->snap;
    uint32_t wd,ctrl,epoch;
    if (b->stage==S9_FAILED) return -1;
    if (b->stage==S9_IDLE) {
        b->drain=(afl2_service){.log=d->io};
        b->off_sent=b->recovered=b->index=b->submitted=0;
        MUST(afl2_service_open(&b->drain));
    }
    MUST(Q(CTRL,ctrl) && ctrl==1 && Q(WD_STATUS,wd) && wd==1 && W(WD_KICK,AFL2_WD_KEY));
    MUST(d->fetch(&b->drain,s,e,32,log,16)==1);
    MUST(!s->fault && !(s->status&0xc000) && (s->status&64));
    if (b->stage==S9_IDLE) {
        b->discarded+=s->events;
        if (s->levels || s->log_level || (s->status&0x238f) || (s->report&1)) return 0;
        MUST((s->status&AFL2_DESYNC) && Q(TR_EPOCH,b->epoch));
        b->pulse=b->second=0;
        b->stage=S9_OFF;
        // Each MARK flushes a separate ioctl. Attempt K5 even if the first
        // batch failed. A poisoned driver may refuse both. Never retry a prefix.
        if (CMD(CMDT,0xc00) && END(0xf000)) b->submitted|=1;
        if (CMD(WAIT,3000) && CMD(CMDT,0xa00) && CMD(WAIT,3000) &&
            CMD(CMDT,0x900) && END(0xf001)) b->submitted|=2;
        MUST(b->submitted==3);
        return 0;
    }
    for (unsigned i=0;i<s->events;i++) {
        unsigned t=e[i].type_flags_seq>>24,f=(e[i].type_flags_seq>>16)&255;
        if ((b->stage==S9_OFF || b->stage==S9_RESET) && f==1 &&
            (t==AFL2_EV_ADDT || t==AFL2_EV_STDT)) { b->late++; continue; }
        MUST(b->index<proof[b->stage].n);
        expected v=proof[b->stage].v[b->index++];
        MUST(t==v.type && f==v.flags && e[i].data==v.data);
        uint64_t tick=((uint64_t)e[i].time_hi<<32)|e[i].time_lo;
        if (t==3) b->reset_tick=tick;
        if (t==5 && b->stage==S9_RESET) MUST(tick>b->reset_tick && tick-b->reset_tick>=15500000);
    }
    if (b->index<proof[b->stage].n || s->levels || s->log_level || (s->status&0x238f)) return 0;
    b->index=0;
    if (b->stage==S9_OFF) {
        b->off_sent=1;
        // A missing board cannot attest shutdown. Never probe repeatedly.
        MUST(b->linked && !b->bad && !s->drops && !b->drain.loss && !b->drain.log.loss &&
             !b->drain.log.drops && !b->gp->last_error);
        b->stage=S9_RESET;
        MUST(W(SEQ_CTRL,0) && CMD(ADRST,470) && CMD(WAIT,15500000) && END(0xf002));
    } else if (b->stage==S9_RESET) {
        MUST((s->status&0xc00)==0xc00);
        b->stage=S9_CLEAR;
        MUST(W(CTRL,AFL2_ENABLE|AFL2_DESYNC_CLR));
    } else if (b->stage==S9_CLEAR) {
        MUST(!(s->status&AFL2_DESYNC));
        b->stage=S9_STATUS;
        MUST(CMD(CMDT,AFL2_WAIT_STDT|0x6000) && CMD(WAITRX,0) && END(0xf003));
    } else if (b->stage==S9_STATUS) {
        b->stage=S9_FRONT;
        MUST(CMD(RELAY,0x1000804) && CMD(RELAY2,0x805));
        for (unsigned i=3;i<8;i++) MUST(CMD(WAIT,3000) && CMD(CMDT,front[i].data));
        MUST(CMD(WAIT,250000) && END(0xf004));
    } else {
        MUST(!b->drain.loss && !b->drain.log.loss && !b->drain.log.drops && !s->report &&
             (s->status&~0x1000u)==0x840 && Q(TR_EPOCH,epoch) && epoch==b->epoch);
        if (b->stage==S9_FRONT && (s->action&7)==6) {
            if (!(s->action&AFL2_TR_READY)) { b->index=proof[S9_FRONT].n; return 0; }
            MUST(W(TR_EPOCH,epoch) && W(TR_ACTION,AFL2_TR_STOP));
            b->stage=S9_STOP;
            return 0;
        }
        MUST(!(s->action&0x7f));
        b->stage=S9_IDLE;
        MUST(b->seen.reg[12]==0xc00 && b->seen.reg[10]==0xa00 &&
             b->seen.reg[9]==0x900 && b->seen.reg[8]==0x805 && confirm(b,&b->seen));
        *a=b->seen;
        b->recovered=1;
        return 1;
    }
    return 0;
failed:
    b->failed_stage=b->stage;
    b->stage=S9_FAILED;
    return -1;
}

int s9_bind(s9_board *b,c1_gp0 *gp,c1_hal *h,c1_linux *p)
{
    if (!b || !gp || !h || !p) return 0;
    *b=(s9_board){.gp=gp};
    gp->board=b;
    gp->confirm=confirm;
    gp->recover=recover;
    gp->events=events;
    if (!cpu1_gp0_bind(gp,h,p)) return 0;
    b->hal=*h;
    return 1;
}

int s9_disable(s9_board *b)
{
    c1_hal *d=&b->hal;
    uint32_t ctrl;
    return b->stage==S9_IDLE && !(b->seen.reg[12]&63) && !(b->seen.reg[10]&4) &&
           confirm(b,&b->seen) && W(CTRL,0) && Q(CTRL,ctrl) && !ctrl;
}
