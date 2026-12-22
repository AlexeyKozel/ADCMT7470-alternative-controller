"""Offline model of two observed ACAL bus sequences. No ROM or board access."""
import argparse
import csv
import hashlib
from pathlib import Path
from cmdt_model import u1_fields

GAIN = {1: 0x1304, 10: 0x1302, 100: 0x1301}
TIMING = (0x2057, 0x2132, 0x22e7, 0x2303, 0x3400, 0x36c4, 0x240f, 0x2527, 0x2700)


def u1(pin):
    """Single input, both banks cleared before selection."""
    low, high = u1_fields(pin)
    return 0x1000, 0x1180, 0x1000 | low, 0x1180 | high


P8 = u1(8)
P7 = u1(7) + (GAIN[1],)
LADDER_PINS = {100: (1, 17), 1000: (1, 16), 10000: (1, 15),
               100000: (2, 14), 1000000: (3, 13)}
DRIVE = {1: (0xb09, 0xc27), 10: (0xb29, 0xc26), 100: (0xb49, 0xc25),
         1000: (0xb69, 0xc08), 2000: (0xb6d, 0xc08), 10000: (0xb89, 0xc10)}
HASH = {"DCV": "b955c5dcd96c9680f82ea4a4b52ca280220a647bea7168fa0230d9f2360cfae6",
        "OHM": "9a96579d3faeb81c3c9391b88008548e9c9a7724b63025e0ef260c228a824b4d"}


# CID, negative tap magnitude (mV), gain, span relay, divider.
DCV = ((3, 1000, 1, False, False), (3, 1000, 10, False, False),
       (4, 100, 10, False, False), (4, 100, 100, False, False),
       (6, 100, 1, True, False), (6, 10000, 1, True, False),
       (6, 100, 10, True, True), (6, 10000, 10, True, True))
# CID, internal resistor (ohms), drive (uA), gain.
LADDER = ((10, 10000, 1000, 1), (14, 1000, 1000, 10),
          (11, 1000, 2000, 1), (13, 100, 2000, 10), (12, 100, 10000, 10),
          (9, 10000, 100, 10), (15, 100000, 100, 1), (8, 100000, 10, 10),
          (16, 1000000, 10, 1), (7, 1000000, 1, 10))
REFERENCE = u1(9) + (0x1200, GAIN[1], 0xa00, 0x900)
TEMPERATURE = u1(12) + (GAIN[10],)


def ladder_tap(ohm):
    pin, shunt = LADDER_PINS[ohm]
    return pin, 0x902 | (1 << (shunt-11))  # K6 connected for conventional ON and OFF


def resistance(ohm, ua, gain):
    pin, relay = ladder_tap(ohm)
    profile, enable = DRIVE[ua]
    for state, current in (("ON", enable), ("OFF", 0xc00)):
        prefix = (profile, current)
        suffix = (0x1200, GAIN[gain], 0xa04, relay)
        mux = u1(pin)
        yield f"{ohm}ohm {ua}uA x{gain} {state}", prefix + mux + suffix, prefix + P8 + suffix


def pairs(mode):
    if mode == "DCV":
        yield "reference", REFERENCE, P8
        for cid, mv, gain, span, divided in DCV:
            path = "divided" if divided else "direct" if span else "gain"
            yield f"{path} -{mv}mV x{gain}", voltage(mv, gain, span, divided), P8
    elif mode == "OHM":
        for cid, ohm, ua, gain in LADDER:
            yield from resistance(ohm, ua, gain)
    else:
        raise ValueError(mode)
    yield "temperature", TEMPERATURE, P8


def voltage(mv, gain, span, divided):
    tap = {100: 0x1204, 1000: 0x1202, 10000: 0x1201}[mv]
    return u1(11 if divided else 10) + (tap, GAIN[gain], 0xa10, 0x901 if span else 0x900)


def sequence(mode):
    prefix = TIMING + ((0x804, 0x800) if mode == "OHM" else ())
    for label, signal, zero in pairs(mode):
        for rep in range(1, 11):
            for role, route in (("signal", signal), ("zero", zero)):
                yield label, role, rep, prefix + route + (0x7000,)
                prefix = ()
    prefix = (0x1200,) + P7 + (0xa01, 0x900) + TIMING
    for gain in (1, 10, 100):
        yield f"return x{gain}", "zero", 1, prefix + P8 + (GAIN[gain], 0x7000)
        prefix = ()
    relay = (0x804, 0x805, 0x801) if mode == "OHM" else ()
    yield "restore", "no trigger", 0, P7 + TIMING[-3:]*2 + (0x2600, 0x2700, 0x2700) + relay + (0x811, 0x801)


def verify(mode, rows, events):
    i = 0
    for n, (_, _, _, words) in enumerate(rows):
        for word in words:
            if i >= len(events) or (events[i].line, events[i].word) != ("CMDT", word):
                raise ValueError((mode, n+1, i, hex(word)))
            i += 1
        if n < len(rows)-1:
            if i+1 >= len(events) or (events[i].line, events[i+1].line) != ("ADTRG", "ADDT"):
                raise ValueError((mode, n+1, "conversion"))
            i += 2
    if i != len(events):
        raise ValueError((mode, "extra events", len(events)-i))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--captures", type=Path, help="directory containing INTCAL_DCV and INTCAL_OHM")
    parser.add_argument("--csv", type=Path)
    args = parser.parse_args()
    output = []
    for mode in HASH:
        rows = list(sequence(mode))
        total = sum(len(row[-1]) for row in rows)
        if args.captures:
            from measurement_edges import read_capture
            digest = hashlib.sha256()
            events = list(read_capture(args.captures/("INTCAL_"+mode), 50, digest))
            verify(mode, rows, events)
            if digest.hexdigest() != HASH[mode]:
                raise ValueError((mode, "capture identity"))
        print(mode, total, "CMDT", len(rows)-1, "conversions", "verified" if args.captures else "model")
        for stage, role, rep, words in rows:
            output.append((mode, stage, role, rep, " ".join(f"{w:04X}" for w in words)))
    if args.csv:
        with args.csv.open("w", newline="", encoding="ascii") as f:
            writer = csv.writer(f)
            writer.writerow(("mode", "stage", "role", "repeat", "CMDT"))
            writer.writerows(output)


if __name__ == "__main__":
    main()
