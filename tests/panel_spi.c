#include "panel_spi.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static fp_link ps, panel;
static fp_view view;
static fp_event key;
static uint8_t a[FP_SIZE], b[FP_SIZE];
static uint64_t now;
#define MS UINT64_C(1000000)

static int cycle(unsigned loss)
{
    now+=10*MS;
    fp_send(&ps,now,&view,a);
    fp_send(&panel,now,NULL,b);
    if (!(loss&1)) fp_receive(&panel,now,a,sizeof a,NULL,NULL);
    return loss&2 ? FP_BAD : fp_receive(&ps,now,b,sizeof b,&view,&key);
}

static void sync_link(void)
{
    for (unsigned i=0;i<5;i++) assert(cycle(0)!=FP_KEY);
    assert(ps.online && panel.online && panel.screen.revision==view.revision);
    fp_scan(&panel,now,0);
}

static void press(unsigned code)
{
    fp_scan(&panel,now,panel.held|(1u<<(code-1)));
}

static void absent(void)
{
    fp_stats stats;
    fp_begin(&stats,11,7,FP_DCV,3);
    fp_init(&ps,FP_PS,1000);
    unsigned sent=0, published=0;
    for (unsigned i=0;i<1000;i++) {
        now=i*MS;
        assert(fp_sample(&stats,now,i==22?9999:i));
        if (fp_publish(&stats,now,&view)) {
            if (++published==2) assert(view.high==9999 && view.last==67);
        }
        if (fp_due(&ps,now,true,true)) {
            ++sent;
            fp_send(&ps,now,&view,a);
            memset(b,i?255:0,sizeof b);
            assert(fp_receive(&ps,now,b,sizeof b,&view,&key)==FP_BAD);
        }
    }
    assert(sent==4 && published==15 && !ps.online);
    now+=100*MS;
    assert(fp_publish(&stats,now,&view));
    assert(view.n==1000 && view.last==999 && view.max==9999 && view.min==0);
    assert(fabs(view.mean-509.477)<1e-10);
    double sum=0;
    for (int i=0;i<1000;i++) {
        double d=(i==22?9999:i)-509.477;
        sum+=d*d;
    }
    assert(fabs(view.sd-sqrt(sum/999))<1e-10);
    assert(!fp_sample(&stats,now,NAN));
    puts("absent: 1000 samples, statistics and 15 updates, 4 probes OK");
}

