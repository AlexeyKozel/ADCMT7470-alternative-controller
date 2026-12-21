"""Create an owner profile for a new S9 build, without ROM or calibration data."""
import argparse
import hashlib
import ipaddress
import json
from pathlib import Path
import struct
import zlib

DEFAULT = Path("build/s9-ps")


MAGIC = ("S9D7470I","S9D7470V","S9D7470R","S9D7470N")


def owner(serial, hz, vref, ohm, address):
    mask = int(vref is None) + 2*int(ohm is None)
    if vref is None:
        vref = 7.2
    if ohm is None:
        ohm = 10000.0
    magic = MAGIC[mask].encode()
    if not 1 <= serial <= 999999999 or hz not in (50, 60):
        raise ValueError("Serial must be 1..999999999 and mains must be 50 or 60 Hz")
    if not (6 < vref < 8 and 9000 < ohm < 11000):
        raise ValueError("Provide assigned internal references in V and ohm")
    ip = ipaddress.IPv4Address(address)
    if ip.is_multicast or ip.is_unspecified or ip.is_loopback or int(ip)==0xffffffff:
        raise ValueError("Expected the instrument IPv4 address for the TLS certificate")
    base = struct.pack(">IBdd4s", serial, hz, vref, ohm, ip.packed)
    digest = hashlib.sha256(magic+base).digest()
    meta = dict(format=MAGIC[mask], serial=serial, mains=hz, address=str(ip),
                vref_V={"value":vref}, ohm_ref_Ohm={"value":ohm}, source_sha256=digest.hex())
    for i, key in enumerate(("vref_V","ohm_ref_Ohm")):
        meta[key]["status"] = "NOMINAL" if mask & (1<<i) else "ASSIGNED"
    data = struct.pack(">8sI32sdd", magic, serial, digest, vref, ohm)
    return meta, data+struct.pack(">I",zlib.crc32(data))


def read_owner(directory=DEFAULT):
    meta = json.loads((directory/"references.json").read_bytes())
    if "format" not in meta:
        return None
    mask = MAGIC.index(meta["format"])
    expected, blob = owner(meta["serial"],meta["mains"],
                           None if mask&1 else meta["vref_V"]["value"],
                           None if mask&2 else meta["ohm_ref_Ohm"]["value"],meta["address"])
    if not mask and all("status" not in meta[k] for k in ("vref_V","ohm_ref_Ohm")):
        for key in ("vref_V","ohm_ref_Ohm"):
            expected[key].pop("status")  # original I profile
    if meta != expected or (directory/"references.s9p").read_bytes()!=blob:
        raise ValueError("Inconsistent owner profile")
    if (directory/"references-z.s9p").exists():
        raise ValueError("Legacy zeros must not accompany an owner profile")
    return meta


def create(directory, *args):
    meta, data = owner(*args)
    directory.mkdir(parents=True,exist_ok=True)
    if any(directory.glob("references*")):
        raise FileExistsError("Use a clean build directory. Existing profiles are never overwritten.")
    with (directory/"references.s9p").open("xb") as file:
        file.write(data)
    with (directory/"references.json").open("x",encoding="ascii") as file:
        json.dump(meta,file,indent=2)
    return read_owner(directory)


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--serial",required=True,type=int)
    parser.add_argument("--hz",required=True,type=int,choices=(50,60))
    parser.add_argument("--vref",required=False,type=float,help="Assigned internal reference in V")
    parser.add_argument("--ohm",required=False,type=float,help="Assigned internal resistance in ohm")
    parser.add_argument("--address",required=True,help="Instrument IPv4 address for TLS")
    parser.add_argument("--output",type=Path,default=DEFAULT)
    a=parser.parse_args()
    try:
        meta=create(a.output,a.serial,a.hz,a.vref,a.ohm,a.address)
    except (ValueError,OSError) as exc:
        parser.error(str(exc))
    for key in ("vref_V","ohm_ref_Ohm"):
        print(key,meta[key]["value"],meta[key]["status"])
    if meta["format"] != MAGIC[0]:
        print("UNCALIBRATED: external calibration required for nominal references.")
    print(f"Initial Setup: {a.serial:09d}, {a.hz} Hz. No calibration bank or terminal zeros supplied.")
