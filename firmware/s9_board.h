#ifndef ADC7470_S9_BOARD_H
#define ADC7470_S9_BOARD_H
#include "cpu1_gp0.h"

enum s9_stage { S9_IDLE, S9_OFF, S9_RESET, S9_CLEAR, S9_STATUS, S9_FRONT, S9_STOP, S9_FAILED };
typedef struct {
    c1_gp0 *gp;
    c1_hal hal;
    cal_shadow seen;
    unsigned pulse, second, status, linked, submitted, bad, confirmations, off_sent, recovered;
    unsigned discarded, late, index, events, last_word, epoch;
    enum s9_stage stage;
    unsigned failed_stage,failed_line;
    afl2_event last;
    afl2_snapshot snap;
    uint64_t reset_tick;
    afl2_service drain;
} s9_board;

int s9_bind(s9_board *,c1_gp0 *,c1_hal *,c1_linux *);
int s9_disable(s9_board *);
#endif
