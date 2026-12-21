#!/bin/bash
# Build the AutoIP applet alone, without changing the Buildroot target.
set -euo pipefail
br=${1:-$HOME/7470_build/out_antminer_s9_x16}
src=$br/build/busybox-1.37.0
out=$PWD/build/s9-nand/zcip
mkdir -p "$(dirname "$out")"
tmp=$(mktemp -d /tmp/s9zcip.XXXXXXXX)
trap 'python3 -c "import shutil,sys; shutil.rmtree(sys.argv[1])" "$tmp"' EXIT
cp -a "$src/." "$tmp/"
cd "$tmp"
export ARCH=arm CROSS_COMPILE="$br/host/bin/arm-linux-"
make -s distclean >/dev/null
make -s allnoconfig >/dev/null
sed -i 's/^# CONFIG_ZCIP is not set/CONFIG_ZCIP=y/' .config
make -s oldconfig </dev/null >/dev/null
grep -qx CONFIG_ZCIP=y .config
make -s -j6 busybox >/dev/null
cp busybox "$out"
"$br/host/bin/arm-linux-readelf" -h "$out" | grep ARM
