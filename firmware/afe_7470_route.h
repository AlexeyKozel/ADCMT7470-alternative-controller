// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef AFE_7470_ROUTE_H
#define AFE_7470_ROUTE_H
#include "afe_cal_fsm.h"

// Functional values in ohms, microamps and V/V. Only qualified tuples
// are selectable. Connection (K6) and excitation (0C) are independent.
typedef struct {
    unsigned ohms, microamps, gain, connected;
} afe_reference;

typedef struct {
    unsigned ladder_relay, k6, pin, microamps, gain;
} afe_elements;

typedef struct {
    uint16_t relay, profile, drive, gain;
} afe_7470_words;

typedef struct { uint16_t low, high; } afe_u1;

// Times of observed CMDT events, not feedback from contacts. A zero time is unknown.
// Two observations are necessary to establish a change. Rewrites still cost time.
typedef struct {
    uint64_t mux_write,gain_write,gain_change,profile_write,drive_change,k6_change;
    uint16_t profile,drive,relay,gain;
} afe_7470_history;

static inline void afe_7470_observe(afe_7470_history *h,uint16_t w,uint64_t t)
{
    switch (w>>8) {
    case 9:
        if (h->relay && ((h->relay^w)&2)) h->k6_change=t;
        h->relay=w;
        break;
    case 11:
        h->profile=w;
        h->profile_write=t;
        break;
    case 12:
        if (h->drive && h->drive!=w) h->drive_change=t;
        h->drive=w;
        break;
    case 16: case 17:
        h->mux_write=t;
        break;
    case 19:
        if (h->gain && h->gain!=w) h->gain_change=t;
        h->gain=w;
        h->gain_write=t;
        break;
    }
}

// Reset 10/11 before applying these two select words. Keep 11.7 set.
static inline int afe_7470_u1(unsigned pin,afe_u1 *out)
{
    static const unsigned bank[]={0,64,64,64,32,32,32,16,16,16,16,32,64};
    if (!pin || pin>12) return 0;
    unsigned bit=1u<<(pin-1);
    *out=(afe_u1){0x1000|(bit&255),0x1180|bank[pin]|(bit>>8)};
    return 1;
}

static inline unsigned afe_gain_code(unsigned gain)
{
    return gain==1 ? 4 : gain==10 ? 2 : gain==100 ? 1 : 0;
}

// Normal measurement targets. Keep the reducer's independent phase checks.
typedef struct {
    unsigned pin,gain,microamps,selector;
} afe_7470_target;

static inline int afe_7470_measurement(const afl2_request *r,unsigned vref,afe_7470_target *out)
{
    static const unsigned vg[]={100,10,1,10,1},rg[]={100,10,10,1,1,1,1};
    static const unsigned ua[]={10000,10000,1000,1000,100,10,1};
    if (!r || !out || vref>1) return 0;
    unsigned j=r->index;
    if (r->mode==AFL2_DCV) {
        if (j>=5 || (vref && (j!=2 || !r->az || r->automatic))) return 0;
        *out=(afe_7470_target){vref ? 9 : j<3 ? 7 : 11,vg[j],0,j<3 ? 0xa01 : 0xa02};
    } else {
        if (vref || j>=7 || (r->mode!=AFL2_OHM2 && r->mode!=AFL2_OHM4)) return 0;
        unsigned four=r->mode==AFL2_OHM4;
        *out=(afe_7470_target){four ? 5 : 7,rg[j],ua[j],four ? 0xa05 : 0xa0d};
    }
    return 1;
}

// 2 mA shares its enable word with 1 mA, but has a distinct profile.
static inline int afe_7470_source(unsigned ua,unsigned enabled,uint16_t *profile,uint16_t *drive)
{
    static const struct { unsigned ua; uint16_t bias,on; } sources[]={
        {1,0xb09,0xc27},{10,0xb29,0xc26},{100,0xb49,0xc25},
        {1000,0xb69,0xc08},{2000,0xb6d,0xc08},{10000,0xb89,0xc10}
    };
    if (enabled>1) return 0;
    for (unsigned i=0;i<sizeof sources/sizeof *sources;i++) {
        if (sources[i].ua!=ua) continue;
        *profile=sources[i].bias;
        *drive=enabled ? sources[i].on : 0xc00;
        return 1;
    }
    return 0;
}

