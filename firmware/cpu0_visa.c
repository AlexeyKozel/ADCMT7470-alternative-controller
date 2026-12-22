// CPU0 only. One non-blocking poll loop owns raw SCPI, RPC and both HiSLIP channels.
#define _GNU_SOURCE
#include "cpu0_internal.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { MAP, CORE, ABORT_RPC, HS, MAP_UDP, SYNC, ASYNC };
enum { PMAP=100000, DEVICE=0x607af, DEVICE_ASYNC=0x607b0, MAX_FRAME=65536, CHUNK=32768 };
typedef unsigned char byte;
typedef struct peer peer;
struct peer {
    int fd,kind,closing;
    uint32_t ip,id,mid,limit;
    client *c;
    peer *other;
    unsigned have,need,mark_n,more,fragments,out,sent;
    byte mark[4];
    unsigned version,expected,interrupted,remote_op,lock_len;
    uint32_t interrupt_id;
    uint64_t skip;
    unsigned pending,proc,want,flags,term,clearing,mav,srq;
    uint64_t deadline,activity;
    int irq;
    unsigned connecting,enabled,handle_n,irq_n,irq_sent,datagram;
    byte handle[40],callback[96];
    // Keep only payload buffers outside the per-connection reset.
    byte rx[MAX_FRAME],tx[MAX_FRAME+128];
};
static peer pool[VISA_PEERS];
static int listeners[5];
static unsigned ports[4],next_id;
static uint64_t ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000+t.tv_nsec/1000000;
}
static uint32_t word(const byte *p)
{
    uint32_t v;
    memcpy(&v,p,4);
    return ntohl(v);
}
static void put(byte *p,uint32_t v)
{
    v=htonl(v);
    memcpy(p,&v,4);
}
static void drop(server *s,peer *p)
{
    if (p->fd<0) return;
    if (p->other) {
        p->other->other=NULL;
        drop(s,p->other);
    }
    if (p->irq>=0) close(p->irq);
    p->irq=-1;
    if (p->c) cpu0_disconnect(s,p->c);
    else close(p->fd);
    p->fd=-1;
    p->other=NULL;
    p->c=NULL;
}
static int claim(server *s,peer *p)
{
    for (client *c=s->clients;c<s->clients+CLIENTS;c++) if (c->fd<0) {
        cpu0_connect(s,c,p->fd);
        c->framed=1;
        p->c=c;
        do { next_id=(next_id+1)&65535; } while (!next_id);
        p->id=next_id;
        return 1;
    }
    return 0;
}
static int lock(server *s,client *c)
{
    if ((s->shared_count && !c->shared) || (s->lock && s->lock!=c) || (s->owner && s->owner!=c) ||
        (s->delivery && s->delivery!=c)) return 0;
    s->lock=c;
    return 1;
}
static void feed(server *s,client *c,const byte *data,unsigned n,int end)
{
    cpu0_input(s,c,data,n);
    if (end && (c->in || c->discard==1)) cpu0_input(s,c,(const byte *)"\n",1);
}
static void consume(server *s,client *c,unsigned n)
{
    c->sent+=n;
    if (c->sent==c->size) {
        c->sent=c->size=0;
        if (s->delivery==c) s->delivery=NULL;
    }
}
static peer *find(int kind,uint32_t ip,unsigned id)
{
    for (peer *p=pool;p<pool+VISA_PEERS;p++)
        if (p->fd>=0 && p->kind==kind && p->c && id==p->id && ip==p->ip) return p;
    return NULL;
}

