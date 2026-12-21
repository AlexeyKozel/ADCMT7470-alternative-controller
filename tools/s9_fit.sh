#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../build/s9-nand/v${1:?generation}"
[[ $1 =~ ^[1-9][0-9]{0,7}$ ]]
test "$(fdtget s9.dtb /chosen adcmt,start)" = serve
test "$(fdtget s9.dtb /axi/afe@43c00000 status)" = disabled
test "$(fdtget s9.dtb /axi/dma@40400000 status)" = disabled
fdtget s9.dtb /axi/memory-controller@e000e000/nand-controller@0,0/nand@0/partitions/partition@0 read-only
cat > release.its <<EOF
/dts-v1/;
/ {
    description = "7470M s9d $1";
    #address-cells = <1>;
    generation = "$(printf '%08x' "$1")";
    images {
        kernel {
            description = "Linux with initramfs";
            data = /incbin/("zImage");
            type = "kernel"; arch = "arm"; os = "linux";
            compression = "none"; load = <0x02080000>; entry = <0x02080000>;
            hash-1 { algo = "sha256"; };
        };
        fdt {
            description = "S9 x16";
            data = /incbin/("s9.dtb");
            type = "flat_dt"; arch = "arm"; compression = "none";
            hash-1 { algo = "sha256"; };
        };
    };
    configurations {
        default = "conf";
        conf { description = "s9d"; kernel = "kernel"; fdt = "fdt"; };
    };
};
EOF
mkimage -f release.its release.itb
test "$(stat -c %s release.itb)" -le 14680064
dumpimage -T flat_dt -p 0 -o check.kernel release.itb >/dev/null
dumpimage -T flat_dt -p 1 -o check.dtb release.itb >/dev/null
cmp check.kernel zImage
cmp check.dtb s9.dtb
