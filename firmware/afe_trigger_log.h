// Single consumer. Callbacks perform ordered, aligned 32-bit I/O, returning 0 on success.
#ifndef ADC7470_TRIGGER_LOG_H
#define ADC7470_TRIGGER_LOG_H
#include "afe_link_v2.h"

typedef struct {
    void *context;
    int (*read)(void *, uint32_t offset, uint32_t *value);
    int (*write)(void *, uint32_t offset, uint32_t value);
    uint32_t drops;
    uint16_t next;
    int initialized, have_next, loss;
} afl2_log;

typedef struct {
    uint64_t tick;
    uint32_t flags, epoch, serial;
    uint16_t ordinal, tag;
} afl2_log_record;

// Return 1 on success. Reopen after PL reset. Never discards pending records.
int afl2_log_open(afl2_log *log);
// Return 1 with a record, 0 when empty, -1 on I/O failure. Loss is sticky.
// On ambiguous POP failure stop and reopen after verifying the bus.
int afl2_log_next(afl2_log *log, afl2_log_record *record);
#endif
