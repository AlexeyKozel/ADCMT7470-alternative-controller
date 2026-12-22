#define _GNU_SOURCE
// SCPI frontend for the S9 profile. All session state is owned by CPU0.
#include "cpu0_internal.h"
#include "afe_inl.h"
#include "afe_text.h"
#include "s9_report.h"
#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

typedef struct { const char *alias,*name; unsigned arg; } header;
static const header headers[]={
#include "cpu0_headers.inc"
};
static const header *lookup(const char *key)
{
    size_t i=0,n=sizeof headers/sizeof *headers;
    while (i<n) {
        size_t mid=(i+n)/2;
        int cmp=strcmp(key,headers[mid].alias);
        if (!cmp) return headers+mid;
        if (cmp<0) n=mid; else i=mid+1;
    }
    return NULL;
}
static const char *message(int code)
{
    switch (code) {
    case 0: return "No error";
    case -102: return "Syntax error";
    case -104: return "Data type error";
    case -108: return "Parameter not allowed";
    case -109: return "Missing parameter";
    case -113: return "Undefined header";
    case -211: return "Trigger ignored";
    case -213: return "Init ignored";
    case -214: return "BUS trigger incompatible with READ";
    case -215: return "BUS arm incompatible with READ";
    case -221: return "Settings conflict";
    case -222: return "Data out of range";
    case -224: return "Illegal parameter value";
    case -225: return "Out of memory";
    case -230: return "Data unavailable";
    case -231: return "Data questionable";
    case -240: return "AFE unavailable";
    case -241: return "Hardware missing";
    case -310: return "Platform unavailable";
    case -350: return "Queue overflow";
    case -363: return "Input buffer overrun";
    case -410: return "Query interrupted";
    default: return "Device error";
    }
}
static void error(client *c,int code)
{
    if (!c || !code) return;
    c->draft.ohms=0; // Never execute a partial upload after a parser error.
    if (c->nerr==32) { c->errors[31]=-350; c->esr|=8; }
    else c->errors[c->nerr++]=code;
    c->esr|=code==-240?8u:1u<<(6-(-code/100)); // physical AFE failure is a device event
}
static void transition(status_group *g,unsigned next)
{
    g->event|=(~g->cond&next&g->ptr)|(g->cond&~next&g->ntr);
    g->cond=next;
}
static void conditions(server *s,client *c)
{
    unsigned action=atomic_load(&s->monitor.action)&7;
    unsigned oper=s->phase==STARTING ? 2:s->draining ? 512:s->active ?
        (action==1?64:action==3?32:16):s->ready_count ? 1024:0;
    unsigned ques=s->phase>=POST_FAILED ? 4096:s->overload;
    transition(&c->oper,oper);
    transition(&c->ques,ques);
}
static void update_levels(server *s)
{
    for (client *c=s->clients;c<s->clients+CLIENTS;c++)
        if (c->fd>=0) conditions(s,c);
}
static int fault_code(server *s)
{
    return s->phase==PLATFORM_FAILED ? -310:s->phase>=POST_FAILED ? -240:0;
}
unsigned cpu0_stb(client *c)
{
    unsigned value=(c->nerr ? 4:0)|((c->ques.event&c->ques.enable)?8:0)|
        (c->size?16:0)|((c->ese&c->esr)?32:0)|((c->oper.event&c->oper.enable)?128:0);
    return value|((value&c->sre)?64:0);
}
static int append(client *c,const void *p,size_t n)
{
    if (n>=OUTPUT-c->size) return -225;
    memcpy(c->output+c->size,p,n);
    c->size+=n;
    return 0;
}
static int answer(client *c,const char *fmt,...)
{
    char buf[1280];
    va_list ap;
    va_start(ap,fmt);
    int n=vsnprintf(buf,sizeof buf,fmt,ap);
    va_end(ap);
    if (n<0 || (size_t)n>=sizeof buf || (c->size && append(c,";",1))) return -225;
    return append(c,buf,n);
}
static int block(client *c,size_t n)
{
    char len[16];
    int digits=snprintf(len,sizeof len,"%zu",n);
    return digits>9 || n+16>OUTPUT-c->size ? -225:answer(c,"#%d%s",digits,len);
}
static int utc_data(server *s,client *c,unsigned start,unsigned n)
{
    if (!s->ready_count) return -230;
    if (!start || !n || start>s->ready_count || n>s->ready_count-start+1) return -222;
    if (21*n+1>=OUTPUT-c->size) return -225;
    if (c->size) c->output[c->size++]=';';
    for (unsigned i=0;i<n;i++) {
        const utc_tag *t=cpu0_utc(s,cpu0_result(s,start-1+i));
        if (i) c->output[c->size++]=',';
        if (!t->ns) {
            if (append(c,"NA,NA",5)) return -225;
        } else {
            char buf[32];
            int k=snprintf(buf,sizeof buf,"%"PRIu64",%"PRIu64,t->ns/1000000000,t->ns%1000000000/20);
            if (k<0 || (size_t)k>=sizeof buf || append(c,buf,k)) return -225;
        }
    }
    return 0;
}
static int data(server *s,client *c,unsigned start,unsigned n)
{
    if (!s->ready_count) return -230;
    if (!start || !n || start>s->ready_count || n>s->ready_count-start+1) return -222;
    if (c->binary) {
        if (block(c,8*n)) return -225;
        for (unsigned i=0;i<n;i++) {
            uint64_t bits;
            const c1_point *p=cpu0_result(s,start-1+i);
            double value=p->reading.outcome==AFL2_OVERLOAD ? 9.9e37 : p->reading.value;
            memcpy(&bits,&value,8);
            for (unsigned j=0;j<8;j++)
                c->output[c->size++]=(unsigned char)(bits>>(8*(c->swap?j:7-j)));
        }
    } else {
        if (26*n+1>=OUTPUT-c->size) return -225;
        if (c->size) c->output[c->size++]=';';
        for (unsigned i=0;i<n;i++) {
            char buf[32];
            const c1_point *p=cpu0_result(s,start-1+i);
            if (i) c->output[c->size++]=',';
            if (p->reading.outcome==AFL2_OVERLOAD) {
                if (append(c,"+9.9E37",7)) return -225;
            } else {
                size_t k=afl2_text_value(buf,sizeof buf,p->reading.value);
                if (!k || append(c,buf,k)) return -225;
            }
        }
    }
    return 0;
}

static int diagnostic(server *s,client *c,const char *key,const char *arg)
{
    const cpu1_boot *b=s->app->boot;
    int known=s->phase!=STARTING && s->phase!=PLATFORM_FAILED;
    if (!strcmp(key,"FAULT?"))
        return answer(c,"%s",s->first_fault[0]?s->first_fault:"NONE");
    if (!strcmp(key,"SESS?")) {
        char text[384];
        return visa_sessions(s,text,sizeof text)<0?-225:answer(c,"%s",text);
    }
    if (!strcmp(key,"WORKER?"))
        return answer(c,"boot=%u,restarts=%u,phase=%u,drain=%u,io=%u,last=%s",
                      s->boot_id,s->restarts,s->phase,s->draining,
                      atomic_load(&s->monitor.ioctl_inflight),s->last_fault[0]?s->last_fault:"NONE");
    if (!strcmp(key,"MODE?")) return answer(c,"OFF");
    if (!strcmp(key,"BOOT?")) {
        unsigned failed=known && b->error && b->diag<=74 && b->check[b->diag].result==POST_FAIL ? b->diag:0;
        return answer(c,"%u,%s,%u,%u,%u",s->boot_id,s->phase==STARTING?"INITIALIZE":
            s->phase==ONLINE?(uncalibrated(s)?"UNCALIBRATED":"READY"):"FAULT",failed,
            known && b->ram_ok?2:0,s->phase==ONLINE && !measurement_blocked(s));
    }
    if (!strcmp(key,"PHAS?") || !strcmp(key,"ZERO?") || !strcmp(key,"AZ:TIM?")) {
        if (s->phase!=ONLINE || s->draining || (s->active ? !s->total : !s->ready_count)) return -230;
        const c1_point *p=cpu0_latest(s);
        if (!p->phases || p->phases>AFL2_SEQ_MAX) return -230;
        if (!strcmp(key,"AZ:TIM?"))
            return answer(c,"%u,%u,%d",p->returns,p->cmd_from_start,p->cmd_from_end);
        if (!strcmp(key,"ZERO?")) {
            const c1_zero *z=&p->zero;
            if (!z->gain) return answer(c,"%u,%u,NA,0,0,NA,NA,NA,NA",p->epoch,p->serial);
            unsigned j=zero_index(z->gain);
            return answer(c,"%u,%u,%s,%llu,%u,%08x,%08x,%08x,%08x",p->epoch,p->serial,
                          (p->adc[0].phase&15)==8 ? "SCAN":"HELD",(unsigned long long)z->tick,
                          j==0 ? 1 : j==1 ? 10 : 100,z->code[j],z->code[0],z->code[1],z->code[2]);
        }
        char line[2048];
        int n=snprintf(line,sizeof line,"%u,%u,%04x,%u",p->epoch,p->serial,p->terminal,p->phases);
        for (unsigned i=0;i<p->phases;i++) {
            if (n<0 || (size_t)n>=sizeof line) return -225;
            int k=snprintf(line+n,sizeof line-n,",%08x:%08x:%u:%u:%u",p->adc[i].phase,
                     p->adc[i].code,p->adc[i].step,p->adc[i].settle,p->adc[i].conversion);
            if (k<0) return -225;
            n+=k;
        }
        if ((size_t)n>=sizeof line || (c->size && append(c,";",1))) return -225;
        return append(c,line,n);
    }
    if (!strcmp(key,"POST?")) {
        if (s->phase==STARTING) {
            uint64_t progress=atomic_load_explicit(&s->progress,memory_order_acquire);
            unsigned rows=progress&4095;
            if (rows>C1_ICAL_ROWS) return -230;
            char *text=NULL;
            size_t len=0;
            FILE *out=open_memstream(&text,&len);
            if (!out) return -225;
            fprintf(out,"PARTIAL stage=%u pc=%u worker=%u rows=%u ms=%u io=%u\n",
                    (unsigned)(progress>>28)&15,(unsigned)(progress>>20)&255,
                    (unsigned)(progress>>12)&255,rows,(unsigned)(progress>>32),atomic_load(&s->monitor.ioctl_inflight));
            if (rows) s9_rows(out,b,rows);
            int err=fclose(out);
            int rc=err || !text || block(c,len) ? -225:append(c,text,len);
            free(text);
            return rc;
        }
        size_t n=strlen(s->report);
        return block(c,n) ? -225:append(c,s->report,n);
    }
    if (!strcmp(key,"LINK?")) {
        if (!known) return answer(c,"NA,NA,NA,NA,NA,NA,NA,NA,NA");
        return answer(c,"50000000,%"PRIuFAST64",NA,NA,NA,NA,NA,NA,%u",
                      atomic_load(&s->monitor.tick),atomic_load(&s->monitor.frame_errors));
    }
    if (!strcmp(key,"DMA?")) {
        if (!known) return answer(c,"NA,NA,NA,NA,NA");
        return answer(c,"NA,NA,NA,%"PRIuFAST64",NA",atomic_load(&s->monitor.consumed));
    }
    if (!strcmp(key,"SETT?"))
        return answer(c,"%s,%"PRIu64",%d,%u",s->storage.failed ? "FAULT" :
                      s->storage.fd<0 ? "NONE":"NAND",s->storage.generation,
                      s->storage.slot,s->storage.damaged);
    if (!strcmp(key,"RELAY?")) {
        c1_monitor *m=&s->monitor;
        for (int i=0;known && i<4;i++) {
            unsigned before=atomic_load(&m->revision),counts[5];
            for (int j=0;j<5;j++) counts[j]=atomic_load(&m->writes[j]);
            unsigned path=atomic_load(&m->analog_path),src=atomic_load(&m->route);
            if (!(before&1) && before==atomic_load(&m->revision) && path)
                return answer(c,"%u,%u,%u,%u,%u,%04X,%04X,%04X",counts[0],counts[1],
                              counts[2],counts[3],counts[4],path,src>>16,src&65535);
        }
        return answer(c,"NA,NA,NA,NA,NA,NA,NA,NA");
    }
    if (!strcmp(key,"SOUR?")) {
        for (int i=0;known && i<4;i++) {
            unsigned before=atomic_load(&s->monitor.revision);
            unsigned route=atomic_load(&s->monitor.route);
            uint_fast64_t tick=atomic_load(&s->monitor.tick);
            if (!(before&1) && before==atomic_load(&s->monitor.revision) && (route>>16) && (route&65535))
                return answer(c,"%"PRIuFAST64",UNK,#H%04X,#H%04X,UNK,NA,NA",tick,route>>16,route&65535);
        }
        return answer(c,"NA,UNK,NA,NA,UNK,NA,NA");
    }
    if (!strcmp(key,"TEST:CAT?")) {
        if (answer(c,"5,6,7,8")) return -225;
        for (int i=11;i<=74;i++) {
            char field[6];
            int len=snprintf(field,sizeof field,",%d",i);
            if (append(c,field,len)) return -225;
        }
        return 0;
    }
    char *end;
    long id=strtol(arg,&end,10);
    if (*end || id<1 || id>83) return -222;
    if (!known || id>78) return -230;
    const boot_check *d=b->check+id;
    const char *state=d->result==POST_PASS?"PASS":d->result==POST_FAIL?"FAIL":
                      d->result==POST_NA?"SKIP":"UNKNOWN";
    char a[24]="NA",z[24]="NA",value[32]="NA",lo[32]="NA",hi[32]="NA";
    static const char *const rule[]={"BITS","LE","GE","IN","STRICT","IN"};
    if (d->mode) {
        if (d->mode!=4) snprintf(a,sizeof a,"#H%08X",d->raw[0]);
        if (d->mode==5) snprintf(z,sizeof z,"#H%08X",d->raw[1]);
        snprintf(value,sizeof value,"%.17g",d->value);
        if (d->mode!=1) snprintf(lo,sizeof lo,"%.17g",d->center-(d->mode==2?0:d->tolerance));
        if (d->mode!=2) snprintf(hi,sizeof hi,"%.17g",d->center+(d->mode==1?0:d->tolerance));
    } else if (d->result==POST_PASS) snprintf(a,sizeof a,"#H%04X",d->raw[0]);
    return answer(c,"%u,%ld,%s,%s,%s,%s,%s,%s,%s",s->boot_id,id,state,a,z,value,lo,hi,rule[d->mode]);
}

