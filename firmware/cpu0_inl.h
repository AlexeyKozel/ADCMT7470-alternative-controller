// The SCPI session table only replays completed buffers. The operator-only
// panel path below starts a full calibration before switching banks.
#ifndef ADC7470_CPU0_INL_H
#define ADC7470_CPU0_INL_H
#include "afe_inl.h"

enum { INL_TICKS=600000 };

static int inl_parse(afl2_inl *dest,const char *a)
{
    if (!strcmp(a,"OFF")) { *dest=(afl2_inl){0}; return 0; }
    afl2_inl t={0};
    for (unsigned i=0;;i++) {
        char *end;
        double v=strtod(a,&end);
        if (end==a || !isfinite(v) || (*end && *end!=',') ||
            strspn(a,"+-.0123456789Ee")!=(size_t)(end-a)) return -222;
        if (i==0) {
            if (v!=INL_TICKS) return -222;
        } else if (i==1) {
            if (v<1 || v>UINT32_MAX || (uint32_t)v!=v) return -222;
            t.source_generation=(uint32_t)v;
        } else if (t.count>=AFL2_INL_CAPACITY) return -222;
        else if (!(i&1)) t.point[t.count].x=v;
        else {
            if (fabs(v)>8192) return -222; // 100 uV nominal at the ADC
            t.point[t.count++].correction=v;
        }
        if (!*end) {
            if (i<5 || !(i&1)) return -222;
            break;
        }
        a=end+1;
    }
    double unused;
    if (!afl2_inl_phase_delta(&t,INL_TICKS,1228800000,&unused)) return -222;
    *dest=t;
    return 0;
}

int panel_inl(server *s,client *c,const char *body)
{
    if (s->phase!=ONLINE || busy(s) || s->delivery || !owner(s,c) || s->switching_inl ||
        !s->dc || !s->ohm || s->active_cal.factors.transfer.present) return -221;
    const cal_bank *old=&s->active_cal;
    char prefix[96];
    snprintf(prefix,sizeof prefix,"%u,%"PRIu64",ACAL,",s->boot_id,old->generation);
    if (strncmp(body,prefix,strlen(prefix))) return -221;
    afl2_inl table;
    if (inl_parse(&table,body+strlen(prefix))) return -222;
    if (table.count) {
        table.source_generation|=AFL2_INL_200MS;
        if (!afl2_inl_global_valid(&table)) return -222;
        // A temporary 50 Hz setting cannot qualify a 60 Hz boot configuration.
        if (old->factors.inl.count || s->mains!=50 || s->app->cfg.mains!=50 ||
            uncalibrated(s)) return -221;
        // Never adopt offsets or electrical CID25 from a different curve.
        // Reuse only the very same table with the same physical references.
        cal_bank *b=&s->inl_base;
        const cal_bank *alt=&s->inl_other;
        const afl2_inl *previous=&alt->factors.inl;
        if (previous->source_generation==table.source_generation && previous->count==table.count &&
            !memcmp(previous->point,table.point,table.count*sizeof *table.point) &&
            s->inl_origin[0]==old->factors.cid[0] && s->inl_origin[1]==old->factors.cid[1])
            *b=*alt;
        else {
            *b=(cal_bank){.external=old->external,.factors={.present=3,.inl=table}};
            memcpy(b->factors.cid,old->factors.cid,2*sizeof(double));
        }
    } else {
        if (!afl2_inl_active(&old->factors.inl) || !s->inl_other.generation ||
            s->inl_other.factors.inl.count) return -221;
        s->inl_base=s->inl_other;
    }
    s->inl_base.generation=old->generation;
    s->switching_inl=1;
    int rc=panel_acal(s,c,3,0);
    if (rc) s->switching_inl=0;
    return rc;
}

static int inl_adc(FILE *out,const server *s,const afl2_inl *t)
{
    const adc_series *d=&s->series;
    if (!s->series_valid || s->recording || !adc_internal_pair(d->selector) ||
        !d->rows || d->rows!=d->limit || d->rows>ADC_ROWS) return -230;
    fprintf(out,",\"selector\":%u,\"pairs\":[",d->selector);
    for (unsigned i=0;i<d->rows;i++) {
        double ds,dz;
        uint32_t signal=d->data[i][0].raw,zero=d->data[i][1].raw;
        if (!afl2_inl_phase_delta(t,INL_TICKS,signal,&ds) ||
            !afl2_inl_phase_delta(t,INL_TICKS,zero,&dz)) return -222;
        fprintf(out,"%s[%u,%u,%.17g,%.17g,%.17g]",i?",":"",signal,zero,ds,dz,
                (double)((int64_t)signal-zero)+(ds-dz));
    }
    fputc(']',out);
    return 0;
}

