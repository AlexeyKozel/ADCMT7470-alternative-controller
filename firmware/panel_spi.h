#ifndef PANEL_SPI_H
#define PANEL_SPI_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

enum { FP_SIZE=160, FP_KEYS=16, FP_PS=1, FP_PANEL=2 };
enum { FP_VALID=1, FP_OVERLOAD=2, FP_FAULT=4, FP_LOCKED=8, FP_BUSY=16,
       FP_REAR=32, FP_AZ=64, FP_OCOMP=128 };
enum { FP_DCV=1, FP_RES, FP_FRES, FP_VREF };
enum { FP_MENU=1, FP_BACK, FP_UP, FP_DOWN, FP_LEFT, FP_RIGHT, FP_ENTER,
       FP_TRIGGER, FP_LOCAL, FP_ABORT, FP_DCV_KEY, FP_RES_KEY, FP_FRES_KEY,
       FP_LO_G, FP_FRONT_REAR, FP_AUTO, FP_RANGE_DOWN, FP_RANGE_UP,
       FP_HOLD, FP_RATE, FP_NULL, FP_SM, FP_LAST=FP_SM, FP_RELEASE=256 };
enum { FP_BAD=-1, FP_SYNC=0, FP_OK=1, FP_KEY=2, FP_REJECT=3 };

typedef struct {
    uint32_t revision, flags, mode, range, status;
    uint64_t series, n, ns, samples;
    double last, min, max, mean, sd, low, high;
    bool adc_active;
} fp_view;

typedef struct {
    fp_view view;
    uint64_t deadline;
    double m2;
} fp_stats;

typedef struct {
    uint32_t revision, code;
} fp_event;

typedef struct {
    uint64_t local, peer, progress, next_poll;
    uint32_t role, tx, rx, echo, ack;
    bool online, armed;
    uint32_t held, key_revision;
    fp_event fifo[FP_KEYS];
    unsigned head, count;
    fp_view screen;
} fp_link;

void fp_begin(fp_stats *, uint64_t series, uint32_t revision, uint32_t mode, uint32_t range);
bool fp_sample(fp_stats *, uint64_t ns, double value);
bool fp_summary(const fp_stats *, fp_view *out);
bool fp_publish(fp_stats *, uint64_t now, fp_view *out);
void fp_init(fp_link *, unsigned role, uint64_t unique_epoch);
void fp_tick(fp_link *, uint64_t now);
bool fp_due(fp_link *, uint64_t now, bool irq, bool changed);
/* Debounced bitmap: bit (code-1). Call even when idle. */
void fp_scan(fp_link *, uint64_t now, uint32_t keys);
void fp_send(fp_link *, uint64_t now, const fp_view *ps, uint8_t *out);
int fp_receive(fp_link *, uint64_t now, const uint8_t *in, size_t length,
               const fp_view *current_ps, fp_event *event);
#endif
