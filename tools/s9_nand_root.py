"""Build the RAM installer or the normal NAND release. Both use a pinned operator key."""
from pathlib import Path
import sys
import hashlib
from s9_rootfs import build
from s9_bitstream import pcap, profile

br, out = map(Path,sys.argv[1:3])
target=br/"target"
d=Path("hardware/antminer_s9/nand")
from initial_setup import read_owner
owner=read_owner()
serial=f"{owner['serial']:09d}" if owner else None
personal = sys.argv[4:] == ["--owner"]
if sys.argv[4:] and not personal:
    raise ValueError("unexpected build mode")
if not personal or (not owner or owner["serial"]==163500007 or int(sys.argv[3])<49):
    raise ValueError("independent owner profile required")
keys=Path("private") if personal else Path.home()/(".local/share/adc7470-s9-"+serial)
version=int(sys.argv[3])
late=version>=45


def extra(add,entries):
    name=profile((out/"release-id").read_text())
    if not version and name!="s9d":
        raise ValueError("JTAG maintenance kit expects s9d")
    add("lib/firmware",0o40755)
    if personal:
        if name != "s9edge" or "BUILD=owner" not in (out/"release-id").read_text().splitlines():
            raise ValueError("owner profile mismatch")
        image=Path("build/owner/s9d.bin").read_bytes()
    else:
        image=pcap(name)
    add("lib/firmware/s9d.bin",0o100644,image)
    add("etc/pl-profile",0o100444,(name+"\n").encode())
    for folder in ("usr/sbin","usr/lib","var/run"):
        add(folder,0o40755)
    for folder in ("root","root/.ssh"):
        add(folder,0o40700)
    for name in "bin/mkdir bin/dd bin/rm bin/rmdir bin/dmesg usr/bin/wc usr/bin/cut usr/bin/head usr/bin/sha256sum".split():
        assert (target/name).samefile(target/"bin/busybox")
        add(name,0o120777,b"/bin/busybox")
    for name in "usr/sbin/dropbear usr/sbin/nanddump usr/sbin/nandwrite usr/sbin/flash_erase usr/lib/libcrypt.so.2 lib/libatomic.so.1".split():
        add(name,0o100755,(target/name).read_bytes())
    for name in ("access","install","start"):
        content=(d/name).read_bytes()
        if owner and name=="install":
            content=content.replace(b"7470M-s9d-@SERIAL@",b"7470M-s9d-"+serial.encode())
        add("etc/"+("ssh-start" if name=="start" else name),0o100755,content)
    for name in ("scan","discovery") if late else ("scan","verify","discovery"):
        add("usr/bin/"+name,0o100755,(out/name).read_bytes())
    add("etc/passwd",0o100644,b"root:x:0:0:root:/root:/bin/sh\n")
    add("etc/group",0o100644,b"root:x:0:\n")
    add("etc/shadow",0o100600,b"root:*:19000:0:99999:7:::\n")
    add("etc/shells",0o100644,b"/bin/sh\n")
    add("etc/host",0o100600,(keys/"host").read_bytes())
    add("root/.ssh/authorized_keys",0o100600,(keys/"operator.pub").read_bytes())
    add("etc/signing.pub",0o100644,(keys/"signing.pub").read_bytes())
    if not version:
        add("etc/installer",0o100400,b"RAM\n")
    else:
        assert (target/"bin/mv").samefile(target/"bin/busybox")
        add("bin/mv",0o120777,b"/bin/busybox")
        add("sbin/zcip",0o100755,(out.parent/"zcip").read_bytes())
        if owner:
            ident=0x74700001 if owner["serial"]==163500007 else owner["serial"]+2
            mac="02:00:"+ident.to_bytes(4,"big").hex(":")
            add("etc/lan-defaults",0o100644,f"{mac} adcmt7470m-{serial}\n".encode())
        for script in ("network","lan-event"):
            add("etc/"+script,0o100755,(d/script).read_bytes())
        add("etc/web",0o40700)
        for obj in ("tls.crt","tls.key","web.verifier"):
            add("etc/web/"+obj,0o100600,(keys/"web"/obj).read_bytes())
        if late:
            from s9_late import prepare
            for name in ("gunzip","chmod"):
                assert (target/"bin"/name).samefile(target/"bin/busybox")
                add("bin/"+name,0o120777,b"/bin/busybox")
            for name in ("late","start-web"):
                add("etc/"+name,0o100755,(d/name).read_bytes())
            prepare(out,version,add)
        else:
            add("usr/bin/s9-web",0o100755,(out/"s9-web").read_bytes())
        for line in (out/"release-id").read_text().splitlines():
            if line.startswith("NTP="):
                add("etc/ntp-servers",0o100444,(line[4:]+"\n").encode("ascii"))
        add("etc/release",0o100444,f"{version}\n".encode())
        token=hashlib.sha256((out/"release-id").read_bytes()).hexdigest()
        add("etc/base-id",0o100444,(token+"\n").encode())
        (out/"base-id").write_text(token)
    # Validate direct and transitive dependencies of every ELF in the archive.
    import re
    import subprocess
    check=dict(entries)
    if late:
        for app in ("verify","s9-web"):
            check[app]=(0,(out/app).read_bytes())
    for name, (_, data) in check.items():
        if not data.startswith(b"\x7fELF"):
            continue
        tmp=out/"check.elf"
        tmp.write_bytes(data)
        listing=subprocess.check_output([br/"host/bin/arm-linux-readelf","-d",tmp])
        tmp.unlink()
        for lib in re.findall(rb"NEEDED.*?\[(.*?)\]",listing):
            if not any(folder+lib.decode() in entries for folder in ("lib/","usr/lib/")):
                raise ValueError(f"{name} requires {lib!r}")
ref=Path("build/s9-ps")/("references.s9p" if owner else "references-z.s9p")
build(br,out,"50",extra,ref.read_bytes() if version else None,late)
