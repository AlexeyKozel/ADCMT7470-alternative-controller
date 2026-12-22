// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include "cpu0_ntp.h"
#include <arpa/inet.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define NS UINT64_C(1000000000)
#define EPOCH UINT32_C(2208988800)
#include <netdb.h>
#include <pthread.h>
#include <stdio.h>
#include <errno.h>

uint64_t ntp_ttl(const ntp_client *s)
{
    return (s->wide?2400:180)*NS;
}

uint64_t ntp_mono(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC_RAW,&ts)) return 0;
    return (uint64_t)ts.tv_sec*NS+ts.tv_nsec;
}

static uint32_t word(const unsigned char *p)
{
    uint32_t v;
    memcpy(&v,p,4);
    return ntohl(v);
}

static uint64_t stamp(const unsigned char *p)
{
    // One era window, including the 2036 wrap. No local calendar required.
    uint32_t sec=word(p)-EPOCH;
    if (sec<1577836800u || sec>=4102444800u || (!word(p) && !word(p+4))) return 0;
    return sec*NS+((word(p+4)*NS)>>32);
}

// A small unicast client with one active peer at a time. Never
// discipline Linux or PL. The caller closes the socket after one valid reply.
int ntp_accept(ntp_client *s,const unsigned char *p,size_t n,uint64_t now)
{
    if (!s->sent || now<s->sent || now-s->sent>NS/4 || n!=48 ||
        (p[0]!=0x24 && p[0]!=0x1c) || !p[1] || p[1]>15 ||
        memcmp(s->cookie,p+24,8)) return 0;
    uint64_t rx=stamp(p+32),tx=stamp(p+40);
    if (!rx || tx<rx || tx-rx>now-s->sent) return 0;
    int64_t delay=(int32_t)word(p+4);
    uint64_t root=((uint64_t)(delay>0?delay:0)*NS/2+word(p+8)*NS)>>16;
    if (root>NS/4) return 0;
    uint64_t mid=s->sent+(now-s->sent)/2;
    uint64_t target=rx+(tx-rx)/2;
    if (target<mid) return 0;
    uint64_t offset=target-mid;
    ntp_binding old=s->current;
    uint64_t delta=offset>old.offset?offset-old.offset:old.offset-offset;
    uint64_t error=root+(now-s->sent-(tx-rx))/2+1000;
    // Require two consistent samples after startup, outage or clock step.
    unsigned valid=old.reference && now>old.reference && now-old.reference<=ntp_ttl(s) &&
                   delta<=NS/100+(now-old.reference)/10000;
    s->rtt_ns=now-s->sent-(tx-rx);
    s->previous=old;
    s->current=(ntp_binding){offset,now,error,old.revision+1,valid};
    s->sent=0;
    return 1;
}

utc_tag ntp_tag(const ntp_client *s,uint64_t end,uint64_t uncertainty)
{
    // An NTP reply and publication can arrive in the same poll cycle.
    // Use only a binding already available at the time of the event.
    const ntp_binding *b=end<s->current.reference?&s->previous:&s->current;
    if (!b->valid || end<b->reference || end-b->reference>ntp_ttl(s)) return (utc_tag){0};
    return (utc_tag){end+b->offset,b->error+uncertainty+(end-b->reference)/10000,b->revision};
}

// DNS work owns its storage. Never wait for the resolver in the poll loop.
struct ntp_lookup {
    pthread_t thread;
    char name[64];
    uint32_t result;
};

static int unicast(uint32_t ip)
{
    unsigned first=ntohl(ip)>>24;
    return first && first!=127 && first<224;
}

static void *resolve(void *arg)
{
    struct ntp_lookup *job=arg;
    struct addrinfo hints={.ai_family=AF_INET,.ai_socktype=SOCK_DGRAM},*list=NULL;
    if (!getaddrinfo(job->name,NULL,&hints,&list)) {
        for (struct addrinfo *it=list;it;it=it->ai_next) {
            uint32_t ip=((struct sockaddr_in *)it->ai_addr)->sin_addr.s_addr;
            if (unicast(ip)) { job->result=ip; break; }
        }
        freeaddrinfo(list);
    }
    return NULL;
}

