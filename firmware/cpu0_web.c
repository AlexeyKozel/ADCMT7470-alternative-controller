// Small, bounded HTTP/1.1 endpoint on the CPU0 poll loop. Trusted bench LAN only.
#define _GNU_SOURCE
#include "cpu0_internal.h"
#include "metrology.h"
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const unsigned char page[]={
#include "panel.inc"
};
typedef struct {
    int fd;
    time_t since;
    size_t used,len,sent;
    char in[4096],out[OUTPUT+512];
} peer;
static peer peers[WEB_PEERS];
static client panel={.fd=-1};

static time_t seconds(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec;
}

static void reply(peer *p,int code,const char *type,const void *data,size_t n)
{
    if (n>OUTPUT) { code=500; n=0; }
    int k=snprintf(p->out,512,"HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\nX-Content-Type-Options: nosniff\r\n"
        "Content-Security-Policy: default-src 'self'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; "
        "frame-ancestors 'none'; base-uri 'none'; form-action 'none'\r\n\r\n",
        code,code==200?"OK":"Error",type,n);
    memcpy(p->out+k,data,n);
    p->len=k+n;
}

static void plain(peer *p,int code,const char *msg)
{
    reply(p,code,"text/plain; charset=utf-8",msg,strlen(msg));
}

static void journal(server *s,peer *p,const char *body)
{
    static char data[120000];
    if (body && (s->active || s->lock || s->committing || s->phase!=ONLINE || s->acal))
        return plain(p,409,"busy");
    met_context ctx=external_context(s);
    int rc=met_request(&ctx,body,data,sizeof data);
    if (rc!=200) return plain(p,rc,"journal");
    reply(p,200,"application/json",data,strlen(data));
}

static void network(server *s,peer *p,const char *body)
{
    if (body) {
        if (s->active || s->draining || s->committing) return plain(p,409,"busy");
        int rc=lan_update(&s->lan,s->boot_id,body);
        if (rc!=200) return plain(p,rc,"network");
    }
    char data[768];
    int n=lan_json(&s->lan,s->boot_id,data,sizeof data);
    if (n<0 || (size_t)n>=sizeof data) return plain(p,500,"network");
    reply(p,200,"application/json",data,n);
}

static unsigned web_id(const server *s)
{
    return s->streaming ? s->run_id:s->request;
}

static unsigned live_count(const server *s)
{
    if (s->phase!=ONLINE || s->draining) return 0;
    if (!s->active) return s->ready_count;
    if (s->recording || s->acal) return 0;
    return s->streaming && s->total>s->window ? s->window:(unsigned)s->total;
}

static int summary_json(const server *s,char *buf,size_t cap)
{
    fp_view v;
    if (!cpu0_summary(s,&v)) return snprintf(buf,cap,"null");
    char sd[48]="null";
    if (v.n>1) snprintf(sd,sizeof sd,"%.17g",v.sd);
    return snprintf(buf,cap,"{\"n\":%"PRIu64",\"min\":%.17g,\"max\":%.17g,"
                    "\"mean\":%.17g,\"sd\":%s,\"span\":%.17g}",
                    v.n,v.min,v.max,v.mean,sd,v.max-v.min);
}

