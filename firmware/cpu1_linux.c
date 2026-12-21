#define _GNU_SOURCE
#include "cpu1_linux.h"
#include <errno.h>
#include <poll.h>
#include <sched.h>
#include <sys/eventfd.h>
#include <time.h>

int cpu1_notify(int fd)
{
    int rc;
    do rc=eventfd_write(fd,1); while (rc && errno==EINTR);
    return !rc || errno==EAGAIN;
}

static int consume(int fd)
{
    eventfd_t n;
    int rc;
    do rc=eventfd_read(fd,&n); while (rc && errno==EINTR);
    return !rc || errno==EAGAIN;
}

static uint64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000+t.tv_nsec/1000000;
}

static int prepare(const c1_linux *p)
{
    if (!p || !p->consume || !p->rearm || p->core>=CPU_SETSIZE ||
        p->command<0 || p->reply<0 || p->irq<0 || p->stop<0) return -1;
    if (p->core>=0) {
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(p->core,&set);
        if (sched_setaffinity(0,sizeof set,&set)) return -1;
    }
    return 0;
}

int cpu1_run(cpu1 *x,const c1_linux *p)
{
    if (prepare(p)) return -1;
    struct pollfd f[]={{p->command,POLLIN,0},{p->irq,POLLIN,0},{p->stop,POLLIN,0}};
    int again=1,masked=0,stopping=0;
    unsigned last=0,recovered=0;
    for (;;) {
        // PENDING remains asserted while the route is being programmed.
        // Leave the level masked until ARM_PLAN consumes the ticket.
        int n=poll(f,3,again ? 0 : masked && x->irq_level ? 1 : 10);
        if (n<0 && errno==EINTR) continue;
        if (n<0) break;
        for (int i=0;i<3;i++) if (f[i].revents&(POLLERR|POLLNVAL|POLLHUP)) goto failed;
        if (f[2].revents&POLLIN) {
            if (!consume(p->stop)) break;
            stopping=1;
        }
        if (stopping && !x->active && x->state==C1_IDLE && !ps_pending(&x->shared->bus)) {
            if (!(x->applied.reg[10]&4) && !(x->applied.reg[12]&63)) return 0;
            (void)ps_cancel(&x->shared->bus);
        }
        if (stopping && !ps_pending(&x->shared->bus)) break;
        if ((f[0].revents&POLLIN) && !consume(p->command)) break;
        int irq=!!(f[1].revents&POLLIN);
        if (irq) {
            if (!p->consume(x->hal.io.context)) break;
            masked=1;
        }
        again=cpu1_step(x,now_ms(),irq);
        unsigned w=atomic_load_explicit(&x->shared->bus.reply.write_pos,memory_order_acquire);
        unsigned g=atomic_load_explicit(&x->shared->bus.recovered,memory_order_acquire);
        if (w!=last || g!=recovered || again<0) {
            if (!cpu1_notify(p->reply)) break;
            last=w; recovered=g;
        }
        if (again<0) return -1;
        if (masked && !again && !x->irq_level && x->state!=C1_DRAIN) {
            if (!p->rearm(x->hal.io.context)) break;
            masked=0;
        }
    }
failed:
    // The adapter must keep serving shutdown even if the notification fd broke.
    cpu1_fail(x,"linux_io",__LINE__);
    x->inhibit=1;
    if (x->svc.log.initialized) (void)afl2_cancel(&x->svc);
    uint64_t end=now_ms()+2000;
    while (!x->hal.recover(x->hal.io.context,&x->applied) && now_ms()<end)
        (void)poll(NULL,0,1);
    x->state=C1_HALTED;
    (void)cpu1_notify(p->reply);
    return -1;
}

int cpu1_boot_run(cpu1_boot *b,cpu1 *x,c1_shared *s,c1_hal h,boot_config cfg,const c1_linux *p)
{
    if (prepare(p) || !cpu1_boot_begin(b,x,s,h,cfg,now_ms())) return -1;
    struct pollfd f[]={{p->irq,POLLIN,0},{p->stop,POLLIN,0}};
    int masked=0;
    for (;;) {
        // Publish only the immutable prefix after complete_io has stored the verdict.
        if (p->progress) {
            uint64_t value=(b->now<<32)|((uint64_t)b->stage<<28)|((uint64_t)b->pc<<20)|
                           ((uint64_t)x->state<<12)|b->trace.used;
            atomic_store_explicit(p->progress,value,memory_order_release);
        }
        if (b->stage==BOOT_STOPPING) {
            (void)poll(NULL,0,1);
            if (cpu1_boot_step(b,now_ms(),0,0)<0) return -1;
            continue;
        }
        int n=poll(f,2,b->again ? 0 : masked ? 1 : 10);
        if (n<0 && errno==EINTR) continue;
        if (n<0 || ((f[0].revents|f[1].revents)&(POLLERR|POLLNVAL|POLLHUP))) goto failed;
        int stop=!!(f[1].revents&POLLIN);
        if (stop && !consume(p->stop)) goto failed;
        int irq=!!(f[0].revents&POLLIN);
        if (irq) {
            if (!p->consume(h.io.context)) goto failed;
            masked=1;
        }
        int rc=cpu1_boot_step(b,now_ms(),irq,stop);
        if (rc<0) return -1;
        if (b->stage==BOOT_STOPPING) continue;
        int worker=b->stage==BOOT_ACAL || b->stage==BOOT_DCV;
        if (masked && (!worker || (!b->again && !x->irq_level && x->state!=C1_DRAIN))) {
            if (!p->rearm(h.io.context)) goto failed;
            masked=0;
        }
        if (rc==1) return 1;
        continue;
failed:
        cpu1_boot_io_error(b);
    }
}
