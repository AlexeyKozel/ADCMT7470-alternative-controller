"""Replay the numerical supplements with Python 3.11+. No device or network access."""
import argparse
import csv
from math import hypot, sqrt
from pathlib import Path
from statistics import mean, stdev

DATA = Path(__file__).resolve().parents[1] / "docs" / "research"
ORDER = (901, 902, 903, 905, 904, 905, 903, 902, 901)


def require(condition, label):
    if not condition:
        raise ValueError(label)


def rows(name, size):
    with (DATA / (name + ".csv")).open(encoding="ascii", newline="") as src:
        items = [{k: v if k == "route" else float(v) for k, v in row.items()}
                 for row in csv.DictReader(src)]
    require(len(items) == size, name)
    return items


def switching():
    items = rows("switching", 1600)
    traces = {}
    for current in (1, 10):
        for route in ("C", "R"):
            for aperture in (1, 200):
                key = current, route, aperture
                group = [r for r in items if (r["current_uA"], r["route"], r["aperture_ms"]) == key]
                t = [r["t_ms"] for r in group]
                require([r["sample"] for r in group] == list(range(1, 201))
                        and all(x < y for x, y in zip(t, t[1:])), key)
                d = [r["p3"] - r["reference"] for r in group]
                if aperture == 1:
                    require(t[15] < 0 < t[16] and all(r["reference"] == 6144000 for r in group), key)
                    traces[key] = t, [-x/409600 for x in d]
                else:
                    require(500 < t[0] < 501, key)
                    tail = mean(d[-50:])
                    y = [(x-tail)/81.92 for x in d]
                    traces[key] = [x/1000 for x in t], y
                    ppm = [(mean(sorted(d[i:i+10])[1:-1])/tail-1)*1e6 for i in range(141)]
                    first = max((i+1 for i, v in enumerate(ppm) if abs(v) > 5), default=0)
                    print(f"{current:2} uA {route}   first {y[0]:7.2f} pA   "
                          f"first 10 {ppm[0]:5.2f} ppm   5 ppm window starts at "
                          + (f"{t[first]/1000:.2f} s" if first < len(ppm) else "no qualifying window"))
    for j, key in enumerate(((1,"C",200), (1,"R",200), (10,"C",200), (10,"R",200))):
        require(round(traces[key][1][0], 2) == (117.80, 29.74, 105.96, 23.06)[j], key)
    return traces


def windows():
    data = rows("windows", 42)
    curves = {}
    for run in (1, 2):
        group = [r for r in data if r["run"] == run]
        require([r["skip"] for r in group] == list(range(21)), "window order")
        for stage in ("d16", "d7"):
            curves[run, stage] = [(r[stage]/group[-1][stage]-1)*1e6 for r in group]
        for skip in (0, 6):
            scale = group[0]["d16"]/group[skip]["d7"]
            ref = group[-1]["d16"]/group[-1]["d7"]
            print(f"v69 run {run}   C7 skip {skip}   10 Mohm scale change {(scale/ref-1)*1e6:+.3f} ppm")
        require(abs(curves[run, "d7"][6]) < 2 and max(map(abs, curves[run, "d16"])) < 1, run)
    return curves


def zeros():
    series = rows("zeros", 7)
    for i, r in enumerate(series):
        delta = r["v77_read_uV"] - (r["v77_z1_uV"] + r["v77_z2_uV"])/2
        require(r["ohms"] == 10**(i+1) and abs(delta-r["v77_residual_uV"]) <= .0011, i)
    print("v77 largest absolute residual, uV", max(abs(r["v77_residual_uV"]) for r in series))
    return series


def closure(groups, corrected, start=2, end=41):
    # Interpolate repeats to the central block. The two directions share this block.
    point = []
    for group in groups:
        part = group[start-1:end]
        values = [r["signal"]-r["zero"] + (r["correction_delta"] if corrected else 0) for r in part]
        point.append((mean(r["t_s"] for r in part), mean(values), stdev(values)/sqrt(len(values))))

    def combine(i):
        (ta, a, sa), (tb, b, sb) = point[i], point[-1-i]
        w = (point[4][0]-ta)/(tb-ta)
        require(0 < w < 1, "time order")
        return (1-w)*a+w*b, hypot((1-w)*sa, w*sb)

    (_, low, sd) = point[4]
    x, y, z = (combine(i) for i in (1, 2, 3))
    ratio = low*y[0]/(x[0]*z[0])
    rel = hypot(sd/low, *(s/v for v, s in (x,y,z)))
    return (ratio-1)*1e6, abs(ratio)*1e6*rel


