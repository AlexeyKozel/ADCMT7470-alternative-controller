#define _POSIX_C_SOURCE 200809L
#include "cpu1_gp0.h"
#include <time.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <string.h>

static int sys_transfer(c1_gp0 *d,unsigned long cmd,void *arg)
{
    // An interrupted MMIO transaction must never be resubmitted.
    if (d->monitor) atomic_store(&d->monitor->ioctl_inflight,_IOC_NR(cmd)+1);
    int rc=ioctl(d->fd,cmd,arg)<0 ? -errno : 0;
    if (rc && !(cmd==AFE_DMA_TAKE && rc==-EAGAIN) && !d->first_error) {
        d->first_error=rc;
        d->first_op=_IOC_NR(cmd);
    }
    if (d->monitor) atomic_store(&d->monitor->ioctl_inflight,0);
    return rc;
}

static int submit(c1_gp0 *d)
{
    struct afe_batch *b=&d->batch;
    int rc=d->transfer(d,AFE_IO,b);
    d->prefix=rc ? 0 : b->done;
    if (!rc) rc=b->error ? b->error : b->done!=b->count ? -EIO : 0;
    if (rc && !d->first_error) { d->first_error=rc; d->first_op=_IOC_NR(AFE_IO); }
    b->count=0;
    if (rc) d->last_error=rc;
    return rc;
}

static int write_gp(void *ctx,uint32_t r,uint32_t v)
{
    c1_gp0 *d=ctx;
    struct afe_batch *b=&d->batch;
    // Discard any not-yet-issued prefix on cancel.
    if (r==AFL2_REG_CTRL && (v&AFL2_ABORT)) b->count=0;
    b->op[b->count++]=(struct afe_op){r,v,1};
    // CPU1 always terminates a route with MARK or ADTRG and a plan with ARM_PLAN.
    int defer=(r==AFL2_REG_CMD && v>>28!=AFL2_OP_MARK && v>>28!=AFL2_OP_ADTRG) ||
              r==AFL2_REG_SEQ_PHASE || r==AFL2_REG_TR_EPOCH || r==AFL2_REG_TR_SERIAL ||
              (r>=AFL2_REG_TR_MODE && r<=AFL2_REG_LINE_FILTER);
    return defer && b->count<AFE_MAX ? 0 : submit(d);
}

static int read_gp(void *ctx,uint32_t r,uint32_t *v)
{
    c1_gp0 *d=ctx;
    struct afe_batch *b=&d->batch;
    unsigned i=b->count++;
    b->op[i]=(struct afe_op){r,0,0};
    int rc=submit(d);
    if (!rc) *v=b->op[i].value;
    return rc;
}

static int fetch(afl2_service *s,afl2_snapshot *snap,afl2_event *evt,unsigned n,
                 afl2_log_record *log,unsigned m)
{
    c1_gp0 *d=s->log.context;
    struct afe_fetch f={.capacity=n,.limit=m};
    *snap=(afl2_snapshot){0};
    if (!s->log.initialized || d->batch.count || n>32 || m>16) return -1;
    int rc=d->transfer(d,AFE_FETCH,&f);
    if (rc || f.events>n || f.records>m) {
        d->last_error=rc ? rc : -EIO;
        s->log.initialized=0;
        return -1;
    }
    *snap=(afl2_snapshot){.events=f.events,.records=f.records,.levels=f.levels,
        .log_level=f.log_level,.status=f.status,.fault=f.fault,.report=f.report,
        .action=f.action,.drops=f.drops};
    for (unsigned i=0;i<f.events;i++) {
        memcpy(evt+i,f.evt[i],sizeof *evt);
        uint16_t seq=evt[i].type_flags_seq;
        if (s->have_next && seq!=s->next) s->loss=1;
        s->next=seq+1;
        s->have_next=1;
    }
    for (unsigned i=0;i<f.records;i++) {
        const __u32 *w=f.log[i];
        log[i]=(afl2_log_record){.flags=w[0],.ordinal=w[1],.tag=w[1]>>16,
            .epoch=w[2],.serial=w[3],.tick=((uint64_t)w[5]<<32)|w[4]};
        if (s->log.have_next && log[i].ordinal!=s->log.next) s->log.loss=1;
        s->log.next=log[i].ordinal+1;
        s->log.have_next=1;
    }
    if (f.error) {
        if (!d->first_error) { d->first_error=f.error; d->first_op=_IOC_NR(AFE_FETCH); }
        d->last_error=f.error;
        s->log.initialized=0;
        return -1;
    }
    if (d->events) d->events(d->board,evt,f.events);
    if (d->monitor) atomic_store(&d->monitor->action,f.action);
    if (f.drops) s->loss=1;
    s->log.drops=f.log_drops;
    if (f.log_drops) s->log.loss=1;
    if (f.levels>>16) snap->causes|=AFL2_IRQ_EVENTS;
    if (f.fault&255) snap->causes|=AFL2_IRQ_FAULT;
    if (f.report&(AFL2_SEQ_DONE|AFL2_SEQ_FAILED)) snap->causes|=AFL2_IRQ_REPORT;
    if (f.action&AFL2_TR_PENDING) snap->causes|=AFL2_IRQ_PLAN;
    return 1;
}

