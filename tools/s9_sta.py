"""Post-route checks for the isolated S9 and common PS7 checks."""
import argparse
import json
from pathlib import Path
import re
from zipfile import ZipFile

from afe_sta import parse_timing, require_met, check_route
from hold_audit import blocks, parse, ps, require, coverage, stats, write


def platform_checks(folder, read, bit):
    props = read("ps7")
    for key, value in {"ACT_FPGA0_PERIPHERAL_FREQMHZ": "50.000000", "UIPARAM_DDR_BUS_WIDTH": "16 Bit",
                       "DDR_RAM_HIGHADDR": "0x0FFFFFFF", "IRQ_F2P_MODE": "DIRECT"}.items():
        require(re.search(r"^CONFIG\.PCW_" + key + r"\s+\w+\s+false\s+" +
                          re.escape(value) + r"\s*$", props, re.M), key)
    with ZipFile(folder / "system.xsa") as xsa:
        require(xsa.read("system.bit") == (folder / bit).read_bytes(), "bit mismatch")
        divisors = re.findall(rb"mask_write 0XF8000170 \S+ (\S+)", xsa.read("ps7_init.tcl"))
        require(set(divisors) == {b"0x00400500"}, "PS7 init")
    nets_count = check_route(read("route"))
    drc = read("drc")
    require("Fully Routed" in drc and not re.search(r"LUTLP-1|Critical Warning|\| Error ", drc), "DRC")
    return nets_count


def audit(folder):
    def read(name):
        return (folder / (name + ".rpt")).read_text(encoding="utf-8", errors="replace")

    bd = folder / "project/s9.srcs/sources_1/bd/system/system.bd"
    design = json.loads(bd.read_text(encoding="utf-8"))["design"]
    require(set(design["interface_ports"]) == {"DDR", "FIXED_IO"} and not design.get("ports"), "PL pins")
    segments = design["addressing"]["/ps7"]["address_spaces"]["Data"]["segments"]
    require(list(segments.values()) == [dict(address_block="/afe/s_axi/reg0",
                                            offset="0x43C00000", range="4K")], "GP0")
    nets = [set(net["ports"]) for net in design["nets"].values()]
    require({"afe/irq", "ps7/IRQ_F2P"} in nets, "IRQ")
    require(any({"ps7/FCLK_CLK0", "afe/s_axi_aclk", "ps7/M_AXI_GP0_ACLK"} <= n for n in nets), "FCLK")
    for name, value, pins in (("idle", "1", {"afe/addt_i", "afe/stdt_i", "afe/m_axis_tready"}),
                              ("inactive", "0", {"afe/safe_req", "afe/ext_i", "afe/line_i"})):
        require(design["components"][name]["parameters"]["CONST_VAL"]["value"] == value
                and pins | {name + "/dout"} in nets, name)
    nets_count = platform_checks(folder, read, "s9_gp0.bit")
    summary = {}
    for model in ("guarded", "timing", "stress"):
        report = read(model)
        checks, m = parse_timing(report, "clk_fpga_0")
        require(not checks["no_input_delay"] and not checks["no_output_delay"], "I/O")
        if model != "stress":
            require_met(m)
        require("**async_default**" not in report and not re.search(r"^\s*(Recovery|Removal) +:", report, re.M),
                "new asynchronous paths need a separate audit")
        summary[model] = m
    g, n = summary["guarded"], summary["timing"]
    require(g["setup"] == n["setup"] and g["hold"][3] == n["hold"][3] and
            ps(n["hold"][0])-ps(g["hold"][0]) == 100, "hold guard")
    rows = [parse(b) for b in blocks(folder / "endpoints.rpt")]
    coverage(rows, g["hold"][3], ps(g["hold"][0]))
    require(all(r["kind"] == "Hold" for r in rows), "unexpected removal")
    write(folder / "hold.csv", rows)
    return dict(routed=nets_count, timing_ns=summary, guarded_ps=stats(rows),
                recovery_removal="N/A", worst=min(rows, key=lambda r: r["slack"]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("folder", type=Path)
    path = parser.parse_args().folder
    result = json.dumps(audit(path), indent=2)
    (path / "audit.json").write_text(result + "\n", encoding="utf-8")
    print(result)