static void close_udp(ntp_client *s)
{
    if (s->fd>=0) close(s->fd);
    s->fd=-1;
    s->sent=0;
}

void ntp_close(ntp_client *s)
{
    close_udp(s);
    if (s->lookup) {
        pthread_join(s->lookup->thread,NULL);
        free(s->lookup);
        s->lookup=NULL;
    }
}

static int peer_name(const char *name,int test,uint32_t *ip)
{
    struct in_addr addr;
    if (inet_pton(AF_INET,name,&addr)==1) {
        *ip=addr.s_addr;
        return test ? *ip==htonl(INADDR_LOOPBACK) : unicast(*ip);
    }
    if (test) return 0;
    int letter=0;
    for (unsigned i=0;name[i];i++) {
        char c=name[i];
        if ((c>='A' && c<='Z') || (c>='a' && c<='z')) letter=1;
        else if (c=='-' || c=='.') {
            if (!i || !name[i+1] || (c=='.' && (name[i-1]=='-' || name[i-1]=='.' ||
                                                name[i+1]=='-'))) return 0;
        } else if (c<'0' || c>'9') return 0;
    }
    return letter;
}

int ntp_set(ntp_client *s,const char *servers)
{
    ntp_client cfg={.port=s->port,.fd=-1,.loopback=s->loopback,.lookup=s->lookup,
                    .lan_status=s->lan_status,.current={.revision=s->current.revision}};
    if (strcmp(servers,"OFF")) {
        const char *comma=strchr(servers,',');
        size_t n=comma?(size_t)(comma-servers):strlen(servers);
        if (!s->port || !n || n>=64 || (comma && (!comma[1] || strlen(comma+1)>=64))) return 0;
        memcpy(cfg.name[0],servers,n);
        if (comma) strcpy(cfg.name[1],comma+1);
        if (comma && !strcasecmp(cfg.name[0],cfg.name[1])) return 0;
        for (unsigned i=0;i<2 && cfg.name[i][0];i++) {
            if (!peer_name(cfg.name[i],cfg.loopback,&cfg.address[i])) return 0;
            if (!cfg.address[i]) cfg.wide=1;
        }
    }
    if (!memcmp(s->name,cfg.name,sizeof cfg.name)) return 1;
    close_udp(s);
    *s=cfg;
    return 1;
}

// Validate a proposed change without closing a live socket or discarding UTC.
int ntp_valid(const ntp_client *s,const char *servers)
{
    ntp_client probe={.fd=-1,.port=s->port,.loopback=s->loopback};
    return ntp_set(&probe,servers);
}

void ntp_list(const ntp_client *s,char out[128])
{
    if (!s->name[0][0]) strcpy(out,"OFF");
    else snprintf(out,128,"%s%s%s",s->name[0],s->name[1][0]?",":"",s->name[1]);
}

void ntp_init(ntp_client *s,int host)
{
    *s=(ntp_client){.fd=-1,.port=123};
    if (host) {
        // PC regression must never contact an instrument or a real NTP peer.
        s->loopback=1;
        s->port=0;
        const char *port=getenv("S9_TEST_NTP_PORT");
        if (!port) return;
        char *end;
        long v=strtol(port,&end,10);
        if (*end || v<1024 || v>65535) return;
        s->port=(unsigned)v;
        return;
    }
    if (!access("/etc/release",F_OK)) s->lan_status="/run/lan.status";
    const char *name=getenv("S9_NTP_SERVER");
    if (name) { ntp_set(s,name); return; }
    FILE *f=fopen("/etc/ntp-servers","r");
    if (f) {
        char buf[132];
        if (fgets(buf,sizeof buf,f)) {
            buf[strcspn(buf,"\r\n")]=0;
            ntp_set(s,buf);
        }
        fclose(f);
    }
}

static void failed(ntp_client *s,uint64_t now,int dns)
{
    unsigned i=s->selected;
    close_udp(s);
    if (s->resolved[i] && now-s->resolved[i]>=3600*NS) {
        s->address[i]=0;
        s->resolved[i]=0;
    }
    s->ip=0;
    if (s->name[1][0]) s->selected^=1;
    if (s->failures<6) s->failures++;
    s->next=now+(s->loopback?NS/4:(dns?4:16)*NS*(1u<<(s->failures-1)));
}