static int natural(const char *a,unsigned max,unsigned *out)
{
    char *end;
    if (*a=='-') return -222;
    unsigned long v=strtoul(a,&end,10);
    if (!*a || *end) return -104;
    if (v>max) return -222;
    *out=v;
    return 0;
}
static int parse_hold(const char *arg,adc_series *d)
{
    static const char *names[]={"1MS,","1PLC,","5PLC,","10PLC,","100PLC,"};
    static const unsigned plc[]={0,1,5,10,100};
    if (strncasecmp(arg,"P8,",3) && strncasecmp(arg,"P9,",3)) return -222;
    const char *a=arg+3;
    unsigned j=0;
    while (j<5 && strncasecmp(a,names[j],strlen(names[j]))) ++j;
    if (j==5) return -222;
    a+=strlen(names[j]);
    if (strncmp(a,"50,",3) && strncmp(a,"60,",3)) return -222;
    unsigned n,groups=plc[j]==100 ? 10 : 1;
    unsigned ga=0,gb=0,extra=0;
    if (strchr(a+3,',')) {
        // Optional fixed six-sample blocks A/B. Zero B suppresses gain rewrites.
        if (groups!=1) return -222;
        const char *part=a+3;
        unsigned *field[]={&n,&ga,&gb};
        for (unsigned i=0;i<3;i++) {
            const char *comma=strchr(part,',');
            char text[5];
            if (!comma || comma==part || comma-part>=4) return -222;
            memcpy(text,part,comma-part);
            text[comma-part]=0;
            if (natural(text,ADC_ROWS,field[i])) return -222;
            part=comma+1;
        }
        if (!n || n%12 || natural(part,50000,&extra) ||
            (ga!=1 && ga!=10 && ga!=100) || (gb && gb!=1 && gb!=10 && gb!=100) ||
            (arg[1]=='9' && (ga!=1 || gb>1))) return -222;
    } else if (natural(a+3,ADC_ROWS/groups,&n) || !n) return -222;
    d->gain_a=ga; d->gain_b=gb; d->extra_us=extra;
    d->selector=arg[1]-'0';
    d->limit=n*groups;
    d->hold_hz=a[0]=='5' ? 50 : 60;
    d->hold_plc=plc[j];
    d->pre_zero_us=0;
    return 0;
}

static int masks(client *c,const char *k,const char *a)
{
    if (!strcmp(k,"STAT:PRES")) {
        c->oper.ptr=c->ques.ptr=32767;
        c->oper.ntr=c->ques.ntr=c->oper.enable=c->ques.enable=0;
        return 0;
    }
    status_group *g=k[5]=='Q'?&c->ques:&c->oper;
    if (k[9]=='?') {
        int rc=answer(c,"%u",g->event);
        if (!rc) g->event=0;
        return rc;
    }
    const char *field=k+10;
    unsigned *v=*field=='C'?&g->cond:*field=='E'?&g->enable:*field=='P'?&g->ptr:&g->ntr;
    return strchr(field,'?')?answer(c,"%u",*v):natural(a,32767,v);
}

static const char *const functions[]={"VOLT:DC","RES","FRES"};
static const double ranges[][7]={{.1,1,10,100,1000},{10,100,1000,10000,100000,1000000,10000000}};
static int mode(const char *arg)
{
    if (!strncmp(arg,"VOLT",4)) return 0;
    if (!strncmp(arg,"FRES",4)) return 2;
    return 1;
}
static c1_layer immediate(void)
{
    return (c1_layer){.count=1,.period=50000000};
}
static void layers(server *s)
{
    s->config.arm=s->config.trig=immediate();
}
void cpu0_defaults(server *s)
{
    memset(s->by_resolution,0,sizeof s->by_resolution);
    memset(s->digits,0,sizeof s->digits);
    memset(s->ocomp,0,sizeof s->ocomp);
    s->mains=s->app->cfg.mains;
    s->capacity=C1_LIMIT;
    s->config=(c1_request){.zero_epoch=s->config.zero_epoch,.az.enabled=1,.settle=250000,.gap=3000,.deadline=15000000};
    layers(s);
    for (unsigned i=0;i<3;i++) {
        s->profiles[i]=(afl2_request){i,2,1,0,30000000/s->mains,1};
        s->plc[i]=10;
        s->seconds[i]=0;
    }
}
static int number(const char *arg,const char *suffix,double *out)
{
    char *end;
    if (!*arg || strchr(arg,'X')) return -104;
    double v=strtod(arg,&end);
    if (!isfinite(v) || end==arg) return -104;
    if (*end && strcmp(end,suffix)) {
        if (!strcmp(end,"MAOHM") && !strcmp(suffix,"OHM")) {
            *out=v*1e6;
            return 0;
        }
        if (!*suffix || strcmp(end+1,suffix)) return -104;
        if (*end=='M') v/=1000;
        else if (*end=='K') v*=1000;
        else if (*end=='U') v/=1000000;
        else if (*end=='N') v/=1e9;
        else if (*end=='P') v/=1e12;
        else return -104;
    }
    *out=v;
    return 0;
}
static int range(afl2_request *r,const char *arg)
{
    unsigned top=r->mode ? 6:4;
    if (!*arg || !strcmp(arg,"DEF") || !strcmp(arg,"DEFAULT")) {
        r->index=top; r->automatic=1;
        return 0;
    }
    const double *table=ranges[!!r->mode];
    double v;
    if (!strcmp(arg,"MAX") || !strcmp(arg,"MAXIMUM")) v=table[top];
    else if (!strcmp(arg,"MIN") || !strcmp(arg,"MINIMUM")) v=table[0];
    else if (number(arg,r->mode?"OHM":"V",&v)) return -104;
    if (!v || fabs(v)>table[top]) return -222;
    unsigned i=0;
    while (table[i]<fabs(v)) i++;
    r->index=i; r->automatic=0;
    return 0;
}
static int timing(server *s,unsigned m,unsigned hz,int secs,double val)
{
    unsigned p=0;
    if (fabs(val-(secs?.001:hz*.001))<=1./6000000*(secs?1:hz)) p=0;
    else {
        for (unsigned i=1;i<=100;i=i==1 ? 5:i==5 ? 10:i*10)
            if (fabs(val-(secs?(double)i/hz:i))<=1./6000000*(secs?1:hz)) { p=i; break; }
        if (!p) return -222;
    }
    s->by_resolution[m]=0;
    s->digits[m]=0;
    s->seconds[m]=secs;
    s->plc[m]=p;
    s->profiles[m].groups=p==100?10:1;
    s->profiles[m].ticks_3mhz=p?(p>10?10:p)*3000000/hz:3000;
    return 0;
}
// At nominal full scale each DCV and OHM range produces 10 V at the ADC.
// One wire count at x1 corresponds to 1/81920000 V for 200 ms.
static const unsigned apertures[]={0,1,5,10,100}; // 0 is fixed 1 ms
static double quantum(unsigned m,unsigned index,unsigned hz,unsigned plc)
{
    return ranges[!!m][index]*(plc?hz:1000)/(4096000000.0*(plc?plc:1));
}

// Every full range maps to the same nominal ADC span. Range cancels out
// of quantum / nominal, including on retries inside one CPU1 AUTO series.
static double available_digits(unsigned hz,unsigned plc)
{
    return log10(4096000000.0*(plc?plc:1)/(plc?hz:1000));
}

static int select_digits(server *s,client *c,unsigned m,double d)
{
    if (!isfinite(d) || d<=0) return -222;
    unsigned p=0;
    int limited=1;
    for (size_t i=0;i<sizeof apertures/sizeof *apertures;i++) {
        p=apertures[i];
        if (available_digits(s->mains,p)>=d) { limited=0; break; }
    }
    int rc=timing(s,m,s->mains,!p,p?p:.001);
    if (!rc) {
        s->digits[m]=d;
        s->by_resolution[m]=1;
        if (limited && c) error(c,-231);
    }
    return rc;
}

static int resolution(server *s,client *c,unsigned m,const afl2_request *r,const char *a)
{
    unsigned plc=1;
    int limited=0;
    if (!strcmp(a,"MIN") || !strcmp(a,"MINIMUM")) plc=100;
    else if (!strcmp(a,"MAX") || !strcmp(a,"MAXIMUM")) plc=0;
    else if (strcmp(a,"DEF") && strcmp(a,"DEFAULT")) {
        double target;
        if (number(a,m?"OHM":"V",&target)) return -104;
        if (!isfinite(target) || target<=0) return -222;
        // The largest nominal has the coarsest step in AUTO.
        unsigned j=r->automatic?(m?6:4):r->index;
        size_t i=0;
        while (i<sizeof apertures/sizeof *apertures &&
               quantum(m,j,s->mains,apertures[i])>target) i++;
        if (i==sizeof apertures/sizeof *apertures) {
            limited=1;
            --i;
        }
        plc=apertures[i];
    }
    int rc=timing(s,m,s->mains,!plc,plc?plc:.001);
    if (!rc) s->by_resolution[m]=strcmp(a,"DEF") && strcmp(a,"DEFAULT");
    // Queue the execution error without suppressing the pending MEAS? response.
    if (!rc && limited) error(c,-231);
    return rc;
}

static int profiles(server *s,client *c,const char *a)
{
    if (*a!='"' && *a!=39) return -104;
    const char *end=strchr(a+1,*a);
    if (!end || end[1]!=',' || !end[2]) return -109;
    if (strchr(end+2,',')) return -108;
    char name[128];
    if (snprintf(name,sizeof name,"CONF:%.*s",(int)(end-a-1),a+1)>=(int)sizeof name) return -224;
    const header *h=lookup(name);
    if (!h || strncmp(h->name,"CONF:",5) || !strcmp(h->name,"CONF:VREF")) return -224;
    unsigned m=mode(h->name+5);
    double v;
    if (number(end+2,m?"OHM":"V",&v)) return -104;
    unsigned j=0,n=m?7:5;
    while (j<n && ranges[!!m][j]!=v) j++;
    if (j==n) return -222;
    if (answer(c,"5")) return -225;
    for (unsigned i=0;i<5;i++) {
        char field[96];
        unsigned p=apertures[i];
        int len=snprintf(field,sizeof field,",%.17g,%.17g,%.17g",p?(double)p:s->mains*.001,
                         p?(double)p/s->mains:.001,quantum(m,j,s->mains,p));
        if (len<0 || (size_t)len>=sizeof field || append(c,field,len)) return -225;
    }
    return 0;
}
static cfg_values snapshot_settings(const server *s)
{
    cfg_values v={{s->config.vref_input ? 3 : s->config.measure.mode,s->config.rear,s->mains,s->capacity}};
    for (unsigned i=0;i<3;i++) {
        unsigned j=4+5*i;
        const afl2_request *r=&s->profiles[i];
        v.value[j]=r->automatic ? (i ? 6 : 4) : r->index;
        v.value[j+1]=r->automatic;
        v.value[j+2]=r->az;
        v.value[j+3]=s->plc[i];
        v.value[j+4]=s->seconds[i];
        memcpy(&v.value[29+i],&s->digits[i],sizeof(double));
    }
    for (unsigned i=0;i<2;i++) {
        const c1_layer *l=i ? &s->config.trig : &s->config.arm;
        unsigned j=19+4*i;
        v.value[j]=l->source; v.value[j+1]=l->count;
        v.value[j+2]=l->delay; v.value[j+3]=l->period;
    }
    v.value[27]=s->ocomp[1]; v.value[28]=s->ocomp[2];
    return v;
}

