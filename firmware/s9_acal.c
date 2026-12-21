#include "cpu0_internal.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

// The storage adapter keeps complete internal banks. External references,
// transfer and terminal zeros come from the external snapshot or original profile.
static const unsigned ids[]={2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,21,22};
_Static_assert(sizeof(cal_relative)==(CFG_ACAL_FIELDS-CFG_FIELDS)*8,"ACAL suffix");

static cfg_values pack(const cal_bank *b)
{
    cfg_values v={{b->generation,b->dc,b->ohm}};
    memcpy(v.value+3,b->factors.cid,2*sizeof(double));
    for (unsigned j=0;j<17;j++) memcpy(v.value+5+j,&b->factors.cid[ids[j]],8);
    for (unsigned j=0;j<4;j++) v.value[22+j]=b->off[j/2][j%2].sum;
    v.value[26]=0x53414331;
    if (b->off[2][0].samples) {
        v.value[26]++;
        for (unsigned j=0;j<6;j++) v.value[27+j]=b->off[2+j/2][j%2].sum;
    }
    memcpy(v.value+CFG_FIELDS,&b->relative,sizeof b->relative);
    return v;
}

static int unpack(const cfg_values *v,cal_bank *b)
{
    if ((v->value[26]!=0x53414331 && v->value[26]!=0x53414332) || memcmp(v->value+3,b->factors.cid,16) ||
        !v->value[1] || !v->value[2] || v->value[0]==UINT64_MAX ||
        v->value[1]>v->value[0] || v->value[2]>v->value[0] ||
        (v->value[1]!=v->value[0] && v->value[2]!=v->value[0])) return 0;
    for (unsigned j=0;j<6;j++) {
        uint64_t sum=v->value[27+j];
        if (sum>8*UINT64_C(0x7fffffff)) return 0;
        b->off[2+j/2][j%2]=v->value[26]==0x53414332 ?
            (afl2_slot){sum,8,AFL2_HALF_EXACT} : (afl2_slot){0};
    }
    b->generation=v->value[0]; b->dc=v->value[1]; b->ohm=v->value[2];
    memcpy(&b->relative,v->value+CFG_FIELDS,sizeof b->relative);
    for (unsigned j=0;j<17;j++) {
        unsigned id=ids[j];
        double d;
        memcpy(&d,v->value+5+j,8);
        if (!isfinite(d) || (id<=16 && !d)) return 0;
        b->factors.cid[id]=d;
        b->factors.present|=UINT64_C(1)<<id;
    }
    for (unsigned j=0;j<4;j++) {
        if (v->value[22+j]>8*UINT64_C(0x7fffffff)) return 0;
        b->off[j/2][j%2]=(afl2_slot){v->value[22+j],8,AFL2_HALF_EXACT};
    }
    return 1;
}

met_context external_context(server *s)
{
    boot_config *p=&s->app->cfg;
    return (met_context){p->serial,s->boot_id,s->active_cal.external,s->active_cal.generation,
                         {p->vref,p->ohm_ref},getenv("S9_TEST_MET"),s->app->core<0};
}

int s9_acal_open(server *s)
{
    boot_config *p=&s->app->cfg;
    const char *path=s->app->core<0 ? getenv("S9_TEST_ACAL") : NULL;
    s->acal_store.fd=-1;
    if (s->app->core<0 && !path) return !p->initial_setup;
    cal_bank seed={.generation=1,.external=1,.factors={.present=3,.cid={p->vref,p->ohm_ref}}};
    if (p->initial_setup) {
        if (!cfg_scan_acal(&s->acal_store,p->serial,path)) return 0;
    } else {
        return 0;
    }
    met_context ctx=external_context(s);
    if (!ctx.host || ctx.test_dir) {
        cal_bank snapshot;
        unsigned calibrated;
        if (!met_restore(&ctx,&snapshot,&calibrated)) return 0;
        p->calibrated_mask=calibrated;
        if (snapshot.generation) {
            if (!snapshot.dc || !snapshot.ohm) return 0;
            for (unsigned side=0;side<2;side++) {
                if (!p->initial_setup && snapshot.zero_generation[side]<=1 &&
                    memcmp(snapshot.zero[side],p->zero[side],sizeof p->zero[side])) return 0;
                if (snapshot.zero_generation[side]>snapshot.generation) return 0;
            }
            memcpy(p->zero,snapshot.zero,sizeof p->zero);
            p->has_zeros=snapshot.zero_generation[0] && snapshot.zero_generation[1];
            seed=snapshot;
            p->vref=seed.factors.cid[0];
            p->ohm_ref=seed.factors.cid[1];
        }
    }
    // A later internal ACAL overlays only its own fields, bound to this pair of references.
    if (s->acal_store.generation && (seed.external==1 || s->acal_store.saved.value[0]>seed.generation) &&
        !unpack(&s->acal_store.saved,&seed)) return 0;
    if (!seed.dc) return p->initial_setup; // No working bank. Wait for explicit full ACAL.
    if (!cal_relative_import(&seed)) return 0;
    s->restored=seed;
    p->restored=&s->restored;
    s->dc=seed.dc; s->ohm=seed.ohm;
    return 1;
}

int s9_acal_save(server *s,c1_slot *slot)
{
    if (!cal_relative_valid(&slot->candidate)) return 0;
    cfg_values v=pack(&slot->candidate);
    cal_bank check=slot->candidate;
    if (!unpack(&v,&check) || !cfg_write(&s->acal_store,&v)) return 0;
    slot->readback=slot->candidate;
    if (!unpack(&s->acal_store.saved,&slot->readback)) return 0;
    slot->verified=CAL_S9_ACAL|CAL_BOUND;
    return 1;
}
