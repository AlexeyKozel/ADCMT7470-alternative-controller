#include "afe_cal_fsm.h"
#include "afe_inl.h"
#include "afe_7470_route.h"
#include "afe_cal_profiles.h"
#include <math.h>
#include <stddef.h>
#include <string.h>

#define DC_LIST 2,3,4,6,5,21
#define OH_LIST 10,14,11,13,12,9,15,8,16,7,22
#define BIT(i) (UINT64_C(1)<<(i))
static const uint8_t plan[][20]={
    [CAL_ICALDC]={DC_LIST}, [CAL_ICALOH]={OH_LIST},
    [CAL_ICAL]={DC_LIST,OH_LIST}, [CAL_DC]={0,19,DC_LIST},
    [CAL_OH]={1,20,OH_LIST}, [CAL_XPOL]={32,33}
};

static void put(cal_bank *b, unsigned i, double v)
{
    b->factors.present|=BIT(i);
    b->factors.cid[i]=v;
}

static const unsigned order[]={10,14,11,13,12,9,15,8,16,7};
static const unsigned den[]={16,15,1,1,14,13,11,10,9,8};
static const unsigned gain[]={3,3,3,2,2,3,3,3,2,2};

// Q1=1; Q_i=D_i * G_g / Q_d. Only relative gains enter this chain.
static int relative_chain(const cal_relative *r,double q[17])
{
    if (!isfinite(r->g10) || !isfinite(r->g100) || r->g10<=0 || r->g100<=0) return 0;
    q[1]=1;
    for (unsigned j=0;j<10;j++) {
        unsigned i=order[j], k=i-7;
        q[i]=r->d[k]*(gain[k]==2 ? 1 : r->g10)/q[den[k]];
        if (!isfinite(q[i]) || !q[i]) return 0;
    }
    return 1;
}

// Construct a measurement-only view. DCV and diagnostic CIDs remain untouched.
int cal_ohm_view(const cal_bank *b,afl2_factors *f)
{
    *f=b->factors;
    const cal_relative *r=&b->relative;
    if (!r->generation) return 1;
    double q[17];
    if (r->generation!=b->ohm || !relative_chain(r,q) || !(f->cid[1]>0)) return 0;
    f->cid[2]=1;
    f->cid[3]=r->g10;
    f->cid[4]=r->g100;
    for (unsigned i=7;i<=12;i++) f->cid[i]=q[i]/f->cid[1];
    return 1;
}

int cal_relative_valid(const cal_bank *b)
{
    const cal_relative *r=&b->relative;
    double q[17];
    if (!r->generation || r->generation!=b->ohm || !relative_chain(r,q)) return 0;
    const double *c=b->factors.cid;
    if (!(c[1]>0) || !isfinite(c[1]) || !c[2] || !isfinite(c[2]) ||
        !isfinite(c[3]) || !c[3] || !isfinite(c[4]) || !c[4]) return 0;
    if (cal_is_k6(r)) {
        if (fabs(r->g10*10-1)>.05 || fabs(r->g100*100-1)>.05) return 0;
    } else if (r->g10!=c[3]/c[2] || r->g100!=c[4]/c[2]) return 0;
    for (unsigned i=7;i<=16;i++) {
        double expected=i<=12 ? q[i]*c[2]/c[1] : q[i]*c[1];
        if (!isfinite(expected) || !expected || !isfinite(c[i]) ||
            fabs(c[i]/expected-1)>1e-12) return 0;
    }
    if (!r->sum[0] && !r->sum[1]) {
        for (unsigned i=0;i<12;i++) if (r->tick[i]) return 0;
        return 1; // legacy bank, no measured reference pair
    }
    for (unsigned i=0;i<2;i++) {
        uint64_t sum=i ? r->sum[1] : cal_begin_sum(r);
        if (sum<UINT64_C(550000000)*CAL_REF_PAIRS ||
            sum>UINT64_C(630000000)*CAL_REF_PAIRS) return 0;
    }
    uint64_t prev=r->tick[0];
    for (unsigned j=0;j<10;j++) {
        uint64_t t=r->tick[order[j]-6];
        if (!prev || t<=prev) return 0;
        prev=t;
    }
    return r->tick[11]>prev;
}

// Reconstruct the effective old scale once, never invent historical anchors.
int cal_relative_import(cal_bank *b)
{
    if (b->relative.generation) return cal_relative_valid(b);
    const double *c=b->factors.cid;
    if (!b->ohm || !c[2] || !c[3] || b->factors.transfer.present || b->factors.inl.count) return 0;
    b->relative=(cal_relative){.generation=b->ohm,.g10=c[3]/c[2],.g100=c[4]/c[2]};
    for (unsigned k=0;k<10;k++) b->relative.d[k]=c[k+7]*c[den[k]]/c[gain[k]];
    return cal_relative_valid(b);
}

// Rebuild compatibility values directly from D, without recursively scaling prior CIDs.
int cal_relative_refresh(cal_bank *b)
{
    double *c=b->factors.cid,q[17];
    if (!c[2] || !(c[1]>0) || !b->ohm || b->factors.transfer.present ||
        (b->factors.inl.count && !afl2_inl_global_valid(&b->factors.inl))) return 0;
    if (!cal_is_k6(&b->relative)) {
        b->relative.g10=c[3]/c[2];
        b->relative.g100=c[4]/c[2];
    }
    if (!relative_chain(&b->relative,q)) return 0;
    for (unsigned i=7;i<=16;i++) put(b,i,i<=12 ? q[i]*c[2]/c[1] : q[i]*c[1]);
    return cal_relative_valid(b);
}

static void transition(cal_fsm *m, enum cal_state state)
{
    m->action=(cal_action){.ticket=m->action.ticket+1,.state=state};
}

static void stop(cal_fsm *m, enum cal_error error)
{
    m->error=error;
    transition(m,CAL_RESTORE);
}

