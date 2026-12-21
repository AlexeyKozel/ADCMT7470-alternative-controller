/* Isolated S9 bench only. One pass after PL reset. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "afe_link_v2.h"
#include "afe_gp0.h"

#ifdef S9_SIM
#include "s9_sim.h"
#else
static int fd;
static int request(unsigned long cmd, void *arg)
{
    if (ioctl(fd, cmd, arg) == 0) return 0;
    perror("AFE ioctl");
    return -1;
}

static int pending(int ms)
{
    struct pollfd p = {fd, POLLIN, 0};
    int n = poll(&p, 1, ms);
    if (n < 0) perror("poll");
    return n == 0 ? 0 : n == 1 && p.revents == POLLIN ? 1 : -1;
}

static uint64_t ns(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &t)) return 0;
    return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

static int pause_clock(void)
{
    return nanosleep(&(struct timespec){0,100000000}, NULL);
}
#endif

static int batch(struct afe_batch *b)
{
    if (request(AFE_IO,b) || b->error || b->done != b->count) {
        fprintf(stderr,"GP0 completed %u/%u error=%d\n",b->done,b->count,b->error);
        return -1;
    }
    return 0;
}

static int put(unsigned r, unsigned v)
{
    struct afe_batch b = {.count=1,.op={{r,v,1}}};
    return batch(&b);
}

static uint64_t wide(__u32 lo, __u32 hi)
{
    return (uint64_t)hi << 32 | lo;
}

static int stamp(uint64_t *tick)
{
    struct afe_batch b = {.count=2,.op={{AFL2_REG_TIME_LO,0,0},{AFL2_REG_TIME_HI,0,0}}};
    if (batch(&b)) return -1;
    *tick = wide(b.op[0].value,b.op[1].value);
    return 0;
}

static int clock_test(uint64_t *last)
{
    uint64_t first, a=ns();
    if (!a || stamp(&first)) return -1;
    uint64_t b=ns();
    if (pause_clock()) return -1;
    uint64_t c=ns();
    if (stamp(last)) return -1;
    uint64_t d=ns();
    if (b<a || c<=b || d<c || b-a>1000000 || d-c>1000000 || *last<=first) return -1;
    double hz=1e9*(*last-first)/(c-b+0.5*((b-a)+(d-c)));
    printf("TIME vs monotonic %.0f Hz\n",hz);
    return hz>=49000000 && hz<=51000000 ? 0 : -1;
}

static int fetch(struct afe_fetch *f, unsigned events, unsigned logs, unsigned status)
{
    *f=(struct afe_fetch){.capacity=events,.limit=logs};
    if (request(AFE_FETCH,f) || f->error || f->events!=events || f->records!=logs ||
        f->levels || f->log_level || f->drops || f->log_drops || f->fault ||
        f->status!=status || f->report || (f->action & ~AFL2_TR_READY) !=
        (logs ? AFL2_TR_CONFIGURED : 0)) {
        fprintf(stderr,"FETCH rc=%d EVT=%u LOG=%u levels=%x/%x drops=%u/%u "
                "fault=%x status=%x seq=%x action=%x\n",f->error,f->events,f->records,
                f->levels,f->log_level,f->drops,f->log_drops,f->fault,f->status,f->report,f->action);
        return -1;
    }
    return 0;
}

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"FAIL %s\n",#x); goto fail; } } while (0)
static int probe(void)
{
    struct afe_batch b={.count=7,.op={
        {AFL2_REG_ID,0,0},{AFL2_REG_VERSION,0,0},{AFL2_REG_HZ,0,0},
        {AFL2_REG_GP0_CAP,0,0},{AFL2_REG_CTRL,0,0},{AFL2_REG_WD_LIMIT,0,0},
        {AFL2_REG_TR_MODE,0,0}}};
    struct afe_fetch f;
    uint64_t last, end;
    int enabled=0;
    CHECK(!batch(&b));
    printf("GP0 ID=%08x ABI=%08x HZ=%u CAP=%08x\n",b.op[0].value,b.op[1].value,
           b.op[2].value,b.op[3].value);
    CHECK(b.op[0].value==AFL2_ID && b.op[1].value==AFL2_VERSION &&
          b.op[2].value==50000000 && b.op[3].value==AFE_CAP);
    CHECK(!b.op[4].value && b.op[5].value==100000000 && !b.op[6].value);
    CHECK(!fetch(&f,0,0,0) && pending(0)==0);
    CHECK(!clock_test(&last));
    CHECK(!put(AFL2_REG_CTRL,AFL2_ENABLE));
    enabled=1;
    for (unsigned i=0;i<2;++i) {
        CHECK(!put(AFL2_REG_WD_KICK,AFL2_WD_KEY));
        unsigned token=0x747000+i;
        CHECK(!stamp(&last));
        CHECK(!put(AFL2_REG_CMD,(AFL2_OP_MARK<<28)|token));
        CHECK(pending(200)==1);
        CHECK(!request(AFE_CONSUME,NULL));
        CHECK(!fetch(&f,1,0,0x40));
        CHECK(!stamp(&end));
        __u32 *e=f.evt[0];
        uint64_t t=wide(e[2],e[3]);
        CHECK(e[0]==((AFL2_EV_MARK<<24)|i) && e[1]==token && t>last && t<end);
        CHECK(!request(AFE_REARM,NULL) && pending(0)==0);
        printf("IRQ MARK seq=%u token=%06x tick=%llu\n",i,token,(unsigned long long)t);
    }
    CHECK(!stamp(&last));
    for (unsigned i=0;i<2;++i) CHECK(!put(AFL2_REG_TR_ACTION,AFL2_TR_LOAD));
    CHECK(!fetch(&f,0,2,0x40) && pending(0)==0);
    CHECK(!stamp(&end));
    for (unsigned i=0;i<2;++i) {
        __u32 *l=f.log[i];
        uint64_t t=wide(l[4],l[5]);
        CHECK(l[0]==AFL2_LOG_LOAD && l[1]==i && !l[2] && !l[3] && t>last && t<end);
        printf("LOG LOAD ordinal=%u tick=%llu\n",i,(unsigned long long)t);
        last=t;
    }
    CHECK(!put(AFL2_REG_TR_MODE,0));
    enabled=0; /* Never repeat an unconfirmed disable. */
    CHECK(!put(AFL2_REG_CTRL,0));
    CHECK(!fetch(&f,0,0,AFL2_DESYNC) && pending(0)==0);
    puts("PASS GP0 IRQ EVT LOG disabled DESYNC");
    return 0;
fail:
    if (enabled && put(AFL2_REG_CTRL,0)) fputs("disable unconfirmed\n",stderr);
    return 1;
}

#ifndef S9_SIM
int main(int argc, char **argv)
{
    if (argc!=2 || strcmp(argv[1],"--run")) {
        fputs("Usage: s9-probe --run (isolated S9 GP0 image after PL reset only)\n",stderr);
        return 2;
    }
    fd=open("/dev/adc7470-afe",O_RDWR|O_CLOEXEC);
    if (fd<0) { perror("open AFE"); return 1; }
    int rc=probe();
    return close(fd) ? 1 : rc;
}
#else
int main(void) { return simulate(probe); }
#endif
