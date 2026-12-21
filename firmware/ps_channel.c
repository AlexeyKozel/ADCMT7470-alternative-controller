#include "ps_channel.h"
#include <limits.h>

_Static_assert(ATOMIC_INT_LOCK_FREE==2 && UINT_MAX==UINT32_MAX,"need lock-free 32-bit counters");
_Static_assert((PS_DEPTH & (PS_DEPTH-1))==0,"power of two");
_Static_assert(sizeof(ps_message)==32 && sizeof(ps_channel)==4480,"review PS budget");

void ps_init(ps_channel *c)
{
    atomic_init(&c->command.write_pos,0);
    atomic_init(&c->command.read_pos,0);
    atomic_init(&c->reply.write_pos,0);
    atomic_init(&c->reply.read_pos,0);
    atomic_init(&c->requested,1);
    atomic_init(&c->recovered,1);
}

int ps_push(ps_queue *q, const ps_message *msg)
{
    unsigned w=atomic_load_explicit(&q->write_pos,memory_order_relaxed);
    unsigned r=atomic_load_explicit(&q->read_pos,memory_order_acquire);
    if (w-r>=PS_DEPTH) return 0;
    q->slot[w & (PS_DEPTH-1)]=*msg;
    atomic_store_explicit(&q->write_pos,w+1,memory_order_release);
    return 1;
}

int ps_pop(ps_queue *q, ps_message *out)
{
    unsigned r=atomic_load_explicit(&q->read_pos,memory_order_relaxed);
    unsigned w=atomic_load_explicit(&q->write_pos,memory_order_acquire);
    if (w==r) return 0;
    *out=q->slot[r & (PS_DEPTH-1)];
    atomic_store_explicit(&q->read_pos,r+1,memory_order_release);
    return 1;
}

uint32_t ps_cancel(ps_channel *c)
{
    unsigned g=atomic_load_explicit(&c->requested,memory_order_relaxed);
    if (atomic_load_explicit(&c->recovered,memory_order_acquire)!=g) return g;
    if (g==UINT32_MAX) return 0;
    atomic_store_explicit(&c->requested,g+1,memory_order_release);
    return g+1;
}

uint32_t ps_pending(const ps_channel *c)
{
    unsigned g=atomic_load_explicit(&c->requested,memory_order_acquire);
    return atomic_load_explicit(&c->recovered,memory_order_relaxed)==g ? 0 : g;
}

int ps_recovered(ps_channel *c, uint32_t generation, int pl_idle, int dma_idle)
{
    if (!generation || pl_idle!=1 || dma_idle!=1 || ps_pending(c)!=generation) return 0;
    atomic_store_explicit(&c->recovered,generation,memory_order_release);
    return 1;
}

int ps_current(const ps_channel *c, uint32_t generation)
{
    return generation && atomic_load_explicit(&c->recovered,memory_order_acquire)==generation &&
           atomic_load_explicit(&c->requested,memory_order_acquire)==generation;
}