// ONC RPC v2. Offsets are relative to the record, excluding its TCP fragment marker.
static void rpc_end(peer *p,unsigned n)
{
    put(p->tx,0x80000000u|n);
    p->out=4+n;
    p->pending=0;
}
static void result(peer *p,unsigned status)
{
    byte *r=p->tx+28;
    put(r,status);
    unsigned n=4;
    if (p->proc==10) {
        put(r+4,status?0:p->id);
        put(r+8,ports[ABORT_RPC]);
        put(r+12,CHUNK);
        n=16;
    } else if (p->proc==11 || p->proc==13) {
        put(r+4,status?0:p->want);
        n=8;
    } else if (p->proc==12 || p->proc==22) {
        put(r+4,0); put(r+8,0);
        n=p->proc==12?12:8;
    }
    rpc_end(p,24+n);
}
static void read_reply(server *s,peer *p)
{
    client *c=p->c;
    if (c->wait || !c->size) {
        if (ms()>=p->deadline) result(p,15);
        return;
    }
    unsigned n=c->size-c->sent;
    if (n>CHUNK) n=CHUNK;
    if (n>p->want) n=p->want;
    const byte *src=c->output+c->sent;
    const byte *t=(p->flags&128) ? memchr(src,p->term&255,n):NULL;
    if (t) n=(unsigned)(t-src)+1;
    unsigned reason=(n==p->want) | (t?2:0) | (c->sent+n==c->size?4:0);
    put(p->tx+28,0); put(p->tx+32,reason); put(p->tx+36,n);
    memcpy(p->tx+40,src,n);
    memset(p->tx+40+n,0,(-n)&3);
    rpc_end(p,36+((n+3)&~3u));
    consume(s,c,n);
}
static void mapping(peer *p,const byte *a,unsigned n)
{
    if (p->proc==3 && n==16) {
        unsigned prog=word(a),v=word(a+4),proto=word(a+8),port=0;
        if (prog==PMAP && v==2 && (proto==6 || proto==17)) port=ports[MAP];
        if (v==1 && proto==6 && prog==DEVICE) port=ports[CORE];
        if (v==1 && proto==6 && prog==DEVICE_ASYNC) port=ports[ABORT_RPC];
        put(p->tx+28,port);
        rpc_end(p,28);
    } else if (p->proc==5 && n==16 && word(a)==DEVICE && word(a+4)==1 &&
               !word(a+8) && !word(a+12)) {
        put(p->tx+28,ports[CORE]); put(p->tx+32,0);
        rpc_end(p,32);
    } else {
        put(p->tx+24,3); rpc_end(p,24);
    }
}
// VXI-11 interrupt callbacks stay on the initiating host. Only the standard
// DEVICE_INTR v1 program is supported, over TCP or UDP.
static void irq_close(peer *p)
{
    if (p->irq>=0) close(p->irq);
    p->irq=-1;
    p->enabled=p->connecting=p->irq_n=p->irq_sent=p->srq=0;
}
static void irq_create(peer *p,const byte *a)
{
    if (p->irq>=0) { result(p,29); return; }
    unsigned port=word(a+4);
    if (word(a)!=ntohl(p->ip) || !port || port>65535 ||
        word(a+8)!=0x607b1 || word(a+12)!=1 || word(a+16)>1) {
        result(p,5); return;
    }
    p->datagram=word(a+16);
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(port),.sin_addr={p->ip}};
    p->irq=socket(AF_INET,(p->datagram?SOCK_DGRAM:SOCK_STREAM)|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if (p->irq<0) { result(p,9); return; }
    if (!connect(p->irq,(void *)&addr,sizeof addr)) { result(p,0); return; }
    if (errno!=EINPROGRESS) { irq_close(p); result(p,6); return; }
    p->pending=p->connecting=1;
    p->deadline=ms()+3000;
}
static void irq_prepare(peer *p)
{
    if (p->connecting) {
        if (ms()>=p->deadline) { irq_close(p); result(p,6); }
        return;
    }
    if (!p->enabled || !p->c || p->irq_n) return;
    unsigned bit=cpu0_stb(p->c)&64;
    if (bit && !p->srq) {
        unsigned n=44+((p->handle_n+3)&~3u);
        byte *b=p->callback+(p->datagram?0:4);
        memset(p->callback,0,sizeof p->callback);
        if (!p->datagram) put(p->callback,0x80000000u|n);
        put(b,++p->mid); put(b+8,2); put(b+12,0x607b1);
        put(b+16,1); put(b+20,30); put(b+40,p->handle_n);
        memcpy(b+44,p->handle,p->handle_n);
        p->irq_n=n+(p->datagram?0:4);
    }
    p->srq=bit;
}
static void irq_step(peer *p,int re)
{
    if (p->irq<0 || !re) return;
    if (p->connecting) {
        int error=0;
        socklen_t len=sizeof error;
        if (getsockopt(p->irq,SOL_SOCKET,SO_ERROR,&error,&len) || error) {
            irq_close(p); result(p,6); return;
        }
        p->connecting=0;
        result(p,0);
    }
    if (re&(POLLHUP|POLLERR|POLLNVAL)) { irq_close(p); return; }
    if (re&POLLIN) {
        byte buf[256];
        if (recv(p->irq,buf,sizeof buf,0)<=0) { irq_close(p); return; }
    }
    if ((re&POLLOUT) && p->irq_n) {
        ssize_t n=send(p->irq,p->callback+p->irq_sent,p->irq_n-p->irq_sent,MSG_NOSIGNAL);
        if (n<0 && (errno==EAGAIN || errno==EINTR)) return;
        if (n<=0) { irq_close(p); return; }
        p->irq_sent+=n;
        if (p->irq_sent==p->irq_n) p->irq_sent=p->irq_n=0;
    }
}
static void rpc(server *s,peer *p)
{
    byte *b=p->rx;
    unsigned n=p->have;
    if (n<24 || word(b+4)!=0 || word(b+8)!=2) { p->closing=1; return; }
    memset(p->tx+4,0,24);
    put(p->tx+4,word(b)); put(p->tx+8,1);
    unsigned prog=word(b+12),version=word(b+16);
    p->proc=word(b+20);
    unsigned pos=24;
    for (unsigned i=0;i<2;i++) {
        if (n-pos<8 || word(b+pos+4)>400) goto bad;
        pos+=8+((word(b+pos+4)+3)&~3u);
        if (pos>n) goto bad;
    }
    const byte *a=b+pos;
    n-=pos;
    unsigned expected=p->kind==MAP?PMAP:p->kind==CORE?DEVICE:DEVICE_ASYNC;
    if (prog!=expected) { put(p->tx+24,1); rpc_end(p,24); return; }
    if (version!=(expected==PMAP?2u:1u)) {
        put(p->tx+24,2); put(p->tx+28,expected==PMAP?2:1);
        put(p->tx+32,expected==PMAP?2:1); rpc_end(p,32); return;
    }
    if (!p->proc) { rpc_end(p,24); return; }
    if (expected==PMAP) { mapping(p,a,n); return; }
    if (expected==DEVICE && p->proc==25) {
        if (n!=20) goto bad;
        irq_create(p,a); return;
    }
    if (expected==DEVICE && p->proc==26) {
        if (p->irq<0) result(p,6);
        else { irq_close(p); result(p,0); }
        return;
    }
    if (n<4) goto bad;
    unsigned id=word(a);
    if (expected==DEVICE_ASYNC) {
        if (p->proc!=1 || n!=4) goto bad;
        peer *q=find(CORE,p->ip,id);
        if (q && q->pending && !q->connecting) result(q,23);
        result(p,q?0:4);
        return;
    }
    client *c=p->c;
    if (p->proc==10) {
        if (n<16 || word(a+12)>n-16) goto bad;
        if (word(a+12)!=5 || memcmp(a+16,"inst0",5)) { result(p,3); return; }
        if (c || !claim(s,p)) { result(p,9); return; }
        if (word(a+4) && !lock(s,p->c)) {
            if (word(a+8)) { p->pending=1; p->deadline=ms()+word(a+8); return; }
            p->c->fd=-1; p->c=NULL; result(p,11); return;
        }
        result(p,0); return;
    }
    if (!c || p->id!=id) { result(p,4); return; }
    if (p->proc>=11 && p->proc<=17) {
        // VXI-11 Device_GenericParms, Device_WriteParms and Device_ReadParms
        // use different XDR positions for flags and lock_timeout.
        if (p->proc==11 ? (n<20 || word(a+16)>n-20) : n!=(p->proc==12?24u:16u)) goto bad;
        if ((s->lock && s->lock!=c) || s->shared_count) {
            unsigned flags=word(a+(p->proc==11?12:p->proc==12?16:4));
            unsigned timeout=word(a+(p->proc==12?12:8));
            if (!(flags&1) || !timeout) { result(p,11); return; }
            // Hold the complete RPC in rx. No polling of this socket until
            // unlock, abort or expiry. The I/O timeout starts after unlock.
            p->pending=3;
            p->deadline=ms()+timeout;
            return;
        }
    }
    unsigned code=0;
    switch (p->proc) {
    case 11:
        if (n<20 || word(a+16)>n-20) goto bad;
        p->want=word(a+16);
        if (p->want>CHUNK) code=5;
        else feed(s,c,a+20,p->want,word(a+12)&8);
        break;
    case 12:
        if (n!=24) goto bad;
        p->want=word(a+4); p->flags=word(a+16); p->term=word(a+20);
        if (!p->want) { code=5; break; }
        p->deadline=ms()+word(a+8); p->pending=1;
        read_reply(s,p); return;
    case 13: p->want=cpu0_stb(c); break;
    case 14: code=cpu0_bus_trigger(s,c)?17:0; break;
    case 15: cpu0_clear(s,c); break;
    case 16: case 17: break;
    case 18:
        if (n!=12) goto bad;
        if (!lock(s,c)) {
            if (word(a+4)&1) { p->pending=1; p->deadline=ms()+word(a+8); return; }
            code=11;
        }
        break;
    case 19:
        if (s->lock==c) { c->draft.ohms=0; s->lock=NULL; }
        else code=12;
        break;
    case 23:
        cpu0_clear(s,c);
        cpu0_release(s,c);
        p->c=NULL;
        irq_close(p);
        break;
    case 20:
        if (n<12 || word(a+8)>40 || word(a+8)>n-12) goto bad;
        if (p->irq<0) { code=6; break; }
        p->enabled=!!word(a+4);
        p->handle_n=word(a+8);
        memcpy(p->handle,a+12,p->handle_n);
        p->srq=0;
        break;
    case 22: code=8; break;
    default: put(p->tx+24,3); rpc_end(p,24); return;
    }
    result(p,code); return;
bad:
    put(p->tx+24,4); rpc_end(p,24);
}

