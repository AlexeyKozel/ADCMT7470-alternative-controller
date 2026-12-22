#ifndef ADC7470_METROLOGY_H
#define ADC7470_METROLOGY_H
#include <stdint.h>
#include "afe_cal_fsm.h"
typedef struct {
    uint32_t serial, boot;
    uint64_t profile, bank;
    double ref[2];
    const char *test_dir;
    int host;
} met_context;
// CPU0 only. A NULL request reads the journal without programming NAND.
int met_request(const met_context *,const char *,char *,unsigned);
int met_begin(const met_context *,const char *,unsigned *,double *);
int met_commit(const met_context *,const char *,const cal_bank *,cal_bank *,const cal_scatter *);
int met_statistics(const met_context *,unsigned,char *,unsigned);
int met_restore(const met_context *,cal_bank *,unsigned *);
#endif