void cpu0_restore(server *s)
{
    const char *path=s->app->core<0 ? getenv("S9_TEST_SETTINGS") : NULL;
    s->storage.fd=-1;
    if (s->app->core<0 && !path) return;
    cfg_values d=snapshot_settings(s);
    if (!cfg_open(&s->storage,s->app->cfg.serial,path,&d)) return;
    const uint64_t *v=s->storage.saved.value;
    if (v[0]<3) s->config.measure.mode=v[0];
    s->config.vref_input=v[0]==3;
    if (v[1]<=1) s->config.rear=v[1];
    if (afl2_inl_active(&s->restored.factors.inl)) s->mains=50;
    else if (v[2]==50 || v[2]==60) s->mains=v[2];
    if (v[3] && v[3]<=C1_LIMIT) s->capacity=v[3];
    for (unsigned i=0;i<3;i++) {
        unsigned j=4+5*i;
        afl2_request *r=&s->profiles[i];
        if (v[j]<(i ? 7u : 5u)) r->index=v[j];
        if (v[j+1]<=1) r->automatic=v[j+1];
        if (v[j+2]<=1) r->az=v[j+2];
        uint64_t p=v[j+3];
        if (p!=0 && p!=1 && p!=5 && p!=10 && p!=100) p=10;
        timing(s,i,s->mains,!p,p ? (double)p : .001);
        s->seconds[i]=v[j+4]==1;
        double d;
        memcpy(&d,&v[29+i],sizeof d);
        if (isfinite(d) && d>0) select_digits(s,NULL,i,d);
        if (i) s->ocomp[i]=v[26+i]==1 && !r->automatic && r->index<=3;
    }
    if (s->config.vref_input) {
        s->config.measure.mode=AFL2_DCV;
        s->profiles[0].index=2; s->profiles[0].az=1; s->profiles[0].automatic=0;
    }
    for (unsigned i=0;i<2;i++) {
        c1_layer *l=i ? &s->config.trig : &s->config.arm;
        unsigned j=19+4*i;
        if (v[j]<=AFL2_TR_BUS) l->source=v[j];
        if (v[j+1] && v[j+1]<=C1_LIMIT) l->count=v[j+1];
        if (!(v[j+2]>>40)) l->delay=v[j+2];
        if (v[j+3] && !(v[j+3]>>40)) l->period=v[j+3];
    }
    if (s->config.arm.count*s->config.trig.count>s->capacity)
        s->config.arm.count=s->config.trig.count=1;
}

static void save_settings(server *s)
{
    if (s->storage.fd<0 || s->storage.failed || s->phase!=ONLINE) return;
    cfg_values v=snapshot_settings(s);
    if (!cfg_write(&s->storage,&v)) s->storage.failed=1;
}

static int boolean(const char *arg,unsigned *value)
{
    if (!strcmp(arg,"ON") || !strcmp(arg,"1")) *value=1;
    else if (!strcmp(arg,"OFF") || !strcmp(arg,"0")) *value=0;
    else return -224;
    return 0;
}
static int layer(client *c,c1_layer *l,const char *field,const char *arg,int query)
{
    if (*field=='S') {
        if (query) return answer(c,"%s",l->source==0?"IMM":l->source==1?"TIM":"BUS");
        if (!strcmp(arg,"BUS")) l->source=AFL2_TR_BUS;
        else if (!strcmp(arg,"TIM") || !strcmp(arg,"TIMER")) l->source=AFL2_TR_TIM;
        else if (!strcmp(arg,"IMM") || !strcmp(arg,"IMMEDIATE")) l->source=AFL2_TR_IMM;
        else return -241;
        return 0;
    }
    if (*field=='C') {
        if (query) return answer(c,"%u",l->count);
        unsigned n;
        int rc=natural(arg,C1_LIMIT,&n);
        if (rc || !n) return rc?rc:-222;
        l->count=n;
        return 0;
    }
    uint64_t *ticks=*field=='T'?&l->period:&l->delay;
    if (query) return answer(c,"%.17g",*ticks/50000000.);
    double v;
    if (number(arg,"S",&v)) return -104;
    if (v<0 || v*50000000.>1099511627775.) return -222;
    uint64_t t=(uint64_t)ceil(v*50000000.);
    if (!t && *field=='T') return -222;
    *ticks=t;
    return 0;
}

static int busy(server *s)
{
    return s->active || s->draining || s->phase==STARTING;
}
static int owner(server *s,client *c)
{
    return (!s->shared_count || c->shared) && (!s->lock || s->lock==c) && (!s->owner || s->owner==c) &&
           (!s->delivery || s->delivery==c);
}
static void cancel(server *s)
{
    if (s->committing) return;
    if (s->draining || (!s->active && (s->phase!=ONLINE ||
        !(atomic_load(&s->monitor.analog_path)&4)))) return;
    s->draining=ps_cancel(&s->app->shared->bus);
    (void)cpu1_notify(s->app->port->command);
    update_levels(s);
}
void cpu0_interrupted(server *s,client *c)
{
    if (s->delivery==c) s->delivery=NULL;
    c->size=c->sent=0;
    error(c,-410);
}

void cpu0_clear(server *s,client *c)
{
    c->draft.ohms=0;
    if (s->owner==c) cancel(s);
    if (s->delivery==c) s->delivery=NULL;
    c->in=c->discard=c->queued_len=c->wait=c->opc=0;
    c->size=c->sent=0;
    c->tail[0]=0;
}

int cpu0_bus_trigger(server *s,client *c)
{
    if (!owner(s,c) || !s->active || s->draining ||
        (s->config.trig.source!=AFL2_TR_BUS && s->config.arm.source!=AFL2_TR_BUS)) return -211;
    if (!cpu1_post(s->app->shared,1,s->request,C1_BUS)) return -211;
    (void)cpu1_notify(s->app->port->command);
    return 0;
}

static int start_cal_job(server *s,client *c,unsigned kind,double reference,unsigned dry,
                         unsigned p5_us,unsigned p4_us)
{
    if (kind<1 || kind>8 || (dry==1 && kind<7) || (dry>=2 && kind!=2) || dry>CAL_RAM+1) return -222;
    if (busy(s) || s->phase!=ONLINE || !owner(s,c) || s->delivery ||
        (!s->dc && !(s->app->cfg.initial_setup && kind==3)) || s->acal_store.failed) return -213;
    if (measurement_blocked(s) && (dry || kind!=3)) return -221;
    if (afl2_inl_active(&s->active_cal.factors.inl) && (dry || (kind>=7))) return -221;
    c1_shared *shared=s->app->shared;
    if (dry) {
        s->diag_ready=0;
        s->cycle.valid=0;
        memset(&s->cal_diag,0,sizeof s->cal_diag);
        s->cal_diag.p5_us=p5_us;
        s->cal_diag.p4_us=p4_us;
        s->cal_diag.hybrid=dry-1;
        if (dry==CAL_RAM+1) s->cal_diag.program=c->draft;
    }
    atomic_store(&s->probes,0);
    shared->slots[1]=(c1_slot){.config={.job=kind==7?CAL_ZERO_FRONT:kind==8?CAL_ZERO_REAR:
                                      kind==5?CAL_DC:kind==6?CAL_OH:
                                      kind==1?CAL_ICALDC:kind==3?CAL_ICAL:CAL_ICALOH,
                              .probes=kind==4 || kind==6,.anchors=(kind>=2 && kind<=4) || kind==6,
                              .external_s9=kind>=5,.reference=reference},
                              .published=&s->probes,.dry_cal=dry ? &s->cal_diag : NULL,
                              .profile_base=s->switching_inl ? &s->inl_base : NULL};
    if (!++s->request) s->request++;
    if (!cpu1_post(shared,1,s->request,C1_CAL)) return -221;
    s->active=1;
    s->owner=c;
    s->acal=kind;
    s->dry_cal=dry;
    s->cal_error=c->nerr=s->ready_count=s->overload=0;
    s->total=s->window=0;
    update_levels(s);
    (void)cpu1_notify(s->app->port->command);
    return 0;
}

int panel_acal(server *s,client *c,unsigned kind,double reference)
{
    return start_cal_job(s,c,kind,reference,0,0,0);
}

static void zero_events(FILE *f,const afl2_event *e,unsigned n)
{
    fputc('[',f);
    for (unsigned i=0;i<n;i++)
        fprintf(f,"%s[%"PRIu64",%u,%u]",i?",":"",((uint64_t)e[i].time_hi<<32)|e[i].time_lo,
                e[i].type_flags_seq>>24,e[i].data);
    fputc(']',f);
}

static void hybrid_summary(FILE *f,const cal_comparison *z)
{
    fprintf(f,",\"rref\":%.17g,\"L\":%.17g,\"X\":%.17g,\"anchors\":[%.17g,%.17g]",
            z->rref,z->l,z->x,z->ref[0],z->ref[1]);
    for (unsigned i=0;i<2;i++) {
        fprintf(f,",\"%s\":{\"g10\":%.17g,\"g100\":%.17g,\"r\":[",
                i?"hybrid":"stock",z->view[i].g10,z->view[i].g100);
        for (unsigned j=0;j<4;j++) fprintf(f,"%s%.17g",j?",":"",z->view[i].r[j]);
        fputs("],\"k\":[",f);
        for (unsigned j=0;j<7;j++) fprintf(f,"%s%.17g",j?",":"",z->view[i].k[j]);
        fputs("]}",f);
    }
    fputs(",\"ppm\":[",f);
    for (unsigned j=0;j<7;j++)
        fprintf(f,"%s%.17g",j?",":"",1e6*(z->view[1].k[j]/z->view[0].k[j]-1));
    fputc(']',f);
}

static const char *const ram_names[]={"CURR","SOURCE","K6","GAIN","MUX","WAIT","READ","AZ"};
_Static_assert(sizeof ram_names/sizeof *ram_names==RAM_AZ+1,"AFE command table");

static int diagnostic_report(server *s,client *c,const char *a,unsigned hybrid)
{
    unsigned id;
    unsigned page=0;
    int bracket=hybrid==CAL_ZSZ;
    if (!bracket && hybrid>=CAL_HYB_LONG && !strncmp(a,"7,",2)) {
        if (natural(a+2,(hybrid==CAL_RAM || cal_iso(hybrid) || cal_abba(hybrid)) ? 8 : cal_k14_fast(hybrid) ? 7 : 5,&page) || !page) return -222;
        a="7";
    }
    if (natural(a,hybrid?60:53,&id) || (id && (hybrid ?
            !((id>=7 && id<=16) || id==22 || id>=57) : id<34))) return -222;
    if (!bracket && hybrid>=CAL_HYB_LONG && id==7 && !page) return -222;
    if (!s->diag_ready || s->cycle.valid || s->dry_cal || s->cal_diag.hybrid!=hybrid) return -230;
    const c1_cal_diag *d=&s->cal_diag;
    char *buf=NULL;
    size_t size=0;
    FILE *f=open_memstream(&buf,&size);
    if (!f) return -225;
    fprintf(f,"{\"run\":%u,\"side\":%u,\"bank\":%"PRIu64",\"used\":%u,\"completed\":%u,\"error\":%u",
            s->diag_ready,d->side,d->bank,d->trace.used,d->completed,d->error);
    if (hybrid) fprintf(f,",\"valid\":%u",d->valid);
    else fprintf(f,",\"p5_us\":%u,\"p4_us\":%u",d->p5_us,d->p4_us);
    if (bracket) {
        fprintf(f,",\"k6\":1,\"c16_signal_pairs\":10,\"c7_signal_pairs\":%u,\"c7_skip\":%u",
                10u+CAL_ZSZ_SKIP,(unsigned)CAL_ZSZ_SKIP);
        hybrid=1;
    }
    if (hybrid>=CAL_HIST60) fprintf(f,",\"history\":%u",hybrid);
    if (!id) {
        if (hybrid==CAL_RAM) {
            fprintf(f,",\"ohms\":%u,\"aperture_us\":200000,\"program\":[",d->program.ohms);
            for (unsigned j=0;j<d->program.count;j++) {
                ram_op op=d->program.ops[j];
                fprintf(f,"%s[\"%s\",%u",j ? "," : "",ram_names[op.kind],op.value);
                if (op.period) fprintf(f,",%u",op.period);
                fputc(']',f);
            }
            fputc(']',f);
        }
        if (hybrid && hybrid<CAL_HIST60 && d->valid) hybrid_summary(f,&d->comparison);
        fputs(",\"prep\":",f);
        zero_events(f,d->prep,d->nprep);
        fputs(",\"restore\":",f);
        zero_events(f,d->restore,d->nrestore);
    } else {
        for (unsigned j=0;hybrid<CAL_HIST60 && j<d->completed;j++) {
            const cal_record *m=&d->log[j];
            if (m->id!=id) continue;
            fputs(",\"sums\":[",f);
            for (unsigned k=0;k<m->count;k++)
                fprintf(f,"%s%"PRIu64,k?",":"",m->slot[k].sum);
            fprintf(f,"],\"kept\":%u,\"value\":%.17g",m->slot[0].samples,m->value);
        }
        fputs(",\"rows\":[",f);
        unsigned rows=0;
        for (unsigned i=0;i<d->trace.used;i++) {
            const c1_cal_row *r=&d->trace.rows[i];
            if (r->id!=id) continue;
            // OFF starts at page 5 even for shortened ON runs.
            if (page && page!=(unsigned)(r->slot<2 ? 1 : 5)+r->repeat/50) continue;
            fprintf(f,"%s{\"id\":%u,\"slot\":%u,\"repeat\":%u,\"domain\":%u,\"raw\":%u,"
                    "\"center\":%.17g,\"tol\":%.17g,\"wait\":%u,\"mark\":%"PRIu64","
                    "\"trigger\":%"PRIu64",\"done\":%"PRIu64",\"flags\":%u,\"error\":%u,\"reg\":[",
                    rows++?",":"",id,r->slot,r->repeat,r->domain,r->raw,r->center,r->tolerance,
                    r->settle,d->mark[i],r->trigger,r->done,r->flags,r->error);
            for (unsigned j=0;j<9;j++) fprintf(f,"%s%u",j?",":"",r->reg[j]);
            fputs("],\"words\":[",f);
            for (unsigned j=0;j<r->count;j++)
                fprintf(f,"%s[%u,%"PRIu64"]",j?",":"",r->words[j],d->ticks[i][j]);
            fputs("]}",f);
        }
        fputc(']',f);
    }
    fputc('}',f);
    int rc=ferror(f);
    if (fclose(f) || rc || !size || (c->size && append(c,";",1)) || append(c,buf,size)) rc=-225;
    free(buf);
    return rc;
}

