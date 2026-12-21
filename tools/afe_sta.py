"""Check post-route timing, clock coverage and routing from Vivado reports."""
from pathlib import Path
import argparse
import re
import math

CHECKS = ("no_clock", "constant_clock", "pulse_width_clock",
          "unconstrained_internal_endpoints", "multiple_clock", "generated_clocks",
          "loops", "partial_input_delay", "partial_output_delay", "latch_loops")
ASYNC = {"addt_i", "stdt_i", "ext_i", "line_i"}
BOARD = {"cmdt_o", "adrst_n_o", "adtrg_n_o", "complete_o", "irq"}


def parse_timing(text, clock="clk", *, partial_inputs=0):
    """Default to full coverage. Async I/O callers must verify exact names and max paths."""
    if not re.search("^" + re.escape(clock) + r"\s+\{[^}]+\}\s+20\.000\s+50\.000\s*$", text, re.M):
        raise ValueError("expected clk at 50 MHz")
    checks = {name:int(value) for name,value in
              re.findall(r"checking (\w+) \((\d+)\)",text)}
    expected = dict(partial_input_delay=partial_inputs)
    for check in CHECKS:
        if checks.get(check) != expected.get(check, 0):
            raise ValueError(f"{check} missing or unexpected count")
    summary = re.search(r"^\s*WNS\(ns\).*TPWS Total Endpoints *\n[^\n]*\n([^\n]+)", text, re.M)
    if not summary:
        raise ValueError("missing timing summary")
    fields = summary[1].split()
    if len(fields)!=12:
        raise ValueError("bad timing summary")
    result = {}
    for i,kind in enumerate(("setup","hold","pulse")):
        worst, total, failed, endpoints = fields[4*i:4*i+4]
        values = (float(worst),float(total),int(failed),int(endpoints))
        if not all(map(math.isfinite,values)) or values[3]<=0:
            raise ValueError(kind + " missing endpoints or nonfinite slack")
        result[kind] = values
    return checks, result


def require_met(metrics):
    for kind,(slack,total,failed,_) in metrics.items():
        if slack<0 or total!=0 or failed!=0:
            raise ValueError(f"{kind}: slack={slack} total={total} failed={failed}")


def check_route(text):
    def count(label):
        m = re.search(r"# of "+label+r"\.+\s*:\s*(\d+)",text)
        if not m:
            raise ValueError("missing routing field: "+label)
        return int(m[1])
    nets = count("routable nets")
    if not nets or nets!=count("fully routed nets") or count("nets with routing errors"):
        raise ValueError("incomplete routing")
    return nets


def check_ports(text, checks):
    for direction,allowed in (("input",ASYNC),("output",BOARD)):
        name = f"no_{direction}_delay"
        block = text.split("checking "+name+" (")[-1].split("checking ")[0]
        names = set(re.findall(r"^([a-zA-Z_]\w*(?:\[\d+\])?)\s*$",block,re.M))
        if names!=allowed or checks.get(name)!=len(allowed):
            raise ValueError(f"unbudgeted {direction}: {sorted(names)}")


def worst_path(text):
    """Report the actual endpoints instead of inferring the path from names."""
    def take(pattern):
        match = re.search(pattern,text)
        if not match:
            raise ValueError(f"missing path field: {pattern}")
        return match[1]
    return (take(r"Source:\s+(\S+)"),take(r"Destination:\s+(\S+)"),
            int(take(r"Logic Levels:\s+(\d+)")),float(take(r"Data Path Delay:\s+([0-9.]+)ns")))


def check_boundary(report, side):
    endpoint = "Source" if side=="in" else "Destination"
    register = "launch_reg" if side=="in" else "observed_reg"
    if not re.search(rf"{endpoint}:\s+[^\s]*{register}",report):
        raise ValueError(f"missing {side} register paths")
    match = re.search(r"Slack \(MET\)\s*:\s*([-0-9.]+)ns",report)
    if not match or "VIOLATED" in report or float(match[1]) < 0:
        raise ValueError("invalid shell path slack")
    return float(match[1])


def audit(path, constrained, shell=False):
    def read(name):
        return (path/name).read_text(encoding="utf-8",errors="replace")
    drc = read("drc.rpt")
    if "Fully Routed" not in drc or re.search(r"LUTLP-1|Critical Warning|\| Error ",drc):
        raise ValueError("DRC or routing failure")
    print("routed",check_route(read("route.rpt")))
    checks,metrics = parse_timing(read("timing.rpt"))
    print("implementation",metrics)
    for name in ("setup", "hold"):
        src,dst,levels,delay = worst_path(read(name+".rpt"))
        print(f"{name}: {src} -> {dst}, {levels} levels, {delay:.3f} ns data")
    require_met(metrics)
    if shell:
        for side in ("in","out"):
            for delay in ("max","min"):
                slack = check_boundary(read(f"shell_{side}_{delay}.rpt"),side)
                print(side, delay, slack)
        print("PASS registered shell only, outer ports not timed",
              checks["no_input_delay"],checks["no_output_delay"])
        return
    if constrained:
        check_ports(read("coverage.rpt"),checks)
    else:
        print("OOC unbudgeted inputs/outputs",checks["no_input_delay"],checks["no_output_delay"])
    coverage,stress = parse_timing(read("axi_budget.rpt"))
    check_ports(read("axi_coverage.rpt"),coverage)
    print("AXI sensitivity",stress)
    try:
        require_met(stress)
    except ValueError as exc:
        if constrained:
            raise
        print("WARNING: post-route AXI budget fails:",exc)
    print("PASS", "AXI budget applied before place" if constrained else "internal timing only")


if __name__=="__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("folder", type=Path)
    profile = parser.add_mutually_exclusive_group()
    profile.add_argument("--constrained",action="store_true")
    profile.add_argument("--shell",action="store_true")
    args = parser.parse_args()
    audit(args.folder,args.constrained,args.shell)