static int consume(void *ctx)
{
    c1_gp0 *d=ctx;
    return !d->transfer(d,AFE_CONSUME,NULL);
}

static int rearm(void *ctx)
{
    c1_gp0 *d=ctx;
    return !d->transfer(d,AFE_REARM,NULL);
}

static int confirm(void *ctx,const cal_shadow *a)
{
    c1_gp0 *d=ctx;
    return d->confirm(d->board,a);
}

static int recover(void *ctx,cal_shadow *a)
{
    c1_gp0 *d=ctx;
    d->batch.count=0;
    struct timespec begin,end;
    clock_gettime(CLOCK_MONOTONIC,&begin);
    int rc=d->use_dma ? d->transfer(d,AFE_DMA_CANCEL,NULL) : 0;
    clock_gettime(CLOCK_MONOTONIC,&end);
    unsigned ms=(unsigned)((end.tv_sec-begin.tv_sec)*1000LL+(end.tv_nsec-begin.tv_nsec)/1000000);
    if (ms>d->cancel_ms) d->cancel_ms=ms;
    if (rc && !d->cancel_error) d->cancel_error=rc;
    int board=d->recover(d->board,a);
    return rc ? -1 : board;
}

static int prepare_dma(void *ctx,const afl2_plan *p)
{
    c1_gp0 *d=ctx;
    __u32 count=p->count;
    int rc=d->transfer(d,AFE_DMA_BEGIN,&count);
    if (rc) d->last_error=rc;
    return rc ? -1 : 1;
}

static int collect_dma(void *ctx,const afl2_plan *p,afl2_event *events,unsigned n)
{
    c1_gp0 *d=ctx;
    struct afe_packet packet;
    int rc=d->transfer(d,AFE_DMA_TAKE,&packet);
    if (rc==-EAGAIN) return 0;
    if (rc) { d->last_error=rc; return -1; }
    if (packet.count!=p->count || n!=afl2_events(p) || p->count>24 ||
        (packet.receipt&127)!=p->count || packet.slot>=32) return -1;
    for (unsigned i=0;i<p->count;i++) {
        const __u32 *w=packet.sample[i];
        const afl2_event *e=events+afl2_sample_at(p,i);
        const afl2_event *rx=events+afl2_rx_at(p,i);
        uint64_t start=((uint64_t)rx->time_hi<<32)|rx->time_lo;
        uint64_t end=((uint64_t)e->time_hi<<32)|e->time_lo;
        if (memcmp(w,e,sizeof(*e)) || w[4]!=p->epoch || w[5]!=p->serial ||
            w[6]!=((unsigned)p->tag<<8|i) || w[6]!=events[afl2_mark_at(p,i)].data || end-start!=w[7])
            return -1;
    }
    if (d->monitor) atomic_fetch_add(&d->monitor->consumed,p->count);
    // During qualification the original FIFO remains an independent witness.
    for (unsigned i=0;i<p->count;i++)
        memcpy(events+afl2_sample_at(p,i),packet.sample[i],sizeof(*events));
    return 1;
}

static void observe(void *ctx,const afl2_log_record *r,unsigned n)
{
    c1_gp0 *d=ctx;
    if (d->observe) d->observe(d->board,r,n);
}

int cpu1_gp0_bind(c1_gp0 *d,c1_hal *h,c1_linux *p)
{
    if (!d || d->fd<0 || !d->confirm || !d->recover || !h || !p) return 0;
    if (!d->transfer) d->transfer=sys_transfer;
    d->batch=(struct afe_batch){0};
    d->last_error=0;
    d->prefix=0;
    *h=(c1_hal){.io={.context=d,.read=read_gp,.write=write_gp},
        .confirm=confirm,.recover=recover,.observe=observe,.fetch=fetch};
    if (d->use_dma) {
        h->prepare_dma=prepare_dma;
        h->collect_dma=collect_dma;
    }
    p->irq=d->fd;
    p->consume=consume;
    p->rearm=rearm;
    return 1;
}
