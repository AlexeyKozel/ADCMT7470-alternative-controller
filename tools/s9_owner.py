"""Offline owner build for the modified Ctrl41. Never changes the qualified PL pins."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from initial_setup import read_owner
from s9_afe_sta import audit
from s9_bitstream import convert
from s9_late import payload
from s9_slot_check import verify

ROOT = Path(__file__).resolve().parents[1]
HW = Path("hardware/antminer_s9")
NAND = HW / "nand"
EPOCH = "1704067200"
PARTS = ("s9-post", "s9d.bin", "s9-web", "verify", "scan", "discovery", "zcip", "libatomic.so.1")
PRIVATE = ("host", "operator.pub", "signing.pub", "web/tls.crt", "web/tls.key", "web/web.verifier")
MANIFEST = "owner-manifest.json"


def digest(path):
    with path.open("rb") as f:
        return sha256(f.read()).hexdigest()


def encode(obj):
    return (json.dumps(obj, sort_keys=True, indent=2, allow_nan=False) + "\n").encode()


def environment(br):
    return dict(PATH=f"/usr/bin:/bin:{br}/host/bin", LC_ALL="C", TZ="UTC", PYTHONUTF8="1",
                SOURCE_DATE_EPOCH=EPOCH, KBUILD_BUILD_TIMESTAMP="@"+EPOCH,
                KBUILD_BUILD_USER="owner", KBUILD_BUILD_HOST="ctrl41", KBUILD_BUILD_VERSION="1",
                ARCH="arm", CROSS_COMPILE=f"{br}/host/bin/arm-linux-", br=str(br))


def sources():
    paths = set()
    for pattern in ("firmware/*.c", "firmware/*.h", "firmware/panel.html", "scpi/catalog.json",
                    "rtl/afe_link/*.v", "rtl/trigger_core.v", "rtl/trigger_input.v",
                    "rtl/afe_dma.tcl", "linux/afe/*.h", "linux/afe/*.c", "linux/afe/*.dtsi",
                    "hardware/antminer_s9/*.xdc", "hardware/antminer_s9/*.v",
                    "hardware/antminer_s9/*.tcl", "hardware/antminer-signals-j6.csv"):
        paths.update(p.relative_to(ROOT) for p in ROOT.glob(pattern))
    paths.discard(Path("firmware/s9_acal_seed.h"))
    for name in ("s9_owner.py s9_afe_sta.py s9_sta.py afe_sta.py hold_audit.py s9_bitstream.py "
                 "run_s9_pl.ps1 run_gp0_sim.ps1 run_dma_sim.ps1 run_cpu1.sh cal_profiles.py cmdt_model.py acal_observed.py cpu1_post_table.py cpu0_headers.py "
                 "scpi_parser.py scpi_spec.py embed_panel.py s9_kernel.sh s9_dma_timeout.py "
                 "s9_nand_root.py s9_rootfs.py s9_slot_check.py s9_late.py initial_setup.py "
                 "s9_fit.sh s9_zcip.sh").split():
        paths.add(Path("tools")/name)
    paths.add(HW/"s9_verify.py")
    paths.update(NAND/name for name in (
        "scan.c discovery.c verify.c web.c access install start network lan-event late start-web "
        "s9_pl.c layout.dtsi").split())
    paths.update(HW/"ram"/name for name in "init inittab rcS dhcp start-7470".split())
    return {str(p): digest(ROOT/p) for p in sorted(paths)}


def pl_info(pl):
    report = audit(pl, write_reports=False)
    if report.get("pin_profile") != "J7+J6":
        raise ValueError("Expected s9edge J7+J6 pinout")
    timing = (pl/"timing.rpt").read_text()
    version = re.search(r"Tool Version\s*:\s*Vivado v\.?([\d.]+).*?Build (\d+)", timing)
    if not version or "7z010-clg400" not in timing:
        raise ValueError("Unknown Vivado version or device")
    bd = "project/s9.srcs/sources_1/bd/system/system.bd"
    evidence = ["s9_afe.bit", "system.xsa", "pins.txt", "init.txt", "console.txt", bd]
    for name, marker in (("dma_sim/banks.log","RESULT PASS double bank"),
                         ("dma_sim/ip.log","HP0 PASS generated"),
                         ("gp0_sim/results.log","S9 PASS GP0 M00")):
        log = (pl/name).read_text(errors="replace")
        if marker not in log or "RESULT PASS" not in log or "Fatal:" in log or "ERROR:" in log:
            raise ValueError("Missing or failed simulation: "+name)
        evidence.append(name)
    evidence += [p.name for p in pl.glob("*.rpt")]
    return dict(profile="s9edge", pinout=report["pin_profile"], pins=report["pins"],
                vivado=version[1]+" build "+version[2], routed=report["routed"],
                guard_ps=100, guarded=report["groups"], timing_ns=report["timing_ns"],
                sha256={name: digest(pl/name) for name in evidence})


def context(pl, sdk):
    br = sdk/"out_antminer_s9_x16"
    env = environment(br)
    libs = ["s9-verify-lib/libcrypto.a", "s9-tls-3.6.2/libssl.a", "s9-tls-3.6.2/libcrypto.a"]
    target = ("bin/busybox lib/ld-linux-armhf.so.3 lib/libc.so.6 lib/libm.so.6 lib/libresolv.so.2 "
              "lib/libgcc_s.so.1 lib/libatomic.so.1 usr/sbin/dropbear usr/sbin/nanddump "
              "usr/sbin/nandwrite usr/sbin/flash_erase usr/lib/libcrypt.so.2").split()
    libs.extend("out_antminer_s9_x16/"+s for s in [".config", "build/linux-custom/.config",
                "host/bin/arm-linux-gcc", *("target/"+name for name in target)])
    tools = {name: subprocess.check_output([name, opt], env=env, text=True).splitlines()[0]
             for name, opt in (("arm-linux-gcc", "--version"), ("mkimage", "-V"), ("dtc", "-v"))}
    tools["python"] = subprocess.check_output(["python3","--version"],env=env,text=True).strip()
    return dict(format=1, scope="owner", qualified=False, board="Antminer S9 Ctrl41 modified x16",
                ddr_mib=256, epoch=int(EPOCH), pl=pl_info(pl), tools=tools, sources=sources(),
                sdk={path: digest(sdk/path) for path in libs}, lxi_schema=False)


def stage(work, inputs):
    for name, expected in inputs["sources"].items():
        dst = work/name
        dst.parent.mkdir(exist_ok=True, parents=True)
        shutil.copyfile(ROOT/name, dst)
        if digest(dst) != expected:
            raise ValueError("Source changed during staging: "+name)


def build(work, inputs, sdk, pl, kit):
    br = sdk/"out_antminer_s9_x16"
    env = environment(br)
    env["HOME"] = str(work)
    def run(*cmd):
        subprocess.run(cmd, check=True, cwd=work, env=env)
    stage(work, inputs)
    kit.mkdir()
    run("bash", "tools/run_cpu1.sh", "--owner-arm", br/"host/bin/arm-linux-gcc")
    shutil.copyfile(work/"build/owner-cpu1/arm/s9-post", kit/"s9-post")
    page = (kit/"s9-post").read_bytes()
    if any(token in page for token in (b"163500007",b"192.168.62.100",b"/lxi/schemas/")):
        raise ValueError("Unexpected bench or schema data in owner executable")
    bit = (pl/"s9_afe.bit").read_bytes()
    if sha256(bit).hexdigest() != inputs["pl"]["sha256"]["s9_afe.bit"]:
        raise ValueError("PL changed during build")
    (kit/"s9d.bin").write_bytes(convert(bit))
    for app in ("scan", "discovery", "verify", "s9-web"):
        src = "web" if app=="s9-web" else app
        extra = []
        if app in ("verify", "s9-web"):
            lib = sdk/("s9-verify-lib" if app=="verify" else "s9-tls-3.6.2")
            extra = ["-I"+str(lib/"include")]
            if app=="s9-web":
                extra.extend(["-std=c11", "-Wextra", lib/"libssl.a", "-pthread"])
            extra.extend([lib/"libcrypto.a", "-latomic"])
        run("arm-linux-gcc", "-Os", "-Wall", "-Werror", "-s", NAND/(src+".c"), *extra, "-o", kit/app)
    run("bash", "tools/s9_zcip.sh", br)
    shutil.copyfile(work/"build/s9-nand/zcip", kit/"zcip")
    shutil.copyfile(br/"target/lib/libatomic.so.1", kit/"libatomic.so.1")
    info = dict(inputs, artifacts={name: digest(kit/name) for name in PARTS})
    (kit/MANIFEST).write_bytes(encode(info))


def check_kit(kit, inputs):
    if set(p.name for p in kit.iterdir()) != {*PARTS, MANIFEST}:
        raise ValueError("Unexpected or missing kit files")
    for name in (*PARTS, MANIFEST):
        if (kit/name).is_symlink() or not (kit/name).is_file():
            raise ValueError("Expected a regular file: "+name)
    actual = dict(inputs, artifacts={name: digest(kit/name) for name in PARTS})
    if (kit/MANIFEST).read_bytes() != encode(actual):
        raise ValueError("Owner manifest mismatch")
    return actual


def image(work, inputs, sdk, kit, profile, gen, out):
    if out.exists():
        raise ValueError("Use a new private output directory")
    if not 49 <= gen <= 99999999:
        raise ValueError("Current controller requires generation 49 or newer")
    if profile.is_relative_to(ROOT) or out.is_relative_to(ROOT):
        raise ValueError("Keep personal files and image outside the repository")
    owner = read_owner(profile)
    if not owner or owner["serial"] == 163500007:
        raise ValueError("Independent owner identity required")
    br = sdk/"out_antminer_s9_x16"
    env = environment(br)
    stage(work, inputs)
    base = work/"build"
    shutil.copytree(kit, base/"owner")
    check_kit(base/"owner", inputs)
    (base/"s9-ps").mkdir()
    for name in ("references.json", "references.s9p"):
        shutil.copyfile(profile/name, base/"s9-ps"/name)
    if read_owner(base/"s9-ps") != owner:
        raise ValueError("Profile changed")
    for name in PRIVATE:
        dst = work/"private"/name
        dst.parent.mkdir(parents=True, exist_ok=True)
        if not (profile/name).is_file() or not (profile/name).stat().st_size:
            raise ValueError("Missing personal file: "+name)
        shutil.copyfile(profile/name, dst)
    if (work/"private/web/web.verifier").stat().st_size != 48:
        raise ValueError("Invalid password verifier size")
    serial = f"{owner['serial']:09d}"
    for arg, value in (("-checkhost", f"adcmt7470m-{serial}.local"), ("-checkip", owner["address"])):
        result = subprocess.check_output(["openssl","x509","-in",work/"private/web/tls.crt",
                                          "-noout",arg,value],env=env)
        if b"does match" not in result:
            raise ValueError("Certificate does not match owner profile")
    cert = subprocess.check_output(["openssl","x509","-in",work/"private/web/tls.crt","-pubkey","-noout"],env=env)
    if cert != subprocess.check_output(["openssl","pkey","-in",work/"private/web/tls.key","-pubout"],
                                       env=env, stdin=subprocess.DEVNULL):
        raise ValueError("TLS key mismatch")
    v = base/"s9-nand"/f"v{gen}"
    v.mkdir(parents=True)
    env["HOME"] = str(work)
    env["BR_BINARIES_DIR"] = str(v)
    for name in ("scan","discovery","verify","s9-web"):
        shutil.copyfile(base/"owner"/name,v/name)
    shutil.copyfile(base/"owner/zcip",v.parent/"zcip")
    (base/"cpu1/arm").mkdir(parents=True)
    shutil.copyfile(base/"owner/s9-post",base/"cpu1/arm/s9-post")
    network = work/NAND/"network"
    text = network.read_text()
    start = text.index("    if [ -f /etc/lan-defaults ]; then")
    end = text.index("    manual=0", start)
    network.write_text(text[:start]+"    read -r mac host < /etc/lan-defaults || exit 1\n"+text[end:])
    identity = ["BUILD=owner", "PL=s9edge", "CONSOLE=none", str(gen)]
    for name in ("build/owner/"+MANIFEST, "build/cpu1/arm/s9-post", "build/s9-ps/references.s9p",
                 "build/s9-nand/zcip", str(NAND/"network"), str(NAND/"lan-event"),
                 *("private/"+p for p in PRIVATE)):
        identity.append(digest(work/name)+"  "+name)
    (v/"release-id").write_text("\n".join(identity)+"\n")
    for cmd in (["python3","-B","tools/s9_nand_root.py",br,v,str(gen),"--owner"],
                ["bash","tools/s9_kernel.sh",str(gen),"none"], ["bash","tools/s9_fit.sh",str(gen)]):
        subprocess.run(cmd, check=True, cwd=work, env=env)
    prev = Path.cwd()
    try:
        os.chdir(work)
        verify(gen, independent=True)
    finally:
        os.chdir(prev)
    out.mkdir(mode=0o700)
    (out/"slot.bin").write_bytes(payload(v,gen))
    for name in ("base-id","release-id","rootfs.json"):
        shutil.copyfile(v/name,out/name)
    print("Private unsigned slot SHA-256",digest(out/"slot.bin"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("build","check","rebuild","image"))
    parser.add_argument("--pl", type=Path, required=True)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--kit", type=Path, required=True)
    parser.add_argument("--profile", type=Path)
    parser.add_argument("--generation", type=int)
    parser.add_argument("--output", type=Path)
    a = parser.parse_args()
    if not __debug__:
        parser.error("Build checks require Python without -O")
    if a.action=="image":
        if not all((a.profile,a.generation,a.output)):
            parser.error("image needs --profile, --generation and --output")
    elif any(x is not None for x in (a.profile,a.generation,a.output)):
        parser.error("personal options only apply to image")
    os.umask(0o077)
    kit, pl, sdk = (p.resolve() for p in (a.kit,a.pl,a.sdk))
    if a.kit.is_symlink() or (a.output and a.output.is_symlink()):
        raise ValueError("Use direct paths for output")
    if a.action=="build" and kit.exists():
        raise ValueError("Use a new kit directory")
    inputs = context(pl,sdk)
    if a.action!="build":
        check_kit(kit,inputs)
        if (kit/"s9d.bin").read_bytes() != convert((pl/"s9_afe.bit").read_bytes()):
            raise ValueError("PCAP does not match the audited PL")
    with tempfile.TemporaryDirectory(prefix="s9owner.",dir="/tmp") as tmp:
        work = Path(tmp)
        if a.action in ("build","rebuild"):
            new = work/"kit"
            build(work,inputs,sdk,pl,new)
            check_kit(new,inputs)
            if a.action=="build":
                shutil.copytree(new,kit)
            elif (new/MANIFEST).read_bytes() != (kit/MANIFEST).read_bytes():
                raise ValueError("Rebuilt artifacts differ")
        elif a.action=="image":
            image(work,inputs,sdk,kit,a.profile.resolve(),a.generation,a.output.resolve())
    print("Owner kit OK, not bench-qualified",digest(kit/MANIFEST))


if __name__=="__main__":
    main()

