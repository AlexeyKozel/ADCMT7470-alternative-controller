"""C41 five-pin profile. Offline post-route checks and release of PL artifacts only."""
import argparse
from collections import Counter, defaultdict
import csv
from hashlib import sha256
import json
from pathlib import Path
import re
from zipfile import ZipFile, ZIP_DEFLATED

from afe_sta import parse_timing, require_met
from hold_audit import blocks, coverage, parse, ps, require, stats, write
from s9_sta import platform_checks

ROOT = Path(__file__).resolve().parents[1]


def topology(d):
    require(set(d["interface_ports"]) == {"DDR", "FIXED_IO"}, "PS ports")
    ports = {p: v["direction"] for p, v in d["ports"].items()}
    require(ports == dict(addt="I", stdt="I", cmdt="O", adrst="O", adtrg="O"), "AFE pins")
    segments = d["addressing"]["/ps7"]["address_spaces"]["Data"]["segments"]
    require(sorted((v["address_block"], v["offset"], v["range"]) for v in segments.values()) ==
            [("/afe/s_axi/reg0", "0x43C00000", "4K"), ("/axi_dma/S_AXI_LITE/Reg", "0x40400000", "64K")], "GP0")
    hp = d["addressing"]["/axi_dma"]["address_spaces"]["Data_S2MM"]["segments"]
    require(list(hp.values()) == [dict(address_block="/ps7/S_AXI_HP0/HP0_DDR_LOWOCM",
                                       offset="0x00000000", range="256M")], "HP0")
    nets = [set(n["ports"]) for n in d["nets"].values()]
    for path in ("afe/irq fabric_irqs/In0", "axi_dma/s2mm_introut fabric_irqs/In1",
                 "fabric_irqs/dout ps7/IRQ_F2P", "axi_dma/s2mm_prmry_reset_out_n afe/dma_resetn",
                 "inactive/dout afe/safe_req afe/ext_i afe/line_i",
                 "addt afe/addt_i", "stdt afe/stdt_i", "afe/cmdt_o pads/cmdt_i",
                 "afe/adrst_n_o pads/adrst_i", "afe/adtrg_n_o pads/adtrg_i",
                 "pads/cmdt cmdt", "pads/adrst adrst", "pads/adtrg adtrg"):
        require(set(path.split()) in nets, path)
    for path in ("ps7/FCLK_CLK0 ps7/M_AXI_GP0_ACLK afe/s_axi_aclk pads/clk ps7/S_AXI_HP0_ACLK "
                 "axi_dma/s_axi_lite_aclk axi_dma/m_axi_s2mm_aclk dma_hp/ACLK",
                 "rst_ps7_50M/peripheral_aresetn pads/resetn afe/s_axi_aresetn axi_dma/axi_resetn"):
        require(any(set(path.split()) <= n for n in nets), path)
    interfaces = [set(n["interface_ports"]) for n in d["interface_nets"].values()]
    for path in ("afe/m_axis axi_dma/S_AXIS_S2MM", "axi_dma/M_AXI_S2MM dma_hp/S00_AXI",
                 "dma_hp/M00_AXI ps7/S_AXI_HP0", "ps7/M_AXI_GP0 ps7_axi_periph/S00_AXI",
                 "ps7_axi_periph/M00_AXI afe/s_axi", "ps7_axi_periph/M01_AXI axi_dma/S_AXI_LITE"):
        require(set(path.split()) in interfaces, path)
    for cell, props in {
        "afe": dict(CLK_HZ=50000000, RESULT_DMA=1), "inactive": dict(CONST_VAL=0),
        "axi_dma": dict(c_include_mm2s=0, c_include_s2mm=1, c_include_sg=0, c_sg_length_width=16,
                        c_s_axis_s2mm_tdata_width=64, c_m_axi_s2mm_data_width=64, c_s2mm_burst_size=16),
    }.items():
        for key, value in props.items():
            require(d["components"][cell]["parameters"][key]["value"] == str(value), key)


def worst(text):
    slacks = re.findall(r"Slack \(MET\)\s*:\s*([0-9.]+)ns", text)
    require(slacks and "VIOLATED" not in text, "missing or failing timed path")
    return min(map(ps, slacks))


def pin_map(folder):
    console = (folder/"console.txt").read_text(errors="replace")
    names = re.findall(r"^S9_PINOUT (\S+)", console, re.M)
    # Archived s9d logs predate the profile marker.
    require(names in ([],["afe_pins.xdc"],["afe_pins_j6.xdc"]), "ambiguous pin profile")
    return ROOT/"hardware"/("antminer-signals-j6.csv" if names==["afe_pins_j6.xdc"]
                            else "antminer-signals.csv")


