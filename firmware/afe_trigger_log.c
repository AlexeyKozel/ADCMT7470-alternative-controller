#include "afe_trigger_log.h"

int afl2_log_open(afl2_log *log)
{
    uint32_t id, version;
    if (!log) return 0;
    log->initialized = 0;
    if (!log->read || !log->write ||
        log->read(log->context, AFL2_REG_ID, &id) || id != AFL2_ID ||
        log->read(log->context, AFL2_REG_VERSION, &version) || version != AFL2_VERSION)
        return 0;
    log->drops = 0;
    log->have_next = log->loss = 0;
    log->initialized = 1;
    return 1;
}

int afl2_log_next(afl2_log *log, afl2_log_record *record)
{
    uint32_t level, word[6];
    if (!log || !log->initialized || !record) return -1;
    if (log->read(log->context, AFL2_REG_LOG_LEVEL, &level) || level > 256)
        return -1;
    if (level) {
        for (uint32_t i = 0; i < 6; ++i)
            if (log->read(log->context, AFL2_REG_LOG_FLAGS + 4*i, &word[i])) return -1;
    }
    uint32_t drops;
    if (log->read(log->context, AFL2_REG_LOG_DROPS, &drops)) return -1;
    log->drops = drops;
    if (drops) log->loss = 1;
    if (!level) return 0;
    if (log->write(log->context, AFL2_REG_LOG_POP, 1)) {
        log->initialized = 0;
        return -1;
    }
    record->tick = ((uint64_t)word[5] << 32) | word[4];
    record->flags = word[0];
    record->ordinal = (uint16_t)word[1];
    record->tag = (uint16_t)(word[1] >> 16);
    record->epoch = word[2];
    record->serial = word[3];
    if (log->have_next && log->next != record->ordinal) log->loss = 1;
    log->next = (uint16_t)(record->ordinal + 1);
    log->have_next = 1;
    return 1;
}
