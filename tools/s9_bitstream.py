"""Select the qualified S9 pinout and convert the Vivado .bit for Linux PCAP."""
from hashlib import sha256
from pathlib import Path
import array

HASHES = {
    "s9edge": "a1b9b6e986f03f1d36c22f39ce8f8423db81a935652bb77638f9aa5e1f2f641e",
    "s9rx": "3964a9680ff032be8ff021d9959e64850b503f528563cbc314b2f07a4aca4e1a",
    "s9ret": "a9f6079afd7c11f2ceb9f93f4995b4abbca7b59aa5ecae621fe61239a61410dd",
    "s9az": "c503fe7c416ab7e03f62b14d991d69967100dd006216cd19a490c315fc0f5fdb",
    "s9d": "fe483a8d3517f6f4fdba7d084384c66a44b1932f4c760bd8fde910a21fa1d183",
    "s9j6": "617103bc8684ac554b8ca580022efa8307d6850ec6273139dc0160091cc56fdc",
}


def profile(release):
    # v0..v4 were built before the PL selection became part of the manifest.
    names = [s[3:] for s in release.splitlines() if s.startswith("PL=")]
    if not names:
        return "s9d"
    if len(names)!=1 or names[0] not in HASHES:
        raise ValueError("unknown or conflicting PL profile")
    return names[0]


def pcap(name):
    if name not in HASHES:
        raise ValueError("unknown PL profile")
    bit = (Path("build")/name/"s9_afe.bit").read_bytes()
    if sha256(bit).hexdigest()!=HASHES[name]:
        raise ValueError("unqualified bitstream "+name)
    return convert(bit)


def convert(bit):
    # Vivado header has variable-size design, device, date and time fields.
    pos = 2+int.from_bytes(bit[:2],"big")
    if bit[pos:pos+2]!=b"\x00\x01":
        raise ValueError("bit preamble")
    pos += 2
    for tag in b"abcd":
        if bit[pos]!=tag:
            raise ValueError("bit header")
        pos += 3+int.from_bytes(bit[pos+1:pos+3],"big")
    data = bit[pos+5:]
    if bit[pos]!=ord("e") or len(data)!=int.from_bytes(bit[pos+1:pos+5],"big"):
        raise ValueError("bit size")
    words = array.array("I")
    if words.itemsize!=4 or b"\xaa\x99\x55\x66" not in data[:256]:
        raise ValueError("bit sync")
    words.frombytes(data)
    words.byteswap()
    return words.tobytes()