static void hs(peer *p,unsigned type,unsigned ctrl,uint32_t param,unsigned n)
{
    p->tx[0]='H'; p->tx[1]='S'; p->tx[2]=type; p->tx[3]=ctrl;
    put(p->tx+4,param); put(p->tx+8,0); put(p->tx+12,n);
    p->out=16+n;
}
static void fatal(peer *p,unsigned reason)
{
    hs(p,2,reason,0,0);
    p->closing=1;
}
// IVI-6.1, tables 21-23. One share group per logical instrument.
// Only the CPU0 poll loop accesses the key. A pending request retains rx.
static byte shared_key[MAX_FRAME];
static unsigned shared_length;
static int blocked(const server *s,const client *c)
{
    return (s->lock && s->lock!=c) || (s->shared_count && !c->shared);
}
static unsigned acquire(server *s,peer *p)
{
    client *c=p->other->c;
    if (s->lock==c) return 3;
    if (!p->lock_len) return lock(s,c)?1:0;
    if (c->shared) return 3;
    if (s->shared_count) {
        if (p->lock_len!=shared_length || memcmp(shared_key,p->rx+16,shared_length)) return 0;
    } else {
        if (s->lock || (s->owner && s->owner!=c) || (s->delivery && s->delivery!=c)) return 0;
        shared_length=p->lock_len;
        memcpy(shared_key,p->rx+16,shared_length);
    }
    c->shared=1;
    s->shared_count++;
    return 1;
}
static void unlock(server *s,peer *p)
{
    client *c=p->other->c;
    unsigned code=3;
    if (s->lock==c) { c->draft.ohms=0; s->lock=NULL; code=1; }
    else if (c->shared) { c->shared=0; s->shared_count--; code=2; }
    hs(p,5,code,0,0);
}
static void remote(server *s,unsigned ctrl)
{
    // RemoteEnable, LocalLockout and Remote, table 25. No physical panel on S9.
    if (!ctrl || ctrl==2) s->ren=s->llo=s->remote=0;
    else if (ctrl==6) s->remote=0;
    else {
        s->ren=1;
        if (ctrl>=4) s->llo=1;
        if (ctrl==3 || ctrl==5) s->remote=1;
    }
}
static unsigned hs_status(peer *q)
{
    unsigned st=cpu0_stb(q->c)&~(16u|64u);
    if (q->mav) st|=16;
    return st|((st&q->c->sre)?64:0);
}
static void interrupt_pair(server *s,peer *q,unsigned id)
{
    cpu0_interrupted(s,q->c);
    q->mav=q->expected=0;
    q->interrupted=q->other->interrupted=1;
    q->interrupt_id=q->other->interrupt_id=id;
}
static void hislip(server *s,peer *p)
{
    unsigned type=p->rx[2],ctrl=p->rx[3],v=word(p->rx+4),n=p->have-16;
    byte *data=p->rx+16;
    if (type==2) { p->closing=1; return; }
    if (p->kind==HS) {
        if (type==0 && (v>>16)>=0x100 && (!n || (n==7 && !memcmp(data,"hislip0",7)))) {
            if (!claim(s,p)) { fatal(p,4); return; }
            p->kind=SYNC; p->limit=1024;
            p->mid=0xfffffefeu;
            p->version=(v>>16)>=0x200?0x200:(v>>16)>=0x101?0x101:0x100;
            hs(p,1,0,(p->version<<16)|p->id,0);
        } else if (type==17 && !n) {
            peer *q=find(SYNC,p->ip,v);
            if (!q || q->other) { fatal(p,3); return; }
            p->kind=ASYNC; p->other=q; q->other=p;
            // No Secure Connection capability or registered VPP-9 vendor ID.
            hs(p,18,0,0,0);
        } else fatal(p,3);
        return;
    }
    if (!p->other) { fatal(p,2); return; }
    peer *q=p->kind==SYNC?p:p->other;
    client *c=q->c;
    if (type==3) return;
    if (p->kind==SYNC && p->clearing) {
        if (type==8 && !n) {
            p->clearing=p->mav=p->srq=p->expected=0;
            p->mid=0xfffffefeu;
            hs(p,9,0,0,0);
        }
        return;
    }
    if (type==26 && q->version>=0x200) {
        // Both channels. All descriptors in IVI-6.1 v2 are TLS-specific.
        hs(p,27,0,0,0);
        return;
    }
    if (type>=128) { hs(p,3,3,0,0); return; }
    if (p->kind==SYNC) {
        if (type!=6 && type!=7 && type!=12) { hs(p,3,1,0,0); return; }
        if (ctrl>1 || (type==12 && n)) { hs(p,3,2,0,0); return; }
        if (s->ren) s->remote=1;
        if (p->expected!=ctrl) cpu0_interrupted(s,c);
        p->mav=p->expected=0;
        p->mid=v;
        if (type==12) {
            if (cpu0_bus_trigger(s,c)) hs(p,3,0,0,0);
        } else feed(s,c,data,n,type==7);
        return;
    }
    if (s->ren && !blocked(s,c) && (type==4 || type==19 || type==21)) s->remote=1;
    switch (type) {
    case 4:
        if (ctrl==1) {
            p->lock_len=n;
            unsigned code=acquire(s,p);
            if (code || !v) hs(p,5,code,0,0);
            else { p->pending=1; p->deadline=ms()+v; }
        } else if (!ctrl && !n) {
            if ((c->shared || s->lock==c) && v && (int32_t)(v-q->mid)>0 &&
                v!=0xfffffefeu) { p->pending=2; p->deadline=ms()+15000; }
            else unlock(s,p);
        } else hs(p,3,2,0,0);
        break;
    case 10:
        if (ctrl>6 || n) { hs(p,3,2,0,0); break; }
        if (blocked(s,c)) q->remote_op=ctrl+1;
        else remote(s,ctrl);
        hs(p,11,0,0,0); break;
    case 15:
        if (n!=8 || (!word(data) && word(data+4)<=16)) { hs(p,3,2,0,0); break; }
        q->limit=word(data) || word(data+4)>MAX_FRAME ? MAX_FRAME:word(data+4);
        put(p->tx+16,0); put(p->tx+20,MAX_FRAME);
        hs(p,16,0,0,8);
        break;
    case 19:
        cpu0_clear(s,c); q->clearing=1;
        p->interrupted=q->interrupted=q->expected=q->mav=q->srq=0;
        if (!q->sent) q->out=0;
        hs(p,23,0,0,0); break;
    case 21:
        if (ctrl&1) q->mav=q->expected=0;
        hs(p,22,hs_status(q),0,0); break;
    case 24:
        hs(p,25,!!s->lock,s->shared_count+(s->lock && !s->lock->shared),0);
        break;
    default: hs(p,3,1,0,0);
    }
}
static void prepare(server *s,peer *p)
{
    if (p->out || p->closing || p->connecting) return;
    if (p->interrupted) {
        hs(p,p->kind==SYNC?13:14,0,p->interrupt_id,0);
        p->interrupted=0;
        return;
    }
    if (p->pending) {
        if (p->kind==ASYNC) {
            byte header[16];
            int len=recv(p->fd,header,16,MSG_PEEK);
            if (len==16 && header[2]==19) { p->pending=0; return; }
            if (p->pending==2) {
                if ((int32_t)(word(p->rx+4)-p->other->mid)>0 && ms()<p->deadline) return;
                unlock(s,p);
            } else {
                unsigned code=acquire(s,p);
                if (!code && ms()<p->deadline) return;
                hs(p,5,code,0,0);
            }
            p->pending=0;
        } else if (p->kind==CORE && p->pending==3) {
            if (blocked(s,p->c)) {
                if (ms()>=p->deadline) result(p,11);
                return;
            }
            p->pending=0;
            p->have=p->need;
            rpc(s,p);
            p->have=0;
        } else if (p->kind==CORE && p->proc==12) read_reply(s,p);
        else {
            int ok=lock(s,p->c);
            if (!ok && ms()<p->deadline) return;
            if (!ok && p->proc==10) { p->c->fd=-1; p->c=NULL; }
            p->pending=0;
            result(p,ok?0:11);
        }
    } else if (p->kind==SYNC && p->other && !p->clearing) {
        client *c=p->c;
        if (p->remote_op && !blocked(s,c)) {
            remote(s,p->remote_op-1);
            p->remote_op=0;
        }
        if (!c->size || c->wait) return;
        byte head[16];
        if (!blocked(s,c) && !p->have && recv(p->fd,head,16,MSG_PEEK)==16 &&
            (head[2]==6 || head[2]==7 || head[2]==12)) {
            interrupt_pair(s,p,word(head+4));
            return;
        }
        unsigned n=c->size-c->sent;
        if (n>p->limit-16) n=p->limit-16;
        memcpy(p->tx+16,c->output+c->sent,n);
        hs(p,c->sent+n==c->size?7:6,0,p->mid,n);
        p->expected=c->sent+n==c->size;
        p->mav=1;
        consume(s,c,n);
    } else if (p->kind==ASYNC) {
        peer *q=p->other;
        unsigned status=hs_status(q);
        if ((status&64) && !q->srq) hs(p,20,status,0,0);
        q->srq=status&64;
    }
}