const afl2_slot *cal_off_slots(const cal_bank *b,unsigned id)
{
    if (!b) return NULL;
    switch (id) {
    case 16: return b->off[0];
    case 7: return b->off[1];
    case CAL_OFF_100UA: return b->off[2];
    case CAL_OFF_1MA: return b->off[3];
    case CAL_OFF_10MA: return b->off[4];
    default: return NULL;
    }
}

int cal_off_read(const cal_bank *b,unsigned cid,double *volts,double *amps)
{
    return b && !afl2_inl_active(&b->factors.inl) && cal_off_corrected(b,cid,0,volts,amps);
}

int cal_off_corrected(const cal_bank *b,unsigned cid,double inc,double *volts,double *amps)
{
    const afl2_slot *s=cal_off_slots(b,cid);
    if (!s || !volts || !amps || !b->ohm) return 0;
    unsigned gain=cid==16 ? 2 : 3;
    if (!(b->factors.present&BIT(gain)) || !(b->factors.present&BIT(16)) ||
        s[0].samples!=8 || s[1].samples!=8 || s[0].domain!=s[1].domain ||
        (s[0].domain!=AFL2_HALF_EXACT && s[0].domain!=AFL2_NATIVE_SLOT) ||
        s[0].sum>8*UINT64_C(0xffffffff) || s[1].sum>8*UINT64_C(0xffffffff)) return 0;
    double r=b->factors.cid[16], k=b->factors.cid[gain];
    if (!isfinite(r) || r<=0 || !isfinite(k) || !k) return 0;
    int64_t delta=(int64_t)s[0].sum-(int64_t)s[1].sum;
    double v=(delta+inc)/(8*s[0].domain)*k;
    if (!isfinite(v) || !isfinite(v/r)) return 0;
    *volts=v;
    *amps=v/r;
    return 1;
}

static int valid(const cal_bank *b)
{
    if (!afl2_inl_valid(&b->factors.inl) || !afl2_transfer_valid(&b->factors.transfer)) return 0;
    for (unsigned i=0;i<34;i++)
        if ((b->factors.present&BIT(i)) && !isfinite(b->factors.cid[i])) return 0;
    for (unsigned s=0;s<2;s++) {
        if (!isfinite(b->temperature[s])) return 0;
        for (unsigned k=0;k<3;k++)
            for (unsigned j=0;j<7;j++)
                if (!isfinite(b->zero[s][k][j])) return 0;
    }
    return 1;
}

int cal_start(cal_fsm *m,const cal_bank *b,enum cal_job job,enum afl2_domain domain,double ref)
{
    static const unsigned lengths[]={20,20,6,11,17,8,13,2};
    static const uint64_t need[]={BIT(3),BIT(3),BIT(0),BIT(1)|BIT(2)|BIT(3),
        BIT(0)|BIT(1),BIT(25)|BIT(3),BIT(2)|BIT(3),BIT(25)|BIT(3)};
    if (!m || !b || b==&m->candidate || (unsigned)job>CAL_XPOL ||
        (domain!=AFL2_NATIVE_SLOT && domain!=AFL2_HALF_EXACT) ||
        (m->action.state!=CAL_IDLE && m->action.state!=CAL_DONE && m->action.state!=CAL_ABORT) ||
        b->generation==UINT64_MAX || m->action.ticket>UINT64_MAX-4096 ||
        !valid(b) || (b->factors.present&need[job])!=need[job] ||
        !isfinite(ref) || (job==CAL_DC && (ref<9 || ref>11)) ||
        (job==CAL_OH && (ref<9000 || ref>11000)) ||
        (job==CAL_XPOL && (ref < -11 || ref > -9))) return 0;
    for (unsigned i=0;i<4;i++)
        if ((need[job]&BIT(i)) && !b->factors.cid[i]) return 0;
    uint64_t ticket=m->action.ticket;
    *m=(cal_fsm){.job=job,.domain=domain,.base=b->generation,.candidate=*b,
                 .length=lengths[job],.action.ticket=ticket};
    cal_bank *c=&m->candidate;
    uint64_t g=++c->generation;
    if (job==CAL_DC) put(c,23,ref);
    if (job==CAL_OH) put(c,24,ref);
    if (job==CAL_XPOL) put(c,30,ref);
    if (job<=CAL_ZERO_REAR) c->zero_generation[job]=g;
    if (job>=CAL_DC || job<=CAL_ZERO_REAR) c->external=g;
    if (job==CAL_ICALDC) c->dc=g; // A01 partial update retains the last OHM chain
    if (job==CAL_ICAL || job==CAL_DC) {
        c->dc=g;
        c->factors.present&=~(((BIT(17)-1) ^ (BIT(7)-1)) | BIT(22));
        c->ohm=0; // previous ohm chain depends on the replaced DC factors
    }
    if (job==CAL_ICALOH || job==CAL_ICAL || job==CAL_OH) c->ohm=g;
    if (c->ohm!=b->ohm) c->relative=(cal_relative){0};
    if (c->ohm!=b->ohm)
        for (unsigned i=0;i<5;i++) for (unsigned j=0;j<2;j++)
            c->off[i][j]=(afl2_slot){0};
    for (unsigned i=0;i<m->length;i++)
        m->log[i].id=job<=CAL_ZERO_REAR ? 34+i : plan[job][i];
    transition(m,CAL_PREPARE);
    if (job>=CAL_ICALDC && job<=CAL_ICAL) {
        static const uint16_t timing[]={0x2057,0x2132,0x22e7,0x2303,0x3400,
                                       0x36c4,0x240f,0x2527,0x2700};
        m->action.count=sizeof timing/sizeof *timing;
        for (unsigned i=0;i<m->action.count;i++) m->action.op[i].word=timing[i];
    }
    m->action.rear=job==CAL_ZERO_REAR;
    m->action.floating=job<=CAL_ZERO_REAR;
    m->action.wait_ms=m->action.floating ? 200 : 0;
    return 1;
}