static void state(server *s,peer *p)
{
    char json[2048],value[48]="null",pair[128]="null",summary[320];
    int size=summary_json(s,summary,sizeof summary);
    if (size<0 || (size_t)size>=sizeof summary) return plain(p,500,"statistics");
    unsigned m=s->config.measure.mode,n=live_count(s);
    panel_levels(s,&panel);
    if (n) {
        const c1_point *q=cpu0_latest(s);
        if (q->reading.outcome==AFL2_ELIGIBLE) snprintf(value,sizeof value,"%.17g",q->reading.value);
        if (q->on.groups) snprintf(pair,sizeof pair,"[%"PRId64",%"PRId64",%u]",
                                   q->on.sum,q->off.sum,q->on.groups);
    }
    const afl2_request *r=&s->profiles[m];
    const cal_bank *b=&s->active_cal;
    int corrected=s->phase==ONLINE && afl2_inl_active(&b->factors.inl);
    const char *phase=s->phase==ONLINE?(uncalibrated(s)?"UNCALIBRATED":"READY"):s->phase==STARTING?"INITIALIZE":"FAULT";
    uint64_t progress=atomic_load(&s->progress);
    int len=snprintf(json,sizeof json,
        "{\"boot\":%u,\"serial\":\"%09u\",\"phase\":\"%s\",\"stage\":%u,\"rows\":%u,"
        "\"ocomp\":%u,\"pair\":%s,\"acal\":%u,\"probes\":%u,\"acerr\":%u,\"calbusy\":%u,\"review\":%u,\"zbank\":%"PRIu64","
        "\"dcgen\":%"PRIu64",\"ohmgen\":%"PRIu64",\"inl\":%u,\"inlSwitch\":%u,"
        "\"continuous\":%u,\"stopping\":%u,\"window\":%u,\"total\":%"PRIu64","
        "\"request\":%u,\"busy\":%u,\"web\":%u,\"locked\":%u,\"error\":%d,\"overload\":%u,\"lastOverload\":%u,\"series\":%u,"
        "\"mode\":%u,\"range\":%u,\"auto\":%u,\"rear\":%u,\"hz\":%u,\"plc\":%u,\"az\":%u,"
        "\"count\":%u,\"capacity\":%u,\"resultMode\":%u,\"n\":%u,\"value\":%s,"
        "\"ticks\":\"%"PRIuFAST64"\",\"dma\":%"PRIuFAST64",\"frames\":%u,\"trigger\":%u,"
        "\"oper\":%u,\"ques\":%u,\"vref\":%.17g,\"rref\":%.17g,\"zeros\":%u,\"vrefStatus\":\"%s\",\"rrefStatus\":\"%s\",\"ownerProfile\":%u,\"zeroMask\":%u,\"stats\":%s}",
        s->boot_id,s->app->cfg.serial,phase,(unsigned)(progress>>28)&15,(unsigned)progress&4095,
        s->ocomp[m],pair,s->acal,atomic_load(&s->probes),s->cal_error,s->committing,!!s->zero_review_until,s->phase==ONLINE?s->active_cal.generation:UINT64_C(0),s->dc,s->ohm,
        corrected?(unsigned)b->factors.inl.source_generation:0,s->switching_inl,
        s->streaming,s->stopping,s->window,s->active||s->window?s->total:(uint64_t)n,
        web_id(s),!!(s->active||s->draining),s->owner==&panel,!!(s->lock||s->shared_count||s->delivery),
        panel.nerr?panel.errors[0]:0,s->overload,n && cpu0_latest(s)->reading.outcome==AFL2_OVERLOAD,
        s->run_id,s->config.vref_input?3:m,r->index+1,r->automatic,s->config.rear,
        s->mains,s->plc[m],r->az,s->config.arm.count*s->config.trig.count,s->capacity,
        s->reading_ref?3:s->reading_mode,n,value,atomic_load(&s->monitor.tick),atomic_load(&s->monitor.consumed),
        atomic_load(&s->monitor.frame_errors),atomic_load(&s->monitor.action)&7,
        panel.oper.cond,panel.ques.cond,corrected?b->factors.cid[0]:s->app->cfg.vref,
        corrected?b->factors.cid[1]:s->app->cfg.ohm_ref,
        corrected?!!(b->zero_generation[0] && b->zero_generation[1]):s->app->cfg.has_zeros,
        reference_status(&s->app->cfg,1),reference_status(&s->app->cfg,2),
        s->app->cfg.initial_setup,s->phase==ONLINE ?
        (unsigned)(!!s->active_cal.zero_generation[0]+2*!!s->active_cal.zero_generation[1]):0,summary);
    if (len<0 || (size_t)len>=sizeof json) return plain(p,500,"state");
    reply(p,200,"application/json",json,len);
}

// One consistent snapshot in chronological order, including after ring wrap.
static void live(server *s,peer *p,int with_stats)
{
    unsigned n=live_count(s);
    uint64_t total=s->active||s->window ? s->total:n;
    if (!n) total=0;
    char *buf=(char *)panel.output;
    size_t len=snprintf(buf,OUTPUT,"%u,%u,%"PRIu64",%u\n",s->boot_id,web_id(s),total,n);
    if (with_stats) {
        int k=summary_json(s,buf+len,OUTPUT-len);
        if (k<0 || (size_t)k>=OUTPUT-len-1) return plain(p,500,"statistics");
        len+=k;
        buf[len++]='\n';
    }
    for (unsigned i=0;i<n;i++) {
        const c1_point *q=cpu0_result(s,i);
        int k=q->reading.outcome==AFL2_OVERLOAD ? snprintf(buf+len,OUTPUT-len,"OL\n") :
            snprintf(buf+len,OUTPUT-len,"%.17g\n",q->reading.value);
        if (k<0 || (size_t)k>=OUTPUT-len) return plain(p,500,"size");
        len+=k;
    }
    reply(p,200,"text/plain; charset=utf-8",buf,len);
}

static void trace(server *s,peer *p)
{
    if (s->active || s->draining || !s->ready_count || s->phase!=ONLINE)
        return plain(p,409,"no series");
    char *buf=(char *)panel.output;
    size_t len=snprintf(buf,OUTPUT,"index,%s\n",s->reading_mode?"ohm":"V");
    for (unsigned i=0;i<s->ready_count;i++) {
        const c1_point *q=cpu0_result(s,i);
        int n=q->reading.outcome==AFL2_OVERLOAD ? snprintf(buf+len,OUTPUT-len,"%u,+9.9E37\n",i+1) :
            snprintf(buf+len,OUTPUT-len,"%u,%.17g\n",i+1,q->reading.value);
        if (n<0 || (size_t)n>=OUTPUT-len) return plain(p,500,"size");
        len+=n;
    }
    reply(p,200,"text/csv",buf,len);
}

