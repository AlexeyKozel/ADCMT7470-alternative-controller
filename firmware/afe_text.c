#include "afe_text.h"
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

_Static_assert(FLT_RADIX == 2 && DBL_MANT_DIG == 53 && DBL_MAX_EXP == 1024,
               "binary64 required");

size_t afl2_text_value(char *out, size_t capacity, double value)
{
    char field[32];
    if (!out || !isfinite(value)) return 0;
    int n = snprintf(field, sizeof field, "%+.*E", DBL_DECIMAL_DIG-1, value);
    if (n < 3 || (size_t)n >= sizeof field || (size_t)n >= capacity || field[2] != '.')
        return 0;
    memcpy(out, field, (size_t)n+1);
    return (size_t)n;
}
