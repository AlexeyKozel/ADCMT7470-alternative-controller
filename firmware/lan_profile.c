#define _GNU_SOURCE
#include "lan_profile.h"
#include <arpa/inet.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

_Static_assert(offsetof(lan_record,verifier)==320,"v25 LAN prefix");
_Static_assert(offsetof(lan_record,version)==248,"v24 LAN prefix");
_Static_assert(offsetof(lan_record,ntp)==CFG_WEB_FIELDS*8,"v75 LAN prefix");
_Static_assert(sizeof(lan_record)==CFG_NTP_FIELDS*8,"NTP profile size");

static int ipv4(const char *text,uint32_t *value)
{
    struct in_addr addr;
    if (inet_pton(AF_INET,text,&addr)!=1) return 0;
    *value=ntohl(addr.s_addr);
    return 1;
}

static int unicast(const char *text,uint32_t *value)
{
    return ipv4(text,value) && *value>>24 && *value>>24!=127 && *value>>24<224;
}

// Wire format: host,mode,address,mask,gateway,dns1,dns2. Empty field = "-".
int lan_parse(lan_config *out,const char *input)
{
    char buf[128],*p=buf,*field[7];
    if (strlen(input)>=sizeof buf) return 0;
    strcpy(buf,input);
    for (int i=0;i<7;i++) {
        field[i]=strsep(&p,",");
        if (!field[i] || !*field[i]) return 0;
        if (i>=2 && !strcmp(field[i],"-")) field[i][0]=0;
    }
    size_t n=strlen(field[0]);
    if (p || n>32 || field[0][0]=='-' || field[0][n-1]=='-' ||
        strspn(field[0],"abcdefghijklmnopqrstuvwxyz0123456789-")!=n ||
        strspn(field[0],"0123456789")==n ||
        (strcmp(field[1],"0") && strcmp(field[1],"1"))) return 0;
    lan_config c={.manual=field[1][0]=='1'};
    strcpy(c.host,field[0]);
    uint32_t ip,mask,a;
    if (c.manual) {
        if (!unicast(field[2],&ip) || ip>>16==0xa9fe || !ipv4(field[3],&mask) ||
            !mask || ~mask<3 || (~mask & (~mask+1)) ||
            !(ip&~mask) || (ip|mask)==UINT32_MAX) return 0;
        if (*field[4] && (!unicast(field[4],&a) || a==ip || ((a^ip)&mask) ||
                          !(a&~mask) || (a|mask)==UINT32_MAX)) return 0;
        strcpy(c.ip,field[2]); strcpy(c.mask,field[3]); strcpy(c.gateway,field[4]);
    } else if (*field[2] || *field[3] || *field[4]) return 0;
    if (*field[6] && (!*field[5] || !strcmp(field[5],field[6]))) return 0;
    for (int i=0;i<2;i++) {
        if (*field[i+5] && !unicast(field[i+5],&a)) return 0;
        strcpy(c.dns[i],field[i+5]);
    }
    *out=c;
    return 1;
}

static const char *opt(const char *v) { return *v?v:"-"; }

static int valid(const lan_config *c)
{
    char buf[128];
    lan_config check;
    // Empty values in NAND are NUL padded. Rebuild the canonical wire form.
    if (!memchr(c->host,0,sizeof c->host) || !memchr(c->ip,0,16) ||
        !memchr(c->mask,0,16) || !memchr(c->gateway,0,16) ||
        !memchr(c->dns[0],0,16) || !memchr(c->dns[1],0,16)) return 0;
    snprintf(buf,sizeof buf,"%s,%d,%s,%s,%s,%s,%s",c->host,c->manual,
             opt(c->ip),opt(c->mask),opt(c->gateway),opt(c->dns[0]),opt(c->dns[1]));
    return lan_parse(&check,buf) && !memcmp(c,&check,sizeof check);
}

static cfg_values pack(const lan_record *record)
{
    cfg_values v={0};
    memcpy(&v,record,sizeof *record);
    return v;
}

static int save(lan_profile *l,lan_record r)
{
    if (!r.version) r.version=1;
    cfg_values v=pack(&r);
    if (!cfg_write(&l->store,&v)) return 0;
    l->record=r;
    return 1;
}

void lan_open(lan_profile *l,unsigned serial,int board,const char *path)
{
    *l=(lan_profile){.store={.fd=-1,.failed=1}};
    snprintf(l->active.host,sizeof l->active.host,"adcmt7470m-%09u",serial);
    l->record.saved=l->active;
    l->record.version=1;
    // A locally administered address per nine-digit serial, allocated once.
    unsigned id=serial+2;
    snprintf(l->record.mac,18,"02:00:%02x:%02x:%02x:%02x",id>>24,id>>16&255,id>>8&255,id&255);
    if (!board && !path) return;
    if (board && access("/etc/release",F_OK)) return; // JTAG and RAM installer
    cfg_values defaults=pack(&l->record);
    if (cfg_open_net(&l->store,path,&defaults)) {
        lan_record r;
        memcpy(&r,&l->store.saved,sizeof r);
        unsigned a,b,c,d;
        char mac[18];
        if (!r.mac[17] && sscanf(r.mac,"02:00:%2x:%2x:%2x:%2x",&a,&b,&c,&d)==4 &&
            snprintf(mac,sizeof mac,"02:00:%02x:%02x:%02x:%02x",a,b,c,d)==17 &&
            !strcmp(mac,r.mac) && r.version<=2 && r.disabled<=1 && !r.service[63] && valid(&r.saved) && (!r.next.host[0] || valid(&r.next))) {
            l->enabled=1;
            l->record=r;
            l->active=r.saved;
            if (r.next.host[0]) {
                // Consume before use. A second cold start always recovers saved.
                lan_config trial=r.next;
                r.next=(lan_config){0};
                if (save(l,r)) { l->active=trial; l->trial=1; }
            }
        }
    }
    if (board) {
        const lan_config *c=&l->active;
        FILE *f=fopen("/run/lan.tmp","w");
        if (f) {
            int ok=fprintf(f,"%s %s %d %s %s %s %s %s\n",l->record.mac,c->host,c->manual,
                          opt(c->ip),opt(c->mask),opt(c->gateway),opt(c->dns[0]),opt(c->dns[1]))>0;
            if (!fclose(f) && ok) rename("/run/lan.tmp","/run/lan.boot");
        }
    }
}