static const struct { unsigned id; afe_reference request; } afe_ladder_routes[]={
    {10,{10000,1000,1,1}}, {14,{1000,1000,10,1}}, {CAL_HYB_X,{1000,100,100,1}},
    {11,{1000,2000,1,1}}, {13,{100,2000,10,1}}, {12,{100,10000,10,1}},
    {CAL_HYB_L,{100,10000,1,1}}, {9,{10000,100,10,1}}, {15,{100000,100,1,1}},
    {8,{100000,10,10,1}}, {16,{1000000,10,1,1}}, {7,{1000000,1,10,1}}
};
enum { AFE_LADDER_COUNT=sizeof afe_ladder_routes/sizeof *afe_ladder_routes };

static inline int afe_ladder_reference(unsigned id,afe_reference *r)
{
    for (unsigned i=0;i<AFE_LADDER_COUNT;i++)
        if (afe_ladder_routes[i].id==id) {
            *r=afe_ladder_routes[i].request;
            return 1;
        }
    return 0;
}

static inline int afe_map_ladder(afe_reference r,afe_elements *out)
{
    unsigned relay,pin;
    switch (r.ohms) {
    case 100:     relay=17; pin=1; break;
    case 1000:    relay=16; pin=1; break;
    case 10000:   relay=15; pin=1; break;
    case 100000:  relay=14; pin=2; break;
    case 1000000: relay=13; pin=3; break;
    default: return 0;
    }
    if (r.connected>1 || (!r.connected && relay!=13)) return 0;
    *out=(afe_elements){relay,r.connected,pin,r.microamps,r.gain};
    return 1;
}

static inline int afe_ladder_elements(afe_reference r,afe_elements *out)
{
    // Reject unqualified combinations even if each individual field is legal.
    unsigned i=0;
    for (;i<AFE_LADDER_COUNT;i++) {
        const afe_reference *allowed=&afe_ladder_routes[i].request;
        if (r.ohms==allowed->ohms && r.microamps==allowed->microamps && r.gain==allowed->gain)
            break;
    }
    if (i==AFE_LADDER_COUNT) return 0;
    return afe_map_ladder(r,out);
}

static inline int afe_encode_ladder(afe_elements e,unsigned enabled,afe_7470_words *out)
{
    unsigned code=afe_gain_code(e.gain);
    if (!code || e.ladder_relay<13 || e.ladder_relay>17 || e.k6>1 ||
        !afe_7470_source(e.microamps,enabled,&out->profile,&out->drive)) return 0;
    out->relay=0x900|(1u<<(e.ladder_relay-11))|(e.k6<<1);
    out->gain=0x1300|code;
    return 1;
}

// Diagnostic routes are selected by validated procedure, never by raw CMDT.
// Keep this allowlist separate from the publishable ladder.
enum { AFE_OFF=0x0c00, AFE_NEUTRAL=0x0a00, AFE_K5=0x0a04, AFE_RELEASE=0x0900 };

static inline int afe_mux_list(unsigned pin,uint16_t words[4])
{
    afe_u1 u;
    if (!afe_7470_u1(pin,&u)) return 0;
    words[0]=0x1000; words[1]=0x1180;
    words[2]=u.low; words[3]=u.high;
    return 1;
}

static inline int afe_diag_c7(unsigned h,unsigned slot,unsigned repeat,afe_elements *out)
{
    static const afe_reference matrix[]={
        {100000,1,10,1},{100000,1,100,1},{100000,10,1,1},
        {100000,10,10,1},{1000000,10,1,1}
    };
    if (slot>3) return 0;
    afe_reference r={1000000,1,1,1};
    if (cal_matrix(h)) {
        if (slot&1) return 0;
        r=matrix[h-CAL_M3];
    } else if (cal_edges(h)) {
        r.microamps=h>=CAL_OFF10 ? 10 : 1;
    } else if (h>=CAL_FAST1 && h<=CAL_KBASE10) {
        r.microamps=cal_fast_ten(h) ? 10 : 1;
        if (cal_k14_fast(h)) r.ohms=100000;
    } else if (cal_alt(h)) {
        if (slot<2 && !(repeat/8%2)) r.microamps=10;
    } else if (h!=CAL_HIST_LOW && h!=CAL_HIST_C && h!=CAL_HIST_D) return 0;
    if ((slot&1) && cal_hold(h)) return 0;
    return afe_map_ladder(r,out);
}

