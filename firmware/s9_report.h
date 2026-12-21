#ifndef ADC7470_S9_REPORT_H
#define ADC7470_S9_REPORT_H
#include "s9_board.h"
#include <stdio.h>
void s9_report(FILE *,const cpu1_boot *,const s9_board *);
void s9_rows(FILE *,const cpu1_boot *,unsigned);
#endif