static void diag(server *s,peer *p,const char *key)
{
    if (panel_diag(s,&panel,key)) return plain(p,409,"no data");
    unsigned char *data=panel.output;
    size_t len=panel.size;
    if (len>=2 && data[0]=='#' && data[1]>='1' && data[1]<='9') {
        unsigned skip=2+data[1]-'0';
        if (len<skip) return plain(p,500,"block");
        data+=skip; len-=skip;
    }
    reply(p,200,"text/plain; charset=utf-8",data,len);
}

// No access to the live CPU1 candidate. The POST snapshot and subsequent
// COMMIT acknowledgements are the only publication points.
// Show the same OHM offset as CPU1 estimate(), including independent K6 gains.
static int zero_scale(const cal_bank *b,const afl2_cal_row *row,afl2_affine *out)
{
    afl2_factors view;
    if (row->mode!=AFL2_DCV && cal_is_k6(&b->relative))
        return cal_ohm_view(b,&view) && afl2_materialize(&view,row,out);
    return afl2_materialize(&b->factors,row,out);
}

static void calibration(server *s,peer *p)
{
    const cal_bank *b=(s->phase==ONLINE || s->phase==WORKER_FAILED) ? &s->active_cal : &s->restored;
    const boot_config *cfg=&s->app->cfg;
    char data[16384];
    FILE *f=fmemopen(data,sizeof data,"w");
    if (!f) return plain(p,500,"calibration");
    fprintf(f,"{\"boot\":%u,\"serial\":\"%09u\",\"active\":%u,\"vrefStatus\":\"%s\",\"rrefStatus\":\"%s\",\"bank\":%"PRIu64
            ",\"external\":%"PRIu64",\"dc\":%"PRIu64",\"ohm\":%"PRIu64",\"cid\":{",
            s->boot_id,cfg->serial,s->phase==ONLINE,reference_status(cfg,1),reference_status(cfg,2),
            b->generation,b->external,b->dc,b->ohm);
    int comma=0;
    for (unsigned i=0;i<34;i++) {
        if (!(b->factors.present&(UINT64_C(1)<<i)) && i>=2) continue;
        double v=afl2_inl_active(&b->factors.inl)?b->factors.cid[i]:
                 i==0?cfg->vref:i==1?cfg->ohm_ref:b->factors.cid[i];
        fprintf(f,"%s\"C%u\":%.17g",comma?",":"",i,v);
        comma=1;
    }
    const cal_relative *r=&b->relative;
    fputs("},\"relativeOhm\":",f);
    if (!cal_relative_valid(b)) fputs("null",f);
    else {
        fprintf(f,"{\"generation\":%"PRIu64",\"g10\":%.17g,\"g100\":%.17g,\"d7to16\":[",
                r->generation,r->g10,r->g100);
        for (unsigned i=0;i<10;i++) fprintf(f,"%s%.17g",i?",":"",r->d[i]);
        fputs("],\"anchors\":",f);
        if (!r->sum[0]) fputs("null",f);
        else {
            double start=cal_begin_sum(r)/(2.*CAL_REF_PAIRS),end=r->sum[1]/(2.*CAL_REF_PAIRS);
            fputc('{',f);
            if (cal_is_k6(r)) fputs("\"method\":\"HYBRID K6\",",f);
            fprintf(f,"\"pairs\":%u,\"apertureUs\":200000,\"start\":%.17g,\"end\":%.17g,"
                      "\"ppm\":%.17g,\"tickHz\":50000000,\"midTicks\":[",
                    CAL_REF_PAIRS,start,end,1e6*(end/start-1));
            for (unsigned i=0;i<12;i++) fprintf(f,"%s\"%"PRIu64"\"",i?",":"",r->tick[i]);
            fputs("]}",f);
        }
        fputc('}',f);
    }
    int on=afl2_inl_active(&b->factors.inl);
    const afl2_inl *t=on?&b->factors.inl:&s->inl_other.factors.inl;
    if (afl2_inl_active(t)) {
        fprintf(f,",\"%s\":{\"id\":%u,\"ticks\":600000,\"knots\":[",
                on?"inl":"savedInl",(unsigned)t->source_generation);
        for (unsigned j=0;j<t->count;j++)
            fprintf(f,"%s[%.17g,%.17g]",j?",":"",t->point[j].x,t->point[j].correction);
        fputs("]}",f);
    }
    fprintf(f,",\"inlPoints\":%u,\"transferMask\":%u,\"off\":[",
            b->factors.inl.count,b->factors.transfer.present);
    comma=0;
    const unsigned ids[]={16,7,CAL_OFF_100UA,CAL_OFF_1MA,CAL_OFF_10MA};
    for (unsigned i=0;i<5;i++) {
        const afl2_slot *v=b->off[i];
        if (!v[0].samples || !v[1].samples) continue;
        fprintf(f,"%s[%u",comma?",":"",ids[i]);
        for (unsigned j=0;j<2;j++)
            fprintf(f,",%.17g",v[j].sum/(double)(v[j].samples*v[j].domain));
        double volts,amps;
        double correction=afl2_inl_active(&b->factors.inl) ? s->inl_off[i] : 0;
        if (b->dc<=b->ohm && cal_off_corrected(b,ids[i],correction,&volts,&amps))
            fprintf(f,",%.17g,%.17g",volts,amps);
        fputc(']',f);
        comma=1;
    }
    fprintf(f,"],\"zgen\":[%"PRIu64",%"PRIu64"],\"ztemp\":[%.17g,%.17g],\"zero\":[",
            b->zero_generation[0],b->zero_generation[1],b->temperature[0],b->temperature[1]);
    comma=0;
    if (cfg->has_zeros) for (unsigned m=0;m<3;m++) for (unsigned i=0;i<(m?7u:5u);i++) {
        fprintf(f,"%s[%u,%u",comma?",":"",m,i);
        for (unsigned side=0;side<2;side++) {
            double z=s->phase==ONLINE ? b->zero[side][m][i] : cfg->zero[side][m][i];
            afl2_cal_row row={m,i,z,1,0,0.2,1,0};
            afl2_affine a;
            fprintf(f,",%.17g,",z);
            if (zero_scale(b,&row,&a)) fprintf(f,"%.17g",a.offset);
            else fputs("null",f);
        }
        fputc(']',f);
        comma=1;
    }
    fputs("]}",f);
    int ok=!fflush(f) && !ferror(f);
    long n=ftell(f);
    if (fclose(f) || !ok || n<=0 || (size_t)n>=sizeof data) return plain(p,500,"calibration");
    reply(p,200,"application/json",data,n);
}

