"""Audit one worst min path per endpoint, in ps, under the common 100 ps guard."""
import argparse
from collections import Counter, defaultdict
import csv
from pathlib import Path
import re

if __package__:
    from .afe_sta import check_route, parse_timing, require_met
else:
    from afe_sta import check_route, parse_timing, require_met


def require(test, reason):
    if not test:
        raise ValueError(reason)


def ps(ns):
    return round(float(ns) * 1000)


def group(pin):
    p = pin.split("/")
    require(p[0] == "system_i", "unknown top "+pin)
    if p[1] == "ps7_axi_periph":
        if p[2] == "xbar":
            return "GP0.xbar." + (p[5] if p[5] in ("reg_slice_r", "addr_arbiter_inst") else "other")
        require(p[3] == "auto_pc", pin)
        channel = p[6]
        if channel == "SI_REG":
            return "GP0.pc.SI_REG."+p[7].split(".")[0]
        if "fifo" in p[7]:
            return "GP0.pc."+p[7]
        return "GP0.pc."+channel.split(".")[-1].split("_")[0]
    if p[1] == "dma_hp":
        require(p[3] == "auto_pc", pin)
        if "cmd" in p[7] and "queue" in p[7]:
            return "HP0.pc."+p[7].split(".")[-1]
        return "HP0.pc."+p[6].split(".")[-1]
    if p[1] == "afe":
        return "afe." + (p[3] if p[3].startswith(("u_", "result_path.")) else "other")
    if p[1] == "axi_dma":
        return "dma."+p[3].split(".")[-1]
    return p[1]


def blocks(path):
    header = []
    with path.open(encoding="utf-8", errors="replace") as f:
        for line in f:
            if line.startswith("Slack ("):
                require(not header, "truncated path")
                header = [line]
            elif header:
                header.append(line)
                if "User Uncertainty" in line:
                    yield "".join(header)
                    header = []
    require(not header, "missing user uncertainty")


def parse(header):
    def take(pattern):
        m = re.search(pattern, header)
        require(m, "missing "+pattern)
        return m[1]
    slack = ps(take(r"Slack \(MET\)\s*:\s*([\d.-]+)ns"))
    require(ps(take(r"User Uncertainty\s+\(UU\):\s+([\d.]+)ns")) == 100, "wrong guard")
    kind = take(r"Path Type:\s+(Hold|Removal) \(Min at \w+ Process Corner\)")
    src, dst = take(r"Source:\s+(\S+)"), take(r"Destination:\s+(\S+)")
    primitive = take(r"Destination:\s+\S+\s+\(\w+ edge-triggered cell (\S+)") if kind == "Hold" else "async"
    delay = ps(take(r"Data Path Delay:\s+([\d.-]+)ns"))
    logic = ps(take(r"logic ([\d.-]+)ns"))
    route = ps(take(r"route ([\d.-]+)ns"))
    require(abs(delay-logic-route) <= 1, "bad delay split")
    require(slack >= 0 and "Timing Exception:" not in header, "unexpected timing exception or violation")
    return dict(kind=kind, slack=slack, source=src, destination=dst, origin=group(src),
                block=group(dst), primitive=primitive, levels=int(take(r"Logic Levels:\s+(\d+)")),
                logic=logic, route=route, skew=ps(take(r"Clock Path Skew:\s+([\d.-]+)ns")),
                requirement=ps(take(r"Requirement:\s+([\d.-]+)ns")))


def coverage(rows, expected, worst):
    require(len(rows) == expected and min(r["slack"] for r in rows) == worst, "incomplete endpoint report")
    # Protected FIFO primitives have redacted names. Keep their multiplicity.
    visible = [r["destination"] for r in rows if "<hidden>" not in r["destination"]]
    require(len(set(visible)) == len(visible), "repeated visible endpoint")


def stats(rows):
    v = sorted(r["slack"] for r in rows)
    return dict(n=len(v), minimum=v[0], p01=v[(len(v)-1)//100], median=v[(len(v)-1)//2],
                **{f"lt{x}": sum(s < x for s in v) for x in (50, 80, 100, 120, 200)},
                direct=sum(r["levels"] == 0 for r in rows))


def write(path, rows):
    with path.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0]), lineterminator="\n")
        w.writeheader()
        w.writerows(rows)


def audit(folder):
    def read(name):
        return (folder/(name+".rpt")).read_text(encoding="utf-8", errors="replace")
    check_route(read("route"))
    drc = read("drc")
    require("Fully Routed" in drc and not re.search(r"LUTLP-1|Critical Warning|\| Error ", drc), "DRC")
    summary = {}
    for model in ("guarded", "timing"):
        checks, metrics = parse_timing(read(model), "clk_fpga_0")
        require_met(metrics)
        require(not checks["no_input_delay"] and not checks["no_output_delay"], "unbudgeted I/O")
        summary[model] = metrics
    g, n = summary["guarded"], summary["timing"]
    require(g["setup"] == n["setup"] and g["hold"][3] == n["hold"][3] and
            ps(n["hold"][0])-ps(g["hold"][0]) == 100, "inconsistent guard")
    rows = [parse(b) for b in blocks(folder/"endpoints.rpt")]
    coverage(rows, g["hold"][3], ps(g["hold"][0]))
    groups = defaultdict(list)
    for r in rows:
        groups[r["kind"], r["block"]].append(r)
    counts = Counter(r["kind"] for r in rows)
    for kind, token in (("Hold", "clk_fpga_0"), ("Removal", "**async_default**")):
        record = next((line for line in read("guarded").splitlines()
                       if line.startswith(token+" ") and len(line.split()) >= 11), None)
        require(record, "missing group "+token)
        fields = record.split()[1 if kind == "Hold" else 3:]
        require(counts[kind] == int(fields[7]), "group count mismatch")
        require(min(r["slack"] for r in rows if r["kind"] == kind) == ps(fields[4]), "group minimum")
    series = [dict(kind=k, block=b, **stats(group_rows)) for (k,b),group_rows in sorted(groups.items())]
    write(folder/"hold_ps.csv", rows)
    write(folder/"distribution_ps.csv", series)
    print(folder.name, "WNS", ps(g["setup"][0]), "WHS nominal", ps(n["hold"][0]), counts)
    for kind in counts:
        print(kind, stats([r for r in rows if r["kind"] == kind]))
    print(min(rows, key=lambda r:r["slack"]))
    return series


def comparison(left, right):
    def index(rows):
        return {(r["kind"], r["block"]): r for r in rows}
    a, b = index(left), index(right)
    require(a.keys() == b.keys(), "changed endpoint groups")
    out = []
    for key in sorted(a):
        require(a[key]["n"] == b[key]["n"], "changed group size "+str(key))
        row = dict(kind=key[0], block=key[1], n=a[key]["n"])
        for metric in ("minimum", "p01", "median", "lt50", "lt100", "lt200", "direct"):
            row[metric+"_before"] = a[key][metric]
            row[metric+"_after"] = b[key][metric]
        out.append(row)
    return out


if __name__ == "__main__":
    cli = argparse.ArgumentParser()
    cli.add_argument("folders", type=Path, nargs="+")
    cli.add_argument("--compare", type=Path, help="write before/after endpoint distributions, ps")
    args = cli.parse_args()
    series = [audit(folder) for folder in args.folders]
    if args.compare:
        require(len(series) == 2, "comparison requires two reports")
        write(args.compare, comparison(*series))