static int begin_lookup(ntp_client *s)
{
    struct ntp_lookup *job=calloc(1,sizeof *job);
    if (!job) return 0;
    strcpy(job->name,s->name[s->selected]);
    if (pthread_create(&job->thread,NULL,resolve,job)) { free(job); return 0; }
    s->lookup=job;
    return 1;
}

int ntp_step(ntp_client *s)
{
    if (!s->name[0][0] && !s->lookup) return -1;
    uint64_t now=ntp_mono();
    unsigned i=s->selected;
    if (s->lookup) {
        struct ntp_lookup *job=s->lookup;
        if (pthread_tryjoin_np(job->thread,NULL)) return -1;
        if (!strcmp(job->name,s->name[i])) {
            s->address[i]=job->result;
            if (job->result) s->resolved[i]=now;
            else failed(s,now,1);
        }
        free(job);
        s->lookup=NULL;
        return -1;
    }
    if (!s->name[0][0] || !now) return -1;
    if (s->fd>=0) {
        unsigned char buf[49];
        ssize_t n=recv(s->fd,buf,sizeof buf,MSG_DONTWAIT);
        int err=errno;
        now=ntp_mono();
        if (n>=0 && ntp_accept(s,buf,(size_t)n,now)) {
            close_udp(s);
            s->failures=0;
            uint64_t seconds=!s->current.valid?16:s->wide?900+now%31:64;
            s->next=now+(s->loopback?NS/4:seconds*NS);
        } else if (n==48 && (buf[0]&7)==4 && !buf[1] && !memcmp(buf+24,s->cookie,8)) {
            // Kiss-o'-Death. Never retry DENY/RSTR during this configuration.
            s->blocked[i]=(!memcmp(buf+12,"DENY",4) || !memcmp(buf+12,"RSTR",4))?
                          UINT64_MAX:now+3600*NS;
            failed(s,now,0);
        } else if (now-s->sent>NS/4 || (n<0 && err!=EAGAIN && err!=EINTR)) failed(s,now,0);
        return s->fd;
    }
    if (now<s->next) return -1;
    if (s->lan_status) {
        // /etc/network publishes the address after routes and resolv.conf.
        // Early DNS failures must not consume the first retry intervals.
        FILE *f=fopen(s->lan_status,"r");
        char mode[16]={0};
        if (f) {
            if (fscanf(f,"%15s",mode)!=1) mode[0]=0;
            fclose(f);
        }
        if (strcmp(mode,"DHCP") && strcmp(mode,"STATIC") && strcmp(mode,"AUTOIP")) {
            s->next=now+NS/10;
            return -1;
        }
        s->lan_status=NULL;
    }
    if (s->blocked[i]>now) {
        if (s->name[1][0] && s->blocked[i^1]<s->blocked[i]) s->selected^=1;
        s->next=s->blocked[s->selected];
        return -1;
    }
    if (!s->address[i]) {
        if (!begin_lookup(s)) failed(s,now,1);
        return -1;
    }
    s->ip=s->address[i];
    s->fd=socket(AF_INET,SOCK_DGRAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if (s->fd<0) { failed(s,now,0); return -1; }
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(s->port),.sin_addr={s->ip}};
    unsigned char buf[48]={0x23};
    struct timespec ts;
    if (connect(s->fd,(void *)&addr,sizeof addr) || clock_gettime(CLOCK_REALTIME,&ts)) {
        failed(s,now,0);
        return -1;
    }
    // Local wall time is only an echoed token. All elapsed times use RAW.
    uint32_t token[2]={htonl((uint32_t)ts.tv_sec+EPOCH),htonl(((uint64_t)ts.tv_nsec<<32)/NS)};
    memcpy(s->cookie,token,8);
    memcpy(buf+40,token,8);
    s->sent=ntp_mono();
    if (!s->sent || send(s->fd,buf,sizeof buf,0)!=sizeof buf) failed(s,now,0);
    return s->fd;
}
