#ifndef ADC7470_LAN_PROFILE_H
#define ADC7470_LAN_PROFILE_H
#include "settings.h"
#include <stddef.h>

typedef struct {
    char host[33],manual,ip[16],mask[16],gateway[16],dns[2][16];
} lan_config;
typedef struct {
    char mac[18];
    lan_config saved,next;
    unsigned char reserved[2],version,disabled;
    uint16_t host_id,service_id;
    char service[64];
    unsigned char pad[2],verifier[48];
    char ntp[128]; // empty: inherit image, OFF: explicitly disabled, else primary[,backup]
} lan_record;
typedef struct {
    cfg_store store;
    lan_record record;
    lan_config active;
    int trial,enabled;
} lan_profile;

void lan_open(lan_profile *,unsigned,int,const char *);
int lan_save_ntp(lan_profile *,const char *);
int lan_password(lan_profile *,const unsigned char [48]);
int lan_update(lan_profile *,unsigned,const char *);
int lan_discovery(lan_profile *,unsigned,const char *);
int lan_names(lan_profile *,unsigned,unsigned);
int lan_json(const lan_profile *,unsigned,char *,size_t);
int lan_parse(lan_config *,const char *);
#endif
