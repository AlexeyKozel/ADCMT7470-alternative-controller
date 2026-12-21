// Host / Cortex-A9 C11. One producer and one consumer in ordinary SMP memory.
// Not a PL descriptor, kernel ABI, persistent format, or DMA target.
#ifndef ADC7470_PS_CHANNEL_H
#define ADC7470_PS_CHANNEL_H
#include <stdatomic.h>
#include <stdint.h>

enum { PS_DEPTH=64, PS_ALIGNMENT=64 };

typedef struct {
    uint32_t generation, request, kind, slot;
    uint32_t length, flags, tick_lo, tick_hi;
} ps_message;

typedef struct {
    _Alignas(PS_ALIGNMENT) atomic_uint write_pos;
    _Alignas(PS_ALIGNMENT) atomic_uint read_pos;
    _Alignas(PS_ALIGNMENT) ps_message slot[PS_DEPTH];
} ps_queue;

typedef struct {
    ps_queue command, reply;
    _Alignas(PS_ALIGNMENT) atomic_uint requested;
    _Alignas(PS_ALIGNMENT) atomic_uint recovered;
} ps_channel;

// Initialize only before starting the two threads. Generation 1 is live.
void ps_init(ps_channel *c);
// Full/empty return 0 without modifying queue or destination.
int ps_push(ps_queue *q, const ps_message *msg);
int ps_pop(ps_queue *q, ps_message *out);
// CPU0: coalesce requests until recovery. Zero means exhausted, stop admission.
uint32_t ps_cancel(ps_channel *c);
// CPU1: positive generation to recover, otherwise zero.
uint32_t ps_pending(const ps_channel *c);
// CPU1 only after PL drain AND return of DMA ownership.
int ps_recovered(ps_channel *c, uint32_t generation, int pl_idle, int dma_idle);
// Check before admission and before publishing. Does not lock a hardware commit.
int ps_current(const ps_channel *c, uint32_t generation);
#endif