// The NTP parser validates the complete list before calling this function.
int lan_save_ntp(lan_profile *l,const char *list)
{
    if (!l->enabled || l->store.failed) return 503;
    if (l->trial) return 409;
    lan_record r=l->record;
    size_t n=strlen(list);
    if (n>=sizeof r.ntp) return 400;
    memset(r.ntp,0,sizeof r.ntp);
    memcpy(r.ntp,list,n);
    return save(l,r)?200:503;
}

int lan_password(lan_profile *l,const unsigned char verifier[48])
{
    lan_record r=l->record;
    if (!l->enabled || l->trial || l->store.failed) return 0;
    r.version=2;
    memcpy(r.verifier,verifier,sizeof r.verifier);
    return save(l,r);
}

int lan_update(lan_profile *l,unsigned boot,const char *body)
{
    char tag[56];
    snprintf(tag,sizeof tag,"%u,%" PRIu64 ",",boot,l->store.generation);
    if (!l->enabled || l->store.failed) return 503;
    if (strncmp(body,tag,strlen(tag))) return 409;
    body+=strlen(tag);
    lan_record r=l->record;
    if (l->trial) {
        if (strcmp(body,"confirm")) return 409;
        if (strcmp(r.saved.host,l->active.host)) r.host_id=0;
        r.saved=l->active;
    } else if (!strcmp(body,"cancel")) r.next=(lan_config){0};
    else {
        if (!lan_parse(&r.next,body)) return 400;
        if (!memcmp(&r.next,&r.saved,sizeof r.saved)) r.next=(lan_config){0};
    }
    if (!save(l,r)) return 503;
    l->trial=0;
    return 200;
}

// UTF-8 service label, truncated on a code point boundary (LXI 10.4.2.1).
static int service_label(char dest[64],const unsigned char *p)
{
    size_t n=0;
    while (*p && n<63) {
        unsigned b=*p, k=b<128?1:b<224?2:b<240?3:4;
        if (b<32 || b==127 || (b>=128 && b<194) || b>244) return 0;
        for (unsigned i=1;i<k;i++) if ((p[i]&192)!=128) return 0;
        if ((b==224 && p[1]<160) || (b==237 && p[1]>=160) ||
            (b==240 && p[1]<144) || (b==244 && p[1]>=144)) return 0;
        if (n+k>63) break;
        memcpy(dest+n,p,k);
        n+=k; p+=k;
    }
    dest[n]=0;
    return !n || strspn(dest," ")!=n;
}

int lan_names(lan_profile *l,unsigned host,unsigned service)
{
    lan_record r=l->record;
    if (!l->enabled || l->trial || l->store.failed || host>65535 || service>65535) return 0;
    r.host_id=host; r.service_id=service;
    return save(l,r);
}

int lan_discovery(lan_profile *l,unsigned boot,const char *body)
{
    char tag[56];
    snprintf(tag,sizeof tag,"%u,%" PRIu64 ",",boot,l->store.generation);
    if (!l->enabled || l->store.failed) return 503;
    if (l->trial || strncmp(body,tag,strlen(tag))) return 409;
    body+=strlen(tag);
    if ((*body!='0' && *body!='1') || body[1]!=',') return 400;
    lan_record r=l->record;
    r.disabled=*body=='0';
    memset(r.service,0,sizeof r.service);
    if (!service_label(r.service,(const unsigned char *)body+2)) return 400;
    if (strcmp(r.service,l->record.service)) r.service_id=0;
    return save(l,r)?200:503;
}

int lan_json(const lan_profile *l,unsigned boot,char *buf,size_t cap)
{
    const lan_config *c=l->record.next.host[0]?&l->record.next:&l->active;
    char status[128]="";
    if (!l->store.emulated && l->enabled) {
        FILE *f=fopen("/run/lan.status","r");
        if (f) {
            if (fgets(status,sizeof status,f))
                status[strspn(status,"0123456789. ABCDEFGHIJKLMNOPQRSTUVWXYZ-")]=0;
            fclose(f);
        }
    }
    char label[128],*w=label;
    for (const char *q=l->record.service;*q;q++) {
        if (*q=='"' || *q=='\\') *w++='\\';
        *w++=*q;
    }
    *w=0;
    return snprintf(buf,cap,"{\"boot\":%u,\"generation\":\"%" PRIu64 "\",\"writable\":%d,\"discovery\":%d,\"service\":\"%s\","
        "\"trial\":%d,\"pending\":%d,\"mac\":\"%s\",\"active\":\"%s\",\"status\":\"%s\","
        "\"host\":\"%s\",\"manual\":%d,\"ip\":\"%s\",\"mask\":\"%s\",\"gateway\":\"%s\","
        "\"dns1\":\"%s\",\"dns2\":\"%s\"}",boot,l->store.generation,l->enabled&&!l->store.failed,!l->record.disabled,label,
        l->trial,!!l->record.next.host[0],l->record.mac,l->active.host,status,c->host,
        c->manual,c->ip,c->mask,c->gateway,c->dns[0],c->dns[1]);
}
