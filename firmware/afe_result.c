#include "afe_result.h"

static uint64_t tick(const afl2_event *e)
{
    return ((uint64_t)e->time_hi << 32) | e->time_lo;
}

static int matches(const afl2_plan *p, const afl2_event *e, uint16_t next)
{
    static const uint16_t fields[12] = {
        [1]=0xc001, [4]=0xa008, [5]=0xa010, [7]=0x9040, [8]=0x9080, [9]=0x9100, [11]=0xa400
    };
    static const uint8_t types[] = {
        AFL2_EV_MARK, AFL2_EV_CMDT, AFL2_EV_CMDT, AFL2_EV_CMDT, AFL2_EV_CMDT,
        AFL2_EV_CMDT, AFL2_EV_CMDT, AFL2_EV_ADTRG, AFL2_EV_ADDT_START, AFL2_EV_ADDT
    };
    if (p->restore>1 || p->reuse>p->restore || p->early>p->restore) return 0;
    if (p->restore) {
        if (p->count<2 || p->count>23) return 0;
        unsigned sig=p->phase[p->count-2]&255, pin=sig&15;
        if ((pin!=7 && pin!=9 && pin!=11) || (p->phase[p->count-1]&255)!=((sig&240)|8)
            || (p->reuse && (p->phase[0]&255)!=sig)) return 0;
    }
    uint16_t seq = (uint16_t)(next - afl2_events(p));
    uint64_t last = 0;
    for (unsigned i=0; i<p->count+p->restore; ++i) {
        unsigned tail=i==p->count, skip=!i && p->reuse;
        uint32_t phase = p->phase[tail ? i-2 : i], pin = phase & 15, gain = phase >> 4 & 15;
        uint32_t settle = phase >> 8, check;
        if (!afl2_phase(pin,gain,settle,&check) || check != phase) return 0;
        uint32_t data[] = {
            ((uint32_t)p->tag << 8) | i, 0x1000, 0x1180,
            0x1000 | (fields[pin] & 255), 0x1100 | (fields[pin] >> 8),
            0x1300 | gain, 0x7000, 0, 0, 0
        };
        const afl2_event *base=e;
        unsigned shifted=i && afl2_edge(p,i-1);
        unsigned edge=!tail && afl2_edge(p,i);
        for (unsigned j=tail; j<(tail ? 6u : 10u); ++j) {
            if (skip && j && j<=5) continue;
            if (j==1 && shifted) continue;
            if (j==9 && edge) {
                if (e->type_flags_seq!=((AFL2_EV_CMDT<<24)|seq) || e->data!=0x1000 ||
                    tick(e)<=last) return 0;
                last=tick(e++);
                ++seq;
            }
            uint32_t h = e->type_flags_seq;
            if (!i && j==9) h &= ~UINT32_C(0x20000); // FIRST_AFTER_RST
            if (h != (((uint32_t)types[j] << 24) | seq) || (j!=9 && e->data != data[j]) ||
                tick(e) < p->earliest || ((i || j) && tick(e) <= last)) return 0;
            ++seq;
            last = tick(e++);
        }
        if (!tail) {
            const afl2_event *rx=e-2-edge;
            if (tick(rx-2)-tick(skip ? base : rx-3) < settle || tick(rx-1)-tick(rx-2) < p->gap ||
                tick(rx)-tick(rx-1) < p->minimum ||
                tick(e-1)-tick(rx-1) > (uint64_t)p->deadline+1) return 0;
        }
    }
    return 1;
}

int afl2_check_events(const afl2_service *s, const afl2_plan *p,
                       const afl2_event *events, unsigned n)
{
    return s && s->log.initialized && p && events && p->tag && p->count &&
           p->count <= AFL2_SEQ_MAX && p->minimum && p->minimum < p->deadline &&
           n == afl2_events(p) && !s->loss && s->have_next && matches(p,events,s->next);
}

int afl2_result(afl2_service *s, const afl2_plan *p, const afl2_event *events,
                unsigned n, enum afl2_decision decision, int ownership_confirmed)
{
    if (!s || !s->log.initialized) return -1;
    if ((decision != AFL2_FINISH && decision != AFL2_RERANGE) ||
        ownership_confirmed != 1 || !afl2_check_events(s,p,events,n)) return 0;

    afl2_log *io = &s->log;
    uint32_t epoch, serial, action, seq, status, fault, levels, drops;
    uint32_t deadline, gap, minimum, lo, hi;
#define READ(reg, dest) if (io->read(io->context, AFL2_REG_##reg, &(dest))) goto uncertain
    READ(TR_EPOCH, epoch);
    READ(TR_SERIAL, serial);
    READ(TR_ACTION, action);
    READ(SEQ_CTRL, seq);
    READ(STATUS, status);
    READ(FAULT, fault);
    READ(LEVELS, levels);
    READ(DROP_COUNT, drops);
    READ(ADDT_DL, deadline);
    READ(SEQ_GAP, gap);
    READ(SEQ_MIN, minimum);
    READ(TIME_LO, lo);
    READ(TIME_HI, hi);
#undef READ
    uint32_t report = ((uint32_t)p->tag << 16) | (p->count << 8) |
                      (p->count << 3) | AFL2_SEQ_DONE;
    if (drops) s->loss = 1;
    if (epoch!=p->epoch || serial!=p->serial ||
        (action & 0xff) != (AFL2_TR_CONFIGURED | AFL2_TR_OWNED | 5) ||
        seq!=report || (status & 0xe7ff)!=0x40 || fault || levels || s->loss ||
        deadline!=p->deadline || gap!=p->gap || minimum!=p->minimum ||
        tick(events+n-1) > (((uint64_t)hi<<32) | lo)) return 0;

    // TR_RESULT is the commit point. Never replay it after an uncertain response.
    uint32_t result = p->tag | (decision==AFL2_RERANGE ? AFL2_TR_RETRY : 0);
    uint32_t cleared;
    if (io->write(io->context,AFL2_REG_TR_EPOCH,p->epoch) ||
        io->write(io->context,AFL2_REG_TR_SERIAL,p->serial) ||
        io->write(io->context,AFL2_REG_TR_RESULT,result) ||
        io->write(io->context,AFL2_REG_SEQ_CTRL,0) ||
        io->read(io->context,AFL2_REG_SEQ_CTRL,&cleared) || cleared) goto uncertain;
    return 1;
uncertain:
    io->initialized = 0;
    return -1;
}