// Read exactly one bounded record per turn. Partial headers and payloads
// survive poll cycles. TCP RPC fragment boundaries are unrelated to SCPI END.
static int receive(peer *p,byte *dst,unsigned *have,unsigned want)
{
    if (*have==want) return 1;
    ssize_t n=recv(p->fd,dst+*have,want-*have,0);
    if (n<0 && (errno==EAGAIN || errno==EINTR)) return 0;
    if (n<=0) return -1;
    p->activity=ms();
    *have+=n;
    return *have==want;
}
static int input(server *s,peer *p)
{
    int rc;
    if (p->kind>=HS) {
        if (p->have<16 && (rc=receive(p,p->rx,&p->have,16))<=0) return rc;
        if (p->rx[0]!='H' || p->rx[1]!='S') { fatal(p,1); return 1; }
        if (word(p->rx+8) || word(p->rx+12)>MAX_FRAME-16) {
            if (!p->skip) p->skip=((uint64_t)word(p->rx+8)<<32)|word(p->rx+12);
            unsigned chunk=p->skip>MAX_FRAME-16?MAX_FRAME-16:(unsigned)p->skip;
            rc=receive(p,p->rx,&p->have,16+chunk);
            if (rc<=0) return rc;
            p->skip-=chunk;
            if (p->skip) { p->have=16; return 0; }
            p->have=0;
            hs(p,3,4,0,0);
            return 1;
        }
        rc=receive(p,p->rx,&p->have,16+word(p->rx+12));
        if (rc<=0) return rc;
        hislip(s,p);
    } else {
        if (p->mark_n<4) {
            rc=receive(p,p->mark,&p->mark_n,4);
            if (rc<=0) return rc;
            uint32_t m=word(p->mark);
            unsigned n=m&0x7fffffffu;
            if (n>MAX_FRAME-p->have || ++p->fragments>256) return -1;
            p->need=p->have+n;
            p->more=!(m>>31);
        }
        rc=receive(p,p->rx,&p->have,p->need);
        if (rc<=0) return rc;
        p->mark_n=0;
        if (p->more) return 0;
        rpc(s,p);
    }
    p->have=p->fragments=0;
    return 1;
}
static void udp_map(server *s)
{
    static peer p;
    struct sockaddr_in addr;
    socklen_t len=sizeof addr;
    ssize_t n=recvfrom(listeners[MAP_UDP],p.rx,1024,0,(void *)&addr,&len);
    if (n<24) return;
    p.have=n; p.out=0;
    rpc(s,&p);
    if (p.out) (void)sendto(listeners[MAP_UDP],p.tx+4,p.out-4,0,(void *)&addr,len);
}
void visa_open(const char *ip,int board)
{
    for (unsigned i=0;i<5;i++) listeners[i]=-1;
    for (unsigned i=0;i<VISA_PEERS;i++) pool[i].fd=pool[i].irq=-1;
    const char *test=board?NULL:getenv("S9_TEST_VISA");
    if (!board && !test) return;
    unsigned base=test?(unsigned)atoi(test):0;
    if (base>60000) return;
    ports[MAP]=base+111; ports[CORE]=base+3950;
    ports[ABORT_RPC]=base+3951; ports[HS]=base+4880;
    for (unsigned i=0;i<4;i++) {
        listeners[i]=listen_on(ip,ports[i]);
        if (listeners[i]<0) perror("VISA listener");
    }
    int fd=socket(AF_INET,SOCK_DGRAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(ports[MAP])};
    // A unicast-only bind does not receive directed broadcasts on loopback.
    if (!board && getenv("S9_TEST_MDNS") && fd>=0) {
        if (setsockopt(fd,SOL_SOCKET,SO_BINDTODEVICE,"lo",3)) { close(fd); return; }
        ip="0.0.0.0";
    }
    if (fd>=0 && inet_pton(AF_INET,ip,&addr.sin_addr)==1 && !bind(fd,(void *)&addr,sizeof addr))
        listeners[MAP_UDP]=fd;
    else if (fd>=0) close(fd);
}
int visa_sessions(server *s,char *buf,size_t cap)
{
    unsigned used=0;
    for (int i=0;i<CLIENTS;i++) used+=s->clients[i].fd>=0;
    int n=snprintf(buf,cap,"%u/%u",used,CLIENTS);
    for (int i=0;i<CLIENTS;i++) {
        client *c=s->clients+i;
        if (c->fd<0) continue;
        const char *transport="TCP";
        for (int j=0;j<VISA_PEERS;j++)
            if (pool[j].fd>=0 && pool[j].c==c) transport=pool[j].kind==CORE?"VXI-11":"HiSLIP";
        if (n<0 || (size_t)n>=cap) return -1;
        int len=snprintf(buf+n,cap-n,",%d:%s:%s:%s",i+1,transport,
            s->lock==c?"EXCLUSIVE":c->shared?"SHARED":"FREE",
            s->owner==c?"OWNER":c->wait?"WAIT":c->size?"OUTPUT":"IDLE");
        if (len<0 || (size_t)len>=cap-n) return -1;
        n+=len;
    }
    return n;
}

