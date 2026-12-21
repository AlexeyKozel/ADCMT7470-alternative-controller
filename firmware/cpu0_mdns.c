// IPv4 link-local DNS-SD. All state belongs to the CPU0 poll loop.
#define _GNU_SOURCE
#include "cpu0_internal.h"
#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

enum { A=1, PTR=12, TXT=16, SRV=33, ANY=255, PORT=5353 };
enum { HOST=MD_SERVICES, REVERSE, ENUMERATE, COUNT };
static const char *const types[MD_SERVICES]={
    "_http._tcp.local","_lxi._tcp.local","_hislip._tcp.local",
    "_scpi-raw._tcp.local","_vxi-11._tcp.local"
};
static const char enumeration[]="_services._dns-sd._udp.local";
typedef unsigned char byte;
typedef struct { byte data[1400]; unsigned n; int error; } packet;
static struct {
    int fd,ctl,ready,tls;
    const char *iface;
    lan_profile *lan;
    unsigned service_suffix;
    uint64_t changes;
    uint64_t persist;
    char service[64];
    unsigned serial,port[MD_SERVICES],index,seq,suffix,rx,tx;
    struct in_addr addr,mask;
    char ip[16],netmask[16],mac[18],host[64],reverse[48];
    char instance[MD_SERVICES][96],resource[MD_SERVICES][80];
    uint64_t check,next,pending,last[COUNT];
    unsigned queued,question[COUNT];
} d={.fd=-1,.ctl=-1};
static const struct sockaddr_in group={.sin_family=AF_INET,
    .sin_port=__builtin_bswap16(PORT),.sin_addr={__builtin_bswap32(0xe00000fb)}};

