#ifndef ADC7470_CPU1_GP0
#define ADC7470_CPU1_GP0
#include "cpu1_linux.h"
#include "../linux/afe/afe_gp0.h"

// Single writer on CPU1. CPU0 reads only atomically published observations.
typedef struct {
    atomic_uint_fast64_t consumed,tick;
    atomic_uint writes[5],analog_path; // completed CMDT 08..0C, last 0A
    atomic_uint action,frame_errors,route,revision,ioctl_inflight;
} c1_monitor;

typedef struct c1_gp0 {
    c1_monitor *monitor;
    int fd;
    unsigned use_dma; // opt in only with the S2MM device tree and matching PL
    struct afe_batch batch;
    unsigned prefix;
    int last_error;
    int first_error,cancel_error;
    unsigned first_op,cancel_ms;
    void *board;
    int (*transfer)(struct c1_gp0 *,unsigned long,void *);
    int (*confirm)(void *,const cal_shadow *);
    int (*recover)(void *,cal_shadow *);
    void (*events)(void *,const afl2_event *,unsigned);
    void (*observe)(void *,const afl2_log_record *,unsigned);
} c1_gp0;

// Caller owns fd, board context and lifetime. Bind before cpu1_open.
// Verify the executed event stream independently of GP0 write ACK.
int cpu1_gp0_bind(c1_gp0 *,c1_hal *,c1_linux *);
#endif
