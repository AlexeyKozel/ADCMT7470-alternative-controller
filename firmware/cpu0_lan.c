#define _GNU_SOURCE
#include "cpu0_internal.h"
#include "s9_report.h"
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

void cpu0_keepalive(int fd)
{
    const int on=1,idle=60,interval=10,tries=3;
    setsockopt(fd,SOL_SOCKET,SO_KEEPALIVE,&on,sizeof on);
    setsockopt(fd,IPPROTO_TCP,TCP_KEEPIDLE,&idle,sizeof idle);
    setsockopt(fd,IPPROTO_TCP,TCP_KEEPINTVL,&interval,sizeof interval);
    setsockopt(fd,IPPROTO_TCP,TCP_KEEPCNT,&tries,sizeof tries);
}

static void publish(server *s,enum phase phase)
{
    atomic_store_explicit(&s->published,phase,memory_order_release);
    (void)cpu1_notify(s->app->port->reply);
}

static void *run(void *arg)
{
    server *s=arg;
    cpu0_app *a=s->app;
    cpu1_boot *b=a->boot;
    a->board->gp->monitor=&s->monitor;
    a->port->progress=&s->progress;
    if (s->restarts) {
        c1_gp0 *d=a->board->gp;
        int rc=d->transfer(d,AFE_RESTART,NULL);
        if (rc) {
            snprintf(s->report,sizeof s->report,"AFE_RESTART errno=%d\n",rc);
            publish(s,PLATFORM_FAILED);
            return NULL;
        }
    }
    // The peer can change while the worker is running. CPU1 only reads RAW.
    a->hal.mono_ns=ntp_mono;
    int result=cpu1_boot_run(b,a->worker,a->shared,a->hal,a->cfg,a->port);
    // Freeze the report before the same worker is reused for online requests.
    if (!b->enabled) {
        snprintf(s->report,sizeof s->report,"PLATFORM CPU1 preflight failed GP0=%d\n",a->board->gp->last_error);
        publish(s,PLATFORM_FAILED);
        return NULL;
    }
    FILE *f=fmemopen(s->report,sizeof s->report,"w");
    if (f) { s9_report(f,b,a->board); fclose(f); }
    else snprintf(s->report,sizeof s->report,"STARTUP stage=%u reason=%u diag=%u\n",
                  b->stage,b->error,b->diag);
    if (result!=1) {
        if (b->off_confirmed) (void)s9_disable(a->board);
        publish(s,POST_FAILED);
        return NULL;
    }
    s->active_cal=a->worker->bank; // visible to CPU0 only after release/acquire
    publish(s,ONLINE);
    int rc=cpu1_run(a->worker,a->port);
    if (!rc || a->worker->drained) (void)s9_disable(a->board);
    if (rc) publish(s,WORKER_FAILED);
    return NULL;
}

// CPU0 calls only after the previous worker has published a terminal state.
// No transport is torn down. Invalidate all live results and restart POST.
int cpu0_restart(server *s)
{
    cpu0_app *a=s->app;
    if (!s->joinable || s->phase!=WORKER_FAILED || s->committing ||
        s->active || s->draining || !s->active_cal.generation) return -221;
    if (pthread_join(s->worker_thread,NULL)) return -310;
    s->joinable=0;
    c1_gp0 *d=a->board->gp;
    eventfd_t count;
    while (!eventfd_read(a->port->command,&count)) {}
    s->restored=s->active_cal;
    s->switching_inl=0;
    a->cfg.restored=s->restored.dc && s->restored.ohm ? &s->restored : NULL;
    s->phase=STARTING;
    atomic_store(&s->published,STARTING);
    atomic_store(&s->progress,0);
    atomic_store(&s->preview,0);
    s->ready_count=s->series_valid=s->diag_ready=s->overload=0;
    s->window=s->total=0;
    s->stats=(fp_stats){0};
    s->config.zero_epoch++;
    s->restarts++;
    if (!++s->boot_id) ++s->boot_id;
    *a->boot=(cpu1_boot){0};
    *a->worker=(cpu1){0};
    memset(a->shared->slots,0,sizeof a->shared->slots);
    s->monitor=(c1_monitor){0};
    d->first_error=d->cancel_error=0;
    d->first_op=d->cancel_ms=0;
    if (!s9_bind(a->board,d,&a->hal,a->port) ||
        pthread_create(&s->worker_thread,NULL,run,s)) {
        snprintf(s->report,sizeof s->report,"AFE restart worker unavailable\n");
        publish(s,PLATFORM_FAILED);
        return -310;
    }
    s->joinable=1;
    return 0;
}

