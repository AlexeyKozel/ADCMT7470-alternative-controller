#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
python3 -B tools/cal_profiles.py
python3 -B tools/cpu1_post_table.py
out=build/cpu1
owner=0
if [[ ${1:-} == --owner-arm ]]; then
    [[ $# == 2 && -x "$2" ]]
    owner=1
    out=build/owner-cpu1
fi
mkdir -p "$out"
python3 -B -m tools.cpu0_headers > "$out/cpu0_headers.inc"
if (( owner )); then
    python3 -B tools/embed_panel.py --owner > "$out/panel.inc"
else
    python3 -B tools/embed_lxi.py > "$out/lxi_schema.inc"
    python3 -B tools/embed_panel.py > "$out/panel.inc"
fi
flags=(-I"$out" -std=c11 -O2 -Wall -Wextra -Werror -ffp-contract=off -pthread -Ifirmware)
src=(firmware/{cpu0_lan,cpu0_mdns,cpu0_ntp,cpu0_visa,cpu0_scpi,lan_profile,settings,metrology,s9_acal,cpu0_web,afe_text,s9_board,s9_report,cpu1,cpu1_boot,cpu1_linux,cpu1_gp0,ps_channel,afe_service,afe_trigger_log,afe_measure,afe_result,afe_cal,afe_cal_fsm}.c)
src+=(firmware/panel_spi.c)
build() {
    local target=$1 cc=$2
    shift 2
    local dir=$out/$target
    mkdir -p "$dir"
    "$cc" --version | head -1
    for f in "${src[@]}"; do
        "$cc" "${flags[@]}" "$@" -c "$f" -o "$dir/$(basename "$f" .c).o"
    done
    local objects=()
    for f in "${src[@]}"; do objects+=("$dir/$(basename "$f" .c).o"); done
    "$("$cc" -print-prog-name=ar)" rcs "$dir/libcpu1.a" "${objects[@]}"
    if (( owner )); then
        "$cc" "${flags[@]}" "$@" firmware/s9_main.c "$dir/libcpu1.a" -lm -o "$dir/s9-post"
        return
    fi
    "$cc" "${flags[@]}" "$@" tests/cpu1.c "$dir/libcpu1.a" -lm -o "$dir/test_cpu1"
    "$cc" "${flags[@]}" "$@" tests/p10_ladder.c "$dir/libcpu1.a" -lm -o "$dir/test_p10_ladder"
    "$cc" "${flags[@]}" "$@" tests/relative_ohm.c "$dir/libcpu1.a" -lm -o "$dir/test_relative_ohm"
    "$cc" "${flags[@]}" "$@" -DGP0_TEST tests/cpu1.c "$dir/libcpu1.a" -lm -o "$dir/test_gp0"
    "$cc" "${flags[@]}" "$@" tests/ntp.c "$dir/libcpu1.a" -o "$dir/test_ntp"
    "$cc" "${flags[@]}" "$@" tests/lan_profile.c "$dir/libcpu1.a" -o "$dir/test_net"
    "$cc" "${flags[@]}" "$@" tests/settings.c "$dir/libcpu1.a" -o "$dir/test_settings"
    "$cc" "${flags[@]}" "$@" tests/gp0_irq.c -o "$dir/test_irq"
    "$cc" "${flags[@]}" "$@" tests/afe_routes.c -o "$dir/test_routes"
    "$cc" "${flags[@]}" "$@" tests/result_dma.c -o "$dir/test_slots"
    "$cc" "${flags[@]}" "$@" firmware/s9_main.c "$dir/libcpu1.a" -lm -o "$dir/s9-post"
    file "$dir/s9-post" "$dir/test_cpu1"
}
if (( owner )); then
    build arm "$2" -DS9_OWNER_BUILD -mcpu=cortex-a9 -mfpu=vfpv3-d16 -mfloat-abi=hard
    exit 0
fi
if [[ $# -eq 2 ]]; then
    python3 -B tools/cpu1_vectors.py "$2" > "$out/measurements.txt"
    python3 -B tools/cpu1_boot_vectors.py "$2" > "$out/boot.txt"
    set -- "$1" "$out/measurements.txt" "$out/boot.txt"
fi
build pc "${CC:-gcc}"
"$out/pc/test_relative_ohm"
"$out/pc/test_p10_ladder"
"$out/pc/test_cpu1" "$@"
"$out/pc/test_gp0" "$@"
"$out/pc/test_irq"
"$out/pc/test_routes"
"$out/pc/test_settings"
"$out/pc/test_net"
"$out/pc/test_ntp"
"$out/pc/test_slots"
if [[ $# -eq 3 ]]; then
    python3 -B tools/test_s9_app.py
    python3 -B tools/test_cpu0_lan.py
    python3 -B tools/test_initial_setup.py
fi
if [[ ${PC_ONLY:-0} == 1 ]]; then exit 0; fi
sdk="$HOME/7470_build/out_antminer_s9_x16/host/bin/arm-linux-gcc"
if [[ ! -x $sdk ]]; then sdk=arm-linux-gnueabihf-gcc; fi
build arm "${ARM_CC:-$sdk}" -mcpu=cortex-a9 -mfpu=vfpv3-d16 -mfloat-abi=hard
readelf -h -A -l "$out/arm/s9-post" | grep -E 'Machine:|Tag_CPU|Tag_ABI_VFP|interpreter'