static void snapshot_series(server *s,const c1_request *cfg,unsigned id)
{
    s->acquired=*cfg;
    s->acquired_boot=s->boot_id;
    s->acquired_hz=s->mains;
    s->acquired_inl=afl2_inl_active(&s->active_cal.factors.inl) ?
        (unsigned)s->active_cal.factors.inl.source_generation : 0;
    s->acquired_dc=s->dc;
    s->acquired_ohm=s->ohm;
    s->acquired_zero=s->active_cal.zero_generation[cfg->rear];
    s->run_id=id;
    s->reading_mode=cfg->measure.mode;
    s->reading_ref=cfg->vref_input;
    s->total=s->window=s->overload=0;
    fp_begin(&s->stats,id,id?id:1,cfg->vref_input?FP_VREF:s->reading_mode+1,cfg->measure.index);
}

static bool publishable(const c1_point *p)
{
    return p->reading.outcome==AFL2_OVERLOAD ||
        (p->reading.outcome==AFL2_ELIGIBLE && isfinite(p->reading.value));
}

static void record_point(server *s,const c1_point *p)
{
    // PL TIME is a 50 MHz counter. CPU0 consumes each completed point once.
    uint64_t ns=p->last*UINT64_C(20);
    if (ns<s->stats.view.ns) ns=s->stats.view.ns;
    if (p->reading.outcome==AFL2_OVERLOAD) s->overload|=s->reading_mode?2:1;
    else {
        fp_sample(&s->stats,ns,p->reading.value);
        s->stats.view.range=p->index;
    }
    size_t i=s->window?s->total%s->window:s->total;
    s->history[i]=*p;
    s->utc[i]=ntp_tag(&s->ntp,p->end_mono_ns,p->bridge_error_ns);
    s->total++;
}

bool cpu0_summary(const server *s,fp_view *out)
{
    if (s->phase!=ONLINE || s->draining || s->acal || s->recording ||
        (!s->active && !s->ready_count)) return false;
    return fp_summary(&s->stats,out);
}

static int queue_read(server *s,c1_request cfg,c1_point *points,unsigned capacity,unsigned restore)
{
    c1_shared *shared=s->app->shared;
    atomic_store_explicit(&s->preview,0,memory_order_relaxed);
    shared->slots[1]=(c1_slot){.points=points,.capacity=capacity,.config=cfg,
                               .published=&s->preview,.restore_after=restore};
    if (!++s->request) s->request++;
    return cpu1_post(shared,1,s->request,C1_READ);
}

static int begin(server *s,client *c,int read)
{
    if (measurement_blocked(s)) return -221;
    if (s->active || s->draining) return -213;
    if (read && s->config.arm.source==AFL2_TR_BUS) return -215;
    if (read && s->config.trig.source==AFL2_TR_BUS) return -214;
    if (s->config.arm.count*s->config.trig.count>s->capacity) return -225;
    unsigned m=s->config.measure.mode;
    if (afl2_inl_active(&s->active_cal.factors.inl) && s->profiles[m].ticks_3mhz!=600000)
        return -221;
    s->config.measure=s->profiles[m];
    s->config.ocomp=s->ocomp[m];
    if (s->config.ocomp && (s->profiles[m].automatic || s->profiles[m].index>3)) return -221;
    if (!queue_read(s,s->config,s->points,s->capacity,0)) return -221;
    snapshot_series(s,&s->config,s->request);
    s->active=1;
    s->owner=c;
    s->ready_count=0;
    if (read) c->wait=DATA;
    update_levels(s);
    (void)cpu1_notify(s->app->port->command);
    return 0;
}

// ZCAL. Use the normal fixed-range burst, including the actual
// AZ preamble (if any), the common reducer, DMA checks and source release.
static int cycle_next(server *s)
{
    zero_cycle *z=&s->cycle;
    zero_range *r=&z->range[z->index];
    c1_request cfg=s->config;
    cfg.measure=(afl2_request){z->mode,z->index,1,0,30000000/z->hz,1};
    cfg.rear=z->rear;
    cfg.ocomp=cfg.vref_input=0;
    cfg.arm=cfg.trig=immediate();
    afe_7470_target target;
    if (!afe_7470_measurement(&cfg.measure,0,&target)) return 0;
    r->skip=z->input.kept || (z->mode==AFL2_OHM4 && target.gain==1);
    r->old=s->active_cal.zero[z->rear][z->mode][z->index];
    cfg.trig.count=z->kept+r->skip;
    z->checked=0;
    return queue_read(s,cfg,r->points,CAL_ZERO_MAX+1,z->index+1==z->count);
}

static int cycle_start(server *s,client *c,unsigned rear,enum afl2_mode mode,unsigned kept,unsigned full)
{
    if (rear>1 || ((full || kept) && (kept<CAL_ZERO_MIN || kept>CAL_ZERO_MAX))) return -222;
    if ((!full && (s->lock!=c || !s->app->cfg.has_zeros)) || measurement_blocked(s) ||
        (s->mains!=50 && s->mains!=60) || (s->active_cal.factors.inl.count &&
        (!full || s->mains!=50 || !afl2_inl_active(&s->active_cal.factors.inl)))) return -221;
    if (busy(s) || s->phase!=ONLINE || !owner(s,c) || s->delivery || !s->dc ||
        ((mode || full) && !s->ohm) || s->acal_store.failed) return -213;
    zero_cycle *z=&s->cycle;
    s->diag_ready=0;
    memset(z,0,sizeof *z);
    z->mode=mode;
    z->base=mode==AFL2_DCV ? 34 : mode==AFL2_OHM4 ? 39 : 46;
    z->count=mode==AFL2_DCV ? 5 : 7;
    z->rear=rear;
    z->hz=s->mains;
    z->bank=s->active_cal.generation;
    z->kept=kept ? kept : ZERO_KEPT;
    z->full=full;
    z->input=(cal_zero_input){.bank=z->bank,.rear=rear,.hz=z->hz,.kept=kept};
    z->generation=s->active_cal.zero_generation[rear];
    if (!cycle_next(s)) return -221;
    z->running=s->active=1;
    s->acal=7+rear;
    s->dry_cal=0;
    s->owner=c;
    s->cal_error=s->ready_count=s->overload=0;
    s->total=s->window=0;
    atomic_store(&s->probes,0);
    update_levels(s);
    (void)cpu1_notify(s->app->port->command);
    return 0;
}

int panel_zero_series(server *s,client *c,unsigned rear,unsigned kept)
{
    return cycle_start(s,c,rear,AFL2_DCV,kept,1);
}

// Never read ahead of the immutable prefix. Check even the discarded pair.
// Initial P8 scans stay in the trace and do not enter the pair statistic.
static int cycle_check(server *s)
{
    zero_cycle *z=&s->cycle;
    const zero_range *r=&z->range[z->index];
    unsigned n=atomic_load_explicit(&s->preview,memory_order_acquire);
    if (n>z->kept+r->skip) return 0;
    for (;z->checked<n;z->checked++) {
        const c1_point *p=&r->points[z->checked];
        if (p->bank!=z->bank || p->index!=z->index || p->attempts!=1 ||
            (p->terminal&15)!=(z->rear ? 10 : 5) || p->raw.groups!=1 ||
            p->reading.outcome!=AFL2_ELIGIBLE || !isfinite(p->reading.value) ||
            (p->phases!=2 && !(p->phases==5 && !z->checked && z->mode!=AFL2_OHM4)))
            return 0;
        unsigned cid=z->base+z->index;
        uint32_t *pair=z->input.raw[cid-34][z->checked];
        for (unsigned j=0;j<2;j++) {
            pair[j]=p->adc[p->phases-2+j].code;
            if (!cal_zero_in_window(cid,j,30000000/z->hz,pair[j])) return 0;
        }
        if (p->raw.sum!=(int64_t)pair[1]-pair[0]) return 0;
        z->used+=p->phases;
        atomic_store(&s->probes,z->used);
    }
    return 1;
}

// A primary zero uses the signed, aperture-normalized raw result, never
// reading.value (which already contains the previous bank correction).
static int cycle_complete(server *s,ps_message m)
{
    zero_cycle *z=&s->cycle;
    zero_range *r=&z->range[z->index];
    unsigned n=z->kept+r->skip;
    if (m.kind!=C1_DONE || m.length!=n || !cycle_check(s) || z->checked!=n ||
        s->active_cal.generation!=z->bank) return -221;
    int64_t sum=0;
    for (unsigned j=0;j<n;j++) sum+=r->points[j].raw.sum;
    double scale=(z->mode==AFL2_OHM4 ? 1.0 : -1.0)*300000/(30000000/z->hz);
    r->all=sum*scale/n;
    r->tail=(sum-r->points[0].raw.sum)*scale/(n-1);
    if (z->input.kept && !cal_zero_profile(&z->input,z->base+z->index-34,
                                          &s->active_cal.factors.inl,&r->tail,&r->sd))
        return -221;
    if (z->full && z->index+1==z->count) {
        if (z->mode==AFL2_OHM2) {
            // Only the operator path can stage a bank. CPU1 now measures P12
            // and returns C1_REVIEW. The decision still needs a fresh token.
            c1_shared *shared=s->app->shared;
            shared->slots[1]=(c1_slot){.config={.job=z->rear ? CAL_ZERO_REAR : CAL_ZERO_FRONT,
                .external_s9=1},.published=&s->probes,.zero_input=&z->input};
            z->running=0;
            if (!++s->request) s->request++;
            if (!cpu1_post(shared,1,s->request,C1_CAL)) return -221;
            (void)cpu1_notify(s->app->port->command);
            return 1;
        }
        z->mode=z->mode==AFL2_DCV ? AFL2_OHM4 : AFL2_OHM2;
        z->base+=z->count;
        z->count=7;
        z->index=0;
    } else if (++z->index==z->count) {
        s->diag_ready=s->request;
        z->valid=1;
        return 0;
    }
    if (!cycle_next(s)) return -221;
    (void)cpu1_notify(s->app->port->command);
    return 1;
}

static int cycle_report(const server *s,client *c,const char *a)
{
    const zero_cycle *z=&s->cycle;
    unsigned cid;
    if (natural(a,53,&cid) || (cid && cid<34)) return -222;
    if (!s->diag_ready || !z->valid || (cid && (cid<z->base || cid>=z->base+z->count)))
        return -230;
    char *buf=NULL;
    size_t size=0;
    FILE *f=open_memstream(&buf,&size);
    if (!f) return -225;
    fprintf(f,"{\"run\":%u,\"engine\":\"READ\",\"side\":%u,\"mode\":%u,\"hz\":%u,"
            "\"bank\":%"PRIu64",\"zero\":%"PRIu64",\"completed\":%u,\"used\":%u,"
            "\"first_cid\":%u,\"ticks3MHz\":%u,\"az\":1,\"ocomp\":0",
            s->diag_ready,z->rear,z->mode,z->hz,z->bank,z->generation,z->count,z->used,
            z->base,30000000/z->hz);
    if (cid) {
        const zero_range *r=&z->range[cid-z->base];
        fprintf(f,",\"id\":%u,\"skip\":%u,\"kept\":%u,\"old\":%.17g,\"value\":%.17g,"
                "\"all\":%.17g,\"tail\":%.17g",cid,r->skip,z->kept,
                r->old,r->skip ? r->tail : r->all,r->all,r->tail);
        if (z->input.kept) fprintf(f,",\"sd\":%.17g",r->sd);
        fputs(",\"pairs\":[",f);
        for (unsigned i=0;i<z->kept+r->skip;i++) {
            const c1_point *p=&r->points[i];
            fprintf(f,"%s{\"serial\":%u,\"sum\":%"PRId64",\"reading\":%.17g,"
                    "\"trigger\":%"PRIu64",\"last\":%"PRIu64",\"previousEnd\":%"PRIu64","
                    "\"driveChange\":%"PRIu64",\"drive\":%u,\"reused\":%u,\"phases\":[",
                    i ? "," : "",p->serial,p->raw.sum,p->reading.value,p->trigger,p->last,
                    p->previous_end,p->path.drive_change,(unsigned)p->path.drive,p->reused);
            for (unsigned k=0;k<p->phases;k++)
                fprintf(f,"%s[%u,%u,%u,%u,%u]",k ? "," : "",p->adc[k].phase,p->adc[k].code,
                        p->adc[k].step,p->adc[k].settle,p->adc[k].conversion);
            fputs("]}",f);
        }
        fputc(']',f);
    }
    fputc('}',f);
    int rc=ferror(f);
    if (fclose(f) || rc || !size || (c->size && append(c,";",1)) || append(c,buf,size)) rc=-225;
    free(buf);
    return rc;
}

