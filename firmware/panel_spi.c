#include "panel_spi.h"
#include <string.h>
#include <math.h>
#include <float.h>

_Static_assert(sizeof(double)==8 && DBL_MANT_DIG==53 && DBL_MAX_EXP==1024, "binary64");
#define MS UINT64_C(1000000)

void fp_begin(fp_stats *s, uint64_t series, uint32_t rev, uint32_t mode, uint32_t range)
{
    *s=(fp_stats){.view={.series=series,.revision=rev,.mode=mode,.range=range}};
}

bool fp_sample(fp_stats *s, uint64_t ns, double v)
{
    fp_view *p=&s->view;
    if (!isfinite(v) || (p->n && ns<p->ns) || p->n==UINT64_MAX) return false;
    if (!p->n || v<p->min) p->min=v;
    if (!p->n || v>p->max) p->max=v;
    if (!p->samples || v<p->low) p->low=v;
    if (!p->samples || v>p->high) p->high=v;
    p->samples++;
    double d=v-p->mean;
    p->mean+=d/++p->n;
    s->m2+=d*(v-p->mean);
    p->ns=ns;
    p->last=v;
    return true;
}

bool fp_summary(const fp_stats *s, fp_view *out)
{
    if (!s->view.n) return false;
    *out=s->view;
    out->flags|=FP_VALID;
    out->sd=out->n>1?sqrt(s->m2/(out->n-1)):0;
    return true;
}

bool fp_publish(fp_stats *s, uint64_t now, fp_view *out)
{
    if (!s->view.samples || now<s->deadline || now<s->view.ns || !fp_summary(s,out)) return false;
    s->view.samples=0;
    s->deadline=now+66666667;
    return true;
}

static void put(uint8_t *b, uint64_t v, unsigned n)
{
    while (n--) { *b++=(uint8_t)v; v>>=8; }
}
static uint64_t get(const uint8_t *b, unsigned n)
{
    uint64_t v=0;
    while (n) v=(v<<8)|b[--n];
    return v;
}
static uint32_t crc(const uint8_t *b)
{
    uint32_t v=UINT32_MAX;
    for (unsigned i=0;i<FP_SIZE-4;i++) {
        v^=b[i];
        for (unsigned k=0;k<8;k++) v=(v>>1)^((v&1)?0xedb88320u:0);
    }
    return ~v;
}

void fp_init(fp_link *l, unsigned role, uint64_t epoch)
{
    *l=(fp_link){.role=role,.local=epoch};
}

static void reconnect(fp_link *l)
{
    fp_init(l,l->role,l->local==UINT64_MAX?1:l->local+1);
}

void fp_tick(fp_link *l, uint64_t now)
{
    if (l->peer && now-l->progress>=500*MS) reconnect(l);
}

bool fp_due(fp_link *l, uint64_t now, bool irq, bool changed)
{
    fp_tick(l,now);
    if (l->role!=FP_PS || now<l->next_poll) return false;
    return !l->online || irq || changed || now-l->next_poll>=95*MS;
}

void fp_scan(fp_link *l, uint64_t now, uint32_t keys)
{
    fp_tick(l,now);
    if (l->role!=FP_PANEL || !l->online) return;
    if (!l->armed) {
        l->armed=keys==0;
        return;
    }
    for (unsigned i=1;i<=FP_LAST;i++) {
        uint32_t bit=1u<<(i-1);
        if (!((keys^l->held)&bit)) continue;
        if (l->count==FP_KEYS) {
            reconnect(l);
            return;
        }
        l->fifo[(l->head+l->count++)%FP_KEYS]=(fp_event){
            l->screen.revision,i|((keys&bit)?0:FP_RELEASE)};
    }
    l->held=keys;
}

static void write_view(uint8_t *b, const fp_view *v)
{
    put(b+36,v->revision,4);
    put(b+40,v->flags,4);
    put(b+44,v->mode,4);
    put(b+48,v->range,4);
    put(b+52,v->status,4);
    put(b+56,v->series,8);
    b[144]=v->adc_active && !(v->flags&FP_FAULT);
    if (!(v->flags&FP_VALID)) return;
    put(b+64,v->n,8);
    put(b+72,v->ns,8);
    put(b+80,v->samples,8);
    double fields[]={v->last,v->min,v->max,v->mean,v->sd,v->low,v->high};
    for (unsigned i=0;i<7;i++) {
        uint64_t bits;
        memcpy(&bits,fields+i,8);
        put(b+88+8*i,bits,8);
    }
}