int cal_add_off_probes(cal_fsm *m,uint64_t t)
{
    if (!m || m->action.ticket!=t || m->action.state!=CAL_PREPARE ||
        (m->job!=CAL_ICALOH && m->job!=CAL_ICAL && m->job!=CAL_OH) || m->length<2 || m->length>17 ||
        m->log[m->length-2].id!=7 || m->log[m->length-1].id!=22) return 0;
    // Immediately after the C7 OFF phase, before the temperature measurement.
    m->log[m->length-1].id=CAL_OFF_100UA;
    m->log[m->length].id=CAL_OFF_1MA;
    m->log[m->length+1].id=CAL_OFF_10MA;
    m->log[m->length+2].id=22;
    m->length+=3;
    return 1;
}

int cal_add_anchors(cal_fsm *m,uint64_t t)
{
    if (!m || m->action.ticket!=t || m->action.state!=CAL_PREPARE || m->anchors ||
        m->domain!=AFL2_HALF_EXACT || (m->job!=CAL_ICALOH && m->job!=CAL_ICAL && m->job!=CAL_OH) ||
        m->length>20 || !m->length || m->log[m->length-1].id!=22) return 0;
    unsigned first=m->job==CAL_ICAL ? 6 : 0;
    for (unsigned j=m->length;j>first;j--) m->log[j]=m->log[j-1];
    m->log[first]=(cal_record){.id=CAL_REF_BEGIN};
    m->log[m->length+1]=(cal_record){.id=CAL_REF_END};
    m->length+=2;
    m->anchors=1;
    return 1;
}

static int add_links(cal_fsm *m,uint64_t t)
{
    if (!cal_add_anchors(m,t)) return 0;
    // Keep K16 through X and K17 through L. Both additions end with OFF/P8.
    unsigned n=m->length;
    for (unsigned i=n;i--;) {
        unsigned id=m->log[i].id;
        if (id!=14 && id!=12) continue;
        for (unsigned j=m->length;j>i+1;j--) m->log[j]=m->log[j-1];
        m->log[i+1]=(cal_record){.id=id==14 ? CAL_HYB_X : CAL_HYB_L};
        m->length++;
    }
    return m->length==n+2;
}

int cal_add_hybrid(cal_fsm *m,uint64_t t)
{
    if (!m || m->job!=CAL_ICALOH || m->length!=11 || !add_links(m,t)) return 0;
    m->hybrid=1; // diagnostic jobs cannot publish
    return m->length==CAL_HYB_STAGES;
}

int cal_add_k6(cal_fsm *m,uint64_t t)
{
    if (!m || m->hybrid || !add_links(m,t)) return 0;
    m->zsz=1;
    return 1;
}

static int link_gains(cal_relative *r,double l,double x)
{
    if (!(l>0 && x>0 && r->d[12-7]>0 && r->d[10-7]>0)) return 0;
    r->g10=l/r->d[12-7];
    r->g100=r->g10*(r->d[14-7]*r->g10/r->d[10-7])*r->d[9-7]/x;
    return 1;
}

int cal_compare_hybrid(const cal_fsm *m,cal_comparison *out)
{
    if (!m || !out || !m->hybrid || m->hybrid>=CAL_HIST60 || m->action.state!=CAL_REVIEW ||
        m->error || m->completed!=CAL_HYB_STAGES || !cal_relative_valid(&m->candidate)) return 0;
    const cal_bank *b=&m->candidate;
    cal_comparison z={.rref=b->factors.cid[1]};
    for (unsigned i=0;i<m->completed;i++) {
        const cal_record *r=m->log+i;
        if (r->id==CAL_HYB_L) z.l=r->value;
        if (r->id==CAL_HYB_X) z.x=r->value;
    }
    return cal_compare_observations(&b->relative,&z,out);
}

int cal_compare_observations(const cal_relative *r,const cal_comparison *links,cal_comparison *out)
{
    if (!r || !links || !out || !(links->l>0 && links->x>0 && links->rref>0)) return 0;
    cal_comparison z=*links;
    cal_relative rel=*r;
    for (unsigned i=0;i<2;i++) {
        z.ref[i]=(double)rel.sum[i]/(2*CAL_REF_PAIRS);
        if (i) {
            // g10 = L/D12. R1k/Rref = D14*g10/D10. X/D9 measures the next ratio.
            if (!link_gains(&rel,z.l,z.x)) return 0;
        }
        double q[17];
        if (!relative_chain(&rel,q)) return 0;
        z.view[i].g10=rel.g10;
        z.view[i].g100=rel.g100;
        for (unsigned j=0;j<4;j++) {
            double r=z.rref*q[13+j];
            if (!isfinite(r) || r<=0) return 0;
            z.view[i].r[j]=r;
        }
        for (unsigned j=0;j<7;j++) {
            static const unsigned divisor[]={12,12,10,10,9,8,7};
            double k=z.rref*(j==0 ? rel.g100 : j<3 ? rel.g10 : 1)/q[divisor[j]];
            if (!isfinite(k) || k<=0) return 0;
            z.view[i].k[j]=k;
        }
    }
    *out=z;
    return 1;
}