static void zero_preview(server *s,peer *p)
{
    if (!s->zero_review_until || s->draining || s->acal<7) return plain(p,409,"no preview");
    const c1_slot *slot=&s->app->shared->slots[1];
    const cal_bank *b=&slot->candidate;
    const cal_scatter *stats=&slot->scatter;
    unsigned side=s->acal-7;
    char data[4096];
    FILE *f=fmemopen(data,sizeof data,"w");
    if (!f) return plain(p,500,"preview");
    fprintf(f,"{\"boot\":%u,\"request\":%u,\"side\":%u,\"temperature\":%.17g,\"kept\":%u,\"skip\":%u,\"rows\":[",
            s->boot_id,s->request,side,b->temperature[side],stats->kept,stats->skip);
    for (unsigned m=0;m<3;m++) for (unsigned i=0;i<(m?7u:5u);i++) {
        const double z=b->zero[side][m][i];
        afl2_cal_row row={m,i,z,1,0,0.2,1,0};
        afl2_affine a;
        fprintf(f,"%s[%u,%u,%.17g,%.17g,",m||i?",":"",m,i,s->active_cal.zero[side][m][i],z);
        if (zero_scale(b,&row,&a)) fprintf(f,"%.17g",a.offset);
        else fputs("null",f);
        if (stats->magic==CAL_SD_V1)
            fprintf(f,",%.17g",stats->sd[(m==AFL2_DCV ? 0 : m==AFL2_OHM4 ? 5 : 12)+i]);
        fputc(']',f);
    }
    fputs("]}",f);
    int ok=!fflush(f) && !ferror(f);
    long n=ftell(f);
    if (fclose(f) || !ok || n<=0 || (size_t)n>=sizeof data) return plain(p,500,"preview");
    reply(p,200,"application/json",data,n);
}

static int numbers(const char *text,unsigned *v,int count)
{
    for (int i=0;i<count;i++) {
        char *end;
        if (*text<'0' || *text>'9') return 0;
        errno=0;
        unsigned long x=strtoul(text,&end,10);
        if (errno || x>UINT32_MAX || *end!=(i+1<count?',':'\0')) return 0;
        v[i]=(unsigned)x;
        text=end+1;
    }
    return 1;
}