static int measure(server *s,client *c,const char *k,const char *a)
{
    int query=!!strchr(k,'?');
    unsigned m=s->config.measure.mode;
    const char *sub=strchr(k,':');
    int ref=s->config.vref_input;
    if (ref && (!strcmp(k,"CONF?") || !strcmp(k,"FUNC?"))) return answer(c,"\"VREF\"");
    if (!strcmp(k,"CONF?")) {
        afl2_request r=s->profiles[m];
        if (s->by_resolution[m]) {
            double q=quantum(m,r.automatic && !s->digits[m]?(m?6:4):r.index,s->mains,s->plc[m]);
            if (r.automatic) return answer(c,"\"%s DEF,%.17g\"",functions[m],q);
            return answer(c,"\"%s %.12g,%.17g\"",functions[m],ranges[!!m][r.index],q);
        }
        if (r.automatic) return answer(c,"\"%s DEF,DEF\"",functions[m]);
        return answer(c,"\"%s %.12g,DEF\"",functions[m],ranges[!!m][r.index]);
    }
    if (!strcmp(k,"FUNC?")) return answer(c,"\"%s\"",functions[m]);
    if (!strcmp(k,"LFRE?") || !strcmp(k,"XLINE:MODE?")) return answer(c,"%u",s->mains);
    if (!strcmp(k,"ROUT:TERM?")) return answer(c,"%s",s->config.rear?"REAR":"FRON");
    if (!strcmp(k,"ZERO:AUTO?")) return answer(c,"%u",s->profiles[m].az);
    if (!strcmp(k,"TRAC:POIN:ACT?")) return answer(c,"%u",s->ready_count);
    if (!strcmp(k,"CALC:STAT:ALL?")) {
        fp_view v;
        if (!cpu0_summary(s,&v) || v.n<2) return -230;
        return answer(c,"%"PRIu64",%.17g,%.17g,%.17g,%.17g",v.n,v.min,v.max,v.mean,v.sd);
    }
    if (!strcmp(k,"TRAC:POIN?")) return answer(c,"%u",s->capacity);
    if (!strcmp(k,"XTRIG:STAT?")) {
        static const char *const names[]={"IDLE","WAITARM","DARM","WAITTRIG","DTRIG","MEAS","DRAIN","FAULT"};
        unsigned state=atomic_load(&s->monitor.action)&7;
        return answer(c,"%s",fault_code(s)?"FAULT":s->draining?"DRAIN":
                      s->active && !state?"WAITARM":s->active?names[state]:"IDLE");
    }
    if (!strcmp(k,"XCAL:STAT?")) return answer(c,"%s",(s->phase==STARTING || s->acal)?"BUSY":fault_code(s)?"FAULT":uncalibrated(s)?"UNCALIBRATED":"IDLE");
    if (!strcmp(k,"TRAC:DATA?") || !strcmp(k,"XTR:UTC?")) {
        unsigned start=1,count=s->ready_count;
        if (*a) {
            char *end;
            unsigned long first=strtoul(a,&end,10);
            if (*end!=',' || first>C1_LIMIT || natural(end+1,C1_LIMIT,&count)) return -222;
            start=first;
        }
        return !strcmp(k,"XTR:UTC?") ? utc_data(s,c,start,count) : data(s,c,start,count);
    }
    if (!strncmp(k,"FETC",4)) {
        if (sub && (s->reading_ref ? strcmp(sub,":VREF?")!=0 : !strcmp(sub,":VREF?") || (unsigned)mode(sub+1)!=s->reading_mode)) return -221;
        if (*a) return -108;
        if (s->recording || s->acal) return -230;
        if (s->active) { c->wait=DATA; return 0; }
        return data(s,c,1,s->ready_count);
    }
    if (!owner(s,c) && (!query || !strncmp(k,"READ",4) || !strncmp(k,"MEAS",4))) return -221;
    if (!strcmp(k,"ABOR")) { cancel(s); return 0; }
    if (!strcmp(k,"*TRG")) return cpu0_bus_trigger(s,c);
    if (!strcmp(k,"*RST")) {
        c->inl_trial=(afl2_inl){0};
        c->draft.ohms=0;
        cancel(s);
        if (s->draining) c->wait=BARRIER;
        s->config.zero_epoch++;
        cpu0_defaults(s);
        s->total=s->window=0;
        s->stats=(fp_stats){0};
        s->ready_count=s->overload=0;
        update_levels(s);
        return 0;
    }
    if (!query || !strncmp(k,"READ",4) || !strncmp(k,"MEAS",4)) {
        if (fault_code(s)) return fault_code(s);
        if (!strcmp(k,"INIT") && busy(s)) return -213;
        if (s->phase!=ONLINE || busy(s)) return -221;
    }
    if (!strcmp(k,"INIT")) return begin(s,c,0);
    if (!strcmp(k,"CONF:VREF") || !strcmp(k,"MEAS:VREF?") ||
        (!strcmp(k,"FUNC") && !strcmp(a,"VREF"))) {
        if (*k!='F') layers(s);
        s->config.measure.mode=AFL2_DCV;
        s->config.vref_input=1;
        s->profiles[0].index=2;
        s->profiles[0].az=1;
        s->profiles[0].automatic=0;
        return *k=='M' ? begin(s,c,1) : 0;
    }
    if (!strncmp(k,"CONF:",5) || !strncmp(k,"MEAS:",5)) {
        m=mode(sub+1);
        afl2_request r=s->profiles[m];
        const char *comma=strchr(a,',');
        char limit[LINE+1];
        if (comma) {
            if (comma==a || !comma[1]) return -109;
            if (strchr(comma+1,',')) return -108;
            memcpy(limit,a,comma-a);
            limit[comma-a]=0;
        }
        int rc=range(&r,comma?limit:a);
        if (rc) return rc;
        rc=resolution(s,c,m,&r,comma?comma+1:"DEF");
        if (rc) return rc;
        layers(s);
        r.az=1;
        s->ocomp[m]=0;
        s->config.vref_input=0;
        s->profiles[m].index=r.index;
        s->profiles[m].automatic=r.automatic;
        s->profiles[m].az=r.az;
        s->config.measure.mode=m;
        return *k=='M'?begin(s,c,1):0;
    }
    if (!strncmp(k,"READ",4)) {
        if (sub && (ref ? strcmp(sub,":VREF?")!=0 : !strcmp(sub,":VREF?") || (unsigned)mode(sub+1)!=m)) return -221;
        if (*a) return -108;
        return begin(s,c,1);
    }
    if (!strcmp(k,"FUNC")) {
        const header *h=NULL;
        char key[64];
        if (strlen(a)>48) return -224;
        snprintf(key,sizeof key,"CONF:%s",a);
        h=lookup(key);
        if (!h || strncmp(h->name,"CONF:",5)) return -224;
        if (!strcmp(h->name,"CONF:VREF")) return -224;
        s->config.vref_input=0;
        s->config.measure.mode=mode(h->name+5);
        return 0;
    }
    if (!strcmp(k,"TRAC:POIN") || !strcmp(k,"TRAC:CLE")) {
        if (*a) {
            unsigned n;
            if (natural(a,C1_LIMIT,&n) || !n) return -222;
            s->capacity=n;
        }
        s->ready_count=s->overload=s->total=s->window=0;
        s->stats=(fp_stats){0};
        update_levels(s);
        return 0;
    }
    if (ref && !strcmp(k,"ZERO:AUTO") && strcmp(a,"1") && strcmp(a,"ON")) return -221;
    if (!strcmp(k,"ZERO:AUTO")) return boolean(a,&s->profiles[m].az);
    if (!strcmp(k,"ROUT:TERM")) {
        if (!strcmp(a,"FRONT") || !strcmp(a,"FRON")) s->config.rear=0;
        else if (!strcmp(a,"REAR")) s->config.rear=1;
        else return -224;
        return 0;
    }
    if (!strcmp(k,"XLINE:MODE")) {
        unsigned hz;
        if (natural(a,60,&hz) || (hz!=50 && hz!=60)) return -222;
        if (hz!=50 && afl2_inl_active(&s->active_cal.factors.inl)) return -221;
        if (hz!=s->mains) {
            for (int j=0;j<3;j++) if (s->seconds[j] && s->plc[j]) return -221;
            s->config.zero_epoch++;
            s->mains=hz;
            for (int j=0;j<3;j++) {
                if (s->digits[j]) select_digits(s,c,j,s->digits[j]);
                else if (s->plc[j]) timing(s,j,hz,0,s->plc[j]);
            }
        }
        return 0;
    }
    if (!sub) return -113;
    if (!strncmp(k,"ARM:",4) || !strncmp(k,"TRIG:",5))
        return layer(c,*k=='A'?&s->config.arm:&s->config.trig,sub+1,a,query);
    m=mode(k);
    if (ref && !m && !query && !strncmp(sub,":RANG",5)) return -221;
    afl2_request *r=s->profiles+m;
    if (!strcmp(sub,":RES:DIG") || !strcmp(sub,":RES:DIG?")) {
        if (query) return answer(c,"%.17g",s->digits[m]?s->digits[m]:available_digits(s->mains,s->plc[m]));
        double d;
        if (!strcmp(a,"MIN") || !strcmp(a,"MINIMUM")) d=available_digits(s->mains,0);
        else if (!strcmp(a,"MAX") || !strcmp(a,"MAXIMUM")) d=available_digits(s->mains,100);
        else if (!strcmp(a,"DEF") || !strcmp(a,"DEFAULT")) d=available_digits(s->mains,1);
        else if (number(a,"",&d)) return -104;
        return select_digits(s,c,m,d);
    }
    if (!strcmp(sub,":RES") || !strcmp(sub,":RES?"))
        return query?answer(c,"%.17g",quantum(m,r->automatic && !s->digits[m]?(m?6:4):r->index,s->mains,s->plc[m])):
                     resolution(s,c,m,r,a);
    if (!strncmp(sub,":OCOM",5)) {
        if (query) return answer(c,"%u",s->ocomp[m]);
        unsigned enable;
        int rc=boolean(a,&enable);
        if (rc) return rc;
        if (enable && (!m || r->automatic || r->index>3)) return -221;
        s->ocomp[m]=enable;
        return 0;
    }
    if (strstr(sub,"AUTO")) return query?answer(c,"%u",r->automatic):boolean(a,&r->automatic);
    if (!strncmp(sub,":RANG",5)) return query?answer(c,"%.12g",ranges[!!m][r->index]):range(r,a);
    int sec=sub[1]=='A';
    if (query) {
        double seconds=r->ticks_3mhz*r->groups/3000000.;
        return answer(c,"%.17g",sec?seconds:seconds*s->mains);
    }
    double v;
    if (number(a,sec?"S":"",&v)) return -104;
    return timing(s,m,s->mains,sec,v);
}

int az_edit(server *s,client *c,const char *a,char out[64])
{
    if (a) {
        if (s->phase!=ONLINE || busy(s) || !owner(s,c)) return -221;
        c1_az next={.enabled=1};
        if (strcmp(a,"AUTO")) {
            for (unsigned i=0;i<6;i++) {
                const char *end=strchr(a,',');
                if (!!end!=(i<5)) return -222;
                size_t len=end ? (size_t)(end-a) : strlen(a);
                if (!len || len>6) return -222;
                if (len!=4 || memcmp(a,"AUTO",4)) {
                    unsigned us=0;
                    for (size_t j=0;j<len;j++) {
                        if (a[j]<'0' || a[j]>'9') return -222;
                        us=us*10+a[j]-'0';
                    }
                    if (us>100000) return -222;
                    next.us1[i/2][i%2]=us+1;
                }
                if (end) a=end+1;
            }
        }
        if (memcmp(&next,&s->config.az,sizeof next)) {
            s->config.az=next;
            s->config.zero_epoch++;
        }
    }
    unsigned n=0;
    for (unsigned i=0;i<6;i++) {
        if (i) out[n++]=',';
        unsigned v=s->config.az.us1[i/2][i%2];
        n+=v ? snprintf(out+n,64-n,"%u",v-1) : snprintf(out+n,64-n,"AUTO");
    }
    return 0;
}