// Midpoint of first and last integration centres. The PL clock is 50 MHz.
int cal_stamp(cal_fsm *m,uint64_t start,uint64_t end)
{
    cal_action *a=&m->action;
    if (!m->anchors) return 1;
    if (a->id==7 && cal_fast(m->hybrid))
        return a->state==CAL_SAMPLE && end>start && end-start>=50000 && end-start<=75000;
    if (a->state!=CAL_SAMPLE || end<=start || end-start<10000000) return 0;
    unsigned id=a->id;
    int ref=id==CAL_REF_BEGIN || id==CAL_REF_END;
    if (!ref && (id<7 || id>16)) return 1;
    uint64_t center=start+5000000;
    unsigned first=m->zsz && id==7 ? CAL_ZSZ_SKIP : 0;
    if (!a->slot && a->repeat==first) m->first_tick=center;
    if (a->slot==(ref ? 1u : 3u) && a->repeat==(ref ? CAL_REF_PAIRS-1u : 9u)) {
        if (center<=m->first_tick) return 0;
        unsigned index=ref ? (id==CAL_REF_BEGIN ? 0 : 11) : id-6;
        m->candidate.relative.tick[index]=m->first_tick+(center-m->first_tick)/2;
    }
    return 1;
}

static void route(cal_fsm *m,unsigned slot,unsigned repeat)
{
    unsigned id=m->log[m->completed].id;
    int ref=id==CAL_REF_BEGIN || id==CAL_REF_END;
    int probe=id>=CAL_OFF_100UA && id<=CAL_OFF_10MA;
    if (probe && slot>1) { stop(m,CAL_MATH); return; }
    int l=id==CAL_HYB_L, x=id==CAL_HYB_X;
    unsigned profile=l ? 12 : x ? 9 : ref ? 2 : id;
    int alt=cal_alt(m->hybrid) && id==7;
    int unity=id==7 && (cal_fast(m->hybrid) || cal_edges(m->hybrid) || alt || m->hybrid==CAL_HIST_C || m->hybrid==CAL_HIST_D);
    if (unity) profile=16; // P3/P8, fixed x1 for both currents
    // 4/5 use the OFF windows for the first isolated zero.
    unsigned phase=m->zsz && (id==7 || id==16) && slot>=4 ? slot-2 : slot;
    const afl2_profile *p=probe ? &afl2_profiles[7][slot+2] : &afl2_profiles[profile][phase];
    transition(m,CAL_ROUTE);
    cal_action *a=&m->action;
    a->id=id;
    a->slot=slot;
    a->repeat=repeat;
    a->center=p->center;
    a->tolerance=p->tolerance;
    if (p->dynamic) {
        a->center=614400000.0+(id ? 40960*m->candidate.factors.cid[24]
                                    : -40960000*m->candidate.factors.cid[23]);
        a->tolerance=a->center*(id ? .05 : .045);
    }
    if (!(slot&1))
        a->cew=(probe || l || x) ? 4000 : id>=34 ? 100 : (id==1 || (id>=7 && id<=16) || id==20 || id==22) ? 4000 : 500;
    a->delay=p->delay;
    if (!p->count || p->count>16) { stop(m,CAL_MATH); return; }
    a->count=p->count;
    for (unsigned i=0;i<a->count;i++) {
        a->op[i].kind=p->ops[i].kind;
        a->op[i].word=p->ops[i].word;
        a->op[i].mask=p->ops[i].mask;
    }
    unsigned h=m->hybrid;
    int matrix=id==7 && cal_matrix(h);
    int diagnostic=matrix || unity || (id==16 && h==CAL_HIST_LOW);
    if (!diagnostic && (l || x || (id>=7 && id<=16)) &&
        !afe_ladder_phase(l || x ? id : profile,phase,a)) {
        stop(m,CAL_MATH);
        return;
    }
    if (diagnostic) {
        afe_elements elements;
        if (!afe_diag_c7(h,slot,repeat,&elements) || !afe_element_phase(elements,slot,a)) {
            stop(m,CAL_MATH);
            return;
        }
        unsigned k=a->count-10;
        if (!slot && (matrix ? (h==CAL_M3 || h==CAL_M5) : elements.microamps==1)) {
            a->center=655360000;
            a->tolerance=2048000;
        }
        if (cal_fast(h)) {
            int half_span=elements.microamps==10 ? 1024000 : 102400;
            if (elements.ladder_relay==14) half_span/=10;
            a->center=3072000+half_span;
            a->tolerance=half_span+102400;
            // First 16 samples after enable only, +0.5 to -14 V. BASE and OFF unchanged.
            if (!slot && repeat>=16 && repeat<32 && !cal_fast_base(m->hybrid)) {
                a->center=3072000+27*51200;
                a->tolerance=29*51200;
            }
            a->cew=a->delay=0;
        }
        if (alt && !slot && repeat && !(repeat%8)) {
            // Both selector words change. Break the drive before updating the selectors.
            for (unsigned j=a->count;j>k;j--) a->op[j]=a->op[j-1];
            ++a->count;
            a->op[k].word=AFE_OFF;
        }
    } else if (l || x) {
        if (!m->hybrid && !m->zsz) { stop(m,CAL_MATH); return; }
        if (l && !slot) {
            a->center=655360000;
            a->tolerance=2048000; // 5% of the nominal 1 V excursion
        }
    } else if ((m->hybrid || m->zsz) && id==11 && !slot && !repeat) {
        // X ends at P8, 0C00, x100. Drop gain before applying 2 mA to K16.
        if (a->count>=16) { stop(m,CAL_MATH); return; }
        for (unsigned j=a->count;j>0;j--) a->op[j]=a->op[j-1];
        ++a->count;
        a->op[0].kind=a->op[0].mask=0;
        a->op[0].word=0x1304;
    } else if (ref && !slot && !repeat) {
        if (a->count>=16) { stop(m,CAL_MATH); return; }
        for (unsigned j=a->count;j>0;j--) a->op[j]=a->op[j-1];
        ++a->count;
        a->op[0].kind=a->op[0].mask=0;
        a->op[0].word=0x0c00;
    } else if (probe) {
        if (p->count!=10 || a->op[0].word!=0x0b09 || a->op[1].word!=0x0c00 ||
            a->op[8].word!=0x0a04 || a->op[9].word!=0x0906) {
            stop(m,CAL_MATH);
            return;
        }
        // Explicit OFF before changing the selector. Never emit a drive-on word.
        const unsigned ua[]={100,1000,10000};
        uint16_t bias,off;
        if (!afe_7470_source(ua[id-CAL_OFF_100UA],0,&bias,&off) || off!=a->op[1].word) {
            stop(m,CAL_MATH);
            return;
        }
        a->op[0]=a->op[1];
        a->op[1].word=bias;
        a->op[1].mask=0;
    } else if (id==22 && !slot && !repeat && m->completed &&
               m->log[m->completed-1].id==CAL_OFF_10MA) {
        if (a->count>=16) { stop(m,CAL_MATH); return; }
        for (unsigned j=a->count;j>0;j--) a->op[j]=a->op[j-1];
        ++a->count;
        a->op[0].kind=a->op[0].mask=0;
        a->op[0].word=0x0b09;
    }
}