static void time_status(server *s,peer *p,const char *body)
{
    ntp_client *clock=&s->ntp;
    if (body) {
        char prefix[24];
        int n=snprintf(prefix,sizeof prefix,"%u,",s->boot_id);
        if (strncmp(body,prefix,n)) return plain(p,409,"stale");
        if (s->phase!=ONLINE || s->active || s->acal || s->draining || s->committing ||
            s->recording) return plain(p,409,"busy");
        const char *list=body+n;
        int reset=!strncmp(list,"DEFAULT,",8);
        if (reset || !strncmp(list,"SAVE,",5)) {
            list+=reset?8:5;
            n=snprintf(prefix,sizeof prefix,"%"PRIu64"%s",s->lan.store.generation,reset?"":",");
            if (strncmp(list,prefix,n) || (reset && list[n])) return plain(p,409,"stale LAN");
            list=reset?s->ntp_default:list+n;
            if (!ntp_valid(clock,list)) return plain(p,400,"NTP servers");
            int rc=lan_save_ntp(&s->lan,reset?"":list);
            if (rc!=200) return plain(p,rc,"NTP storage");
        }
        if (!ntp_set(clock,list)) return plain(p,400,"NTP server name, IPv4 or OFF");
    }
    uint64_t now=ntp_mono();
    utc_tag tag=ntp_tag(clock,now,0);
    uint64_t ref=clock->current.reference;
    const char *state=!clock->name[0][0]?"OFF":tag.ns?"SYNC":
        ref && now>=ref && now-ref>ntp_ttl(clock)?"EXPIRED":"WAIT";
    char ip[INET_ADDRSTRLEN]="",out[768],utc[128]="null",active[128];
    ntp_list(clock,active);
    const char *saved=s->lan.record.ntp;
    const char *scope=strncmp(active,*saved?saved:s->ntp_default,sizeof active)?
                      "SESSION":*saved?"SAVED":"DEFAULT";
    if (clock->ip) inet_ntop(AF_INET,&clock->ip,ip,sizeof ip);
    if (tag.ns) snprintf(utc,sizeof utc,
        "{\"seconds\":%"PRIu64",\"nanoseconds\":%"PRIu64",\"uncertaintyNs\":%"PRIu64"}",
        tag.ns/1000000000,tag.ns%1000000000,tag.uncertainty_ns);
    int n=snprintf(out,sizeof out,
        "{\"boot\":%u,\"primary\":\"%s\",\"secondary\":\"%s\",\"selected\":%u,"
        "\"generation\":\"%"PRIu64"\",\"writable\":%d,\"scope\":\"%s\","
        "\"server\":\"%s\",\"status\":\"%s\",\"revision\":%u,"
        "\"ageMs\":%"PRIu64",\"rttNs\":%"PRIu64",\"unix\":%s}",
        s->boot_id,clock->name[0],clock->name[1],clock->selected,
        s->lan.store.generation,s->lan.enabled && !s->lan.store.failed && !s->lan.trial,
        scope,ip,state,clock->current.revision,
        ref && now>=ref?(now-ref)/1000000:0,clock->rtt_ns,utc);
    if (n<0 || (size_t)n>=sizeof out) return plain(p,500,"time");
    reply(p,200,"application/json",out,n);
}

// An absolute ordinal cannot silently acquire another point when the window moves.
static void result_json(server *s,peer *p,const char *id)
{
    uint64_t key[3];
    for (unsigned i=0;i<3;i++) {
        char *end;
        if (*id<'0' || *id>'9') return plain(p,400,"result key");
        errno=0;
        key[i]=strtoull(id,&end,10);
        if (errno || *end!=(i<2?',':'\0')) return plain(p,400,"result key");
        id=end+1;
    }
    unsigned n=live_count(s);
    if (!n || key[0]!=s->acquired_boot || key[1]!=s->run_id ||
        key[2]<=s->total-n || key[2]>s->total) return plain(p,409,"no such result");
    const c1_point *q=cpu0_result(s,n-1-(unsigned)(s->total-key[2]));
    const c1_request *c=&s->acquired;
    const afl2_request *r=&c->measure;
    char buf[4096],value[48]="null",utc[192]="null";
    const utc_tag *t=cpu0_utc(s,q);
    if (t->ns) snprintf(utc,sizeof utc,
        "{\"seconds\":%"PRIu64",\"nanoseconds\":%"PRIu64",\"source\":\"NTP\","
        "\"revision\":%u,\"uncertaintyNs\":%"PRIu64"}",
        t->ns/1000000000,t->ns%1000000000,t->revision,t->uncertainty_ns);
    if (q->reading.outcome==AFL2_ELIGIBLE) snprintf(value,sizeof value,"%.17g",q->reading.value);
    int len=snprintf(buf,sizeof buf,
        "{\"boot\":%u,\"series\":%u,\"ordinal\":\"%"PRIu64"\",\"status\":\"%s\",\"value\":%s,"
        "\"mode\":%u,\"rear\":%u,\"hz\":%u,\"ticks3MHz\":%u,\"groups\":%u,\"az\":%u,\"ocomp\":%u,\"inl\":%u,"
        "\"auto\":%u,\"range\":%u,\"attempts\":%u,\"epoch\":%u,\"serial\":%u,"
        "\"bank\":\"%"PRIu64"\",\"dc\":\"%"PRIu64"\",\"ohm\":\"%"PRIu64"\",\"zero\":\"%"PRIu64"\","
        "\"tickHz\":50000000,\"first\":\"%"PRIu64"\",\"trigger\":\"%"PRIu64"\",\"last\":\"%"PRIu64"\","
        "\"previousPhase\":%u,\"previousEnd\":\"%"PRIu64"\",\"reused\":%u,\"unix\":%s,"
        "\"previousTrigger\":\"%"PRIu64"\",\"firstAfterReset\":%u,"
        "\"path\":{\"muxWrite\":\"%"PRIu64"\",\"gainWrite\":\"%"PRIu64"\",\"gainChange\":\"%"PRIu64"\","
        "\"profileWrite\":\"%"PRIu64"\",\"driveChange\":\"%"PRIu64"\",\"k6Change\":\"%"PRIu64"\","
        "\"profile\":%u,\"drive\":%u,\"relay\":%u,\"gain\":%u},"
        "\"rawGroups\":%u,\"sum\":%"PRId64",\"on\":%"PRId64",\"off\":%"PRId64",\"phases\":[",
        s->acquired_boot,s->run_id,key[2],q->reading.outcome==AFL2_OVERLOAD?"OL":"OK",value,
        c->vref_input?3:r->mode,c->rear,s->acquired_hz,r->ticks_3mhz,r->groups,r->az,c->ocomp,s->acquired_inl,
        r->automatic,q->index+1,q->attempts,q->epoch,q->serial,
        q->bank,s->acquired_dc,s->acquired_ohm,s->acquired_zero,q->first,q->trigger,q->last,
        q->previous_phase,q->previous_end,q->reused,utc,q->previous_trigger,q->first_after_reset,
        q->path.mux_write,q->path.gain_write,q->path.gain_change,q->path.profile_write,
        q->path.drive_change,q->path.k6_change,q->path.profile,q->path.drive,q->path.relay,q->path.gain,
        q->raw.groups,q->raw.sum,q->on.sum,q->off.sum);
    if (len<0 || (size_t)len>=sizeof buf || q->phases>AFL2_SEQ_MAX) return plain(p,500,"result");
    for (unsigned i=0;i<q->phases;i++) {
        int k=snprintf(buf+len,sizeof buf-len,"%s[%u,%u,%u,%u,%u]",i?",":"",
            q->adc[i].phase,q->adc[i].code,q->adc[i].step,q->adc[i].settle,q->adc[i].conversion);
        if (k<0 || (size_t)k>=sizeof buf-len) return plain(p,500,"phase");
        len+=k;
    }
    if ((size_t)len+2>sizeof buf) return plain(p,500,"result");
    memcpy(buf+len,"]}",2);
    reply(p,200,"application/json",buf,len+2);
}