static bool read_view(const uint8_t *b, fp_view *v)
{
    *v=(fp_view){.revision=get(b+36,4),.flags=get(b+40,4),.mode=get(b+44,4),
        .range=get(b+48,4),.status=get(b+52,4),.series=get(b+56,8),
        .n=get(b+64,8),.ns=get(b+72,8),.samples=get(b+80,8)};
    if (!v->revision || v->flags>255 || v->mode>FP_VREF || b[144]>1) return false;
    v->adc_active=b[144]!=0 && !(v->flags&FP_FAULT);
    if (!(v->flags&FP_VALID)) return !v->n && !v->samples;
    if (!v->mode || !v->n || !v->samples || v->samples>v->n ||
        (v->flags&(FP_OVERLOAD|FP_FAULT))) return false;
    double *fields[]={&v->last,&v->min,&v->max,&v->mean,&v->sd,&v->low,&v->high};
    for (unsigned i=0;i<7;i++) {
        uint64_t bits=get(b+88+8*i,8);
        memcpy(fields[i],&bits,8);
        if (!isfinite(*fields[i])) return false;
    }
    return v->min<=v->low && v->low<=v->last && v->last<=v->high &&
           v->high<=v->max && v->sd>=0;
}

void fp_send(fp_link *l, uint64_t now, const fp_view *ps, uint8_t *b)
{
    fp_tick(l,now);
    if (l->tx==UINT32_MAX || l->ack==UINT32_MAX) reconnect(l);
    memset(b,0,FP_SIZE);
    memcpy(b,"747P",4);
    b[4]=1;
    b[5]=l->role;
    put(b+8,l->local,8);
    put(b+16,l->peer,8);
    put(b+24,++l->tx,4);
    put(b+28,l->rx,4);
    if (l->role==FP_PS) {
        if (l->key_revision!=ps->revision) {
            l->held=0;
            l->key_revision=ps->revision;
        }
        l->next_poll=now+(l->online?5:250)*MS;
        put(b+32,l->ack,4);
        write_view(b,ps);
    } else if (l->online && l->count) {
        put(b+32,l->ack+1,4);
        put(b+36,l->fifo[l->head].revision,4);
        put(b+40,l->fifo[l->head].code,4);
    }
    put(b+156,crc(b),4);
}

int fp_receive(fp_link *l, uint64_t now, const uint8_t *b, size_t length,
               const fp_view *ps, fp_event *event)
{
    fp_tick(l,now);
    if (length!=FP_SIZE || !b || memcmp(b,"747P",4) || b[4]!=1 ||
        b[5]!=3-l->role || b[6] || b[7] || get(b+156,4)!=crc(b)) return FP_BAD;
    uint64_t peer=get(b+8,8), target=get(b+16,8);
    uint32_t seq=get(b+24,4), echo=get(b+28,4), id=get(b+32,4);
    fp_view view={0};
    if (!peer || !seq || (l->role==FP_PANEL && !read_view(b,&view))) return FP_BAD;
    if (l->peer!=peer) {
        if (l->peer && l->role==FP_PS) reconnect(l);
        l->peer=peer;
        l->progress=now;
        l->online=false;
        l->armed=false;
        l->held=0;
        l->rx=l->echo=l->ack=l->head=l->count=0;
        l->screen=(fp_view){0};
    }
    if (seq<=l->rx) return FP_BAD;
    l->rx=seq;
    if (target!=l->local || !echo || echo>l->tx || echo<=l->echo) return FP_SYNC;
    if (!l->online && l->role==FP_PS) l->next_poll=now+5*MS;
    l->echo=echo;
    l->progress=now;
    l->online=true;
    if (l->role==FP_PANEL) {
        if (l->screen.revision!=view.revision) {
            l->armed=false;
            l->held=0;
        }
        l->screen=view;
        if (l->count && id==l->ack+1) {
            l->ack=id;
            l->head=(l->head+1)%FP_KEYS;
            l->count--;
        }
        return FP_OK;
    }
    if (!id || id==l->ack) return FP_OK;
    if (id!=l->ack+1) return FP_BAD;
    l->ack=id;
    unsigned code=get(b+40,4), k=code&~FP_RELEASE;
    if (!k || k>FP_LAST || get(b+36,4)!=ps->revision) return FP_REJECT;
    uint32_t bit=1u<<(k-1);
    if (code&FP_RELEASE) {
        if (!(l->held&bit)) return FP_REJECT;
        l->held&=~bit;
    } else {
        if ((l->held&bit) || ((ps->flags&FP_LOCKED) && k!=FP_LOCAL)) return FP_REJECT;
        l->held|=bit;
    }
    *event=(fp_event){ps->revision,code};
    return FP_KEY;
}
