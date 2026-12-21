#include "s9_report.h"
#include <inttypes.h>

void s9_report(FILE *out,const cpu1_boot *b,const s9_board *d)
{
    static const char *const stages[]={"OFF","INITIALIZE","ECHO","RATIO","LINES","ANALOG",
        "ACAL","RESTORE","DCV","READY","STOPPING","FAULT"};
    static const char *const errors[]={"OK","CONFIG","IO","TIMEOUT","NO_STDT","PROTOCOL",
        "WINDOW","CAL_ERROR","UNCONFIRMED","CANCELLED","MEASURE_ERROR"};
    static const char *const results[]={"NA","BLOCKED","PASS","FAIL"};
    static const char *const compare[]={"","<=",">=","inside","ratio","delta"};
    const cpu1 *x=b->worker;
    unsigned totals[4]={0};
    fprintf(out,"STARTUP stage=%s failed=%s reason=%s diag=%03u next_pc=%u ms=%"PRIu64" deadline=%"PRIu64"\n",
            stages[b->stage],b->error ? stages[b->failed_stage]:"NONE",errors[b->error],b->diag,b->pc,b->now,b->deadline);
    fprintf(out,"POST/RESTORE status=%08x fault=%08x levels=%08x drops=%u action=%08x report=%08x\n",
            b->status,b->fault,b->snapshot.levels,b->snapshot.drops,b->snapshot.action,b->snapshot.report);
    fprintf(out,"EVENT type_flags_seq=%08x data=%08x tick=%"PRIu64" query=%04x query_tick=%"PRIu64
            " events=%u STDT=%u ADDT=%u orphans=%u\n",b->last.type_flags_seq,b->last.data,
            b->last_tick,b->query,b->query_tick,b->events,b->replies,b->samples,b->orphans);
    if (b->error==BOOT_NO_STDT)
        fprintf(out,"STDT_TMO delta=%"PRIu64" ticks DESYNC=1 check AFE power and link\n",
                b->last_tick-b->query_tick);
    for (unsigned i=1;i<=78;i++) {
        const boot_check *c=&b->check[i];
        totals[c->result]++;
        fprintf(out,"DIAG %03u %s",i,results[c->result]);
        const struct post_case *r=cpu1_boot_case(i);
        if (c->start) fprintf(out," ticks=%"PRIu64"..%"PRIu64,c->start,c->end);
        if (c->result==POST_PASS || c->result==POST_FAIL) {
            if (i<=8 || i==16 || i==17) {
                fputs(i<=8 ? " ECHO":i==16 ? " ADTRG":" CMDT=4000",out);
                if (c->result==POST_PASS) fprintf(out," STDT=%04x",c->raw[0]);
                if (i==17) fprintf(out," reset_queries=%u",c->raw[1]);
            } else if (i<=15) fprintf(out," CMDT=%04x",0x3500|(1u<<(i-11)));
            else if (r && r->count) {
                fprintf(out," aperture=%ums route=",r->ms);
                for (unsigned j=0;j<r->count;j++) fprintf(out,"%s%04x",j?",":"",r->route[j]);
            } else if (r) fprintf(out," slots=(%u-%u)/(%u-%u)",r->ref[0],r->ref[2],r->ref[1],r->ref[3]);
        }
        if (c->mode) {
            fprintf(out," %s value=%.17g center=%.17g tol=%.17g",compare[c->mode],
                    c->value,c->center,c->tolerance);
            if (c->mode!=4) fprintf(out," raw=%08x",c->raw[0]);
            if (c->mode==5) fprintf(out,",%08x",c->raw[1]);
        }
        fputc('\n',out);
    }
    fprintf(out,"POST %s pass=%u fail=%u blocked=%u na=%u\n",b->post_ok?"PASS":"FAIL",
            totals[POST_PASS],totals[POST_FAIL],totals[POST_BLOCKED],totals[POST_NA]);
    if (b->config.has_zeros)
        fprintf(out,"%s zeros=38 DCV10 FRONT=%.17g REAR=%.17g\n",b->config.initial_setup?"Owner":"U17",
                b->config.zero[0][0][2],b->config.zero[1][0][2]);
    const c1_cal_row *bad=x && x->cal.error==CAL_WINDOW && b->trace.used ?
                          &b->trace.rows[b->trace.used-1] : NULL;
    if (b->config.restored && b->ram_ok)
        fprintf(out,"ACAL restored bank=%"PRIu64" dc=%"PRIu64" ohm=%"PRIu64"\n",
                x->bank.generation,x->bank.dc,x->bank.ohm);
    if (x) fprintf(out,"ACAL ram=%u records=%u samples=%"PRIu64" error=%u id=%u slot=%u repeat=%u worker=%u irq=%"PRIu64"\n",
            b->ram_ok,x->cal.completed,x->samples,x->cal.error,bad ? bad->id : x->cal.action.id,
            bad ? bad->slot : x->cal.action.slot,bad ? bad->repeat : x->cal.action.repeat,x->state,x->irq_count);
    fprintf(out,"GP0 err=%d events=%u checks=%u last_CMDT=%04x STDT=%04x terminal=%04x route=%04x source=%04x contacts=UNOBSERVED\n",
            d->gp->last_error,d->events,d->confirmations,d->last_word,d->status,
            d->seen.reg[8],d->seen.reg[10],d->seen.reg[12]);
    fprintf(out,"RECOVER state=%u discarded=%u late=%u submitted=%u off_sequence=%u restored=%u digital_off=%u status=%08x fault=%08x\n",
            d->stage,d->discarded,d->late,d->submitted,d->off_sent,d->recovered,b->off_confirmed,d->snap.status,d->snap.fault);
    s9_rows(out,b,b->trace.used);
    if (b->stage==BOOT_READY && b->config.initial_setup &&
        (!b->config.has_zeros || (b->config.nominal_mask & ~b->config.calibrated_mask)))
        fputs(b->config.has_zeros?"UNCALIBRATED nominal reference\n":"UNCALIBRATED no reading\n",out);
    else if (b->stage==BOOT_READY)
        fprintf(out,"READY FRONT DCV 10V AZ ON 10PLC %uHz V=%.17g bank=%"PRIu64" trigger_serial=%u\n",
                b->config.mains,b->reading.reading.value,b->reading.bank,b->reading.serial);
    else fputs("NOT_READY no reading\n",out);
}