def ladder():
    items = rows("ladder", 738)
    results = {}
    for bank, expected in ((16, (-24.83039, 2.15522)), (18, (-23.73538, 3.25090))):
        record = [r for r in items if r["bank"] == bank]
        times = [r["t_s"] for r in record]
        require(len(record) == 369 and all(a < b for a,b in zip(times,times[1:])), bank)
        groups = [record[i:i+41] for i in range(0, 369, 41)]
        for step, (selector, group) in enumerate(zip(ORDER, groups), 1):
            require(all((r["step"],r["selector"],r["pair"]) == (step,selector,n)
                        for n,r in enumerate(group,1)), (bank,step))
        for corrected in (False, True):
            e, se = closure(groups, corrected)
            require(abs(e-expected[corrected]) < .00001, (bank, corrected, e))
            parts = [closure(groups, corrected, i, i+9)[0] for i in (2,12,22,32)]
            results[bank, corrected] = e, se, parts
            print(f"v83 bank {bank}   correction {int(corrected)}   {e:+.5f} +/- {se:.5f} ppm")
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--plots", type=Path, help="Render SVGs here with Matplotlib")
    args = parser.parse_args()
    traces, curves, offsets, results = switching(), windows(), zeros(), ladder()
    controls = rows("controls", 4)
    for r in controls:
        require((abs(r["replay_ppm"]) < abs(r["raw_ppm"])) == (r["input_mV"] < 0), r)
    if args.plots:
        render(args.plots, traces, curves, offsets, results, controls)