int listen_on(const char *ip,unsigned port)
{
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(port)};
    if (port>65535 || inet_pton(AF_INET,ip,&addr.sin_addr)!=1) return -1;
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0),one=1;
    if (fd<0) return -1;
    if (setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one) ||
        bind(fd,(struct sockaddr *)&addr,sizeof addr) || listen(fd,CLIENTS)) {
        close(fd);
        return -1;
    }
    return fd;
}

static void *uart(void *arg)
{
    fputs(arg,stdout);
    free(arg);
    fflush(stdout);
    return NULL;
}

static int serve(server *s,int listener,int http)
{
    struct pollfd f[CLIENTS+6+WEB_PEERS+VISA_FDS]={{listener,POLLIN,0},{s->app->stop,POLLIN,0},
                                {s->app->port->reply,POLLIN,0}};
    int printed=0;
    struct pollfd *web=f+CLIENTS+3;
    for (;;) {
        web[2+WEB_PEERS+VISA_FDS]=(struct pollfd){ntp_step(&s->ntp),POLLIN,0};
        cpu0_update(s);
        if (!printed && s->phase!=STARTING && s->app->core>=0) {
            // A subsequent software restart replaces the POST report.
            pthread_t output;
            char *copy=strdup(s->report);
            if (copy && !pthread_create(&output,NULL,uart,copy)) pthread_detach(output);
            else free(copy);
            printed=1;
        }
        for (int i=0;i<CLIENTS;i++) {
            client *c=s->clients+i;
            f[i+3]=(struct pollfd){c->framed?-1:c->fd,POLLIN|((c->size && !c->wait)?POLLOUT:0),0};
        }
        web[0]=(struct pollfd){http,POLLIN,0};
        web_poll(web+1);
        visa_poll(s,web+1+WEB_PEERS);
        mdns_poll(web+1+WEB_PEERS+VISA_FDS);
        int n=poll(f,CLIENTS+6+WEB_PEERS+VISA_FDS,50);
        if (n<0 && errno==EINTR) continue;
        if (n<0) return 3;
        if (f[0].revents&(POLLERR|POLLNVAL|POLLHUP)) f[0].fd=-1;
        if (f[1].revents) return 0;
        if (f[2].revents) {
            eventfd_t count;
            if (eventfd_read(f[2].fd,&count) && errno!=EAGAIN && errno!=EINTR) return 3;
            cpu0_update(s);
        }
        for (int i=0;i<CLIENTS;i++) {
            client *c=s->clients+i;
            int re=f[i+3].revents;
            if (!re) continue;
            if (re&(POLLHUP|POLLERR|POLLNVAL)) goto drop;
            if (re&POLLIN) {
                unsigned char buf[4096];
                ssize_t k=recv(c->fd,buf,sizeof buf,0);
                if (k<0 && (errno==EAGAIN || errno==EINTR)) continue;
                if (k<=0) goto drop;
                cpu0_input(s,c,buf,(size_t)k);
                if (c->discard==2) goto drop;
            }
            if ((re&POLLOUT) && c->size && !c->wait) {
                ssize_t k=send(c->fd,c->output+c->sent,c->size-c->sent,MSG_NOSIGNAL);
                if (k<0 && (errno==EAGAIN || errno==EINTR)) continue;
                if (k<=0) goto drop;
                c->sent+=k;
                if (c->sent==c->size) {
                    c->size=c->sent=0;
                    if (s->delivery==c) s->delivery=NULL;
                }
            }
            continue;
drop:
            cpu0_disconnect(s,c);
        }
        web_step(s,web);
        visa_step(s,web+1+WEB_PEERS);
        mdns_step(web+1+WEB_PEERS+VISA_FDS);
        if (f[0].revents&POLLIN) {
            int fd=accept4(listener,NULL,NULL,SOCK_NONBLOCK|SOCK_CLOEXEC);
            if (fd>=0) {
                int i=0;
                while (i<CLIENTS && s->clients[i].fd>=0) i++;
                if (i==CLIENTS) close(fd);
                else {
                    cpu0_keepalive(fd);
                    cpu0_connect(s,s->clients+i,fd);
                }
            }
        }
    }
}

