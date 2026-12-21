#ifndef ADC7470_CPU0_INTERNAL_H
#define ADC7470_CPU0_INTERNAL_H
#include "cpu0.h"
#include "settings.h"
#include "metrology.h"
#include "lan_profile.h"
#include "panel_spi.h"
#include <stddef.h>
#include <pthread.h>

enum { CLIENTS=8, LINE=4096, OUTPUT=300000 };
enum phase { STARTING, ONLINE, POST_FAILED, PLATFORM_FAILED, WORKER_FAILED };
enum wait_for { NONE, BARRIER, OPC_QUERY, DATA };
typedef struct { unsigned cond,event,enable,ptr,ntr; } status_group;
typedef struct {
    unsigned framed,shared;
    int fd, errors[32];
    unsigned nerr,esr,ese,sre,binary,swap,opc,units;
    status_group oper,ques;
    char input[LINE+2],tail[LINE+1],path[128],queued[LINE+2];
    unsigned in,discard,queued_len;
    enum wait_for wait;
    size_t size,sent;
    unsigned char output[OUTPUT];
} client;
typedef struct {
    cpu0_app *app;
    atomic_int published;
    atomic_uint_fast64_t progress;
    enum phase phase;
    pthread_t worker_thread;
    unsigned joinable,restarts;
    char first_fault[1024],last_fault[1024];
    char report[290000];
    c1_monitor monitor;
    adc_series series;
    c1_cal_diag cal_diag;
    unsigned dry_cal,diag_ready;
    unsigned recording,series_valid;
    cfg_store storage,acal_store;
    lan_profile lan;
    cal_bank restored,active_cal;
    uint64_t dc,ohm;
    unsigned acal,cal_error,committing;
    char external_request[321];
    uint64_t zero_review_until;
    atomic_uint probes;
    unsigned boot_id;
    unsigned shared_count,ren,remote,llo;
    client clients[CLIENTS], *lock,*owner,*delivery;
    unsigned active,draining,request,ready_count,capacity,overload,reading_mode;
    unsigned reading_ref;
    unsigned mains,plc[3],seconds[3],ocomp[3],by_resolution[3];
    double digits[3]; // zero selects direct timing or absolute resolution
    afl2_request profiles[3];
    c1_request config;
    c1_point points[C1_LIMIT];
    double ready[C1_LIMIT];
    atomic_uint preview;
    unsigned streaming,stopping,window,run_id;
    uint64_t total;
    fp_stats stats;
    double history[C1_LIMIT];
    c1_point latest;
} server;
static inline int uncalibrated(const server *s)
{
    const boot_config *p=&s->app->cfg;
    return p->initial_setup && (!s->dc || !s->ohm || !p->has_zeros ||
                                (p->nominal_mask & ~p->calibrated_mask));
}
static inline int measurement_blocked(const server *s)
{
    return s->app->cfg.initial_setup && (!s->dc || !s->ohm);
}
static inline const char *reference_status(const boot_config *p,unsigned bit)
{
    return p->calibrated_mask&bit ? "CALIBRATED" : p->nominal_mask&bit ? "NOMINAL" : "ASSIGNED";
}
bool cpu0_summary(const server *,fp_view *);
int s9_acal_open(server *);
int s9_acal_save(server *,c1_slot *);
met_context external_context(server *);
int panel_zero_decide(server *,int);
int panel_acal(server *,client *,unsigned,double);
int az_edit(server *,client *,const char *,char [64]);
void cpu0_defaults(server *);
void cpu0_restore(server *);
void cpu0_connect(server *,client *,int fd);
void cpu0_keepalive(int fd);
int visa_sessions(server *,char *,size_t);
void cpu0_release(server *,client *);
void cpu0_disconnect(server *,client *);
void cpu0_input(server *,client *,const unsigned char *,size_t);
void cpu0_update(server *);
int cpu0_restart(server *);
enum { WEB_PEERS=4 };
struct pollfd;
enum { VISA_PEERS=20, VISA_FDS=2*VISA_PEERS+5 };
int listen_on(const char *,unsigned);
void visa_open(const char *,int);
void visa_poll(server *,struct pollfd *);
void visa_step(server *,struct pollfd *);
void visa_close(server *);
enum { MD_HTTP, MD_LXI, MD_HISLIP, MD_RAW, MD_VXI, MD_SERVICES };
void visa_ports(unsigned [MD_SERVICES]);
void mdns_open(unsigned,int,unsigned,unsigned,lan_profile *);
void mdns_reset(void);
void mdns_poll(struct pollfd *);
void mdns_step(const struct pollfd *);
void mdns_close(void);
int mdns_host(const char *,unsigned);
int mdns_description(char *,size_t,int);
unsigned cpu0_stb(client *);
void cpu0_interrupted(server *,client *);
void cpu0_clear(server *,client *);
int cpu0_bus_trigger(server *,client *);
void web_poll(struct pollfd *);
void web_step(server *,struct pollfd *);
void web_close(void);
int panel_command(server *,client *,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned);
void panel_levels(server *,client *);
int panel_diag(server *,client *,const char *);
#endif