static inline int afe_diag_k6(unsigned h,unsigned connected,afe_7470_words *out)
{
    unsigned ua;
    if (cal_join(h)) ua=((h-CAL_JOIN)&1) ? 10 : 1;
    else if (cal_iso(h)) ua=((h-CAL_ISO)&2) ? 10 : 1;
    else if (cal_abba(h)) ua=h==CAL_ABBA1 ? 1 : h==CAL_ABBA10 ? 10 : 100;
    else if (h==CAL_COIL) ua=1;
    else return 0;
    afe_elements e;
    return afe_map_ladder((afe_reference){1000000,ua,1,connected},&e) &&
           afe_encode_ladder(e,cal_join(h)||cal_iso(h),out);
}

static inline int afe_7470_k6(afe_reference r,afe_7470_words *out)
{
    afe_elements e;
    if (r.ohms!=1000000 ||
        !((r.microamps==10 && r.gain==1) || (r.microamps==1 && r.gain==10))) return 0;
    return afe_ladder_elements(r,&e) && afe_encode_ladder(e,1,out);
}

// Keep terminal actions and window/timing policy in the enclosing FSM.
// Apply masks after synthesis, including 11.7 inherited from the reset.
static inline int afe_element_phase(afe_elements e,unsigned slot,cal_action *a)
{
    afe_7470_words w;
    afe_u1 u;
    if (slot>=4 || a->count!=(slot ? 10u : 11u) ||
        !afe_encode_ladder(e,slot<2,&w) || !afe_7470_u1(slot&1 ? 8 : e.pin,&u)) return 0;
    const uint16_t words[]={w.profile,w.drive,0x1000,0x1180,u.low,u.high,0x1200,w.gain,0xa04,w.relay};
    static const uint16_t masks[]={0,0xc0,0,0,0,0x80,0xf8,0xf8,0xc0,0x80};
    for (unsigned j=0;j<10;j++) {
        unsigned k=a->count-10+j;
        if (a->op[k].kind || a->op[k].mask!=masks[j]) return 0;
        a->op[k].word=words[j]&~masks[j];
    }
    return 1;
}

static inline int afe_ladder_phase(unsigned id,unsigned slot,cal_action *a)
{
    afe_reference r;
    afe_elements e;
    return afe_ladder_reference(id,&r) && afe_ladder_elements(r,&e) &&
           afe_element_phase(e,slot,a);
}

enum { K6_MOTION_TICKS=2500000, K6_ENABLE_TICKS=3200 };
typedef struct {
    afe_7470_words target;
    uint16_t setup[3];
    unsigned configure, move, delay;
} afe_k6_plan;

// Validate the full transition against the last confirmed shadow before emission.
static inline int afe_plan_k6(afe_reference r,const cal_shadow *s,
                              unsigned slot,unsigned repeat,unsigned delay,afe_k6_plan *out)
{
    afe_k6_plan p={.delay=delay};
    if (!afe_7470_k6(r,&p.target) || slot>=6 || r.connected!=(slot<2) ||
        repeat>=10u+(r.microamps==1 && slot<2 ? CAL_ZSZ_SKIP : 0) ||
        s->reg[10]!=0x0a04) return 0;
    const uint16_t *v=s->reg;
    if (!(slot&1) && !repeat) {
        if (v[16]!=0x1080 || v[17]!=0x1190) return 0; // P8 during motion
        if (slot==4) {
            if (r.microamps==10 ? (v[9]!=0x090a || v[12]!=0x0c00) :
                                  (v[9]!=0x0904 || v[12]!=0x0c26)) return 0;
            p.configure=1;
            p.setup[0]=p.target.relay;
            p.setup[1]=p.target.profile;
            p.setup[2]=p.target.gain;
        } else {
            if (v[9]!=(p.target.relay^2) || delay<=K6_MOTION_TICKS) return 0;
            p.move=1;
            p.delay-=K6_MOTION_TICKS;
        }
    } else if (v[9]!=p.target.relay) return 0;
    if (!p.configure && (v[11]!=p.target.profile || v[12]!=p.target.drive ||
                         v[19]!=p.target.gain)) return 0;
    *out=p;
    return 1;
}
#endif