static int finish(cal_fsm *m)
{
    cal_record *r=&m->log[m->completed];
    cal_bank *b=&m->candidate;
    unsigned id=r->id;
    double v;
    double *inc=m->phase_inc;
    // History and alternating-current experiments have no calibration estimate.
    if (m->hybrid>=CAL_HIST60) {
        ++m->completed;
        return 1;
    }
    if (id==CAL_REF_BEGIN || id==CAL_REF_END) {
        if (r->count!=2 || r->slot[1].sum<=r->slot[0].sum) return 0;
        uint64_t diff=r->slot[1].sum-r->slot[0].sum;
        b->relative.sum[id==CAL_REF_END]=diff;
        r->value=(diff+(inc[1]-inc[0]))/(2*CAL_REF_PAIRS);
        if (id==CAL_REF_END) {
            b->relative.generation=b->ohm;
            if (m->zsz && !m->hybrid) {
                double l=0,x=0;
                for (unsigned i=0;i<m->completed;i++) {
                    if (m->log[i].id==CAL_HYB_L) l=m->log[i].value;
                    if (m->log[i].id==CAL_HYB_X) x=m->log[i].value;
                }
                if (!link_gains(&b->relative,l,x)) return 0;
                b->relative.sum[0]|=CAL_K6_TAG;
            }
            if (!cal_relative_refresh(b)) return 0;
        }
        m->completed++;
        return 1;
    }
    if (id==CAL_HYB_L || id==CAL_HYB_X) {
        if ((!m->hybrid && !m->zsz) || r->count!=4) return 0;
        int64_t delta=(int64_t)r->slot[0].sum-(int64_t)r->slot[1].sum
                     -(int64_t)r->slot[2].sum+(int64_t)r->slot[3].sum;
        if (delta<=0) return 0;
        r->value=(delta+((inc[0]-inc[1])-(inc[2]-inc[3])))/(r->slot[0].samples*r->slot[0].domain);
        m->completed++;
        return 1;
    }
    if (id>=CAL_OFF_100UA && id<=CAL_OFF_10MA) {
        if (r->count!=2) return 0;
        unsigned index=2+id-CAL_OFF_100UA;
        b->off[index][0]=r->slot[0];
        b->off[index][1]=r->slot[1];
        m->off_inc[index]=inc[0]-inc[1];
        if (!cal_off_corrected(b,id,m->off_inc[index],&v,&r->value)) return 0;
        m->completed++;
        return 1;
    }
    if (id>=34) {
        unsigned i=id-34;
        enum afl2_mode mode=i<5 ? AFL2_DCV : i<12 ? AFL2_OHM4 : AFL2_OHM2;
        if (r->count!=2 || !afl2_cal_zero(mode,r->slot,&v)) return 0;
        v+=(mode==AFL2_OHM4?-1.:1.)*(inc[0]-inc[1])/(r->slot[0].samples*r->slot[0].domain);
        if (i==19) {
            v*=b->factors.cid[3]*100;
            if (!isfinite(v)) return 0;
            b->temperature[m->job]=v;
        } else {
            b->zero[m->job][mode][i<5 ? i : i<12 ? i-5 : i-12]=v;
            if (i==2 && m->job==CAL_ZERO_FRONT) put(b,25,v);
        }
    } else {
        afl2_slot balanced[4];
        const afl2_slot *inputs=r->slot;
        int bracket=m->zsz && (id==7 || id==16);
        // The OFF report refers to the final zero, before bracket averaging.
        if (id==7 || id==16) m->off_inc[id==7]=inc[2]-inc[3];
        if (bracket) {
            if (r->count!=6 || m->hybrid>1) return 0;
            // Keep the six independent trimmed sums in the report. Double
            // the common denominator to avoid rounding half a raw count.
            for (unsigned j=0;j<4;j++) {
                balanced[j]=r->slot[j];
                balanced[j].sum+=r->slot[j<2 ? j : j+2].sum;
                inc[j]+=inc[j<2 ? j : j+2];
                balanced[j].samples*=2;
            }
            inputs=balanced;
        }
        if (!afl2_cal_corrected(&b->factors,id,inputs,inc,bracket ? 4 : r->count,0,&v) ||
            (!v && (id<=16 || id==32))) return 0;
        if (id==16 || id==7) {
            b->off[id==7][0]=r->slot[2];
            b->off[id==7][1]=r->slot[3];
        }
        put(b,id,v);
        if (m->anchors && id>=7 && id<=16) {
            int64_t delta=(int64_t)inputs[0].sum-(int64_t)inputs[1].sum
                          -(int64_t)inputs[2].sum+(int64_t)inputs[3].sum;
            b->relative.d[id-7]=(delta+((inc[0]-inc[1])-(inc[2]-inc[3])))/(inputs[0].samples*inputs[0].domain);
        }
    }
    r->value=v;
    m->completed++;
    return 1;
}

