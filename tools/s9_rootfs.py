"""Assemble the dedicated RAM-only image without copying the old target tree."""
from pathlib import Path
import hashlib
import json
import struct
import sys
import zlib


def parse(blob):
    files = {}
    offset = 0
    while True:
        if blob[offset:offset+6] != b"070701":
            raise ValueError("invalid newc header")
        fields = [int(blob[i:i+8], 16) for i in range(offset+6, offset+110, 8)]
        end = offset+110+fields[11]
        start = (end+3) & ~3
        name = blob[offset+110:end-1].decode("ascii")
        if name == "TRAILER!!!":
            if any(blob[start:]):
                raise ValueError("extra archive")
            return files
        if name in files or blob[end-1] or start+fields[6]>len(blob):
            raise ValueError(name)
        files[name] = (fields[1], blob[start:start+fields[6]])
        offset = (start+fields[6]+3) & ~3


def build(br, out, mains, extra=None, extended=None, late=False):
    base = Path("hardware/antminer_s9/ram")
    target = br/"target"
    image = bytearray()
    entries = {}

    def add(name, mode, data=b"", major=0, minor=0):
        label = name.encode("ascii")+b"\0"
        fields = (len(entries)+1, mode, 0, 0, 1, 0, len(data), 0, 0, major, minor, len(label), 0)
        image.extend(b"070701"+b"".join(b"%08x" % v for v in fields)+label)
        image.extend(bytes(-len(image)%4))
        image.extend(data)
        image.extend(bytes(-len(image)%4))
        if name != "TRAILER!!!":
            entries[name] = mode, data

    cfg = json.loads(Path("build/s9-ps/references.json").read_bytes())
    profile = Path("build/s9-ps/references.s9p").read_bytes()
    owner = "format" in cfg
    if owner:
        from initial_setup import read_owner
        mains = str(read_owner()["mains"])
    if mains not in ("50","60") or struct.unpack(">8sI32sddI",profile) != (
            cfg["format"].encode() if owner else b"S9D7470B", cfg["serial"], bytes.fromhex(cfg["source_sha256"]),
            cfg["vref_V"]["value"], cfg["ohm_ref_Ohm"]["value"], zlib.crc32(profile[:60])):
        raise ValueError("instrument profile")
    if owner and extended is not None:
        if extended != profile:
            raise ValueError("unexpected owner profile override")
    elif extended is not None:
        if (len(extended) != 368 or extended[:60] != b"S9D7470Z"+profile[8:60] or
                extended[-4:] != struct.pack(">I", zlib.crc32(extended[:-4]))):
            raise ValueError("terminal zeros profile")
        profile = extended
    for folder in "bin dev etc lib proc run sbin sys tmp usr usr/bin var".split():
        add(folder, 0o40755)
    add("dev/console", 0o20600, major=5, minor=1)
    add("dev/null", 0o20666, major=1, minor=3)
    for name in ("bin/busybox","lib/ld-linux-armhf.so.3","lib/libc.so.6","lib/libm.so.6",
                 "lib/libresolv.so.2","lib/libgcc_s.so.1"):
        data = (target/name).read_bytes()
        if data[:6]!=b"\x7fELF\x01\x01" or data[18:20]!=b"\x28\x00":
            raise ValueError(name)
        add(name, 0o100755, data)
    for name in "bin/sh bin/cat bin/grep bin/hostname bin/mount bin/sleep sbin/ip sbin/ifconfig sbin/init sbin/udhcpc usr/bin/awk".split():
        if not (target/name).samefile(target/"bin/busybox"):
            raise ValueError(name)
        add(name, 0o120777, b"/bin/busybox")
    for name in ("init","etc/inittab","etc/rcS","etc/dhcp","etc/start-7470"):
        data = (base/Path(name).name).read_bytes().replace(b"\r\n",b"\n")
        data = data.replace(b"@SERIAL@",b"%09d"%cfg["serial"]).replace(b"@HZ@",mains.encode())
        if name=="init" and extra and extended is not None:
            data=data.replace(b"exec /sbin/init",b"ip link set lo up\nexec /sbin/init")
        if name=="etc/rcS" and extra:
            if extended is not None:
                marker=b"hostname adcmt7470m\n"
                assert data.count(marker)==1
                data=data.split(marker)[0]+b"/etc/network </dev/null >/dev/console 2>&1 &\n"
            data+=b"/etc/ssh-start\n"
            if late:
                data+=b"/etc/start-web </dev/null >/dev/console 2>&1 &\n"
        if name=="etc/inittab" and extra and extended is not None and not late:
            data+=b"::respawn:/usr/bin/s9-web\n"
        add(name, 0o100644 if name=="etc/inittab" else 0o100755, data)
    add("etc/references.s9p", 0o100600, profile)
    add("usr/bin/s9-post", 0o100755, Path("build/cpu1/arm/s9-post").read_bytes())
    if extra:
        extra(add,entries)
    add("TRAILER!!!", 0)
    image.extend(bytes(-len(image)%512))
    if parse(image)!=entries:
        raise ValueError("newc mismatch")
    (out/"rootfs.cpio").write_bytes(image)
    (out/"rootfs.json").write_text(json.dumps({k: [oct(m),hashlib.sha256(v).hexdigest()]
        for k,(m,v) in entries.items()},indent=2)+"\n", encoding="ascii")


if __name__=="__main__":
    build(Path(sys.argv[1]),Path(sys.argv[2]),sys.argv[3])
