#ifndef ADC7470_CPU1_LINUX_H
#define ADC7470_CPU1_LINUX_H
#include "cpu1_boot.h"

// Nonblocking eventfds for CPU0 -> CPU1 and CPU1 -> CPU0.
// IRQ fd is supplied by the adapter. consume masks/acknowledges the notification,
// rearm must check the actual device level before unmasking.
typedef struct {
    int command,reply,irq,stop,core;
    int (*consume)(void *);
    int (*rearm)(void *);
    atomic_uint_fast64_t *progress;
} c1_linux;
// Returns 1 at READY. Continue with cpu1_run on the same thread.
int cpu1_boot_run(cpu1_boot *,cpu1 *,c1_shared *,c1_hal,boot_config,const c1_linux *);
int cpu1_run(cpu1 *,const c1_linux *);
int cpu1_notify(int fd);
#endif