int cal_zero_in_window(unsigned cid,unsigned phase,uint32_t ticks,uint32_t code)
{
    if (cid<34 || cid>52 || phase>1 || (ticks!=600000 && ticks!=500000) || code>INT32_MAX)
        return 0;
    const afl2_profile *p=&afl2_profiles[cid][phase];
    uint64_t v=(uint64_t)code*300000;
    return v>=(uint64_t)(p->center-p->tolerance)*ticks &&
           v<=(uint64_t)(p->center+p->tolerance)*ticks;
}

// Center differences in integers before squaring. With n<=16 and two
// uint32_t codes per pair even n*x-sum fits comfortably in int64_t.
static double paired_sd(const int64_t *x,unsigned n,double scale,double *value)
{
    int64_t sum=0;
    for (unsigned i=0;i<n;i++) sum+=x[i];
    if (value) *value=sum*scale/n;
    double ss=0;
    for (unsigned i=0;i<n;i++) {
        double d=x[i]*n-sum;
        ss+=d*d;
    }
    return sqrt(ss/(n-1))*fabs(scale)/n;
}

// One warm-up pair is checked, then excluded from BOTH estimators.
int cal_zero_estimate(const cal_zero_input *in,unsigned row,double *value,double *sd)
{
    return cal_zero_profile(in,row,NULL,value,sd);
}

int cal_zero_profile(const cal_zero_input *in,unsigned row,const afl2_inl *profile,double *value,double *sd)
{
    if (!in || !value || !sd || row>=CAL_ZERO_ROWS || in->kept<CAL_ZERO_MIN ||
        in->kept>CAL_ZERO_MAX || (in->hz!=50 && in->hz!=60)) return 0;
    unsigned ticks=30000000/in->hz;
    double scale=(row>=5 && row<12 ? 1.0 : -1.0)*300000/ticks;
    int64_t diff[CAL_ZERO_MAX];
    for (unsigned j=0;j<=in->kept;j++) {
        const uint32_t *p=in->raw[row][j];
        if (!cal_zero_in_window(34+row,0,ticks,p[0]) ||
            !cal_zero_in_window(34+row,1,ticks,p[1])) return 0;
        if (j) diff[j-1]=(int64_t)p[1]-p[0];
    }
    if (afl2_inl_active(profile)) {
        double mean=0,ss=0;
        for (unsigned j=1;j<=in->kept;j++) {
            const uint32_t *p=in->raw[row][j];
            double inc;
            if (!afl2_inl_pair(profile,ticks,p[1],p[0],&inc)) return 0;
            double v=(diff[j-1]+inc)*scale, d=v-mean;
            mean+=d/j;
            ss+=d*(v-mean);
        }
        *value=mean;
        *sd=sqrt(ss/(in->kept-1));
    } else *sd=paired_sd(diff,in->kept,scale,value);
    return isfinite(*value) && isfinite(*sd);
}

// CPU1 recomputes the whole set from the immutable pairs. CID53, release,
// operator review and readback remain on the existing calibration path.
int cal_use_zeros(cal_fsm *m,const cal_zero_input *in)
{
    if (!m || !in || m->action.state!=CAL_PREPARE || m->completed ||
        m->job>CAL_ZERO_REAR || m->job!=in->rear || m->domain!=AFL2_HALF_EXACT ||
        m->base!=in->bank || m->length!=20 || m->log[19].id!=53) return 0;
    cal_scatter stats={.magic=CAL_SD_V1,.kept=in->kept,.skip=1,.hz=in->hz,.count=CAL_ZERO_ROWS};
    double v[CAL_ZERO_ROWS];
    for (unsigned i=0;i<CAL_ZERO_ROWS;i++)
        if (!cal_zero_profile(in,i,&m->candidate.factors.inl,&v[i],&stats.sd[i])) return 0;
    for (unsigned i=0;i<CAL_ZERO_ROWS;i++) {
        unsigned mode=i<5 ? AFL2_DCV : i<12 ? AFL2_OHM4 : AFL2_OHM2;
        m->candidate.zero[in->rear][mode][i<5 ? i : i<12 ? i-5 : i-12]=v[i];
        m->log[i].value=v[i];
    }
    if (m->job==CAL_ZERO_FRONT) put(&m->candidate,25,v[2]);
    m->scatter=stats;
    m->completed=CAL_ZERO_ROWS;
    return 1;
}