static int ram_command(server *s,client *c,const char *op,const char *a)
{
    ram_program *p=&c->draft;
    if (!strcmp(op,"DATA?")) {
        unsigned page;
        if (natural(a,8,&page)) return -222;
        char key[]="7,0";
        key[2]+=(char)page;
        return diagnostic_report(s,c,page ? key : "0",CAL_RAM);
    }
    if (s->lock!=c || busy(s) || s->phase!=ONLINE) return -221;
    if (!strcmp(op,"CLEAR")) { *p=(ram_program){0}; return 0; }
    if (!strcmp(op,"BEGIN")) {
        unsigned load;
        if (natural(a,1000000,&load) || (load!=100000 && load!=1000000)) return -222;
        *p=(ram_program){.ohms=load};
        return 0;
    }
    if (!strcmp(op,"CHECK?")) return answer(c,"%u",ram_validate(p));
    if (!p->ohms) return -221;
    if (!strcmp(op,"RUN")) {
        if (!ram_validate(p)) return -221;
        return start_cal_job(s,c,2,0,CAL_RAM+1,0,0);
    }
    if (p->count>=RAM_LIMIT) return -222;
    unsigned k=0,v,period=0;
    while (k<=RAM_AZ && strcmp(op,ram_names[k])) k++;
    if (k>RAM_AZ) return -113;
    if (k==RAM_AZ && strchr(a,',')) {
        const char *comma=strchr(a,',');
        char count[12]={0};
        if ((size_t)(comma-a)>=sizeof count) return -222;
        memcpy(count,a,comma-a);
        if (natural(count,RAM_ROWS/2,&v) || !v ||
            natural(comma+1,600000,&period) || period<320000) return -222;
    } else if (k==RAM_K6 || k==RAM_SOURCE) {
        if (strcmp(a,"ON") && strcmp(a,"OFF")) return -222;
        v=!strcmp(a,"ON");
    } else {
        if (k==RAM_MUX) {
            if (*a!='P') return -222;
            a++;
        }
        if (natural(a,180000000,&v) || !v) return -222;
    }
    p->ops[p->count++]=(ram_op){k,v,period};
    return 0;
}

#include "cpu0_inl.h"

static int execute(server *s,client *c,const char *k,const char *a)
{
    if (!strncmp(k,"XDIAG:INL:",10)) return inl_command(s,c,k+10,a);
    if (!strncmp(k,"XDIAG:AFE:",10)) return ram_command(s,c,k+10,a);
#define IS(name) (!strcmp(k,name))
    if (IS("XDIAG:RECOVER")) {
        char expected[40];
        snprintf(expected,sizeof expected,"%u,POST",s->boot_id);
        if (!owner(s,c) || strcmp(a,expected)) return -221;
        return cpu0_restart(s);
    }
    if (IS("XDIAG:AZ:RET?")) return answer(c,"%s",s->config.az_late ? "END" : "START");
    if (IS("XDIAG:AZ:RET")) {
        if (s->phase!=ONLINE || busy(s) || !owner(s,c)) return -221;
        if (strcmp(a,"START") && strcmp(a,"END")) return -222;
        s->config.az_late=!strcmp(a,"END");
        return 0;
    }
    if (IS("XDIAG:AZ:WAIT") || IS("XDIAG:AZ:WAIT?")) {
        int query=IS("XDIAG:AZ:WAIT?");
        char out[64];
        int rc=az_edit(s,c,query ? NULL : a,out);
        return rc || !query ? rc : answer(c,"%s",out);
    }
    if (IS("XDIAG:OHM:C7HIST?")) {
        if (!s->diag_ready || s->dry_cal || s->cal_diag.hybrid<CAL_HIST60 || s->cal_diag.hybrid>=CAL_ZSZ) return -230;
        return diagnostic_report(s,c,a,s->cal_diag.hybrid);
    }
    if (IS("XDIAG:OHM:C7HIST")) {
        if (s->lock!=c) return -221;
        unsigned kind=!strcmp(a,"60,10") ? CAL_HIST60 : !strcmp(a,"180,10") ? CAL_HIST180 :
                      !strcmp(a,"60,1") ? CAL_HIST_LOW : !strcmp(a,"ALT") ? CAL_HIST_ALT :
                      !strcmp(a,"B") ? CAL_HIST_B : !strcmp(a,"C") ? CAL_HIST_C :
                      !strcmp(a,"D") ? CAL_HIST_D : !strcmp(a,"ALTNOAZ") ? CAL_HIST_HOLD :
                      !strcmp(a,"M3") ? CAL_M3 : !strcmp(a,"M4") ? CAL_M4 :
                      !strcmp(a,"M5") ? CAL_M5 : !strcmp(a,"M6") ? CAL_M6 :
                      !strcmp(a,"M7") ? CAL_M7 :
                      !strcmp(a,"OFF1") ? CAL_OFF1 : !strcmp(a,"KEEP1") ? CAL_KEEP1 :
                      !strcmp(a,"OFF10") ? CAL_OFF10 : !strcmp(a,"KEEP10") ? CAL_KEEP10 :
                      !strcmp(a,"FAST1") ? CAL_FAST1 : !strcmp(a,"BASE1") ? CAL_BASE1 :
                      !strcmp(a,"FAST10") ? CAL_FAST10 : !strcmp(a,"BASE10") ? CAL_BASE10 :
                      !strcmp(a,"KFAST1") ? CAL_KFAST1 : !strcmp(a,"KBASE1") ? CAL_KBASE1 :
                      !strcmp(a,"KFAST10") ? CAL_KFAST10 : !strcmp(a,"KBASE10") ? CAL_KBASE10 :
                      !strcmp(a,"ABBA1") ? CAL_ABBA1 :
                      !strcmp(a,"ABBA10") ? CAL_ABBA10 :
                      !strcmp(a,"ABBA100") ? CAL_ABBA100 :
                      !strcmp(a,"COIL") ? CAL_COIL : 0;
        const char *join_modes[]={"JFC1","JFC10","JFR1","JFR10","JSC1","JSC10","JSR1","JSR10"};
        for (unsigned j=0;j<sizeof join_modes/sizeof *join_modes;j++)
            if (!strcmp(a,join_modes[j])) kind=CAL_JOIN+j;
        // K6FA1, K6FB10Z, K6SC1Z etc. No arbitrary relay or current words.
        if (!strncmp(a,"K6",2) && (a[2]=='F' || a[2]=='S') && a[3]>='A' && a[3]<='C') {
            const char *suffix[]={"1","1Z","10","10Z"};
            for (unsigned j=0;j<4;j++) if (!strcmp(a+4,suffix[j]))
                kind=CAL_ISO+12*(a[2]=='S')+4*(a[3]-'A')+j;
        }
        if (!kind) return -222;
        return start_cal_job(s,c,2,0,kind+1,0,0);
    }
    if (IS("XDIAG:OHM:C7LONG?")) return diagnostic_report(s,c,a,CAL_HYB_LONG);
    if (IS("XDIAG:OHM:C7LONG")) {
        if (s->lock!=c) return -221;
        return start_cal_job(s,c,2,0,4,0,0);
    }
    if (IS("XDIAG:OHM:C7?")) return diagnostic_report(s,c,a,CAL_HYB_C7);
    if (IS("XDIAG:OHM:C7")) {
        if (s->lock!=c) return -221;
        return start_cal_job(s,c,2,0,3,0,0);
    }
    if (IS("XDIAG:OHM:HYBRID?")) {
        if (!strncmp(a,"K6,",3)) return diagnostic_report(s,c,a+3,CAL_ZSZ);
        return diagnostic_report(s,c,a,1);
    }
    if (IS("XDIAG:OHM:HYBRID")) {
        if (s->lock!=c) return -221;
        if (!strcmp(a,"K6")) return start_cal_job(s,c,2,0,CAL_ZSZ+1,0,0);
        if (*a) return -222;
        return start_cal_job(s,c,2,0,2,0,0);
    }
    if (IS("XDIAG:ZCAL?"))
        return s->cycle.valid ? cycle_report(s,c,a) : diagnostic_report(s,c,a,0);
    if (IS("XDIAG:ZCAL")) {
        int rear=!strncmp(a,"REAR,",5);
        if (!rear && strncmp(a,"FRONT,",6)) return -222;
        const char *profile=a+(rear?5:6);
        static const char *const read_mode[]={"DCV,READ","2W,READ","4W,READ"};
        for (unsigned m=0;m<3;m++) {
            size_t len=strlen(read_mode[m]);
            if (strncmp(profile,read_mode[m],len)) continue;
            unsigned kept=0;
            if (profile[len] && (profile[len]!=',' || natural(profile+len+1,CAL_ZERO_MAX,&kept) ||
                kept<CAL_ZERO_MIN)) return -222;
            return cycle_start(s,c,rear,m,kept,0);
        }
        if (strncmp(profile,"4W",2)) return -222;
        const char *suffix=profile+2;
        unsigned p5=10000,delay=0;
        if (!strcmp(suffix,",5000,5000")) p5=delay=5000;
        else if (!strcmp(suffix,",500")) delay=500;
        else if (!strcmp(suffix,",5000")) delay=5000;
        else if (!strcmp(suffix,",10000")) delay=10000;
        else if (!strcmp(suffix,",20000")) delay=20000;
        else if (!strcmp(suffix,",50000")) delay=50000;
        else if (*suffix && strcmp(suffix,",0")) return -222;
        if (s->lock!=c || !s->app->cfg.has_zeros) return -221;
        return start_cal_job(s,c,7+rear,0,1,p5,delay);
    }
    if (IS("XDIAG:ADC:HOLD?")) {
        const adc_series *d=&s->series;
        if (!s->series_valid || s->recording || !adc_hold(d->selector)) return -230;
        uint16_t w[4];
        c1_aperture_words(d->engine.hold_ticks,w);
        unsigned groups=d->hold_plc==100 ? 10 : 1;
        if (d->gain_a)
            return answer(c,"P%u,%u%s,%u,%u,1,%04X,%04X,%04X,%04X,%u,%u,%u",
                          d->selector,d->hold_plc?d->hold_plc:1,d->hold_plc?"PLC":"MS",
                          d->hold_hz,d->rows,w[0],w[1],w[2],w[3],d->gain_a,d->gain_b,d->extra_us);
        return answer(c,"P%u,%u%s,%u,%u,%u,%04X,%04X,%04X,%04X",d->selector,
                      d->hold_plc ? d->hold_plc : 1,d->hold_plc ? "PLC":"MS",
                      d->hold_hz,d->rows/groups,groups,w[0],w[1],w[2],w[3]);
    }
    if (IS("XDIAG:ADC:SER") || IS("XDIAG:ADC:PAIR") || IS("XDIAG:ADC:HOLD")) {
        if (s->phase!=ONLINE || uncalibrated(s) || busy(s) || s->lock!=c || !owner(s,c) ||
            s->config.measure.mode!=AFL2_DCV || s->config.rear ||
            s->profiles[0].automatic || s->profiles[0].index!=2)
            return -221;
        c1_az series_az=s->config.az;
        if (IS("XDIAG:ADC:HOLD")) {
            if (parse_hold(a,&s->series)) return -222;
        } else {
            if (s->mains!=50) return -221;
            char *end;
            unsigned long sel=strtoul(a,&end,10);
            if (*end!=',' || sel>986) return -222;
            const char *count=end+1;
            unsigned long n=strtoul(count,&end,10);
            unsigned wait=0;
            if (*count=='-' || !n || n>ADC_ROWS) return -222;
            if (adc_ladder(sel) && (!*end || n%ADC_LEGS)) return -222;
            if (*end && adc_internal_pair(sel) && IS("XDIAG:ADC:PAIR")) {
                // In acquisition order. Only PAIR uses split WAITs for these delays.
                if (*end!=',' || !isdigit((unsigned char)end[1])) return -222;
                unsigned long signal=strtoul(end+1,&end,10);
                unsigned p8;
                if (signal>500000 || *end!=',' || !isdigit((unsigned char)end[1]) ||
                    natural(end+1,500000,&p8)) return -222;
                for (unsigned g=0;g<3;g++) {
                    series_az.us1[g][1]=signal+1;
                    series_az.us1[g][0]=p8+1;
                }
            } else if (*end && (*end!=',' || !adc_fixed_tap(sel) ||
                                natural(end+1,500000,&wait))) return -222;
            if (IS("XDIAG:ADC:PAIR")) {
                if (!adc_pair(sel) || n>100) return -222;
            } else if (!(sel==1 || sel==10 || sel==100 || (sel>=11 && sel<=15))) return -222;
            if (adc_probe(sel) || adc_tap_return(sel)) {
                if (n>16) return -222;
            } else if (!adc_internal_pair(sel) && s->plc[0]!=10) return -221;
            s->series.pre_zero_us=wait;
            s->series.selector=sel; s->series.limit=n;
        }
        c1_shared *shared=s->app->shared;
        s->series.az=series_az;
        s->series.late=s->config.az_late;
        s->series_valid=0;
        shared->slots[1]=(c1_slot){.series=&s->series};
        if (!++s->request) s->request++;
        if (!cpu1_post(shared,1,s->request,C1_CAPTURE)) return -221;
        s->active=s->recording=1;
        s->ready_count=s->total=s->window=s->overload=0;
        s->owner=c;
        (void)cpu1_notify(s->app->port->command);
        update_levels(s);
        return 0;
    }
    if (IS("XDIAG:ADC:DATA?")) {
        if (!s->series_valid || s->recording) return -230;
        const adc_series *d=&s->series;
        int pair=adc_pair(d->selector);
        unsigned sides=pair || (d->selector>=11 && d->selector<=15) ? 2 : 1;
        if (answer(c,"%u,%u",d->selector,d->rows)) return -225;
        for (unsigned i=0;i<d->rows;i++) for (unsigned k=0;k<sides;k++) {
            char field[112];
            int len=snprintf(field,sizeof field,",%"PRIu64":%"PRIu64":%08x",
                      d->data[i][k].start,d->data[i][k].end,d->data[i][k].raw);
            if ((pair || (adc_hold(d->selector) && d->gain_a)) && len>0 && (size_t)len<sizeof field) {
                int extra=snprintf(field+len,sizeof field-len,":%"PRIu64":%"PRIu64,
                                   d->data[i][k].mux,d->data[i][k].last);
                if (extra<0) return -225;
                len+=extra;
            }
            if (len<0 || (size_t)len>=sizeof field || append(c,field,len)) return -225;
            if (!k && adc_ladder(d->selector)) {
                unsigned leg=i/(d->rows/ADC_LEGS);
                len=snprintf(field,sizeof field,":%04X:%"PRIu64,
                             d->change[leg].word,d->change[leg].tick);
                if (len<0 || (size_t)len>=sizeof field || append(c,field,len)) return -225;
            }
            if (k && adc_tap_return(d->selector)) {
                len=snprintf(field,sizeof field,":%"PRIu64":%"PRIu64":%"PRIu64":%"PRIu64,
                             d->ret[i].rx,d->ret[i].disconnect,d->ret[i].mux,d->ret[i].gain);
                if (len<0 || (size_t)len>=sizeof field || append(c,field,len)) return -225;
            }
        }
        return 0;
    }
    if (IS("*IDN?")) return answer(c,"ADCMT,7470M,%09u,0.1",s->app->cfg.serial);
    if (IS("XCAP:PROF?")) return profiles(s,c,a);
    if (IS("*OPT?")) return answer(c,"LAN");
    if (IS("XCAP:CAT?")) return answer(c,"DCV,RES,FRES,DIAG");
    if (IS("XCAP:VERS?")) return answer(c,"\"0.1\"");
    if (IS("SYST:VERS?")) return answer(c,"1999.0");
    if (IS("XCAP:HEAD?")) {
        const header *h=lookup(a+(*a==':'));
        return answer(c,"%d",h && *h->name);
    }
    if (IS("SYST:ERR:COUN?")) return answer(c,"%u",c->nerr);
    if (IS("SYST:ERR?")) {
        int n=c->nerr?c->errors[0]:0;
        if (c->nerr) memmove(c->errors,c->errors+1,--c->nerr*sizeof(int));
        return answer(c,"%d,\"%s\"",n,message(n));
    }
    if (IS("*CLS")) {
        c->nerr=c->esr=c->opc=c->oper.event=c->ques.event=0;
        return 0;
    }
    if (IS("*ESE")) return natural(a,255,&c->ese);
    if (IS("*SRE")) {
        int rc=natural(a,255,&c->sre);
        c->sre&=~64u;
        return rc;
    }
    if (IS("*ESE?")) return answer(c,"%u",c->ese);
    if (IS("*SRE?")) return answer(c,"%u",c->sre);
    if (IS("*ESR?")) { unsigned v=c->esr; c->esr=0; return answer(c,"%u",v); }
    if (IS("*STB?")) return answer(c,"%u",cpu0_stb(c));
    if (IS("*OPC")) { if (busy(s)) c->opc=1; else c->esr|=1; return 0; }
    if (IS("*OPC?") || IS("*WAI")) {
        if (busy(s)) c->wait=IS("*WAI")?BARRIER:OPC_QUERY;
        else if (IS("*OPC?")) return answer(c,"1");
        return 0;
    }
    if (IS("XLOCK:REQ?")) {
        if (owner(s,c)) s->lock=c;
        return answer(c,"%d",s->lock==c);
    }
    if (IS("XLOCK:REL")) {
        if (s->lock!=c || s->active) return -221;
        c->draft.ohms=0;
        s->lock=NULL;
        return 0;
    }
    if (IS("XLOCK:STAT?")) return answer(c,"%s",s->lock?(s->lock==c?"SELF":"OTHER"):s->shared_count?(c->shared?"SELF":"OTHER"):"FREE");
    if (IS("FORM?")) return answer(c,"%s",c->binary?"REAL,64":"ASC");
    if (IS("FORM:BORD?")) return answer(c,"%s",c->swap?"SWAP":"NORM");
    if (IS("FORM")) {
        if (!strcmp(a,"ASC") || !strcmp(a,"ASCII")) c->binary=0;
        else if (!strcmp(a,"REAL,64")) c->binary=1;
        else return -224;
        return 0;
    }
    if (IS("FORM:BORD")) {
        if (!strcmp(a,"NORM") || !strcmp(a,"NORMAL")) c->swap=0;
        else if (!strcmp(a,"SWAP") || !strcmp(a,"SWAPPED")) c->swap=1;
        else return -224;
        return 0;
    }
    if (!strncmp(k,"STAT:",5)) return masks(c,k,a);
    if (!strncmp(k,"XDIAG:",6)) return diagnostic(s,c,k+6,a);
    return measure(s,c,k,a);
#undef IS
}

