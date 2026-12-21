#include "afe_service.h"

static int failed(afl2_service *s)
{
    s->log.initialized = 0;
    return -1;
}

#define READ(reg, dest) do { if (s->log.read(s->log.context, AFL2_REG_##reg, &(dest))) return failed(s); } while (0)
#define WRITE(reg, value) do { if (s->log.write(s->log.context, AFL2_REG_##reg, (value))) return failed(s); } while (0)

int afl2_service_open(afl2_service *s)
{
    uint32_t hz;
    if (!s || !afl2_log_open(&s->log)) return 0;
    if (s->log.read(s->log.context, AFL2_REG_HZ, &hz) || hz != 50000000) {
        s->log.initialized = 0;
        return 0;
    }
    s->loss = s->have_next = 0;
    return 1;
}

int afl2_poll(afl2_service *s, afl2_snapshot *out, afl2_event *events,
              unsigned capacity, afl2_log_record *records, unsigned log_capacity)
{
    uint32_t a, b, lo, hi;
    if (!out) return -1;
    *out = (afl2_snapshot){0};
    if (!s || !s->log.initialized || (capacity && !events) || (log_capacity && !records))
        return -1;
    while (out->events < capacity) {
        READ(LEVELS, out->levels);
        if (out->levels >> 16 > 256) return failed(s);
        if (!(out->levels >> 16)) break;
        READ(EVT0, a);
        READ(EVT1, b);
        READ(EVT2, lo);
        READ(EVT3, hi);
        WRITE(POP, 1);
        events[out->events++] = (afl2_event){a, b, lo, hi};
        if (s->have_next && s->next != (uint16_t)a) s->loss = 1;
        s->next = (uint16_t)(a + 1);
        s->have_next = 1;
    }
    while (out->records < log_capacity) {
        int rc = afl2_log_next(&s->log, &records[out->records]);
        if (rc < 0) return failed(s);
        if (!rc) break;
        ++out->records;
    }
    READ(LOG_LEVEL, out->log_level);
    READ(LOG_DROPS, s->log.drops);
    if (s->log.drops) s->log.loss = 1;
    READ(DROP_COUNT, out->drops);
    if (out->drops) s->loss = 1;
    READ(STATUS, out->status);
    READ(FAULT, out->fault);
    READ(SEQ_CTRL, out->report);
    READ(TR_ACTION, out->action);
    READ(LEVELS, out->levels);
    if (out->log_level > 256 || out->levels >> 16 > 256) return failed(s);
    if (out->levels >> 16) out->causes |= AFL2_IRQ_EVENTS;
    if (out->fault & 255) out->causes |= AFL2_IRQ_FAULT;
    if (out->report & (AFL2_SEQ_FAILED | AFL2_SEQ_DONE)) out->causes |= AFL2_IRQ_REPORT;
    if (out->action & AFL2_TR_PENDING) out->causes |= AFL2_IRQ_PLAN;
    return 1;
}

int afl2_cancel(afl2_service *s)
{
    uint32_t enabled;
    if (!s || !s->log.initialized) return -1;
    READ(CTRL, enabled);
    if (enabled != AFL2_ENABLE) return 0;
    WRITE(CTRL, AFL2_ENABLE | AFL2_ABORT);
    return 1;
}

int afl2_stop_recovered(afl2_service *s, uint32_t recovered_epoch)
{
    afl2_snapshot snap;
    uint32_t epoch, action;
    if (afl2_poll(s, &snap, 0, 0, 0, 0) < 0) return -1;
    // STATUS requires ENABLE and rst_since_desync, allows first_after_rst.
    if ((snap.status & ~UINT32_C(0x1000)) != 0x840 || snap.fault || snap.report ||
        snap.levels || s->loss || (snap.action & 0x1ff) !=
        (AFL2_TR_CONFIGURED | AFL2_TR_READY | 6)) return 0;
    READ(TR_EPOCH, epoch);
    if (epoch != recovered_epoch) return 0;
    WRITE(TR_EPOCH, epoch);
    WRITE(TR_ACTION, AFL2_TR_STOP);
    READ(TR_ACTION, action);
    if ((action & 7) != 0) return failed(s);
    return 1;
}