void visa_ports(unsigned service[MD_SERVICES])
{
    if (listeners[HS]>=0) service[MD_HISLIP]=ports[HS];
    if (listeners[CORE]>=0 && listeners[MAP]>=0) service[MD_VXI]=ports[MAP];
}
void visa_poll(server *s,struct pollfd *f)
{
    for (int i=0;i<5;i++) f[i]=(struct pollfd){listeners[i],POLLIN,0};
    uint64_t now=ms();
    for (int i=0;i<VISA_PEERS;i++) {
        peer *p=pool+i;
        if (p->fd>=0 && (p->have || p->mark_n || p->fragments || p->kind==HS ||
            (p->kind==SYNC && !p->other) || p->kind==MAP) && now-p->activity>15000) drop(s,p);
        if (p->fd>=0) prepare(s,p);
        if (p->irq>=0) irq_prepare(p);
        f[5+VISA_PEERS+i]=(struct pollfd){p->irq,POLLIN|((p->connecting||p->irq_n)?POLLOUT:0),0};
        int hold=p->kind==SYNC && p->c && !p->clearing && blocked(s,p->c);
        f[5+i]=(struct pollfd){p->fd,POLLRDHUP|(p->out?POLLOUT:p->pending||hold||p->interrupted?0:POLLIN),0};
    }
}
void visa_step(server *s,struct pollfd *f)
{
    for (int i=0;i<VISA_PEERS;i++) {
        peer *p=pool+i;
        irq_step(p,f[5+VISA_PEERS+i].revents);
        int re=f[5+i].revents;
        if (p->fd<0 || !re) continue;
        if (re&(POLLRDHUP|POLLHUP|POLLERR|POLLNVAL)) { drop(s,p); continue; }
        if (p->kind==SYNC && (re&POLLIN) && !p->clearing && blocked(s,p->c)) continue;
        if ((re&POLLIN) && input(s,p)<0) { drop(s,p); continue; }
        if ((re&POLLOUT) && p->out) {
            ssize_t n=send(p->fd,p->tx+p->sent,p->out-p->sent,MSG_NOSIGNAL);
            if (n<=0) {
                if (n<0 && (errno==EAGAIN || errno==EINTR)) continue;
                drop(s,p); continue;
            }
            p->sent+=n;
            if (p->sent==p->out) p->sent=p->out=0;
        }
        if ((p->closing && !p->out) || (p->c && p->c->discard==2)) drop(s,p);
    }
    if (f[MAP_UDP].revents&POLLIN) udp_map(s);
    for (int i=0;i<4;i++) if (f[i].revents&POLLIN) {
        struct sockaddr_in addr;
        socklen_t len=sizeof addr;
        int fd=accept4(listeners[i],(void *)&addr,&len,SOCK_NONBLOCK|SOCK_CLOEXEC);
        if (fd<0) continue;
        int one=1;
        (void)setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof one);
        int j=0;
        while (j<VISA_PEERS && pool[j].fd>=0) j++;
        if (j==VISA_PEERS) close(fd);
        else {
            peer *p=pool+j;
            memset(p,0,offsetof(peer,rx));
            cpu0_keepalive(fd);
            p->irq=-1; p->fd=fd; p->kind=i; p->ip=addr.sin_addr.s_addr; p->activity=ms();
        }
    }
}
void visa_close(server *s)
{
    for (int i=0;i<VISA_PEERS;i++) drop(s,pool+i);
    for (int i=0;i<5;i++) if (listeners[i]>=0) close(listeners[i]);
}