static void accept(cal_fsm *m,uint32_t x)
{
    cal_action *a=&m->action;
    unsigned s=a->slot,n=a->repeat;
    double value=(double)x/m->domain;
    if ((m->domain==AFL2_HALF_EXACT && x>INT32_MAX) ||
        value<a->center-a->tolerance || value>a->center+a->tolerance) {
        stop(m,CAL_WINDOW);
        return;
    }
    // Warm-up pairs still undergo the same window and timing checks.
    if (a->id==7 && cal_hold(m->hybrid)) {
        // P3 only. Do not feed unpaired values into the estimator.
        unsigned limit=s ? (cal_k14_fast(m->hybrid) ? CAL_KOFF : CAL_C7_PAIRS) : cal_alt(m->hybrid) ? CAL_ALT_ON : CAL_LONG_ON;
        if (n+1<limit) route(m,s,n+1);
        else if (!s) route(m,2,0);
        else if (!finish(m) || m->completed>=m->length) stop(m,CAL_MATH);
        else route(m,0,0);
        return;
    }
    unsigned skip=m->zsz && a->id==7 && s<2 ? CAL_ZSZ_SKIP : 0;
    if (n>=skip && n-skip<10) m->raw[s&1][n-skip]=x;
    if (!(s&1)) { route(m,s+1,n); return; }
    int ref=a->id==CAL_REF_BEGIN || a->id==CAL_REF_END;
    unsigned pairs=ref ? CAL_REF_PAIRS : 10;
    unsigned total=pairs+skip;
    if (a->id==7 && m->hybrid>=CAL_HYB_C7)
        total=(m->hybrid>=CAL_HYB_LONG && s<2) ?
              (cal_alt(m->hybrid) ? CAL_ALT_ON : CAL_LONG_ON) : CAL_C7_PAIRS;
    if (n+1<total) { route(m,s-1,n+1); return; }
    cal_record *r=&m->log[m->completed];
    if ((m->job==CAL_DC && r->id==0) || (m->job==CAL_OH && r->id==1)) {
        // One SD per paired block AB, CD, ... before independent phase
        // trimming. Do not infer the uncertainty of the resulting ratio.
        int64_t diff[10];
        for (unsigned j=0;j<pairs;j++) diff[j]=(int64_t)m->raw[1][j]-m->raw[0][j];
        m->scatter.magic=CAL_SD_V1;
        m->scatter.kept=pairs;
        m->scatter.count=s/2+1;
        const afl2_inl *t=&m->candidate.factors.inl;
        if (afl2_inl_active(t)) {
            double mean=0,ss=0;
            for (unsigned j=0;j<pairs;j++) {
                double inc;
                if (m->domain!=AFL2_HALF_EXACT ||
                    !afl2_inl_pair(t,600000,m->raw[1][j],m->raw[0][j],&inc)) {
                    stop(m,CAL_MATH);
                    return;
                }
                double v=(diff[j]+inc)/m->domain,d=v-mean;
                mean+=d/(j+1);
                ss+=d*(v-mean);
            }
            m->scatter.sd[s/2]=sqrt(ss/(pairs-1));
        } else m->scatter.sd[s/2]=paired_sd(diff,pairs,1.0/m->domain,NULL);
    }
    for (unsigned i=0;i<2;i++) {
        uint32_t lo=UINT32_MAX,hi=0;
        uint64_t sum=0;
        for (unsigned j=0;j<pairs;j++) {
            uint32_t y=m->raw[i][j];
            if (y<lo) lo=y;
            if (y>hi) hi=y;
            sum+=y;
        }
        r->slot[s-1+i]=(afl2_slot){ref ? sum : sum-lo-hi,8,m->domain};
        const afl2_inl *curve=&m->candidate.factors.inl;
        double change=0;
        if (afl2_inl_active(curve)) {
            // Strict monotonicity preserves both trimmed indices, including ties.
            int low=!ref,high=!ref;
            for (unsigned j=0;j<pairs;j++) {
                uint32_t y=m->raw[i][j];
                if (low && y==lo) { low=0; continue; }
                if (high && y==hi) { high=0; continue; }
                double inc;
                if (m->domain!=AFL2_HALF_EXACT || !afl2_inl_phase_delta(curve,600000,y,&inc)) {
                    stop(m,CAL_MATH);
                    return;
                }
                change+=inc;
            }
        }
        m->phase_inc[s-1+i]=change;
    }
    if (m->zsz && (r->id==16 || r->id==7)) {
        if (s==5) { route(m,0,0); return; }
        if (s==1) { route(m,2,0); return; }
        r->count=6;
    } else r->count=s+1;
    if (((r->id==CAL_HYB_L || r->id==CAL_HYB_X) && s==1) ||
        (r->id<CAL_OFF_100UA && s<7 && afl2_profiles[r->id][s+1].count)) { route(m,s+1,0); return; }
    if (!finish(m)) { stop(m,CAL_MATH); return; }
    if (m->completed<m->length && m->log[m->completed].id==5 && !finish(m)) {
        stop(m,CAL_MATH);
        return;
    }
    if (m->completed==m->length) stop(m,CAL_OK);
    else {
        unsigned next=m->log[m->completed].id;
        route(m,m->zsz && (next==16 || next==7) ? 4 : 0,0);
    }
}

int cal_cancel(cal_fsm *m,uint64_t t)
{
    if (!m || m->action.ticket!=t) return 0;
    switch (m->action.state) {
    case CAL_PREPARE: case CAL_ROUTE: case CAL_SAMPLE: stop(m,CAL_CANCELLED); break;
    case CAL_RESTORE: if (!m->error) m->error=CAL_CANCELLED; break;
    case CAL_REVIEW: case CAL_VERIFY:
        m->error=CAL_CANCELLED;
        transition(m,CAL_ABORT);
        break;
    default: return 0;
    }
    return 1;
}

unsigned cal_requirements(const cal_bank *b)
{
    unsigned mask=CAL_BOUND|CAL_FRAM;
    if (b->external==b->generation) {
        mask|=CAL_NAND_A|CAL_NAND_B|CAL_INHERITED;
        if (b->dc!=b->generation) mask|=CAL_COMPATIBLE;
    }
    return mask;
}

int cal_ack(cal_fsm *m,uint64_t t,int ok,uint32_t sample)
{
    if (!m || t!=m->action.ticket) return 0;
    enum cal_state state=m->action.state;
    if (state<CAL_PREPARE || state>CAL_REVIEW) return 0;
    if (state==CAL_RESTORE) {
        if (!ok) m->error=CAL_IO;
        transition(m,!ok ? CAL_FAULT : m->error ? CAL_ABORT : CAL_REVIEW);
    } else if (state==CAL_REVIEW) {
        if (m->hybrid && ok) return 0;
        if (!ok) m->error=CAL_CANCELLED;
        transition(m,ok ? CAL_VERIFY : CAL_ABORT);
        if (ok) {
            m->action.required=cal_requirements(&m->candidate);
        }
    } else if (!ok) stop(m,CAL_IO);
    else if (state==CAL_PREPARE) route(m,0,0);
    else if (state==CAL_ROUTE) {
        m->action.ticket++;
        m->action.state=CAL_SAMPLE;
        m->action.count=1;
        m->action.op[0].kind=m->action.op[0].mask=0;
        m->action.op[0].word=0x7000;
        m->action.delay=m->action.cew=0;
    } else accept(m,sample);
    return 1;
}

