"""Cross-check a built Linux/PL slot against the qualified s9d kit. Offline."""
from pathlib import Path
from s9_bitstream import pcap, profile
import hashlib
import sys
from s9_rootfs import parse

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"hardware/antminer_s9"))
from s9_verify import tree, check, gzip_streams, cells


def verify(gen, *, independent=False):
    base = Path("build/s9-nand")
    v = base/f"v{gen}"
    nodes = tree((v/"s9.dtb").read_bytes())
    for path in ("/axi/afe@43c00000","/axi/dma@40400000"):
        check(nodes[path]["status"]==b"disabled\0",path)
    check(nodes["/chosen"]["adcmt,start"]==b"serve\0","POST")
    if gen>=48:
        reset, = [v for k,v in nodes.items() if k.endswith("/rstc@200")]
        check(reset["compatible"]==b"xlnx,zynq-reset\0" and reset["reg"]==cells(0x200,0x48)
              and reset["#reset-cells"]==cells(1)
              and nodes["/axi/afe@43c00000"]["resets"]==reset["phandle"]+cells(512)
              and "CONFIG_RESET_ZYNQ=y" in (v/".config").read_text().splitlines(),
              "FCLK_RESET0_N")
    if gen >= 44:
        mode, = [l for l in (v/"release-id").read_text().splitlines() if l.startswith("CONSOLE=")]
        check(mode in ("CONSOLE=none","CONSOLE=uart"),"console profile")
        if mode == "CONSOLE=none":
            config = (v/".config").read_text().splitlines()
            check("CONFIG_NULL_TTY=y" in config and "CONFIG_PRINTK_TIME=y" in config
                  and "CONFIG_SERIAL_XILINX_PS_UART_CONSOLE=y" not in config,"null console")
            check(nodes["/chosen"]["bootargs"]==b"console=null\0" and "stdout-path" not in nodes["/chosen"]
                  and nodes["/axi/serial@e0001000"]["status"]==b"disabled\0","UART disabled")
    check(nodes["/axi/slcr@f8000000/clkc@100"]["fclk-enable"]==cells(1),"FCLK0")
    prefix = "/axi/memory-controller@e000e000/nand-controller@0,0/nand@0/partitions/"
    parts = {p["label"][:-1].decode():(p["reg"],"read-only" in p)
             for path,p in nodes.items() if path.startswith(prefix)}
    expected = {}
    for name,start,end in (("boot",0,8),("env",8,9),("dtb",9,10),("s9_a",10,26),
                           ("s9_b",26,42),("cal_a",42,58),("cal_b",58,74),("data",74,256)):
        ro = name not in ("s9_a","s9_b") and (name!="boot" or gen!=0)
        if name in ("cal_a","cal_b") and gen>=28:
            ro=False
        expected[name] = (cells(start<<20,(end-start)<<20),ro)
    if gen>=17 or (gen==0 and "settings" in parts):
        expected.update(data=(cells(74<<20,148<<20),True),
                        settings=(cells(222<<20,4<<20),False),
                        reserve=(cells(226<<20,30<<20),True))
    if gen>=24 or (gen==0 and "network" in parts):
        expected.update(data=(cells(74<<20,147<<20),True),
                        network=(cells(221<<20,1<<20),False))
    check(parts==expected,"partition map")
    kernel, = gzip_streams((v/"zImage").read_bytes())
    check(b"s9pl: PCAP DONE" in kernel and len(kernel)<0x1ff8000,"PL boot driver")
    archive = (v/"rootfs.cpio").read_bytes()
    check(archive in gzip_streams(kernel),"embedded initramfs")
    files = parse(archive)
    check(("etc/installer" in files)==(gen==0),"installer only in RAM")
    if gen>=26:
        check(b"ip link set lo up\nexec /sbin/init" in files["init"][1],"early loopback")
        if gen>=45:
            from s9_late import validate, payload
            validate(v,gen,files,payload(v,gen))
            rc=files["etc/rcS"][1]
            check(b"s9-web" not in files["etc/inittab"][1] and
                  rc.index(b"adc7470-start")<rc.index(b"/etc/network ")<rc.index(b"/etc/start-web"),
                  "late web startup")
            for path in ("etc/start-web","etc/late","etc/access"):
                check(files[path]==(0o100755,Path("hardware/antminer_s9/nand",Path(path).name).read_bytes()),path)
            for path in ("bin/chmod","bin/gunzip","usr/bin/head","usr/bin/sha256sum","bin/mv"):
                check(files[path]==(0o120777,b"/bin/busybox"),path)
        else:
            check(b"::respawn:/usr/bin/s9-web" in files["etc/inittab"][1],"web startup")
            check(files["usr/bin/s9-web"]==(0o100755,(v/"s9-web").read_bytes()),"gateway")
        check(len(files["etc/web/web.verifier"][1])==48 and files["etc/web/tls.key"][0]==0o100600
              and "etc/web/web-password.txt" not in files,"web credentials")
    if gen>=24:
        check(b"/etc/network " in files["etc/rcS"][1],"LAN startup")
        for item in ("sbin/zcip","etc/lan-event","etc/network"):
            check(files[item][0]==0o100755,item)
            path="build/s9-nand/zcip" if item=="sbin/zcip" else "hardware/antminer_s9/nand/"+Path(item).name
            check(hashlib.sha256(files[item][1]).hexdigest()+"  "+path in
                  (v/"release-id").read_text().splitlines(),item+" digest")
    if gen:
        check(files["etc/release"][1]==f"{gen}\n".encode(),"release")
        peers=[line[4:] for line in (v/"release-id").read_text().splitlines() if line.startswith("NTP=")]
        check(len(peers)<=1 and files.get("etc/ntp-servers")==(
              (0o100444,(peers[0]+"\n").encode("ascii")) if peers else None),"NTP defaults")
        check(files["etc/base-id"][1].strip()==(v/"base-id").read_bytes(),"base")
    name = profile((v/"release-id").read_text())
    if independent:
        check(gen>=49 and name=="s9edge" and "BUILD=owner" in (v/"release-id").read_text().splitlines(),
              "owner mode")
        expected_pl=Path("build/owner/s9d.bin").read_bytes()
    else:
        check("BUILD=owner" not in (v/"release-id").read_text().splitlines(),"qualified mode")
        expected_pl=pcap(name)
    check(files["lib/firmware/s9d.bin"][1]==expected_pl,"PCAP payload")
    check(files.get("etc/pl-profile",(0,b"s9d"))[1].strip()==name.encode(),"pin profile")
    if independent:
        from initial_setup import read_owner
        owner=read_owner()
        check(owner and owner["serial"]!=163500007,"owner identity")
        serial=f"{owner['serial']:09d}".encode()
        keydir=Path("private")
        service={
            "etc/references.s9p":(0o100600,Path("build/s9-ps/references.s9p").read_bytes()),
            "lib/libatomic.so.1":(0o100755,Path("build/owner/libatomic.so.1").read_bytes()),
            "etc/install":(0o100755,Path("hardware/antminer_s9/nand/install").read_bytes().replace(
                b"7470M-s9d-@SERIAL@",b"7470M-s9d-"+serial)),
            "usr/bin/verify":(0o100755,Path("build/owner/verify").read_bytes()),
            "etc/host":(0o100600,(keydir/"host").read_bytes()),
            "etc/signing.pub":(0o100644,(keydir/"signing.pub").read_bytes()),
            "root/.ssh/authorized_keys":(0o100600,(keydir/"operator.pub").read_bytes())}
        for filename in ("tls.key","tls.crt","web.verifier"):
            check(files["etc/web/"+filename]==(0o100600,(keydir/"web"/filename).read_bytes()),filename)
        check(b"163500007" not in archive,"bench data in owner image")
    else:
        service = parse((base/"v0/rootfs.cpio").read_bytes())
    # An application update must match its own release, not the RAM installer.
    app = "build/cpu1/arm/s9-post"
    digest, = [line.split()[0] for line in (v/"release-id").read_text().splitlines()
               if line.endswith("  "+app)]
    check(hashlib.sha256(files["usr/bin/s9-post"][1]).hexdigest()==digest,"release s9-post")
    check(hashlib.sha256((v/"release-id").read_bytes()).hexdigest()==(v/"base-id").read_text()
          if gen else files["usr/bin/s9-post"]==service["usr/bin/s9-post"],"release identity")
    zfile = "build/s9-ps/references-z.s9p"
    zeros = [line.split()[0] for line in (v/"release-id").read_text().splitlines()
             if line.endswith("  "+zfile)]
    ref = "etc/references.s9p"
    if files[ref][1][:8] not in (b"S9D7470B", b"S9D7470Z"):
        from initial_setup import read_owner
        owner=read_owner()
        check(owner and files[ref][1]==Path("build/s9-ps/references.s9p").read_bytes()
              and not zeros and files[ref]==service[ref],"owner profile")
        check(files["etc/start-7470"][1].endswith(b" %09d %d\n"%(owner["serial"],owner["mains"])),
              "owner serial and mains")
    if zeros:
        blob = files[ref][1]
        check(zeros == [hashlib.sha256(blob).hexdigest()] and blob == Path(zfile).read_bytes()
              and blob[:60] == b"S9D7470Z"+service[ref][1][8:60], "U17 terminal zeros")
    else:
        check(files[ref]==service[ref],ref)
    for item in ("lib/libatomic.so.1","etc/signing.pub","etc/host",
                 "root/.ssh/authorized_keys","etc/install","usr/bin/verify"):
        mode,content=service[item]
        if gen>=45 and item=="usr/bin/verify":
            check((v/"verify").read_bytes()==content,"pinned late verifier")
            continue
        if not independent and gen>=17 and item=="etc/install":
            # Ten MTD nodes. Keep the rest of the installer pinned byte for byte.
            content=content.replace(b"/sys/class/mtd/mtd[0-7]",b"/sys/class/mtd/mtd[0-9]")
        check(files[item]==(mode,content),item)
    print(f"v{gen}: {name}, FCLK0, delayed AXI, MTD, initramfs, identity OK")


if __name__=="__main__":
    for generation in sys.argv[1:]:
        verify(int(generation))