// Point raw.sum is P8 - signal, or P4 - P5. Ignore the three preparation
// conversions. In AZ OFF the recorded zero may come from a preceding block.
static int inl_point(const afl2_inl *t,const c1_point *p,unsigned paired,double *inc)
{
    unsigned n=p->raw.groups, count=paired ? 2*n : n;
    if (!n || n>10 || p->phases>AFL2_SEQ_MAX ||
        (p->phases!=count && p->phases!=count+3) || (!paired && !p->zero.gain)) return 0;
    int64_t sum=0;
    double correction=0;
    for (unsigned i=p->phases-count;i<p->phases;) {
        uint32_t a=p->adc[i++].code,b=paired ? p->adc[i++].code : p->zero.code[zero_index(p->zero.gain)];
        double da,db;
        if (!afl2_inl_phase_delta(t,INL_TICKS,a,&da) ||
            !afl2_inl_phase_delta(t,INL_TICKS,b,&db)) return 0;
        sum+=(int64_t)b-a;
        correction+=db-da;
    }
    if (sum!=p->raw.sum) return 0;
    *inc=correction;
    return 1;
}

static int inl_result(FILE *out,const server *s,const afl2_inl *t,const char *a)
{
    unsigned index;
    if (natural(a,C1_LIMIT,&index) || !index) return -222;
    if (index>s->ready_count || s->acquired_boot!=s->boot_id || s->acquired.ocomp) return -230;
    const c1_point *p=cpu0_result(s,index-1);
    const afl2_request *r=&s->acquired.measure;
    const cal_bank *bank=&s->active_cal;
    if (r->ticks_3mhz!=INL_TICKS || p->reading.outcome!=AFL2_ELIGIBLE ||
        p->bank!=bank->generation || r->groups!=p->raw.groups || p->on.groups) return -230;
    double inc;
    if (!inl_point(t,p,r->az || r->mode==AFL2_OHM4,&inc)) return -222;
    afl2_factors f=bank->factors;
    if (r->mode && !cal_ohm_view(bank,&f)) return -230;
    afl2_cal_row row={r->mode,p->index,0,1,0,INL_TICKS/1500000.,1,0};
    afl2_affine scale;
    if (!afl2_materialize(&f,&row,&scale)) return -230;
    double value=p->reading.value+(r->mode==AFL2_OHM4?inc:-inc)/r->groups*scale.gain;
    if (!isfinite(value)) return -222;
    fprintf(out,",\"series\":%u,\"index\":%u,\"bank\":%"PRIu64",\"sum\":%"PRId64
            ",\"delta\":%.17g,\"original\":%.17g,\"fixedBank\":%.17g",
            s->run_id,index,p->bank,p->raw.sum,inc,p->reading.value,value);
    return 0;
}

static int inl_zero(FILE *out,const server *s,const afl2_inl *t)
{
    const zero_cycle *z=&s->cycle;
    if (!s->diag_ready || !z->valid || z->running || z->hz!=50 || z->count>7 ||
        z->kept<2 || z->kept>CAL_ZERO_MAX) return -230;
    fprintf(out,",\"run\":%u,\"zero\":[",s->diag_ready);
    for (unsigned j=0;j<z->count;j++) {
        const zero_range *r=&z->range[j];
        double avg=0,ss=0;
        for (unsigned i=0;i<z->kept;i++) {
            const c1_point *p=&r->points[r->skip+i];
            double inc;
            if (p->raw.groups!=1 || !inl_point(t,p,1,&inc)) return -222;
            double v=(p->raw.sum+inc)*(z->mode==AFL2_OHM4?.5:-.5);
            double diff=v-avg;
            avg+=diff/(i+1);
            ss+=diff*(v-avg);
        }
        fprintf(out,"%s[%u,%.17g,%.17g,%.17g]",j?",":"",z->base+j,r->skip?r->tail:r->all,
                avg,sqrt(ss/(z->kept-1)));
    }
    fputc(']',out);
    return 0;
}

