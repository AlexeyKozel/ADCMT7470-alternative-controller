#!/bin/bash
# Called in the release tree after rootfs assembly. Same kernel path for both profiles.
set -euo pipefail
root=$PWD
out=$root/build/s9-nand/v$1
console=$2
d=hardware/antminer_s9/nand
tmp=$(mktemp -d /tmp/s9nand.XXXXXXXX)
trap 'python3 -c "import shutil,sys; shutil.rmtree(sys.argv[1])" "$tmp"' EXIT
cp -a "$br/build/linux-custom/." "$tmp/"
cd "$tmp"
if (( $1 >= 49 )); then python3 -B "$root/tools/s9_dma_timeout.py" "$tmp"; fi
mkdir drivers/misc/adc7470
cp "$root"/linux/afe/{adc7470.c,result_dma.h,irq_state.h,engine.h,afe_gp0.h} "$root/firmware/afe_link_v2.h" drivers/misc/adc7470/
cp "$root/$d/s9_pl.c" drivers/misc/adc7470/
echo 'obj-y += adc7470.o s9_pl.o'  > drivers/misc/adc7470/Makefile
echo 'obj-y += adc7470/' >> drivers/misc/Makefile
sed -i 's/ | NAND_BBT_CREATE | NAND_BBT_WRITE//g' drivers/mtd/nand/raw/pl35x-nand-controller.c
dt=arch/arm/boot/dts/xilinx
cat "$dt/antminer-s9-x16.dts" "$root/linux/afe/antminer-"{afe,dma}.dtsi "$root/$d/layout.dtsi" > "$dt/s9.dts"
if (( $1 )); then sed -i 's@/\*BOOT_RO\*/@read-only;@' "$dt/s9.dts"; fi
if (( $1 >= 28 )); then sed -i '/MET\*\//s/read-only;//' "$dt/s9.dts"; fi
grep -E '^CONFIG_(MTD_NAND_PL35X|MTD_RAW_NAND|MTD_CHAR|INITRAMFS_SOURCE)' .config
if [[ $console == none ]]; then
    scripts/config -e NULL_TTY -d SERIAL_XILINX_PS_UART_CONSOLE -e PRINTK_TIME
    make -s olddefconfig
    grep -Fx CONFIG_NULL_TTY=y .config
fi
make -s -j8 zImage xilinx/s9.dtb
gzip -dc usr/initramfs_inc_data | cmp - "$out/rootfs.cpio"
cp arch/arm/boot/zImage "$dt/s9.dtb" .config "$out/"
cd "$out"
fdtput -t s s9.dtb /chosen adcmt,start serve
if [[ $console == none ]]; then
    fdtput -t s s9.dtb /axi/serial@e0001000 status disabled
    fdtput -d s9.dtb /chosen stdout-path
    fdtput -t s s9.dtb /chosen bootargs console=null
fi
dtc -q -I dtb -O dts s9.dtb -o s9.dts
sha256sum s9.dtb zImage