static char *trim(char *p)
{
    while (isspace((unsigned char)*p)) p++;
    char *end=p+strlen(p);
    while (end>p && isspace((unsigned char)end[-1])) *--end=0;
    return p;
}

static int unit(server *s,client *c,char *text)
{
    char *p=trim(text);
    if (!*p || ++c->units>64) return -102;
    char *arg=p+strcspn(p," \t");
    if (*arg) *arg++=0;
    arg=trim(arg);
    char path[128];
    int absolute=*p==':';
    if (absolute) p++;
    if (snprintf(path,sizeof path,"%s%s",(*p=='*'||absolute)?"":c->path,p)>=(int)sizeof path)
        return -113;
    const header *h=lookup(path);
    if (!h) return -113;
    if (!*h->name) return -241;
    if (*p!='*') {
        char *colon=strrchr(path,':');
        if (colon) { colon[1]=0; strcpy(c->path,path); }
        else *c->path=0;
    }
    if (*arg && !h->arg) return -108;
    if (!*arg && h->arg==1) return -109;
    if ((*arg=='"' || *arg==39) && strcmp(h->name,"XCAP:PROF?")) {
        size_t n=strlen(arg);
        if (n<2 || arg[n-1]!=*arg) return -102;
        if (strcmp(h->name,"FUNC") && strcmp(h->name,"XCAP:HEAD?")) return -104;
        arg[n-1]=0; arg++;
    } else {
        char *q=arg;
        for (char *r=arg;*r;r++) {
            if (isspace((unsigned char)*r)) {
                while (isspace((unsigned char)r[1])) r++;
                if (q>arg && q[-1]!=',' && r[1]!=',') return -104;
            } else *q++=*r;
        }
        *q=0;
    }
    return execute(s,c,h->name,arg);
}
static void program(server *s,client *c,char *text)
{
    while (*text) {
        char *end=strchr(text,';');
        if (end) *end=0;
        size_t before=c->size;
        int rc=unit(s,c,text);
        if (rc) { c->size=before; error(c,rc); break; }
        if (!end) break;
        text=end+1;
        if (!*text) { error(c,-102); break; }
        if (c->wait) { memmove(c->tail,text,strlen(text)+1); save_settings(s); return; }
    }
    save_settings(s);
    if (!c->wait && c->size) c->output[c->size++]='\n';
}

static int interrupts_wait(const char *msg)
{
    if (*msg==':') msg++;
    size_t n=strcspn(msg," \t;");
    if (!((n==4 && (!strncmp(msg,"ABOR",4) || !strncmp(msg,"*RST",4))) ||
          (n==5 && !strncmp(msg,"ABORT",5)))) return 0;
    msg+=n;
    while (isspace((unsigned char)*msg)) msg++;
    return !*msg || *msg==';';
}

void cpu0_input(server *s,client *c,const unsigned char *buf,size_t len)
{
    for (size_t i=0;i<len;i++) {
        unsigned ch=buf[i];
        if (ch!='\n') {
            if (c->discard) continue;
            if ((c->in>=LINE && !(ch=='\r' && c->in==LINE)) || (!isprint(ch) && ch!='\t' && ch!='\r')) {
                error(c,c->in>=LINE?-363:-102); c->discard=1;
            } else c->input[c->in++]=(char)toupper(ch);
            continue;
        }
        if (c->discard) { c->discard=c->in=0; continue; }
        if (c->in && c->input[c->in-1]=='\r') c->in--;
        c->input[c->in]=0;
        if (strchr(c->input,'\r')) { c->in=0; error(c,-102); continue; }
        c->in=0;
        char *msg=trim(c->input);
        if (!*msg) continue;
        if (c->wait || c->size) {
            int aborting=interrupts_wait(msg);
            if (c->wait==BARRIER && !aborting) {
                size_t n=strlen(msg);
                if (c->queued_len+n+1>sizeof c->queued) { error(c,-363); continue; }
                memcpy(c->queued+c->queued_len,msg,n);
                c->queued_len+=n;
                c->queued[c->queued_len++]='\n';
                continue;
            }
            if (c->wait && !aborting) { error(c,-410); continue; }
            if (s->delivery==c) s->delivery=NULL;
            c->queued_len=0;
            if (c->sent) { c->discard=2; return; }
            if (c->wait!=BARRIER || c->size) error(c,-410);
            c->tail[0]=0;
            c->size=c->wait=0;
        }
        c->units=0; c->path[0]=c->tail[0]=0;
        program(s,c,msg);
    }
}

void cpu0_connect(server *s,client *c,int fd)
{
    memset(c,0,sizeof *c);
    c->fd=fd;
    c->oper.ptr=c->ques.ptr=32767;
    conditions(s,c);
    error(c,fault_code(s));
}
void cpu0_release(server *s,client *c)
{
    if (c->shared) { c->shared=0; s->shared_count--; }
    if (s->owner==c) { cancel(s); s->owner=NULL; }
    if (s->lock==c) s->lock=NULL;
    if (s->delivery==c) s->delivery=NULL;
    c->fd=-1;
}
void cpu0_disconnect(server *s,client *c)
{
    close(c->fd);
    cpu0_release(s,c);
}

static void finish(server *s,int rc)
{
    s->switching_inl=0;
    if (s->acal && rc) s->cal_error=1;
    s->cycle.running=0;
    s->zero_review_until=0;
    s->dry_cal=s->acal=s->committing=0;
    s->recording=s->streaming=s->stopping=0;
    s->active=s->draining=0;
    client *previous=s->owner;
    if (rc) {
        error(previous,rc);
        s->ready_count=s->total=s->window=s->overload=0;
        s->stats=(fp_stats){0};
    }
    if (previous && previous->wait==DATA && s->ready_count) s->delivery=previous;
    s->owner=NULL;
    update_levels(s);
    for (client *c=s->clients;c<s->clients+CLIENTS;c++) {
        if (c->fd<0) continue;
        if (c->opc) { c->esr|=1; c->opc=0; }
        enum wait_for w=c->wait;
        if (!w) continue;
        c->wait=NONE;
        int err=w==DATA?data(s,c,1,s->ready_count):w==OPC_QUERY?answer(c,"1"):0;
        if (err) {
            if (c!=previous || rc!=err) error(c,err);
            if (c->size) c->output[c->size++]='\n';
        } else {
            char rest[LINE+1];
            strcpy(rest,c->tail);
            c->tail[0]=0;
            program(s,c,rest);
        }
        if (!c->size && s->delivery==c) s->delivery=NULL;
        if (c->queued_len && !c->wait) {
            unsigned char queued[LINE+2];
            unsigned n=c->queued_len;
            memcpy(queued,c->queued,n);
            c->queued_len=0;
            cpu0_input(s,c,queued,n);
        }
    }
}

static uint64_t review_clock(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec;
}

int panel_zero_decide(server *s,int accept)
{
    if (!s->zero_review_until || s->acal<7 || s->committing || s->draining ||
        !s->active || s->phase!=ONLINE) return 409;
    int expired=review_clock()>=s->zero_review_until;
    s->zero_review_until=0;
    c1_shared *shared=s->app->shared;
    c1_slot *slot=&shared->slots[1];
    met_context ctx=external_context(s);
    int profile=afl2_inl_active(&s->active_cal.factors.inl);
    int save=accept && !expired && (profile ? s9_inl_save(s,slot) :
             met_commit(&ctx,s->external_request,&slot->candidate,&slot->readback,&slot->scatter));
    if (!profile) slot->verified=save ? ((slot->required&~CAL_FRAM)|CAL_S9_EXTERNAL):0;
    s->committing=save?1:2;
    if (!cpu1_post(shared,1,s->request,save?C1_COMMIT:C1_DISCARD)) {
        s->committing=0;
        cancel(s);
        return 500;
    }
    (void)cpu1_notify(s->app->port->command);
    return accept && !save ? 409:200;
}

