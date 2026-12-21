#ifndef ADC7470_AFE_SERVICE_H
#define ADC7470_AFE_SERVICE_H
#include "afe_trigger_log.h"

typedef struct {
    afl2_log log; // supply context/read/write before open, single owner
    uint16_t next;
    int have_next, loss;
} afl2_service;

enum {
    AFL2_IRQ_EVENTS = 1, AFL2_IRQ_FAULT = 2,
    AFL2_IRQ_REPORT = 4, AFL2_IRQ_PLAN = 8
};
typedef struct {
    uint32_t status, fault, report, action, levels, drops, log_level, causes;
    unsigned events, records;
} afl2_snapshot;

// Ordered MMIO. No concurrent consumers. On I/O failure stop and reconcile PL.
int afl2_service_open(afl2_service *s);
// Independent capacities. Counts remain valid on error, remaining fields only on success.
int afl2_poll(afl2_service *s, afl2_snapshot *out, afl2_event *events,
              unsigned capacity, afl2_log_record *records, unsigned log_capacity);
// 1 success, 0 precondition not met, -1 ambiguous operation (reopen required).
int afl2_cancel(afl2_service *s);
// Only after external recovery, clearing the old plan and draining events.
int afl2_stop_recovered(afl2_service *s, uint32_t recovered_epoch);
#endif