int cpu0_serve(cpu0_app *a,const char *ip,unsigned port)
{
    static server state;
    server *s=&state;
    s->app=a;
    ntp_init(&s->ntp,a->core<0);
    ntp_list(&s->ntp,s->ntp_default);
    atomic_init(&s->published,STARTING);
    atomic_init(&s->progress,0);
    atomic_init(&s->preview,0);
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    s->boot_id=(unsigned)ts.tv_nsec+1;
    for (int i=0;i<CLIENTS;i++) s->clients[i].fd=-1;
    s->ren=1;
    cpu0_defaults(s);
    if (a->core>=0) {
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(a->core,&set);
        if (sched_setaffinity(0,sizeof set,&set)) return 3;
    }
    atomic_init(&s->probes,0);
    int error=a->platform_error;
    if (!error && !s9_acal_open(s)) error=EIO;
    if (!error) error=pthread_create(&s->worker_thread,NULL,run,s);
    s->joinable=!error;
    if (error) {
        snprintf(s->report,sizeof s->report,"PLATFORM unavailable errno=%d\n",error);
        publish(s,PLATFORM_FAILED);
    }
    lan_open(&s->lan,a->cfg.serial,a->core>=0,a->core<0?getenv("S9_TEST_NET"):NULL);
    if (s->lan.enabled && s->lan.record.ntp[0] &&
        (s->lan.record.ntp[127] || !ntp_set(&s->ntp,s->lan.record.ntp)))
        ntp_set(&s->ntp,"OFF"); // malformed override must not enable an external peer
    if (a->core>=0) {
        // CPU1 publishes progress only after boot_begin submitted the first
        // AFE batch. Bound the wait on CPU0 so a fault cannot hide diagnostics.
        for (unsigned i=0;i<1000 && !atomic_load(&s->progress) &&
             atomic_load(&s->published)==STARTING;i++) usleep(1000);
        FILE *marker=fopen("/run/adc7470-start","w");
        if (marker) {
            fprintf(marker,"S9D_POST stage=%u before LAN\n",
                    (unsigned)(atomic_load(&s->progress)>>28)&15);
            fclose(marker);
        }
    }
    if (!error || !a->cfg.initial_setup) cpu0_restore(s);
    else s->storage.fd=-1;
    int fd=listen_on(ip,port);
    if (fd<0) perror("SCPI unavailable");
    else printf("7470M SCPI TCP %s:%u\n",ip,port);
    fflush(stdout);
    const char *test_port=a->core<0 ? getenv("S9_TEST_HTTP") : NULL;
    unsigned http_port=a->core<0 ? (test_port ? atoi(test_port) : 0) : 80;
    int gateway=a->core>=0 ? !access("/etc/release",F_OK) : !!getenv("S9_TEST_TLS");
    int http=http_port ? listen_on(gateway?"127.0.0.1":ip,gateway?18080:http_port) : -1;
    if (gateway) http_port=443;
    if (http_port && http<0) perror("HTTP unavailable");
    visa_open(ip,a->core>=0);
    mdns_open(a->cfg.serial,a->core>=0,fd>=0 ? port:0,http>=0 ? http_port:0,&s->lan);
    int rc=serve(s,fd,http);
    ntp_close(&s->ntp);
    mdns_close();
    visa_close(s);
    if (http>=0) close(http);
    web_close();
    if (s->lan.store.fd>=0) close(s->lan.store.fd);
    if (s->storage.fd>=0) close(s->storage.fd);
    if (!a->platform_error && s->acal_store.fd>=0) close(s->acal_store.fd);
    if (fd>=0) close(fd);
    for (int i=0;i<CLIENTS;i++) if (s->clients[i].fd>=0) cpu0_disconnect(s,s->clients+i);
    if (s->joinable) {
        (void)cpu1_notify(a->port->stop);
        pthread_join(s->worker_thread,NULL);
    }
    return rc;
}