def pin_checks(folder, read):
    pinlist = (folder/"pins.txt").read_text().splitlines()
    result = {}
    require((folder/"init.txt").read_text().strip() == "system_i/pads/inst/released_reg FDRE 1'b0",
            "output power-up state")
    coverage_text = read("coverage")
    block = coverage_text.split("checking partial_input_delay (")[-1].split("checking ")[0]
    require(set(re.findall(r"^([a-z]+)\s*$",block,re.M)) == {"addt","stdt"}, "unexpected partial inputs")
    with pin_map(folder).open(encoding="utf-8-sig") as file:
        mapping = {row["signal"].lower(): row for row in csv.DictReader(file)}
    for pin in ("addt","stdt","cmdt","adrst","adtrg"):
        row = mapping[pin]
        direction = row["direction_at_controller"]
        require(direction == ("IN" if pin in ("addt","stdt") else "OUT"), pin)
        fields = [pin, row["fpga_pin"], direction, "LVCMOS33"]
        if direction == "OUT":
            fields += ["16","SLOW"]
        require(any(line.split()[:len(fields)] == fields for line in pinlist), "pinout "+pin)
        text = read(pin)
        require("MaxDelay Path 12.000ns -datapath_only" in text, pin+" path budget")
        require(re.search(r"^\| "+fields[1]+r" +\| "+pin+r" +\|[^\n]+?\| +34 +\|",read("pins"),re.M),
                pin+" bank")
        data = dict(pin=fields[1], slack_ps=worst(text))
        if direction == "IN":
            require(re.findall(r"Destination:\s+(\S+)", text) == [
                    f"system_i/afe/inst/u_core/u_{pin}/s1_reg/D"], pin+" fanout")
            for mode in ("min","max"):
                path = read(pin+"_sync_"+mode)
                require(f"u_{pin}/s1_reg/C" in path and f"u_{pin}/s2_reg/D" in path, pin+" CDC")
                data["sync_"+mode+"_ps"] = worst(path)
        else:
            driver = {"cmdt":"u_tx/line_reg/C", "adtrg":"adtrg_n_o_reg/C", "adrst":"adrst_n_o_reg/C"}
            starts = set(re.findall(r"Source:\s+(\S+)", text))
            require(starts == {"system_i/pads/inst/released_reg/C", "system_i/afe/inst/u_core/"+driver[pin]},
                    pin+" output sources")
        result[pin] = data
    return result


def group_slacks(text):
    result = {}
    for regex, keys in [(r"^clk_fpga_0\s+", ("Setup","Hold")),
                        (r"^\*\*async_default\*\*\s+clk_fpga_0\s+clk_fpga_0\s+", ("Recovery","Removal"))]:
        matches = re.findall(regex+r"(-?\d+\.\d+[^\n]*)", text, re.M)
        if not matches and keys[0] == "Recovery":
            continue
        require(len(matches)==1, "timing group "+keys[0])
        fields = matches[0].split()
        for key, i in zip(keys, (0,4)):
            result[key] = dict(slack_ps=ps(fields[i]), count=int(fields[i+3]))
            require(ps(fields[i])>=0 and int(fields[i+2])==0, key)
    return result


