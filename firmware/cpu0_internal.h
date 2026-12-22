#ifndef ADC7470_CPU0_INTERNAL_H
#define ADC7470_CPU0_INTERNAL_H
#include "cpu0.h"
#include "afe_inl.h"
#include "cpu0_ntp.h"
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
    ram_program draft;
    afl2_inl inl_trial; // owner of this SCPI session only, never persisted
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
// CPU1 writes ordinary C1_READ points. CPU0 owns the estimates and publishes
// the diagnostic only after every range has completed and released its source.
enum { ZERO_KEPT=10 };
typedef struct {
    c1_point points[CAL_ZERO_MAX+1];
    unsigned skip;
    double old,all,tail,sd;
} zero_range;
typedef struct {
    unsigned running,valid,rear,hz,base,count,index,checked,used;
    enum afl2_mode mode;
    uint64_t bank,generation;
    zero_range range[7];
    unsigned full,kept;
    cal_zero_input input;
} zero_cycle;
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
    zero_cycle cycle;
    unsigned dry_cal,diag_ready;
    unsigned recording,series_valid;
    cfg_store storage,acal_store;
    lan_profile lan;
    cal_bank restored,active_cal;
    cal_bank inl_other,inl_base;
    double inl_origin[2]; // BYPASS references at the last successful enable
    double inl_off[5]; // sum increments for diagnostics, current OHM generation
    unsigned switching_inl;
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
    // Only CPU0 owns this snapshot and the chronological result ring.
    c1_request acquired;
    unsigned acquired_hz,acquired_boot,acquired_inl;
    uint64_t acquired_dc,acquired_ohm,acquired_zero;
    atomic_uint preview;
    unsigned streaming,stopping,window,run_id;
    uint64_t total;
    fp_stats stats;
    c1_point history[C1_LIMIT];
    ntp_client ntp;
    char ntp_default[128];
    utc_tag utc[C1_LIMIT];
} server;

// i is zero-based in the visible window, oldest first, even after STOP.
static inline const c1_point *cpu0_result(const server *s,unsigned i)
{
    if (s->window && s->total>s->window) i=(unsigned)((s->total%s->window+i)%s->window);
    return &s->history[i];
}
static inline const utc_tag *cpu0_utc(const server *s,const c1_point *p)
{
    return &s->utc[p-s->history];
}
static inline const c1_point *cpu0_latest(const server *s)
{
    return &s->history[(s->total-1)%(s->window?s->window:C1_LIMIT)];
}
static inline int uncalibrated(const server *s)
{
    const boot_config *p=&s->app->cfg;
    if (s->phase==ONLINE && afl2_inl_active(&s->active_cal.factors.inl) &&
        !s->active_cal.zero_generation[s->config.rear]) return 1;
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
int s9_inl_save(server *,c1_slot *);
met_context external_context(server *);
int panel_zero_decide(server *,int);
int panel_acal(server *,client *,unsigned,double);
int panel_inl(server *,client *,const char *);
int panel_zero_series(server *,client *,unsigned,unsigned);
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
