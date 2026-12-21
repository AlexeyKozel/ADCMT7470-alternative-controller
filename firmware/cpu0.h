#ifndef ADC7470_CPU0_H
#define ADC7470_CPU0_H
#include "s9_board.h"

// Single CPU0 network owner. Only CPU1 may perform AFE I/O.
typedef struct {
    cpu1 *worker;
    cpu1_boot *boot;
    c1_shared *shared;
    c1_linux *port;
    s9_board *board;
    c1_hal hal;
    boot_config cfg;
    int platform_error; // positive errno if GP0 was unavailable
    int stop;           // service eventfd, separate from CPU1 stop
    int core;           // 0 on S9, negative for host tests
} cpu0_app;

int cpu0_serve(cpu0_app *,const char *ipv4,unsigned port);
#endif