int main(void)
{
    absent();
    fp_init(&panel,FP_PANEL,2000);
    fp_send(&panel,now,NULL,b);
    assert(!memcmp(b+156,"\x8e\xbe\x85\x84",4)); /* independent zlib vector */
    press(FP_TRIGGER);
    assert(!panel.count);
    for (unsigned i=0;i<1200;i++) {
        now+=MS;
        if (!fp_due(&ps,now,false,false)) continue;
        fp_send(&ps,now,&view,a);
        fp_send(&panel,now,NULL,b);
        fp_receive(&panel,now,a,sizeof a,NULL,NULL);
        fp_receive(&ps,now,b,sizeof b,&view,&key);
    }
    assert(panel.online && ps.online && panel.screen.n==1000);
    sync_link();
    assert(panel.screen.mean==view.mean && panel.screen.ns==view.ns);
    view.adc_active=true;
    assert(!fp_due(&ps,now+4*MS,false,true));
    assert(fp_due(&ps,now+5*MS,false,true));
    cycle(0);
    assert(a[144]==1 && panel.screen.adc_active && panel.screen.n==view.n);
    view.adc_active=false;
    assert(fp_due(&ps,now+5*MS,false,true));
    cycle(0);
    assert(!a[144] && !panel.screen.adc_active && panel.screen.n==view.n);
    for (unsigned k=FP_DCV_KEY;k<=FP_LAST;k++) {
        press(k);
        assert(cycle(0)==FP_KEY && key.code==k);
        cycle(0);
        fp_scan(&panel,now,0);
        assert(cycle(0)==FP_KEY && key.code==(k|FP_RELEASE));
        cycle(0);
    }
    press(FP_MENU);
    press(FP_TRIGGER);
    assert(cycle(2)==FP_BAD);
    assert(cycle(0)==FP_KEY && key.code==FP_MENU);
    assert(cycle(1)==FP_OK); /* ACK lost */
    assert(cycle(0)!=FP_KEY);
    assert(cycle(0)==FP_KEY && key.code==FP_TRIGGER);
    assert(fp_receive(&ps,now,b,sizeof b,&view,&key)==FP_BAD);
    cycle(0);
    assert(!panel.count);
    fp_scan(&panel,now,0);
    assert(cycle(0)==FP_KEY && key.code==(FP_MENU|FP_RELEASE));
    cycle(0);
    assert(cycle(0)==FP_KEY && key.code==(FP_TRIGGER|FP_RELEASE));
    cycle(0);
    assert(!ps.held);
    press(FP_UP);
    view.revision++;
    assert(cycle(0)==FP_REJECT);
    cycle(0);
    view.flags|=FP_LOCKED;
    fp_scan(&panel,now,0);
    press(FP_TRIGGER);
    assert(cycle(0)==FP_REJECT);
    cycle(0);
    press(FP_LOCAL);
    assert(cycle(0)==FP_KEY && key.code==FP_LOCAL);
    cycle(0);
    view.flags=FP_FAULT;
    view.adc_active=true;
    cycle(0);
    assert(panel.screen.flags==FP_FAULT && !panel.screen.n && !panel.screen.adc_active);
    view.adc_active=false;
    view.flags=FP_VALID;
    cycle(0);
    fp_send(&ps,now,&view,a);
    for (unsigned i=0;i<FP_SIZE;i++) {
        a[i]^=1;
        assert(fp_receive(&panel,now,a,sizeof a,NULL,NULL)==FP_BAD);
        a[i]^=1;
    }
    assert(fp_receive(&panel,now,a,42,NULL,NULL)==FP_BAD);
    assert(fp_receive(&panel,now,a,sizeof a,NULL,NULL)==FP_OK);
    puts("full duplex, lost ACK, duplicates, lock, fault, CRC and truncation OK");

    fp_scan(&panel,now,0);
    for (int i=0;i<4;i++) cycle(0);
    press(FP_TRIGGER);
    assert(panel.count==1);
    fp_init(&ps,FP_PS,3000);
    view.revision=1;
    view.flags=FP_BUSY;
    view.adc_active=true;
    assert(cycle(0)!=FP_KEY && !panel.screen.n && !panel.count);
    for (unsigned i=0;i<5;i++) {
        press(FP_TRIGGER);
        assert(cycle(0)!=FP_KEY && !panel.count);
    }
    fp_scan(&panel,now,0);
    press(FP_TRIGGER);
    assert(cycle(0)==FP_KEY && key.code==FP_TRIGGER);
    assert(!panel.screen.n && panel.screen.flags==FP_BUSY);
    assert(panel.screen.adc_active);
    view.adc_active=false;
    fp_init(&panel,FP_PANEL,4000);
    sync_link();
    assert(!ps.held);
    for (unsigned i=0;i<FP_KEYS;i++) fp_scan(&panel,now,(i+1)%2);
    assert(panel.count==FP_KEYS);
    press(FP_UP);
    assert(!panel.count && !panel.online);
    sync_link();
    for (unsigned loss=1;loss<=3;loss++) {
        view.flags=FP_VALID;
        view.adc_active=true;
        sync_link();
        assert(panel.screen.n==1000 && panel.screen.adc_active);
        for (int j=0;j<55;j++) cycle(loss);
        assert(!panel.online && !panel.screen.n && !ps.online && !panel.screen.adc_active);
        view.adc_active=false;
        sync_link();
        assert(!panel.screen.adc_active);
    }
    puts("restart PS, restart STM32, overflow, one-way and total loss OK");
}