static uint64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000+t.tv_nsec/1000000;
}
static unsigned u16(const byte *p) { return p[0]*256u+p[1]; }
static void set16(byte *p,unsigned n) { p[0]=n>>8; p[1]=n; }
static void bytes(packet *p,const void *src,unsigned n)
{
    if (n>sizeof p->data-p->n) { p->error=1; return; }
    memcpy(p->data+p->n,src,n);
    p->n+=n;
}
static void number(packet *p,unsigned n)
{
    byte b[2];
    set16(b,n); bytes(p,b,2);
}
static void label(packet *p,const char *s,unsigned n)
{
    if (!n || n>255) { p->error=1; return; }
    byte len=n;
    bytes(p,&len,1); bytes(p,s,n);
}
static void name(packet *p,const char *s)
{
    for (;;) {
        const char *dot=strchr(s,'.');
        unsigned n=dot ? (unsigned)(dot-s):strlen(s);
        if (n>63) { p->error=1; return; }
        label(p,s,n);
        if (!dot) break;
        s=dot+1;
    }
    bytes(p,"",1);
}
// Compression pointers must lead backwards. Bound pointer chains and expanded names.
static int decode(const byte *buf,unsigned len,unsigned *pos,char dest[256])
{
    unsigned i=*pos,stop=len,n=0,resume=0;
    for (unsigned hops=0;hops<128 && i<stop;hops++) {
        unsigned size=buf[i++];
        if (!size) {
            dest[n]=0;
            *pos=resume?resume:i;
            return 1;
        }
        if ((size&192)==192 && i<stop) {
            unsigned off=((size&63)<<8)|buf[i];
            if (off<12 || off>=i-1) return 0;
            if (!resume) resume=i+1;
            stop=i-1; i=off;
            continue;
        }
        if (size>63 || size>stop-i || n+size+1>=256 || memchr(buf+i,0,size)) return 0;
        if (n) dest[n++]='.';
        memcpy(dest+n,buf+i,size); n+=size; i+=size;
    }
    return 0;
}
static void txt(packet *p,unsigned i)
{
    char field[128];
    label(p,"txtvers=1",9);
    if (i==MD_HTTP) { label(p,"path=/",6); return; }
    label(p,"Manufacturer=ADCMT",18);
    label(p,"Model=7470M",11);
    snprintf(field,sizeof field,"SerialNumber=%09u",d.serial);
    label(p,field,strlen(field));
    label(p,"FirmwareVersion=0.1",19);
    if (i==MD_VXI && *d.resource[i]) {
        snprintf(field,sizeof field,"Address=%.79s",d.resource[MD_VXI]);
        label(p,field,strlen(field));
    }
}
static void wire_name(packet *p,const char *s)
{
    // A dot inside the instance is data, not a DNS label separator.
    for (unsigned i=0;i<MD_SERVICES;i++) if (!strcasecmp(s,d.instance[i])) {
        label(p,s,strlen(d.service)); name(p,types[i]); return;
    }
    name(p,s);
}
static void rr(packet *p,unsigned i,unsigned type,int legacy,int goodbye)
{
    const char *owner=i==HOST?d.host:i==REVERSE?d.reverse:
        i>=ENUMERATE?enumeration:type==PTR?types[i]:d.instance[i];
    wire_name(p,owner); number(p,type);
    number(p,legacy || type==PTR ? 1:0x8001);
    number(p,0); number(p,goodbye?0:legacy==1?10:type==PTR?4500:120);
    unsigned start=p->n;
    number(p,0);
    if (p->error) return;
    if (type==A) bytes(p,&d.addr,4);
    else if (type==PTR) wire_name(p,i==REVERSE?d.host:i>=ENUMERATE?types[i-ENUMERATE]:d.instance[i]);
    else if (type==SRV) {
        number(p,0); number(p,0); number(p,d.port[i]); name(p,d.host);
    } else txt(p,i);
    set16(p->data+start,p->n-start-2);
}
static void transmit(packet *p,const struct sockaddr_in *to)
{
    if (!p->error && sendto(d.fd,p->data,p->n,MSG_NOSIGNAL,(const void *)to,sizeof *to)==(ssize_t)p->n)
        d.tx++;
}
static void probe(void)
{
    packet p={.n=12};
    unsigned count=1;
    name(&p,d.host); number(&p,ANY); number(&p,0x8001);
    for (unsigned i=0;i<MD_SERVICES;i++) if (d.port[i]) {
        wire_name(&p,d.instance[i]); number(&p,ANY); number(&p,0x8001);
        count++;
    }
    set16(p.data+4,count); set16(p.data+8,count);
    rr(&p,HOST,A,2,0);
    for (unsigned i=0;i<MD_SERVICES;i++) if (d.port[i]) rr(&p,i,SRV,2,0);
    transmit(&p,&group);
}
static void reply(unsigned i,int goodbye,const struct sockaddr_in *to,
                  unsigned id,const char *question,unsigned qt)
{
    packet p={.n=12};
    int legacy=question!=NULL;
    set16(p.data,id); set16(p.data+2,0x8400);
    if (legacy) {
        set16(p.data+4,1); wire_name(&p,question); number(&p,qt); number(&p,1);
    }
    unsigned answers=1,extra=0;
    if (i==ENUMERATE) {
        answers=0;
        for (unsigned j=0;j<MD_SERVICES;j++) if (d.port[j]) {
            rr(&p,ENUMERATE+j,PTR,legacy,goodbye); answers++;
        }
    } else if (i==HOST || i==REVERSE) rr(&p,i,i==HOST?A:PTR,legacy,goodbye);
    else {
        if (qt==TXT || qt==SRV) {
            rr(&p,i,qt,legacy,goodbye);
            rr(&p,i,qt==TXT?SRV:TXT,legacy,goodbye);
            extra=2;
        } else {
            if (qt==PTR) rr(&p,i,PTR,legacy,goodbye);
            rr(&p,i,SRV,legacy,goodbye); rr(&p,i,TXT,legacy,goodbye);
            if (qt==PTR) extra=3;
            else { answers=2; extra=1; }
        }
        rr(&p,HOST,A,legacy,goodbye);
    }
    set16(p.data+6,answers); set16(p.data+10,extra);
    transmit(&p,to);
}
static void announce(int goodbye)
{
    for (unsigned i=0;i<MD_SERVICES;i++)
        if (d.port[i]) reply(i,goodbye,&group,0,NULL,PTR);
    reply(REVERSE,goodbye,&group,0,NULL,PTR);
}
static void names(void)
{
    char suffix[16]="",base[64];
    if (d.suffix) snprintf(suffix,sizeof suffix,"-%u",d.suffix+1);
    snprintf(d.host,sizeof d.host,"%s%s.local",d.lan->active.host,suffix);
    snprintf(base,sizeof base,"ADCMT 7470M %09u",d.serial);
    const char *service=*d.lan->record.service?d.lan->record.service:base;
    *suffix=0;
    if (d.service_suffix) snprintf(suffix,sizeof suffix," (%u)",d.service_suffix+1);
    size_t n=strlen(service),limit=63-strlen(suffix);
    if (n>limit) {
        n=limit;
        while (n && ((unsigned char)service[n]&192)==128) n--;
    }
    memcpy(d.service,service,n);
    strcpy(d.service+n,suffix);
    for (unsigned i=0;i<MD_SERVICES;i++)
        snprintf(d.instance[i],sizeof d.instance[i],"%s.%s",d.service,types[i]);
}
static void detach(void)
{
    if (d.fd>=0) {
        if (d.ready) announce(1);
        close(d.fd);
    }
    d.fd=-1; d.ready=0; d.queued=d.seq=0;
}
static void refresh(uint64_t now)
{
    d.check=now+500;
    struct ifreq r={0};
    snprintf(r.ifr_name,sizeof r.ifr_name,"%s",d.iface);
    if (ioctl(d.ctl,SIOCGIFFLAGS,&r) || !(r.ifr_flags&IFF_UP) ||
        !(r.ifr_flags&IFF_RUNNING) || ioctl(d.ctl,SIOCGIFADDR,&r)) {
        detach(); d.ip[0]=0; return;
    }
    struct in_addr addr=((struct sockaddr_in *)&r.ifr_addr)->sin_addr;
    if (!addr.s_addr || ioctl(d.ctl,SIOCGIFNETMASK,&r)) { detach(); return; }
    struct in_addr mask=((struct sockaddr_in *)&r.ifr_netmask)->sin_addr;
    if (d.fd>=0 && addr.s_addr==d.addr.s_addr && mask.s_addr==d.mask.s_addr) return;
    detach();
    if (ioctl(d.ctl,SIOCGIFINDEX,&r)) return;
    d.index=r.ifr_ifindex;
    if (ioctl(d.ctl,SIOCGIFHWADDR,&r)) return;
    const byte *mac=(const byte *)r.ifr_hwaddr.sa_data;
    snprintf(d.mac,sizeof d.mac,"%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
    d.addr=addr; d.mask=mask;
    inet_ntop(AF_INET,&addr,d.ip,sizeof d.ip);
    inet_ntop(AF_INET,&mask,d.netmask,sizeof d.netmask);
    const byte *a=(const byte *)&addr;
    snprintf(d.reverse,sizeof d.reverse,"%u.%u.%u.%u.in-addr.arpa",a[3],a[2],a[1],a[0]);
    snprintf(d.resource[MD_HISLIP],80,"TCPIP::%s::hislip0::INSTR",d.ip);
    snprintf(d.resource[MD_VXI],80,"TCPIP::%s::inst0::INSTR",d.ip);
    snprintf(d.resource[MD_RAW],80,"TCPIP::%s::%u::SOCKET",d.ip,d.port[MD_RAW]);
    if (d.lan->record.disabled) return;
    int fd=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
    if (fd<0) return;
    int one=1,ttl=255;
    struct sockaddr_in local={.sin_family=AF_INET,.sin_port=htons(PORT)};
    struct ip_mreqn join={.imr_multiaddr=group.sin_addr,.imr_address=addr,.imr_ifindex=d.index};
    if (setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one) ||
        setsockopt(fd,IPPROTO_IP,IP_PKTINFO,&one,sizeof one) ||
        setsockopt(fd,IPPROTO_IP,IP_TTL,&ttl,sizeof ttl) ||
        setsockopt(fd,IPPROTO_IP,IP_MULTICAST_TTL,&ttl,sizeof ttl) ||
        setsockopt(fd,IPPROTO_IP,IP_MULTICAST_IF,&join,sizeof join) ||
        bind(fd,(void *)&local,sizeof local) ||
        setsockopt(fd,IPPROTO_IP,IP_ADD_MEMBERSHIP,&join,sizeof join)) {
        close(fd); return;
    }
    d.fd=fd;
    d.next=now+now%251;
}