static int same(const cal_bank *a,const cal_bank *b)
{
    if (memcmp(&a->relative,&b->relative,sizeof a->relative)) return 0;
    for (unsigned i=0;i<5;i++) for (unsigned j=0;j<2;j++) {
        const afl2_slot *l=&a->off[i][j], *r=&b->off[i][j];
        if (l->sum!=r->sum || l->domain!=r->domain || l->samples!=r->samples) return 0;
    }
    const afl2_transfer *u=&a->factors.transfer, *v=&b->factors.transfer;
    if (!afl2_transfer_valid(u) || !afl2_transfer_valid(v) ||
        u->kind!=v->kind || u->present!=v->present ||
        u->source_generation!=v->source_generation) return 0;
    for (unsigned i=0;i<AFL2_TRANSFER_ROWS;i++)
        if ((u->present & (1u<<i)) && u->factor[i]!=v->factor[i]) return 0;
    const afl2_inl *x=&a->factors.inl, *y=&b->factors.inl;
    if (!afl2_inl_valid(x) || !afl2_inl_valid(y) ||
        x->count!=y->count || x->source_generation!=y->source_generation) return 0;
    for (unsigned i=0;i<x->count;i++)
        if (x->point[i].x!=y->point[i].x ||
            x->point[i].correction!=y->point[i].correction) return 0;
    if (a->generation!=b->generation || a->external!=b->external ||
        a->dc!=b->dc || a->ohm!=b->ohm || a->factors.present!=b->factors.present) return 0;
    for (unsigned i=0;i<34;i++)
        if ((a->factors.present&BIT(i)) && a->factors.cid[i]!=b->factors.cid[i]) return 0;
    for (unsigned s=0;s<2;s++) {
        if (a->temperature[s]!=b->temperature[s] ||
            a->zero_generation[s]!=b->zero_generation[s]) return 0;
        for (unsigned k=0;k<3;k++)
            for (unsigned j=0;j<7;j++)
                if (a->zero[s][k][j]!=b->zero[s][k][j]) return 0;
    }
    return 1;
}

int cal_publish(cal_fsm *m,uint64_t t,cal_bank *active,const cal_bank *readback,
                unsigned verified)
{
    if (!m || m->hybrid || m->action.state!=CAL_VERIFY || t!=m->action.ticket ||
        !active || active==&m->candidate) return 0;
    if (active->generation!=m->base) m->error=CAL_CONFLICT;
    else if (((verified&m->action.required)!=m->action.required &&
              !((m->job==CAL_DC || m->job==CAL_OH || m->job<=CAL_ZERO_REAR) &&
                verified==((m->action.required&~CAL_FRAM)|CAL_S9_EXTERNAL)) &&
              !((m->job==CAL_ICALDC || m->job==CAL_ICALOH || m->job==CAL_ICAL) &&
                verified==(CAL_BOUND|CAL_S9_ACAL) && m->candidate.external==active->external)) ||
             !readback || readback==&m->candidate || !same(&m->candidate,readback))
        m->error=CAL_READBACK;
    if (m->error) { transition(m,CAL_ABORT); return 0; }
    *active=m->candidate;
    transition(m,CAL_DONE);
    return 1;
}

// CPU1 verifies the profile and ACAL as one unit after storage readback.
int cal_publish_profile(cal_fsm *m,uint64_t t,cal_bank *active,const cal_bank *copy)
{
    if (!m || !active || !copy || m->action.ticket!=t || m->action.state!=CAL_VERIFY ||
        m->domain!=AFL2_HALF_EXACT || m->error || m->hybrid ||
        m->completed!=m->length || active->generation!=m->base ||
        copy==&m->candidate || active==&m->candidate || !valid(copy) ||
        !same(&m->candidate,copy) || !cal_relative_valid(copy) ||
        (!afl2_inl_active(&active->factors.inl) && !afl2_inl_active(&copy->factors.inl)) ||
        (active->factors.inl.source_generation!=copy->factors.inl.source_generation &&
         (m->job!=CAL_ICAL || !m->zsz || copy->ohm!=copy->generation || copy->dc!=copy->generation))) {
        if (m) transition(m,CAL_ABORT);
        return 0;
    }
    *active=m->candidate;
    transition(m,CAL_DONE);
    return 1;
}

int cal_publish_ram(cal_fsm *m,uint64_t t,cal_bank *active,const cal_bank *copy)
{
    if (!m || !active || !copy || m->action.ticket!=t || m->action.state!=CAL_REVIEW ||
        m->job!=CAL_ICAL || m->domain!=AFL2_HALF_EXACT || m->error ||
        m->completed!=17 || m->length!=17 || active->generation!=m->base ||
        m->candidate.external!=active->external || m->candidate.dc!=m->base+1 ||
        m->candidate.ohm!=m->base+1 || copy==&m->candidate || active==&m->candidate ||
        !valid(copy) || !same(&m->candidate,copy)) return 0;
    *active=m->candidate;
    transition(m,CAL_DONE);
    return 1;
}

unsigned cal_expand(const cal_action *a,cal_shadow *shadow,uint16_t out[32])
{
    if (!a || !shadow || !out || a->count>16) return 0;
    if (a->state==CAL_SAMPLE) { out[0]=0x7000; return 1; }
    if (a->state!=CAL_ROUTE) return 0;
    unsigned n=0;
    for (unsigned i=0;i<a->count;i++) {
        unsigned w=a->op[i].word,reg=w>>8;
        if (reg>=32) return 0;
        unsigned old=shadow->reg[reg],target=w|(old&a->op[i].mask);
        if (!a->op[i].kind) out[n++]=target;
        else if ((old^target)&15) {
            // Only 0800/FC appears in the phase catalog.
            if (target&12) out[n++]=0x800|(target&12);
            out[n++]=0x800;
        }
        shadow->reg[reg]=target;
    }
    return n;
}
