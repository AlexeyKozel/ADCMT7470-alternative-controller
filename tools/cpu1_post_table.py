"""Build the startup checks from electrical routes and v58 acceptance rules."""
import argparse
from hashlib import sha256
from pathlib import Path

from acal_observed import GAIN, DRIVE, TAPS
from cmdt_model import u1_fields, current_pair, artifact_words

HEADER = Path(__file__).resolve().parents[1]/"firmware/cpu1_post_table.h"
BASELINE = "e15139a64c32de55280089dacd300072756b271b497215b993fe59ab1a039fcb"


def route(pin, gain=1, path=None, relay=None, drive=(), tap=0, *, short=False):
    low, high = u1_fields(pin)
    words = [*drive, 0x1000, 0x1180]
    if not short:
        words.append(0x1000 | low)
    elif low:
        raise ValueError("short route requires an empty low bank")
    words.append(0x1180 | high)
    if pin != 12:
        words.append(0x1200 | tap)
    if tap == 4 and gain == 1:  # DIAG 024 selects the tap before connecting P10.
        words[-2:] = reversed(words[-2:])
    words.append(GAIN[gain])
    if path is not None:
        words.append(0xa00 | path)
    if relay is not None:
        words.append(relay)
    return words


def generate():
    cases = {}
    saved = set()

    def add(i, body):
        if i in cases:
            raise ValueError(i)
        cases[i] = f"    [{i}] = {{ {body} }},"

    def measure(i, words, mv, width_mv, slot=-1, mode=3, *, bias=0):
        # Converted input in mV including gain, 20 ms or 100 ms integration.
        ms = 100 if 65 <= i <= 67 else 20
        scale = 4096 * (ms//20)
        center = (15000-mv)*scale-bias
        tol = round(width_mv*scale)+bias
        if not (0 < len(words) <= 10 and all(8 <= w >> 8 <= 19 for w in words)):
            raise ValueError((i, words))
        if slot != -1:
            if slot in saved or not 0 <= slot < 17:
                raise ValueError(slot)
            saved.add(slot)
        add(i, f".center={center}, .tol={tol}, .mode={mode}, .slot={slot}, "
            f".ms={ms}, .count={len(words)}, .route={{"+",".join(f"0x{v:04x}" for v in words)+"}")

    def ratio(i, nominal, a, b, za=7, zb=7):
        if not {a,b,za,zb} <= saved:
            raise ValueError("ratio before measurement")
        add(i, f".center={float(nominal)}, .tol=0.02, .ref={{{a},{b},{za},{zb}}}")

    for n, tol in enumerate((.0024, .0039, .0156, .0625, .25)):
        add(11+n, f".center={1200*4**min(n,3)}, .tol={tol}")
    for i, gain in enumerate((1, 10, 100), 18):
        measure(i, route(8, gain), 0, 5*gain)
    measure(21, route(9, path=0), 7200, 509)
    for i, tap, mv, gain in ((22,1,-10000,1), (23,2,-1000,1), (24,4,-100,1),
                             (26,2,-1000,10), (27,4,-100,100)):
        width = 5 + abs(mv)*.07 if gain == 1 else {10:750, 100:1200}[gain]
        measure(i, route(10, gain, 16, tap=tap), mv*gain, width)
    measure(25, route(6, 1, 0, 0x901), 5000, 255)
    measure(28, route(11, 1, 32, 0x901), 50, 7.5)
    measure(29, route(6, 100, 0), 12500, 0, mode=1)
    measure(30, route(10, 100, 16, tap=2, short=True), -12500, 0, mode=2)

    # Ladder open, +5 V excitation, then ratios with independent zero samples.
    for slot, pin in enumerate((3, 2, 1)):
        measure(31+slot, route(pin, 1, 0, 0x900), 0, 5, slot)

    def ladder(pin, relay):
        return route(pin, 1, 0x22, artifact_words(pin, relay, True)[2])

    for relay, pin in enumerate((3, 2, 1, 1), 13):
        measure(34+relay-13, ladder(pin, relay), 5000, 255)
    for i, pin, relay, a, b, width in ((38,3,13,4,3,35), (41,2,14,5,6,30)):
        measure(i, ladder(pin, relay), 5000, 305, a)
        measure(i+1, ladder(pin-1, relay), 500, width, b)
        ratio(i+2, 10, a, b, 3-pin, 4-pin)

    # Compare overlapping current settings on the same 1 kohm resistor.
    measure(44, route(1, 1, 0, 0x900, DRIVE[10000]), 0, 5, 7)
    for i, slot, decade, multiplier in ((45,8,4,1), (46,9,4,2), (47,10,4,10),
                                        (50,11,3,10), (51,12,3,20), (54,13,2,20),
                                        (55,14,2,10), (57,15,1,10), (59,16,0,10)):
        ua = 10**decade*multiplier//10
        measure(i, route(1, 1, 4, 0x923, current_pair(decade, multiplier)),
                -ua, 5+.07*ua, slot)
    for i, a, b, nominal in ((48,8,9,.5), (49,8,10,.1), (52,10,11,10),
                             (53,11,12,.5), (56,11,14,10), (58,14,15,10), (60,15,16,10)):
        ratio(i, nominal, a, b)

    for i, ua, width in ((61,10000,35), (62,1000,39), (63,100,39), (64,10,22)):
        measure(i, route(11, 1, 6, 0x900, DRIVE[ua], short=True), -200 if i==61 else -170, width)
    for i, relay, bias in ((65,17,1), (66,13,6144)):
        measure(i, route(7, 10, 1, artifact_words(7, relay, False)[2]), 0, 50, bias=bias)
    measure(67, route(11, 10, 0, 0x900, short=True), 0, 50, bias=410)

    measure(68, route(7, 1, 7, 0x900, DRIVE[1]), -10000, 805)
    for i, (ohm, ua) in enumerate(((1000000,10), (100000,100), (10000,1000),
                                   (1000,10000), (100,10000)), 69):
        pin, relay = TAPS[ohm]
        mv = ohm*ua//1000
        measure(i, route(pin.bit_length(), 1, 4, relay, DRIVE[ua]),
                -mv, 5 + mv*(.09 if ohm==1000000 else .08))
    measure(74, route(12), 300, 305)
    if set(cases) != set(range(11,16)) | set(range(18,75)) or len(saved)!=17:
        raise ValueError("incomplete POST")
    lines = ["// Generated by tools/cpu1_post_table.py. DIAG numbers are one-based.",
             "static const struct post_case cases[75] = {"]
    return "\n".join(lines+[cases[i] for i in sorted(cases)]+["};",""])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true")
    args = parser.parse_args()
    text = generate()
    if sha256(text.split("\n", 1)[1].encode()).hexdigest() != BASELINE:
        raise SystemExit("review POST compatibility against v58")
    if args.write:
        HEADER.write_text(text, encoding="ascii", newline="\n")
    if HEADER.read_text(encoding="ascii") != text:
        raise SystemExit("stale POST descriptors")
    print("POST verified: 5 paired checks, 48 measurements, 9 ratios")
