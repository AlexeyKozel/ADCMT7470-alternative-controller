#ifndef ADC7470_SETTINGS_H
#define ADC7470_SETTINGS_H
#include <stdint.h>
enum { CFG_V1_FIELDS=27, CFG_FIELDS=33, CFG_LAN_FIELDS=40, CFG_WEB_FIELDS=46, CFG_NET_BLOCKS=8, CFG_BLOCKS=32, CFG_PAGE=2048, CFG_BLOCK=131072 };
enum { CFG_ACAL_FIELDS=60 };
typedef struct {
    uint64_t value[CFG_ACAL_FIELDS];
} cfg_values;
typedef struct {
    int fd,emulated,slot,failed;
    unsigned serial,damaged,first,blocks;
    uint64_t generation;
    cfg_values saved;
} cfg_store;
// A non-null path selects an existing regular file in host tests only.
int cfg_open(cfg_store *,unsigned,const char *,const cfg_values *);
int cfg_scan_acal(cfg_store *,unsigned,const char *);
int cfg_open_acal(cfg_store *,unsigned,const char *,const cfg_values *);
int cfg_open_net(cfg_store *,const char *,const cfg_values *);
int cfg_write(cfg_store *,const cfg_values *);
#endif