def audit(folder, *, write_reports=True):
    def read(name):
        return (folder / (name+".rpt")).read_text(encoding="utf-8", errors="replace")

    bd = folder/"project/s9.srcs/sources_1/bd/system/system.bd"
    topology(json.loads(bd.read_text(encoding="utf-8"))["design"])
    require(re.search(r"PCW_S_AXI_HP0_DATA_WIDTH\s+string\s+false\s+64\b", read("ps7")), "HP width")
    routed = platform_checks(folder, read, "s9_afe.bit")
    console = (folder/"console.txt").read_text(errors="replace")
    require("S9_DONE" in console and not re.search(r"^(CRITICAL WARNING|ERROR):",console,re.M),
            "unfinished build or critical warning")
    result = dict(routed=routed, pins=pin_checks(folder, read))
    if pin_map(folder).name=="antminer-signals-j6.csv":
        result["pin_profile"]="J7+J6"
    result["paths_ps"] = {name: worst(read(name)) for name in (
        "gp_IN_min", "gp_IN_max", "gp_OUT_min", "gp_OUT_max",
        "bank_max", "bank_min", "dma_max", "dma_min", "hp_IN_max", "hp_IN_min",
        "hp_OUT_max", "hp_OUT_min", "stream_max", "stream_min", "ready_max", "ready_min")}
    guarded, nominal = [group_slacks(read(name)) for name in ("guarded", "timing")]
    require(guarded.keys() == nominal.keys(), "changed timing groups")
    for kind, group in guarded.items():
        delta = nominal[kind]["slack_ps"] - group["slack_ps"]
        require(delta == (100 if kind in ("Removal","Hold") else 0)
                and nominal[kind]["count"] == group["count"], "guard "+kind)
    result["groups"] = guarded
    require(set(guarded)=={"Setup","Hold","Removal","Recovery"}, "missing timing group")
    require(guarded["Setup"]["count"]==guarded["Hold"]["count"] and
            guarded["Recovery"]["count"]==guarded["Removal"]["count"], "endpoint group counts")
    summary = {}
    for model in ("guarded", "timing", "stress"):
        text = read(model)
        checks, metrics = parse_timing(text, "clk_fpga_0", partial_inputs=2)
        require(checks.get("no_input_delay")==checks.get("no_output_delay")==0, "missing I/O delays")
        if model != "stress":
            require_met(metrics)
        summary[model] = metrics
    require(summary["guarded"]["setup"][3] == guarded["Setup"]["count"] +
            guarded["Recovery"]["count"] + 5, "unaccounted max endpoints")
    result["timing_ns"] = summary
    rows = [parse(b) for b in blocks(folder / "endpoints.rpt")]
    g, n = summary["guarded"], summary["timing"]
    coverage(rows, g["hold"][3], ps(g["hold"][0]))
    require(g["setup"] == n["setup"] and g["hold"][3] == n["hold"][3] and
            ps(n["hold"][0])-ps(g["hold"][0]) == 100, "hold guard")
    for kind in ("Hold","Removal"):
        group = [r for r in rows if r["kind"] == kind]
        require(len(group) == guarded.get(kind, {}).get("count",0), kind+" coverage")
        if group:
            require(min(r["slack"] for r in group) == guarded[kind]["slack_ps"], kind+" minimum")
    groups = defaultdict(list)
    for row in rows:
        groups[row["kind"], row["block"]].append(row)
    if write_reports:
        write(folder/"hold.csv", rows)
        write(folder/"distribution.csv", [dict(kind=k, block=b, **stats(v)) for (k,b),v in sorted(groups.items())])
    for kind in Counter(r["kind"] for r in rows):
        subset = [r for r in rows if r["kind"] == kind]
        result[kind] = dict(stats_ps=stats(subset), worst=min(subset, key=lambda x:x["slack"]))
    return result


def package(folder):
    # The D09 zImage/DTB pair and its RAM loader deliberately stay outside this kit.
    artifacts = ["s9_afe.bit", "s9_afe.bin", "system.xsa", "audit.json", "pins.txt",
                 "init.txt", "distribution.csv", "hold.csv"]
    artifacts += [p.name for p in sorted(folder.glob("*.rpt")) if p.name != "endpoints.rpt"]
    for name, marker in (("dma_sim/banks.log","RESULT PASS double bank"),
                         ("dma_sim/ip.log","HP0 PASS generated"),
                         ("gp0_sim/results.log","S9 PASS GP0 M00")):
        data = (folder/name).read_text(errors="replace")
        require(marker in data and "RESULT PASS" in data and "Fatal:" not in data and "ERROR:" not in data, name)
        artifacts.append(name)
    archive = folder/"s9-afe-pl.zip"
    with ZipFile(archive, "w", ZIP_DEFLATED) as z:
        for name in artifacts:
            z.writestr(name, (folder/name).read_bytes())
        z.write(folder/"project/s9.srcs/sources_1/bd/system/system.bd", "system.bd")
        z.write(pin_map(folder), "antminer-signals.csv")
        z.write(ROOT/"docs/antminer-afe-pl.md", "antminer-afe-pl.md")
        with ZipFile(folder/"system.xsa") as xsa:
            z.writestr("ps7_init.tcl", xsa.read("ps7_init.tcl"))
        z.writestr("SHA256SUMS", "".join(f"{sha256(z.read(n)).hexdigest()}  {n}\n" for n in z.namelist()))
    with ZipFile(archive) as z:
        require(z.testzip() is None, "corrupt archive")
    print(archive, sha256(archive.read_bytes()).hexdigest())


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("folder", type=Path)
    parser.add_argument("--package", action="store_true")
    args = parser.parse_args()
    folder = args.folder
    output = json.dumps(audit(folder), indent=2)
    (folder/"audit.json").write_text(output+"\n", encoding="utf-8")
    print(output)
    if args.package:
        package(folder)
