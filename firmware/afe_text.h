#ifndef ADC7470_AFE_TEXT_H
#define ADC7470_AFE_TEXT_H

#include <stddef.h>

// Numeric field for GPIB/LAN/USB. Caller supplies a finite, valid reading.
// Returns length excluding NUL, or zero without changing the destination.
// Requires a C numeric locale. Display settings do not enter this interface.
size_t afl2_text_value(char *out, size_t capacity, double value);

#endif
