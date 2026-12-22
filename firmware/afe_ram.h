// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef AFE_RAM_H
#define AFE_RAM_H
#include "afe_7470_route.h"

// No host addresses, raw CMDT, jumps, or persistent operations.
enum { RAM_LIMIT=64, RAM_ROWS=400 };
enum ram_kind { RAM_CURRENT, RAM_SOURCE, RAM_K6, RAM_GAIN, RAM_MUX,
                RAM_WAIT, RAM_READ, RAM_AZ };
typedef struct { unsigned kind,value,period; } ram_op;
typedef struct { unsigned ohms,count; ram_op ops[RAM_LIMIT]; } ram_program;
typedef struct {
    unsigned pc,left,rows,ua,enabled,connected,gain,pin;
} ram_cursor;
typedef struct {
    unsigned n,us,sample,period;
    uint16_t w[4];
} ram_step;

static inline ram_cursor ram_initial(void)
{
    return (ram_cursor){.ua=1,.connected=1,.gain=1,.pin=8};
}

static inline int ram_route(const ram_program *p,const ram_cursor *c,afe_7470_words *w)
{
    unsigned k13=p->ohms==1000000;
    if ((!k13 && p->ohms!=100000) || (c->ua!=1 && c->ua!=10) ||
        (c->pin!=8 && c->pin!=(k13 ? 3u : 2u)) ||
        (c->gain!=1 && c->gain!=10 && c->gain!=100) ||
        (k13 && c->gain==100) || c->ua*c->gain>(k13 ? 10u : 100u)) return 0;
    afe_elements e;
    return afe_map_ladder((afe_reference){p->ohms,c->ua,c->gain,c->connected},&e) &&
           afe_encode_ladder(e,c->enabled,w);
}

// Expand the same bounded stream for preflight and execution. Each AZ pair
// explicitly selects the signal then P8. READ leaves the current pin alone.
static inline int ram_next(const ram_program *p,ram_cursor *c,ram_step *s)
{
    if (c->pc>=p->count || p->count>RAM_LIMIT) return 0;
    ram_op op=p->ops[c->pc];
    unsigned v=op.value;
    *s=(ram_step){0};
    unsigned reuse=0;
    if (op.period && (op.kind!=RAM_AZ || op.period<320000 || op.period>600000)) return 0;
    switch (op.kind) {
    case RAM_CURRENT:
        if (c->enabled) return 0;
        c->ua=v;
        break;
    case RAM_SOURCE:
        if (v>1) return 0;
        c->enabled=v;
        break;
    case RAM_K6:
        if (p->ohms!=1000000 || v>1) return 0;
        c->connected=v;
        break;
    case RAM_GAIN:
        if (c->pin!=8) return 0;
        c->gain=v;
        break;
    case RAM_MUX: c->pin=v; break;
    case RAM_WAIT:
        if (!v || v>180000000) return 0;
        s->us=v;
        break;
    case RAM_READ:
    case RAM_AZ:
        if (!v || v>RAM_ROWS || c->rows>=RAM_ROWS) return 0;
        if (op.period) {
            if (c->left) s->period=op.period;
            else reuse=c->pin!=8; // Preselected before the edge, as in JSR.
        }
        if (!c->left) c->left=v*(op.kind==RAM_AZ ? 2 : 1);
        if (op.kind==RAM_AZ) c->pin=(c->left&1) ? 8 : p->ohms==1000000 ? 3 : 2;
        c->left--;
        c->rows++;
        s->sample=1;
        break;
    default: return 0;
    }
    afe_7470_words w;
    if (!ram_route(p,c,&w)) return 0;
    if (reuse) return 1;
    if (op.kind==RAM_MUX || op.kind==RAM_AZ) {
        s->n=4; s->us=5000;
        if (!afe_mux_list(c->pin,s->w)) return 0;
    } else if (op.kind!=RAM_WAIT && op.kind!=RAM_READ) {
        s->n=1; s->us=50000;
        s->w[0]=op.kind==RAM_CURRENT ? w.profile : op.kind==RAM_SOURCE ? w.drive :
                op.kind==RAM_K6 ? w.relay : w.gain;
    }
    if (!c->left) c->pc++;
    return 1;
}

static inline unsigned ram_validate(const ram_program *p)
{
    if (!p->count || p->count>RAM_LIMIT) return 0;
    ram_cursor c=ram_initial();
    ram_step s={0};
    unsigned words=9; // timing prefix in first row, plus a reserved 7000
    uint64_t delay=0,open=0;
    while (c.pc<p->count) {
        if (!ram_next(p,&c,&s)) return 0;
        words+=s.n;
        if (words>=32) return 0;
        if (s.sample) words=0;
        delay+=s.period ? s.period-200000 : s.us;
        if (delay>240000000) return 0;
        if (c.enabled && !c.connected) {
            open+=s.period ? s.period+110000 : s.us+(s.sample ? 310000 : 0);
            if (open>10050000) return 0;
        } else open=0;
    }
    return s.sample ? c.rows : 0;
}
#endif