static int match(const char *q,unsigned t)
{
    if ((t==A || t==ANY) && !strcasecmp(q,d.host)) return HOST;
    if ((t==PTR || t==ANY) && !strcasecmp(q,d.reverse)) return REVERSE;
    if ((t==PTR || t==ANY) && !strcasecmp(q,enumeration)) return ENUMERATE;
    for (unsigned i=0;i<MD_SERVICES;i++) if (d.port[i]) {
        if ((t==PTR || t==ANY) && !strcasecmp(q,types[i])) return i;
        if ((t==SRV || t==TXT || t==ANY) && !strcasecmp(q,d.instance[i])) return i;
    }
    return -1;
}
static void process(const byte *buf,unsigned len,const struct sockaddr_in *src,int multicast)
{
    if (len<12 || (u16(buf+2)&0x780f)) return;
    unsigned qd=u16(buf+4),an=u16(buf+6),ns=u16(buf+8),ar=u16(buf+10);
    if (qd>64 || an+ns+ar>128) return;
    int response=buf[2]&128,legacy=src->sin_port!=htons(PORT);
    if (response && (legacy || src->sin_addr.s_addr==d.addr.s_addr)) return;
    if (!multicast && ((src->sin_addr.s_addr^d.addr.s_addr)&d.mask.s_addr)) return;
    if (legacy && qd!=1) return;
    unsigned pos=12,selected=0,unicast=0,kind[COUNT]={0};
    char q[256],original[256]="";
    for (unsigned k=0;k<qd;k++) {
        if (!decode(buf,len,&pos,q) || len-pos<4) return;
        unsigned t=u16(buf+pos),cl=u16(buf+pos+2);
        pos+=4;
        int i=match(q,t);
        if (i<0 || (cl&32767)!=1) continue;
        if (legacy) strcpy(original,q);
        if (!legacy && i<MD_SERVICES && !strcasecmp(types[i],q) && t==ANY) t=PTR;
        if (!multicast || legacy || (cl&32768)) unicast|=1u<<i;
        selected|=1u<<i;
        if (kind[i] && kind[i]!=t) kind[i]=ANY;
        else kind[i]=t;
    }
    unsigned clash=0;
    for (unsigned k=0;k<an+ns+ar;k++) {
        if (!decode(buf,len,&pos,q) || len-pos<10) return;
        unsigned t=u16(buf+pos),ttl=u16(buf+pos+4)*65536u+u16(buf+pos+6),n=u16(buf+pos+8);
        pos+=10;
        if (n>len-pos) return;
        int i=match(q,t);
        int competing=!response && !legacy && !d.ready && k>=an && k<an+ns;
        if ((response || competing) && ttl && (u16(buf+pos-8)&32767)==1 &&
            src->sin_addr.s_addr!=d.addr.s_addr) {
            if (i==HOST && t==A && n==4) {
                int cmp=memcmp(buf+pos,&d.addr,4);
                if (response?cmp!=0:cmp>0) clash|=1;
            } else if (i>=0 && i<MD_SERVICES && t==SRV && n>=7) {
                unsigned off=pos+6;
                char target[256];
                if (!decode(buf,len,&off,target) || off!=pos+n) return;
                int cmp=memcmp(buf+pos,"\0\0\0\0",4);
                if (!cmp) cmp=(int)u16(buf+pos+4)-(int)d.port[i];
                if (!cmp && strcasecmp(target,d.host)) {
                    packet remote={0},own={0};
                    name(&remote,target); name(&own,d.host);
                    if (remote.error) return;
                    cmp=memcmp(remote.data,own.data,remote.n<own.n?remote.n:own.n);
                }
                if (response?cmp!=0:cmp>0) clash|=2;
            } else if (response && i>=0 && i<MD_SERVICES && t==TXT) {
                packet own={0}; txt(&own,i);
                if (n!=own.n || memcmp(buf+pos,own.data,n)) clash|=2;
            }
        }
        if (!response && k<an && i>=0 && i<MD_SERVICES && t==PTR && ttl>=2250 &&
            kind[i]==PTR && !(unicast&(1u<<i))) {
            unsigned off=pos;
            if (decode(buf,len,&off,q) && off==pos+n && !strcasecmp(q,d.instance[i]))
                selected&=~(1u<<i);
        }
        pos+=n;
    }
    if (clash) {
        if (d.ready) announce(1);
        if (clash&1) d.suffix=(d.suffix%65535)+1;
        if (clash&2) d.service_suffix=(d.service_suffix%65535)+1;
        names();
        d.ready=d.seq=d.queued=0;
        d.next=now_ms()+1000;
        d.persist=d.next+5000;
        return;
    }
    if (!selected || !d.ready || response) return;
    d.rx++;
    uint64_t now=now_ms();
    for (unsigned i=0;i<COUNT;i++) if (selected&(1u<<i)) {
        if (unicast&(1u<<i)) {
            reply(i,0,src,legacy?u16(buf):0,legacy?original:NULL,kind[i]);
        } else {
            if (!d.queued) d.pending=now+20+now%61;
            unsigned t=kind[i];
            if ((d.queued&(1u<<i)) && d.question[i]!=t)
                t=(t==PTR || d.question[i]==PTR)?PTR:ANY;
            d.question[i]=t;
            d.queued|=1u<<i;
        }
    }
}
void mdns_reset(void)
{
    detach();
    d.check=d.persist=0;
    d.suffix=d.lan->trial && strcmp(d.lan->active.host,d.lan->record.saved.host)?0:d.lan->record.host_id;
    d.service_suffix=d.lan->record.service_id;
    names();
}
void mdns_open(unsigned serial,int board,unsigned raw,unsigned http,lan_profile *lan)
{
    d.lan=lan;
    d.serial=serial;
    mdns_reset();
    // Port 80 still serves public XML and redirects browsers to HTTPS.
    d.port[MD_HTTP]=d.port[MD_LXI]=http==443?80:http;
    d.tls=http==443;
    d.port[MD_RAW]=raw;
    visa_ports(d.port);
    if (!board && !getenv("S9_TEST_MDNS")) return;
    d.iface=board?"eth0":"lo";
    d.ctl=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0);
}
void mdns_poll(struct pollfd *f)
{
    uint64_t now=now_ms();
    if (d.ctl>=0 && now>=d.check) refresh(now);
    *f=(struct pollfd){d.fd,POLLIN,0};
    if (d.fd<0) return;
    if (d.seq<5 && now>=d.next) {
        if (d.seq<3) probe();
        else { d.ready=1; announce(0); }
        d.next=now+(d.seq<3?250:1000);
        d.seq++;
    }
    if (d.ready && d.persist && now>=d.persist && !d.lan->trial && now>=d.changes) {
        if (lan_names(d.lan,d.suffix,d.service_suffix)) d.changes=now+60000;
        d.persist=0;
    }
    if (d.queued && now>=d.pending) {
        for (unsigned i=0;i<COUNT;i++) if ((d.queued&(1u<<i)) && now-d.last[i]>=1000) {
            reply(i,0,&group,0,NULL,d.question[i]);
            d.last[i]=now;
            d.queued&=~(1u<<i);
        }
    }
}
void mdns_step(const struct pollfd *f)
{
    if (d.fd<0 || !(f->revents&POLLIN)) return;
    byte buf[2048];
    struct sockaddr_in src;
    struct iovec vec={buf,sizeof buf};
    union { struct cmsghdr align; byte buf[CMSG_SPACE(sizeof(struct in_pktinfo))]; } control;
    struct msghdr m={.msg_name=&src,.msg_namelen=sizeof src,.msg_iov=&vec,.msg_iovlen=1,
                     .msg_control=control.buf,.msg_controllen=sizeof control.buf};
    ssize_t n=recvmsg(d.fd,&m,0);
    if (n<=0 || (m.msg_flags&(MSG_TRUNC|MSG_CTRUNC))) return;
    for (struct cmsghdr *c=CMSG_FIRSTHDR(&m);c;c=CMSG_NXTHDR(&m,c)) {
        if (c->cmsg_level!=IPPROTO_IP || c->cmsg_type!=IP_PKTINFO) continue;
        struct in_pktinfo pkt;
        memcpy(&pkt,CMSG_DATA(c),sizeof pkt);
        if ((unsigned)pkt.ipi_ifindex==d.index)
            process(buf,n,&src,pkt.ipi_addr.s_addr==group.sin_addr.s_addr);
    }
}
void mdns_close(void)
{
    detach();
    if (d.ctl>=0) close(d.ctl);
    d.ctl=-1;
}
int mdns_host(const char *host,unsigned port)
{
    char full[80];
    snprintf(full,sizeof full,"%s:%u",d.host,port);
    return d.ready && !strcasecmp(host,port==80?d.host:full);
}
int mdns_description(char *body,size_t cap,int xml)
{
    if (!xml) return snprintf(body,cap,
        "{\"ready\":%d,\"hostname\":\"%s\",\"ip\":\"%s\",\"rx\":%u,\"tx\":%u,"
        "\"http\":%u,\"hislip\":%u,\"socket\":%u,\"vxi11\":%u}",
        d.ready,d.host,d.ip,d.rx,d.tx,d.port[MD_HTTP],d.port[MD_HISLIP],d.port[MD_RAW],d.port[MD_VXI]);
    char resources[512]="";
    for (unsigned i=MD_HISLIP;i<MD_SERVICES;i++) if (d.port[i] && *d.resource[i]) {
        size_t used=strlen(resources);
        snprintf(resources+used,sizeof resources-used,
                 "<InstrumentAddressString>%s</InstrumentAddressString>",d.resource[i]);
    }
    if (!d.ip[0] || (!d.ready && !d.lan->record.disabled)) return -1;
    char gateway[48]="",address[16],description[400],*w=description;
    FILE *f=d.lan->store.emulated?NULL:fopen("/run/lan.status","r");
    if (f) {
        struct in_addr a;
        if (fscanf(f,"%*s %*s %*s %15s",address)==1 && inet_pton(AF_INET,address,&a)==1)
            snprintf(gateway,sizeof gateway,"<Gateway>%s</Gateway>",address);
        fclose(f);
    }
    for (const char *q=d.service;*q;q++) {
        const char *escape=*q=='&'?"&amp;":*q=='<'?"&lt;":*q=='>'?"&gt;":NULL;
        if (escape) { strcpy(w,escape); w+=strlen(escape); }
        else *w++=*q;
    }
    *w=0;
    char port[16]="";
    if (d.port[MD_HTTP]!=80) snprintf(port,sizeof port,":%u",d.port[MD_HTTP]);
    char functions[384]="",custom[48]="";
    if (d.port[MD_HISLIP] && d.port[MD_HISLIP]!=4880)
        snprintf(custom,sizeof custom,"<Port>%u</Port>",d.port[MD_HISLIP]);
    if (d.port[MD_VXI] || d.port[MD_HISLIP])
        snprintf(functions,sizeof functions,"<LXIExtendedFunctions>%s%s%s%s</LXIExtendedFunctions>",
            d.port[MD_VXI]?"<Function FunctionName=\"LXI VXI-11 Discovery and Identification\" Version=\"1.1\"/>":"",
            d.port[MD_HISLIP]?"<Function FunctionName=\"LXI HiSLIP\" Version=\"1.4\">":"",
            custom,d.port[MD_HISLIP]?"</Function>":"");
    const char *automatic=d.lan->active.manual?"false":"true";
    return snprintf(body,cap,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<LXIDevice xmlns=\"http://lxistandard.org/schemas/InstrumentIdentification/2.0\" "
        "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" "
        ">"
        "<Manufacturer>ADCMT</Manufacturer><Model>7470M</Model><SerialNumber>%09u</SerialNumber>"
        "<FirmwareRevision>0.1</FirmwareRevision><ManufacturerDescription>7470M</ManufacturerDescription>"
        "<HomepageURL>%s://%s%s/%s</HomepageURL><UserDescription>%s</UserDescription>"
        "<IdentificationURL>%s://%s%s/lxi/identification</IdentificationURL>"
        "<Interface xsi:type=\"NetworkInformation\" InterfaceType=\"LXI\" IPType=\"IPv4\">"
        "%s<Hostname>%s</Hostname><IPAddress>%s</IPAddress><SubnetMask>%s</SubnetMask>"
        "<MACAddress>%s</MACAddress>%s<DHCPEnabled>%s</DHCPEnabled>"
        "<AutoIPEnabled>%s</AutoIPEnabled></Interface>"
        "<LXIVersion>1.6.2</LXIVersion>%s</LXIDevice>\n",
        d.serial,d.tls?"https":"http",d.ip,port,d.tls?"lxi":"",description,d.tls?"https":"http",d.ip,port,resources,d.lan->record.disabled?d.lan->active.host:d.host,
        d.ip,d.netmask,d.mac,gateway,automatic,automatic,
        functions);
}
