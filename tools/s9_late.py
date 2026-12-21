"""One signed payload per slot: inline FIT, FF gap, two pinned application blobs."""
from hashlib import sha256
import gzip

START = 13 << 19
LIMIT = 14 << 20
APPS = ("s9-web","verify")


def prepare(out,gen,add):
    offset = START
    for app in APPS:
        data = (out/app).read_bytes()
        packed = gzip.compress(data, compresslevel=9, mtime=0)
        blob = packed + b"\xff"*(-len(packed)%2048)
        label = "s9_b" if gen%2 else "s9_a"
        meta = f"{label} {offset} {len(blob)} {sha256(blob).hexdigest()} {sha256(data).hexdigest()} {len(packed)}\n"
        add("etc/"+app+".late",0o100444,meta.encode())
        (out/(app+".blob")).write_bytes(blob)
        offset += len(blob)
    if offset>LIMIT:
        raise ValueError("late data exceeds 14 MiB")


def payload(out,gen):
    fit=(out/"release.itb").read_bytes()
    if gen<45:
        return fit
    if len(fit)>START:
        raise ValueError("FIT overlaps late data")
    return fit.ljust(START,b"\xff")+b"".join((out/(app+".blob")).read_bytes() for app in APPS)


def validate(out,gen,files,data):
    if len(data)>LIMIT or not data.startswith((out/"release.itb").read_bytes()):
        raise ValueError("slot size or FIT")
    offset=START
    for app in APPS:
        label,pos,n,compressed,plain,packed=files["etc/"+app+".late"][1].decode().split()
        size=int(n)
        blob=data[offset:offset+size]
        if (label!=("s9_b" if gen%2 else "s9_a") or int(pos)!=offset or size%2048 or
                size!=len(blob) or sha256(blob).hexdigest()!=compressed or
                not 0<int(packed)<=size or "usr/bin/"+app in files):
            raise ValueError("bad late block "+app)
        raw=gzip.decompress(blob[:int(packed)])
        if sha256(raw).hexdigest()!=plain or raw!=(out/app).read_bytes():
            raise ValueError("bad application "+app)
        offset+=size
    if offset!=len(data):
        raise ValueError("trailing bytes")