void s9_rows(FILE *out,const cpu1_boot *b,unsigned rows)
{
    if (b->trace.prep_count) {
        fputs("ICAL PREP",out);
        for (unsigned j=0;j<b->trace.prep_count;j++) fprintf(out," %04x",b->trace.prep[j]);
        fputc('\n',out);
    }
    for (unsigned i=0;i<rows;i++) {
        const c1_cal_row *r=&b->trace.rows[i];
        fprintf(out,"ICAL n=%u cid=%u slot=%u rep=%u raw=%08x div=%u code=%.17g center=%.17g tol=%.17g"
                    " err=%u flags=%u trig=%"PRIu64" dt=%"PRIu64" wait=%u actual=%"PRIu64" min_step=%"PRIu64" regs=",
                i+1,r->id,r->slot,r->repeat,r->raw,r->domain,(double)r->raw/r->domain,
                r->center,r->tolerance,r->error,r->flags,r->trigger,r->done-r->trigger,
                r->settle,r->trigger-r->route_tick,r->min_interval);
        for (unsigned j=0;j<9;j++) fprintf(out,"%s%04x",j?",":"",r->reg[j]);
        fputs(" cmd=",out);
        for (unsigned j=0;j<r->count;j++) fprintf(out,"%s%04x",j?",":"",r->words[j]);
        fputc('\n',out);
    }
}