// Apply the same profile to each retained conversion in HYBRID K6. Monotonicity
// preserves the indices of both trimmed extrema. The old sums are checked first.
static int inl_hybrid(FILE *out,const server *s,const afl2_inl *t)
{
    const c1_cal_diag *d=&s->cal_diag;
    if (!s->diag_ready || s->cycle.valid || s->dry_cal || d->hybrid!=CAL_ZSZ ||
        !d->valid || d->error || d->completed!=CAL_HYB_STAGES ||
        d->trace.used!=cal_diag_rows(CAL_ZSZ)) return -230;
    cal_relative rel={.g10=d->comparison.view[0].g10,.g100=d->comparison.view[0].g100};
    cal_comparison view={.rref=d->comparison.rref};
    double refs[2]={0};
    for (unsigned j=0;j<d->completed;j++) {
        const cal_record *r=&d->log[j];
        unsigned id=r->id;
        if (id==22) continue; // thermometer
        unsigned ref=id==CAL_REF_BEGIN || id==CAL_REF_END;
        if (r->count!=(ref ? 2 : id==7 || id==16 ? 6 : 4)) return -230;
        double sums[6]={0};
        for (unsigned k=0;k<r->count;k++) {
            double inc=0,lo_delta=0,hi_delta=0;
            uint32_t lo=UINT32_MAX,hi=0;
            unsigned n=0;
            uint64_t total=0;
            for (unsigned i=0;i<d->trace.used;i++) {
                const c1_cal_row *a=&d->trace.rows[i];
                if (a->id!=id || a->slot!=k || (id==7 && k<2 && a->repeat<CAL_ZSZ_SKIP)) continue;
                double change;
                if (a->error || a->domain!=AFL2_HALF_EXACT ||
                    !afl2_inl_phase_delta(t,INL_TICKS,a->raw,&change)) return -222;
                if (a->raw<lo) { lo=a->raw; lo_delta=change; }
                if (a->raw>hi) { hi=a->raw; hi_delta=change; }
                total+=a->raw;
                inc+=change;
                n++;
            }
            if (n!=(ref ? 8u : 10u)) return -230;
            if (!ref) { total-=lo+(uint64_t)hi; inc-=lo_delta+hi_delta; }
            if (total!=r->slot[k].sum) return -230;
            sums[k]=total+inc;
        }
        if (ref) { refs[id-CAL_REF_BEGIN]=(sums[1]-sums[0])/16; continue; }
        double zero=sums[2]-sums[3];
        if (r->count==6) zero=(zero+(sums[4]-sums[5]))/2;
        double obs=((sums[0]-sums[1])-zero)/16;
        if (id==CAL_HYB_L) view.l=obs;
        else if (id==CAL_HYB_X) view.x=obs;
        else if (id>=7 && id<=16) rel.d[id-7]=obs;
        else return -230;
    }
    if (!cal_compare_observations(&rel,&view,&view)) return -230;
    memcpy(view.ref,refs,sizeof refs);
    fprintf(out,",\"run\":%u,\"bank\":%"PRIu64",\"d\":[",s->diag_ready,d->bank);
    for (unsigned i=0;i<10;i++) fprintf(out,"%s%.17g",i?",":"",rel.d[i]);
    fputc(']',out);
    hybrid_summary(out,&view);
    return 0;
}

static int inl_command(server *s,client *c,const char *k,const char *a)
{
    int table=!strcmp(k,"TABL?");
    if (!table && strcmp(k,"TABL") && strcmp(k,"DATA?")) return -113;
    if (!strcmp(k,"TABL")) return inl_parse(&c->inl_trial,a);
    const afl2_inl *t=&c->inl_trial;
    if (!table && (!t->count || s->phase!=ONLINE || busy(s) || !owner(s,c) ||
        afl2_inl_active(&s->active_cal.factors.inl))) return -221;
    char *buf=NULL;
    size_t size=0;
    FILE *f=open_memstream(&buf,&size);
    if (!f) return -225;
    fprintf(f,"{\"ticks\":%u,\"profile\":%"PRIu64",\"boot\":%u",t->count?INL_TICKS:0,t->source_generation,s->boot_id);
    int rc=0;
    if (table) {
        fputs(",\"knots\":[",f);
        for (unsigned i=0;i<t->count;i++)
            fprintf(f,"%s[%.17g,%.17g]",i?",":"",t->point[i].x,t->point[i].correction);
        fputc(']',f);
    } else if (!strcmp(a,"ADC")) rc=inl_adc(f,s,t);
    else if (!strcmp(a,"K6")) rc=inl_hybrid(f,s,t);
    else if (!strcmp(a,"ZERO")) rc=inl_zero(f,s,t);
    else rc=inl_result(f,s,t,a);
    fputc('}',f);
    int failed=ferror(f);
    if (fclose(f) || failed || !size) rc=-225;
    if (!rc && ((c->size && append(c,";",1)) || append(c,buf,size))) rc=-225;
    free(buf);
    return rc;
}
#endif
