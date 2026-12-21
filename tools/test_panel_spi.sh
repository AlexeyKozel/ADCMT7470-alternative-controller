#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/panel
flags=(-std=c11 -O2 -Wall -Wextra -Werror -ffp-contract=off -Ifirmware)
gcc "${flags[@]}" -fsanitize=undefined,bounds firmware/panel_spi.c tests/panel_spi.c -lm -o build/panel/test
build/panel/test
cc=$HOME/7470_build/out_antminer_s9_x16/host/bin/arm-linux-gcc
if [[ -x $cc ]]; then
    "$cc" "${flags[@]}" -mcpu=cortex-a9 -mfpu=vfpv3-d16 -mfloat-abi=hard -c firmware/panel_spi.c -o build/panel/a9.o
    file build/panel/a9.o
fi
if command -v arm-none-eabi-gcc >/dev/null; then
    arm-none-eabi-gcc "${flags[@]}" -mcpu=cortex-m33 -mthumb -c firmware/panel_spi.c -o build/panel/m33.o
    file build/panel/m33.o
fi