static void save_worker_fault(server *s)
{
    const cpu1 *x=s->app->worker;
    const s9_board *b=s->app->board;
    const c1_gp0 *d=b->gp;
    const afl2_snapshot *v=&x->failure.snapshot;
    snprintf(s->last_fault,sizeof s->last_fault,
             "boot=%u,req=%u,cause=%s,line=%u,state=%u,from=%u,ms=%llu,deadline=%llu,"
             "used=%u,plan=%u,serial=%u,epoch=%u,cancel=%u,ioctl=%u,errno=%d,"
             "dma_cancel=%d,cancel_ms=%u,gp=%d,stage=%u,proof=%u,board_line=%u,"
             "status=%08x,fault=%08x,levels=%08x,seq=%08x,action=%08x,"
             "end_status=%08x,end_fault=%08x,end_seq=%08x,end_action=%08x,"
             "event=%08x,data=%08x,tick=%llu",
             s->boot_id,s->request,x->failure.reason?x->failure.reason:"worker_exit",
             x->failure.line,x->failure.state,x->drain_state,
             (unsigned long long)x->failure.ms,(unsigned long long)x->failure.deadline,
             x->failure.used,x->plan.count,x->serial,x->epoch,s->draining,
             d->first_op,d->first_error,d->cancel_error,d->cancel_ms,d->last_error,
             b->failed_line?b->failed_stage:b->stage,b->index,b->failed_line,
             v->status,v->fault,v->levels,v->report,v->action,
             b->snap.status,b->snap.fault,b->snap.report,b->snap.action,
             b->last.type_flags_seq,b->last.data,(unsigned long long)atomic_load(&s->monitor.tick));
    if (!s->first_fault[0]) strcpy(s->first_fault,s->last_fault);
}

void cpu0_update(server *s)
{
    enum phase phase=atomic_load_explicit(&s->published,memory_order_acquire);
    if (s->phase!=phase) {
        if (phase==WORKER_FAILED) save_worker_fault(s);
        s->phase=phase;
        if (phase==ONLINE) {
            s->points[0]=s->app->boot->reading;
            // The POST sample is always FRONT DCV 10 V 10 PLC AZ ON.
            s->ready_count=!measurement_blocked(s) && (!s->app->cfg.initial_setup || s->app->cfg.has_zeros) &&
                !s->config.vref_input && s->config.measure.mode==AFL2_DCV && !s->config.rear &&
                !s->profiles[0].automatic && s->profiles[0].index==2 && s->profiles[0].az &&
                s->plc[0]==10 && s->mains==s->app->cfg.mains;
            if (s->ready_count) {
                snapshot_series(s,&s->app->shared->slots[0].config,0);
                record_point(s,&s->points[0]);
            }
        } else {
            s->ready_count=0;
            for (client *c=s->clients;c<s->clients+CLIENTS;c++)
                if (c->fd>=0) error(c,fault_code(s));
        }
        finish(s,0);
    }
    if (s->phase!=ONLINE) return;
    update_levels(s);
    c1_shared *shared=s->app->shared;
    if (s->draining) {
        if (ps_current(&shared->bus,s->draining)) finish(s,-230);
        return;
    }
    if (s->zero_review_until && review_clock()>=s->zero_review_until)
        panel_zero_decide(s,0);
    if (s->cycle.running && !cycle_check(s)) {
        cancel(s);
        return;
    }
    // Only completed slots are immutable. Never expose a partial batch to FETC?.
    if (s->active && !s->streaming && !s->recording && !s->acal) {
        unsigned n=atomic_load_explicit(&s->preview,memory_order_acquire);
        while (s->total<n && s->total<s->capacity) {
            const c1_point *p=&s->points[s->total];
            if (!publishable(p)) break;
            record_point(s,p);
        }
    }
    ps_message m;
    while (cpu1_take(shared,&m)) {
        if (!s->active || m.slot!=1 || m.request!=s->request) continue;
        if (m.kind==C1_IGNORED) { error(s->owner,-211); continue; }
        if (m.kind==C1_FAULT) continue; // worker publishes terminal fault
        if (s->acal) {
            c1_slot *slot=&shared->slots[1];
            if (s->cycle.running) {
                int result=cycle_complete(s,m);
                if (result<0) { cancel(s); return; }
                if (!result) finish(s,0);
                continue;
            }
            if (s->dry_cal) {
                if (m.kind==C1_REVIEW) { cancel(s); return; }
                unsigned hybrid=s->dry_cal-1;
                int ok=m.kind==C1_DONE && s->cal_diag.valid && s->cal_diag.hybrid==hybrid &&
                    m.length==(hybrid>=CAL_COIL && hybrid!=CAL_ZSZ ? 0 : hybrid?CAL_HYB_STAGES:20) && s->cal_diag.completed==m.length &&
                    s->cal_diag.trace.used==(hybrid==CAL_RAM ? ram_validate(&s->cal_diag.program) : cal_diag_rows(hybrid)) && !s->cal_diag.error && !slot->ticket &&
                    s->cal_diag.bank==s->active_cal.generation;
                if (s->cal_diag.trace.used || (ok && hybrid==CAL_COIL)) s->diag_ready=s->request;
                finish(s,ok?0:-221);
                continue;
            }
            if (m.kind==C1_REVIEW) {
                unsigned dc=s->acal&1,ohm=s->acal!=1,extra=s->acal==4;
                int save;
                int profile=s->switching_inl || afl2_inl_active(&s->active_cal.factors.inl);
                if (s->acal>=7) {
                    const cal_bank *old=&s->active_cal,*b=&slot->candidate;
                    unsigned side=s->acal-7;
                    unsigned expected=slot->zero_input ? s->cycle.used+20 : 400;
                    if (slot->ticket && m.length==20 && atomic_load(&s->probes)==expected &&
                        (!slot->zero_input || (slot->scatter.magic==CAL_SD_V1 &&
                            slot->scatter.kept==s->cycle.kept && slot->scatter.count==CAL_ZERO_ROWS)) &&
                        b->generation==old->generation+1 && b->zero_generation[side]==b->generation &&
                        !memcmp(b->zero[1-side],old->zero[1-side],sizeof b->zero[0]) &&
                        b->dc==old->dc && b->ohm==old->ohm &&
                        b->factors.cid[0]==old->factors.cid[0] && b->factors.cid[1]==old->factors.cid[1]) {
                        s->zero_review_until=review_clock()+300;
                        return;
                    }
                    save=0;
                } else if (s->acal>=5) {
                    int resistance=s->acal==6;
                    met_context ctx=external_context(s);
                    save=slot->ticket && m.length==(resistance?20u:8u) &&
                        atomic_load(&s->probes)==(resistance?744u:260u) &&
                        cal_relative_valid(&slot->candidate) &&
                        (profile ? s9_inl_save(s,slot) : met_commit(&ctx,s->external_request,
                         &slot->candidate,&slot->readback,&slot->scatter));
                    if (!profile) slot->verified=save ? ((slot->required&~CAL_FRAM)|CAL_S9_EXTERNAL):0;
                } else save=slot->ticket && m.length==6*dc+15*ohm+3*extra &&
                    atomic_load(&s->probes)==200*dc+584*ohm+60*extra &&
                    (!ohm || cal_is_k6(&slot->candidate.relative)) &&
                    (profile ? s9_inl_save(s,slot) : s9_acal_save(s,slot));
                s->committing=save?1:2;
                if (!cpu1_post(shared,1,s->request,save?C1_COMMIT:C1_DISCARD)) {
                    s->committing=0;
                    cancel(s);
                    return;
                }
                (void)cpu1_notify(s->app->port->command);
                return;
            }
            int ok=m.kind==C1_DONE && s->committing==1;
            if (ok) {
                if (s->switching_inl) {
                    if (afl2_inl_active(&slot->readback.factors.inl))
                        memcpy(s->inl_origin,s->active_cal.factors.cid,sizeof s->inl_origin);
                    s->inl_other=s->active_cal;
                }
                s->active_cal=slot->readback;
                int profile=afl2_inl_active(&s->active_cal.factors.inl);
                if (profile && s->active_cal.ohm==s->active_cal.generation)
                    memcpy(s->inl_off,slot->off_inc,sizeof s->inl_off);
                if (!profile && (s->acal==5 || s->acal==6)) s->app->cfg.calibrated_mask|=1u<<(s->acal-5);
                if (!profile && s->acal>=7) {
                    memcpy(s->app->cfg.zero,s->active_cal.zero,sizeof s->app->cfg.zero);
                    s->app->cfg.has_zeros=s->active_cal.zero_generation[0] && s->active_cal.zero_generation[1];
                }
                if (!profile && s->acal>=5) {
                    s->app->cfg.vref=s->active_cal.factors.cid[0];
                    s->app->cfg.ohm_ref=s->active_cal.factors.cid[1];
                }
                s->dc=slot->candidate.dc;
                s->ohm=slot->candidate.ohm;
            }
            finish(s,ok?0:-240);
            continue;
        }
        if (s->recording) {
            s->series_valid=m.kind==C1_DONE && s->series.rows==s->series.limit;
            finish(s,s->series_valid ? 0 : -221);
            continue;
        }
        int rc=m.kind==C1_DONE && m.length && m.length<=s->capacity?0:-221;
        for (unsigned i=0;!rc && i<m.length;i++) {
            const c1_point *p=s->points+i;
            if (!publishable(p)) rc=-230;
        }
        if (!rc) {
            s->profiles[s->reading_mode].index=s->points[m.length-1].index;
            if (s->streaming) {
                // One complete trigger per transaction. Keep ownership and OPC pending.
                record_point(s,&s->points[0]);
                if (!s->stopping) {
                    shared->slots[1].config.measure=s->profiles[s->reading_mode];
                    atomic_store_explicit(&s->preview,0,memory_order_relaxed);
                    if (!++s->request) s->request++;
                    if (cpu1_post(shared,1,s->request,C1_READ)) {
                        (void)cpu1_notify(s->app->port->command);
                        return;
                    }
                    rc=-221;
                } else {
                    unsigned n=s->total<s->window ? (unsigned)s->total:s->window;
                    s->ready_count=n;
                }
            } else {
                while (s->total<m.length) record_point(s,&s->points[s->total]);
                s->ready_count=m.length;
            }
        }
        finish(s,rc);
    }
}

// CPU0 poll loop only. No raw program strings from HTTP.
void panel_levels(server *s,client *c) { conditions(s,c); }

int panel_diag(server *s,client *c,const char *name)
{
    c->size=0;
    return diagnostic(s,c,name,"");
}

int panel_command(server *s,client *c,unsigned m,unsigned range_no,unsigned rear,
                  unsigned hz,unsigned aperture,unsigned az,unsigned count,unsigned continuous,unsigned comp)
{
    if (!owner(s,c) || busy(s) || s->phase!=ONLINE || measurement_blocked(s)) return -221;
    unsigned ref=m==3;
    if (ref) {
        if (range_no!=3 || !az || comp) return -222;
        m=0;
    }
    if (m>2 || range_no>(m?7u:5u) || rear>1 || (hz!=50 && hz!=60) ||
        (aperture!=0 && aperture!=1 && aperture!=5 && aperture!=10 && aperture!=100) ||
        comp>1 || (comp && (!m || !range_no || range_no>4)) || az>1 || !count || count>s->capacity) return -222;
    // CONF semantics: manual start, immediate triggers, no inherited delays.
    c1_request old=s->config;
    afl2_request profiles[3];
    memcpy(profiles,s->profiles,sizeof profiles);
    unsigned old_comp=s->ocomp[m];
    unsigned old_hz=s->mains,plc[3],sec[3],by[3];
    double digits[3];
    memcpy(plc,s->plc,sizeof plc);
    memcpy(sec,s->seconds,sizeof sec);
    memcpy(by,s->by_resolution,sizeof by);
    memcpy(digits,s->digits,sizeof digits);
    int rc=measure(s,c,"XLINE:MODE",hz==50?"50":"60");
    if (rc) return rc;
    layers(s);
    s->config.measure.mode=m;
    s->config.vref_input=ref;
    s->config.rear=rear;
    s->config.trig.count=continuous ? 1:count;
    afl2_request *r=&s->profiles[m];
    if (range_no) r->index=range_no-1;
    else if (!r->automatic || !az || !r->az || old.measure.mode!=m || old.rear!=rear)
        r->index=m ? 6 : 4;
    r->automatic=!range_no;
    r->az=az;
    s->ocomp[m]=comp;
    c->nerr=0;
    rc=timing(s,m,hz,!aperture,aperture?aperture:0.001);
    if (!rc) rc=begin(s,c,0);
    if (!rc && continuous) {
        s->window=count;
        s->streaming=1;
    }
    if (rc) {
        s->ocomp[m]=old_comp;
        s->config=old;
        memcpy(s->profiles,profiles,sizeof profiles);
        s->mains=old_hz;
        memcpy(s->plc,plc,sizeof plc);
        memcpy(s->seconds,sec,sizeof sec);
        memcpy(s->by_resolution,by,sizeof by);
        memcpy(s->digits,digits,sizeof digits);
    } else save_settings(s);
    return rc;
}
