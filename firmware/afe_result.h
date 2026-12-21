#ifndef ADC7470_AFE_RESULT_H
#define ADC7470_AFE_RESULT_H
#include "afe_service.h"

// Retain from admission. Never reconstruct ownership from a late DONE.
typedef struct {
    uint64_t earliest;
    uint32_t epoch, serial, deadline, gap, minimum;
    uint16_t tag, count;
    uint32_t off_gain, off_code; // CPU only. Zero gain requires a fresh scan for AZ OFF.
    uint32_t phase[AFL2_SEQ_MAX];
    unsigned vref_input; // CPU only, explicitly authorizes P9 instead of P7
    unsigned restore, reuse, early; // ARM_PLAN bits 21, 22 and 23
} afl2_plan;

static inline unsigned afl2_events(const afl2_plan *p)
{
    return 10u*p->count+5u*p->restore-5u*p->reuse;
}

// An early 1000 moves from after the next MARK to before this ADDT.
// The three initial P8 scans are not paired zeros.
static inline unsigned afl2_edge(const afl2_plan *p,unsigned i)
{
    if (!p->early || !i || (p->phase[i]&15)!=8) return 0;
    unsigned pin=p->phase[i-1]&15;
    return (pin==7 || pin==9 || pin==11) && !((p->phase[i]^p->phase[i-1])&240);
}

static inline unsigned afl2_mark_at(const afl2_plan *p,unsigned i)
{
    return 10u*i-(i ? 5u*p->reuse : 0)+(i ? afl2_edge(p,i-1) : 0);
}

static inline unsigned afl2_rx_at(const afl2_plan *p,unsigned i)
{
    return 10u*i+8-5u*p->reuse;
}

static inline unsigned afl2_sample_at(const afl2_plan *p,unsigned i)
{
    return afl2_rx_at(p,i)+1+afl2_edge(p,i);
}

enum afl2_decision { AFL2_FINISH = 1, AFL2_RERANGE = 2 };

// Event checks only. The final MMIO checks still belong to afl2_result.
int afl2_check_events(const afl2_service *, const afl2_plan *, const afl2_event *, unsigned);

// For managed blocks with SEQ_MIN > 0. Caller establishes analog ownership,
// assesses the samples and supplies the original, immutable plan and events.
// 1 committed and cleared, 0 rejected before writes, -1 stop and reconcile PL.
int afl2_result(afl2_service *s, const afl2_plan *p, const afl2_event *events,
                unsigned n, enum afl2_decision decision, int ownership_confirmed);
#endif