def render(dest, traces, curves, offsets, results, controls):
    import matplotlib as mpl
    mpl.use("Agg")
    import matplotlib.pyplot as plt
    mpl.rcdefaults()
    navy, teal, amber, gray = "#172f49", "#02766c", "#b7471a", "#58718b"
    mpl.rcParams.update({"svg.fonttype": "none", "svg.hashsalt": "7470",
                         "axes.spines.top": False, "axes.spines.right": False,
                         "axes.edgecolor": "#becbd6", "xtick.color": navy, "ytick.color": navy,
                         "axes.labelcolor": navy, "text.color": navy, "font.size": 11,
                         "axes.titleweight": "bold", "axes.titlelocation": "left",
                         "lines.linewidth": 2, "legend.frameon": False})
    dest.mkdir(parents=True, exist_ok=True)

    def panels(title, sub, height=4.8):
        fig, ax = plt.subplots(1, 2, figsize=(11.6, height))
        fig.text(.07, .91, title, size=17, weight="bold")
        fig.text(.07, .84, sub, color=gray)
        fig.subplots_adjust(left=.085, bottom=.16, top=.7, right=.97, wspace=.32)
        for a in ax:
            a.set_axisbelow(True)
            a.grid(axis="y", color="#e1e8ed")
        return fig, ax

    def save(name):
        path = dest/(name+".svg")
        fig.savefig(path, metadata={"Date": None, "Title": fig.texts[0].get_text()})
        plt.close(fig)
        # Matplotlib leaves spaces before newlines within multi-line path data.
        path.write_bytes(b"".join(line.rstrip()+b"\n" for line in path.read_bytes().splitlines()))

    fig, (a,b) = panels("Two ways to connect the same 1 MΩ load",
                        "v67    /    1 µA setting    /    ×1    /    Separate acquisitions at each aperture")
    a.set_title("First apertures   ·   1 ms, AZ off")
    b.set_title("Approach to the late mean   ·   200 ms, AZ on")
    for mode, color, label in (("C",amber,"Enable by command"), ("R",teal,"Close K6")):
        t,y = traces[1,mode,1]
        a.plot(t[16:25], y[16:25], "o-", color=color, label=label, ms=5)
        t,y = traces[1,mode,200]
        b.plot(t, y, ".-", color=color, lw=1.5, ms=5)
    a.set(xlabel="Time from command (ms)", ylabel="Nominal voltage (V)", ylim=(-14,.1))
    a.legend(loc="lower right", fontsize=10)
    b.set(xlabel="Time from command (s, logarithmic)", ylabel="Equivalent current difference (pA)",
          xscale="log", ylim=(-8,125))
    b.set_xticks([.5,1,3,10,30,100],["0.5","1","3","10","30","100"])
    save("switching")

    fig, axes = panels("How much of the loaded interval should we keep?",
                       "v69    /    Ten-pair sliding mean relative to pairs 21–30    /    A separate trim on each phase")
    for axis, key, label, chosen in zip(axes, ("d16","d7"), ("C16   ·   10 µA, ×1","C7   ·   1 µA, ×10"), (0,6)):
        axis.set_title(label)
        axis.axhline(2, ls="--", color=gray, lw=1)
        for run, color in ((1, navy), (2, teal)):
            vals = curves[run,key]
            axis.plot(range(21), vals, ".-", color=color, label=f"Run {run}")
            axis.scatter(chosen, vals[chosen], s=85, marker="D", color=amber, zorder=4)
        axis.set(xlabel="Pairs skipped", ylabel="Difference (ppm)", ylim=(-.22,5.55))
        axis.set_xticks([0,3,6,9,12,15,18,20])
        axis.text(10,2.18,"2 ppm target",color=gray,fontsize=10)
        axis.text(10,3.55,f"Keep pairs {chosen+1}–{chosen+10}", color=amber,weight="bold")
    axes[0].legend(loc="upper left", ncol=2, fontsize=10)
    save("windows")

    fig, axes = panels("Does a calibrated short read zero?",
                       "FRONT    /    Four-wire short    /    Ordinary reading minus estimated zero, in input voltage")
    labels = ["10 Ω","100 Ω","1 kΩ","10 kΩ","100 kΩ","1 MΩ","10 MΩ"]
    for axis, title in zip(axes,("v76   ·   Redistribute the same 10 ms", "v77   ·   Share the read cycle")):
        axis.set_title(title)
        axis.axvline(0,color=gray,lw=1)
        axis.set_yticks(range(7), labels)
        axis.set(xlabel="Residual (µV)", xlim=(-1.32,1.05), ylim=(6.55,-1.7))
    for axis,key,color,mark,lab in ((axes[0],"v76_10_0_uV",amber,"o","10 / 0 ms"),
                                    (axes[0],"v76_5_5_uV",navy,"s","5 / 5 ms"),
                                    (axes[1],"v77_residual_uV",teal,"D","Bracketed zero")):
        axis.plot([r[key] for r in offsets], range(7), mark, ms=7, color=color, label=lab)
        axis.legend(loc="upper left", ncol=2, fontsize=10)
    save("zeros")

    fig, (a,b) = panels("An improved internal check can hide a worse result elsewhere",
                        "Difference in ppm of the low reading    /    Each row replays the same pairs twice    /    Scales differ")
    for axis, name in ((a,"v83   ·   Internal taps"), (b,"v81   ·   External 100 Ω, held out")):
        axis.set_title(name)
        axis.grid(False)
        axis.axvline(0,color=gray,ls="--",lw=1)
        axis.set_xlabel("Closure error (ppm)")
    for axis, labels, values in (
        (a, ["Before ACAL", "After ZCAL"], [(results[k,False][0],results[k,True][0]) for k in (16,18)]),
        (b, ["−10 mV   ×1/10","−10 mV   ×10/100","+10 mV   ×1/10","+10 mV   ×10/100"],
         [(r["raw_ppm"],r["replay_ppm"]) for r in controls])):
        for i, (x,y) in enumerate(values):
            axis.plot([x,y],[i,i], color="#acbcc9",lw=2)
            axis.plot(x,i,"o",color=amber,ms=8,label="Raw" if not i else None)
            axis.plot(y,i,"D",color=teal,ms=7,label="With #8306" if not i else None)
            axis.text(.015,i-.19,labels[i],transform=axis.get_yaxis_transform(),fontsize=10)
            axis.text(.98,i-.19,f"{x:+.2f} → {y:+.2f}",transform=axis.get_yaxis_transform(),
                      ha="right",weight="bold",fontsize=10)
        axis.set(yticks=[], ylim=(len(values)-.6,-.72))
        axis.margins(x=.08)
    a.legend(loc="lower center", bbox_to_anchor=(.5,.37), ncol=2, fontsize=10)
    save("closure")


if __name__ == "__main__":
    main()