static void handle(server *s,peer *p)
{
    if (memchr(p->in,0,p->used)) return plain(p,400,"header");
    char *end=strstr(p->in,"\r\n\r\n");
    if (!end) {
        if (p->used>=sizeof p->in-1) plain(p,413,"length");
        return;
    }
    size_t offset=end-p->in+4;
    char header[4096];
    memcpy(header,p->in,offset); header[offset]=0;
    char *next,*line=strtok_r(header,"\r\n",&next);
    char method[8],path[100],extra;
    int pos=0;
    if (!line || sscanf(line,"%7s %99s HTTP/1.1%n%c",method,path,&pos,&extra)!=2 || !pos)
        return plain(p,400,"request");
    int marker=0,have_len=0;
    unsigned len=0;
    const char *host=NULL,*origin=NULL;
    while ((line=strtok_r(NULL,"\r\n",&next))) {
        char *v=strchr(line,':');
        if (!v) return plain(p,400,"header");
        *v++=0;
        while (*v==' ' || *v=='\t') v++;
        if (!strcasecmp(line,"Host")) {
            if (host) return plain(p,400,"host");
            host=v;
        } else if (!strcasecmp(line,"Origin")) origin=v;
        else if (!strcasecmp(line,"X-7470-Panel")) marker=!strcmp(v,"1");
        else if (!strcasecmp(line,"Transfer-Encoding")) return plain(p,400,"encoding");
        else if (!strcasecmp(line,"Content-Length")) {
            if (have_len++ || !numbers(v,&len,1) || len>(!strcmp(path,"/api/inl")?2048u:!strcmp(path,"/api/external") || !strcmp(path,"/api/journal")?320u:(!strcmp(path,"/api/network") || !strcmp(path,"/api/time"))?176u:!strcmp(path,"/api/discovery")?320u:96u)) return plain(p,400,"length");
        }
    }
    if (!host || !*host || offset+len>=sizeof p->in) return plain(p,400,"request");
    if (p->used<offset+len) return;
    if (p->used!=offset+len || memchr(p->in+offset,0,len)) return plain(p,400,"length");
    if (!strcmp(path,"/internal/verifier")) {
        // Only the loopback backend of the TLS gateway serves this private route.
        struct sockaddr_in local;
        socklen_t sl=sizeof local;
        if (getsockname(p->fd,(void *)&local,&sl) || local.sin_addr.s_addr!=htonl(INADDR_LOOPBACK) ||
            ntohs(local.sin_port)!=18080 || (s->app->core<0 && !getenv("S9_TEST_TLS")))
            return plain(p,404,"unknown");
        if (!strcmp(method,"GET") && !len) {
            if (s->lan.record.version<2) return plain(p,s->lan.enabled?204:503,"");
            return reply(p,200,"application/octet-stream",s->lan.record.verifier,48);
        }
        if (strcmp(method,"POST") || len!=96 || s->active || s->committing) return plain(p,409,"busy");
        unsigned char verifier[48];
        for (int j=0;j<48;j++) {
            unsigned v;
            if (sscanf(p->in+offset+2*j,"%2x",&v)!=1) return plain(p,400,"hex");
            verifier[j]=v;
        }
        return plain(p,lan_password(&s->lan,verifier)?200:503,"");
    }
    if (!strcmp(method,"GET") && !len) {
        if (!strcmp(path,"/") || !strcmp(path,"/lxi") || !strcmp(path,"/lxi/")) return reply(p,200,"text/html; charset=utf-8",page,sizeof page);
        if (!strcasecmp(path,"/lxi/identification") || !strcmp(path,"/api/discovery")) {
            char body[3072];
            int xml=path[1]!='a';
            if (xml && s->phase!=ONLINE) return plain(p,503,"not ready");
            int size=mdns_description(body,sizeof body,xml);
            if (size<0 || (size_t)size>=sizeof body) return plain(p,503,"description");
            return reply(p,200,xml?"text/xml; charset=utf-8":"application/json",body,size);
        }
        if (!strcmp(path,"/api/az")) {
            char out[64];
            az_edit(s,&panel,NULL,out);
            return plain(p,200,out);
        }
        if (!strcmp(path,"/api/time")) return time_status(s,p,NULL);
        if (!strcmp(path,"/api/network")) return network(s,p,NULL);
        if (!strcmp(path,"/api/journal")) return journal(s,p,NULL);
        if (!strncmp(path,"/api/journal/",13)) {
            unsigned seq;
            char data[1024];
            if (!numbers(path+13,&seq,1)) return plain(p,400,"record");
            met_context ctx=external_context(s);
            int rc=met_statistics(&ctx,seq,data,sizeof data);
            if (rc!=200) return plain(p,rc,"statistics");
            return reply(p,200,"application/json",data,strlen(data));
        }
        if (!strncmp(path,"/api/result/",12)) return result_json(s,p,path+12);
        if (!strcmp(path,"/api/live")) return live(s,p,0);
        if (!strcmp(path,"/api/live-stats")) return live(s,p,1);
        if (!strcmp(path,"/api/calibration")) return calibration(s,p);
        if (!strcmp(path,"/api/state")) return state(s,p);
        if (!strcmp(path,"/api/series.csv")) return trace(s,p);
        if (!strcmp(path,"/api/post")) return diag(s,p,"POST?");
        if (!strcmp(path,"/api/zero-cal")) return zero_preview(s,p);
        if (!strcmp(path,"/api/zero")) return diag(s,p,"ZERO?");
        if (!strcmp(path,"/api/phases")) return diag(s,p,"PHAS?");
        if (!strcmp(path,"/api/source")) return diag(s,p,"SOUR?");
        if (!strcmp(path,"/api/link")) return diag(s,p,"LINK?");
        if (!strcmp(path,"/api/fault")) return diag(s,p,"FAULT?");
        if (!strcmp(path,"/api/worker")) return diag(s,p,"WORKER?");
        if (!strcmp(path,"/api/sessions")) return diag(s,p,"SESS?");
        if (!strcmp(path,"/api/dma")) return diag(s,p,"DMA?");
        return plain(p,404,"unknown");
    }
    if (strcmp(method,"POST")) return plain(p,405,"method");
    struct sockaddr_in local;
    socklen_t sl=sizeof local;
    if (getsockname(p->fd,(void *)&local,&sl)) return plain(p,500,"address");
    char name[64];
    unsigned port=ntohs(local.sin_port);
    snprintf(name,sizeof name,"%s:%u",inet_ntoa(local.sin_addr),port);
    if (port==80) *strchr(name,':')=0;
    if (!marker || (strcmp(name,host) && !mdns_host(host,port)) || !origin || strncmp(origin,"http://",7) ||
        strcmp(origin+7,host)) return plain(p,403,"use instrument IP");
    if (!strcmp(path,"/api/discovery")) {
        int rc=lan_discovery(&s->lan,s->boot_id,p->in+offset);
        if (rc!=200) return plain(p,rc,"discovery");
        mdns_reset();
        return network(s,p,NULL);
    }
    if (!strcmp(path,"/api/az")) {
        char out[64];
        int rc=az_edit(s,&panel,p->in+offset,out);
        if (rc) return plain(p,rc==-222?400:409,"AZ");
        return plain(p,200,out);
    }
    if (!strcmp(path,"/api/time")) return time_status(s,p,p->in+offset);
    if (!strcmp(path,"/api/network")) return network(s,p,p->in+offset);
    if ((!strcmp(path,"/api/inl") || !strcmp(path,"/api/external") || !strcmp(path,"/api/journal") ||
         !strcmp(path,"/api/zero-cal") || !strcmp(path,"/api/zero-decision")) &&
        (port!=18080 || local.sin_addr.s_addr!=htonl(INADDR_LOOPBACK)))
        return plain(p,403,"operator gateway required");
    if (!strcmp(path,"/api/inl")) {
        int rc=panel_inl(s,&panel,p->in+offset);
        if (rc) return plain(p,rc==-222?400:409,"INL");
        return state(s,p);
    }
    if (!strcmp(path,"/api/zero-decision")) {
        unsigned v[4];
        if (!numbers(p->in+offset,v,4) || v[3]>1) return plain(p,400,"parameters");
        if (v[0]!=s->boot_id || v[1]!=s->request || v[2]+7!=s->acal || v[2]>1)
            return plain(p,409,"stale");
        int rc=panel_zero_decide(s,v[3]);
        if (rc!=200) return plain(p,rc,"zero commit");
        return state(s,p);
    }
    int zero_cal=!strcmp(path,"/api/zero-cal");
    if (zero_cal || !strcmp(path,"/api/external")) {
        if (!zero_cal && afl2_inl_active(&s->active_cal.factors.inl) &&
            (!s->active_cal.zero_generation[0] || !s->active_cal.zero_generation[1]))
            return plain(p,409,"profile zeros required");
        if (s->phase!=ONLINE || s->active || s->committing || s->acal ||
            (!s->app->cfg.has_zeros && !(zero_cal && s->app->cfg.initial_setup && s->dc && s->ohm)) ||
            s->acal_store.fd<0) return plain(p,409,"unavailable");
        met_context ctx=external_context(s);
        unsigned kind;
        double ref;
        unsigned kept=0;
        char *body=p->in+offset;
        if (zero_cal && !strncmp(body,"READ,",5)) {
            char *end=strchr(body+5,',');
            if (!end) return plain(p,400,"pairs");
            *end=0;
            if (!numbers(body+5,&kept,1) || kept<CAL_ZERO_MIN || kept>CAL_ZERO_MAX)
                return plain(p,400,"pairs");
            body=end+1;
        }
        int rc=met_begin(&ctx,body,&kind,&ref);
        if (rc!=200) return plain(p,rc,"external");
        if (zero_cal!=(kind>=2)) return plain(p,400,"calibration type");
        if (kept ? panel_zero_series(s,&panel,kind-2,kept) : panel_acal(s,&panel,5+kind,ref))
            return plain(p,409,"busy");
        memcpy(s->external_request,body,strlen(body)+1);
        return state(s,p);
    }
    if (!strcmp(path,"/api/journal")) {
        if (afl2_inl_active(&s->active_cal.factors.inl)) return plain(p,409,"separate INL profile");
        if (uncalibrated(s)) return plain(p,409,"complete initial setup first");
        return journal(s,p,p->in+offset);
    }
    int stop=!strcmp(path,"/api/abort");
    int continuous=!strcmp(path,"/api/continuous");
    int cal=!strcmp(path,"/api/acal");
    if (!cal && !stop && !continuous && strcmp(path,"/api/start")) return plain(p,404,"unknown");
    unsigned v[10]={0};
    unsigned fields=stop?2:cal?3:9;
    if (fields==9 && numbers(p->in+offset,v,10)) fields=10;
    if (!numbers(p->in+offset,v,fields)) return plain(p,400,"parameters");
    if (v[0]!=s->boot_id || v[1]!=web_id(s)) return plain(p,409,"stale");
    if (stop) {
        if (s->acal && s->acal<5) return plain(p,409,"calibration");
        if (s->owner!=&panel || s->draining || s->committing) return plain(p,409,"owner");
        if (s->streaming) {
            s->stopping=1;
            return state(s,p);
        }
        panel.size=0;
        cpu0_input(s,&panel,(const unsigned char *)"ABOR\n",5);
    } else {
        if (cal && v[2]>4) return plain(p,400,"parameters");
        int rc=cal?panel_acal(s,&panel,v[2],0):panel_command(s,&panel,v[2],v[3],v[4],v[5],v[6],v[7],v[8],continuous,v[9]);
        if (rc) return plain(p,rc==-222?400:409,"unavailable");
    }
    state(s,p);
}

static void drop(peer *p)
{
    close(p->fd);
    p->since=0;
}

void web_close(void)
{
    for (int i=0;i<WEB_PEERS;i++) if (peers[i].since) drop(&peers[i]);
}

void web_poll(struct pollfd *f)
{
    for (int i=0;i<WEB_PEERS;i++) {
        peer *p=peers+i;
        f[i]=(struct pollfd){p->since?p->fd:-1,p->len?POLLOUT:POLLIN,0};
    }
}

void web_step(server *s,struct pollfd *f)
{
    time_t now=seconds()+1;
    for (int i=0;i<WEB_PEERS;i++) {
        peer *p=peers+i;
        if (!p->since) continue;
        int re=f[i+1].revents;
        if (now-p->since>=6 || (re&(POLLHUP|POLLERR|POLLNVAL))) { drop(p); continue; }
        ssize_t n;
        if (re&POLLIN) {
            n=recv(p->fd,p->in+p->used,sizeof p->in-1-p->used,0);
            if (n>0) {
                p->used+=n; p->in[p->used]=0;
                handle(s,p);
            }
        } else if (re&POLLOUT) {
            n=send(p->fd,p->out+p->sent,p->len-p->sent,MSG_NOSIGNAL);
            if (n>0 && (p->sent+=n)==p->len) { drop(p); continue; }
        } else continue;
        if (!n || (n<0 && errno!=EAGAIN && errno!=EINTR)) drop(p);
    }
    if (f->revents&POLLIN) {
        int fd=accept4(f->fd,NULL,NULL,SOCK_NONBLOCK|SOCK_CLOEXEC);
        if (fd<0) return;
        for (int i=0;i<WEB_PEERS;i++) if (!peers[i].since) {
            peers[i].fd=fd; peers[i].since=now;
            peers[i].used=peers[i].len=peers[i].sent=0;
            return;
        }
        close(fd);
    }
}
