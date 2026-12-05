"""Tables of the step A table points from their synthesis reports
(build/asic/table/<point>/), as markdown on stdout.

Usage: report.py BUILD_TABLE_DIR [MGD_RAW_CSV [TIGHT_BUILD_DIR]]

MGD_RAW_CSV is a saved compare_modes.py raw.csv of the mgd16-hash experiment;
its dual_pool_merge_hash rows at DgD8way's tracking bits give the pool's table
searches per demand. TIGHT_BUILD_DIR holds some points rebuilt at a tighter
clock (table.mk's TABLE_CLOCK_NS), whose lookup paths are then listed. Every number is "Sky130 synthesis; SRAM from CACTI
(fakeram)": macro area, leakage, energy and timing come from CACTI through
fakeram, standard cells from Genus at ss_100C_1v60.
"""
import csv
import re
import statistics
import sys
from pathlib import Path

import points as P

LABEL = "Sky130 synthesis; SRAM from CACTI (fakeram)"
PATH_LABEL = ("macro timing from CACTI at one corner; path differences between modes mostly "
              "reflect bank width and depth")


def read_point(root, pt):
    run = root / pt.name / "syn-rundir" / "reports"
    r = {"pt": pt}
    macro_area = macro_leak = macro_n = 0
    for line in (run / "final_gates.rpt").read_text().splitlines():
        f = line.split()
        # The cell list's macro rows (the type summary repeats them, ending in a percent).
        if len(f) == 6 and f[0].startswith("fakeram_") and f[4] == f[0]:
            macro_n += int(f[1])
            macro_area += float(f[2])
            macro_leak += float(f[3])
        if len(f) == 4 and f[0] == "total":
            total_area, total_leak = float(f[2]), float(f[3])
    expect = pt.banks[0] if pt.banks else 0
    if macro_n != expect:
        sys.exit(f"{pt.name}: {macro_n} macros in final_gates.rpt, expected {expect}")
    hier = {}
    for line in (run / "final_area.rpt").read_text().splitlines():
        f = line.split()
        if f and f[0] in ("dgc_dir_table_syn", "u_table", "u_mem"):
            hier.setdefault(f[0], [float(x) for x in f[-4:]])  # cells, cell, net, total
    r["macro_area"] = macro_area
    r["logic_area"] = total_area - macro_area
    r["lookup_area"] = hier["u_table"][1] - hier["u_mem"][1]
    r["net_area"] = hier["dgc_dir_table_syn"][2]
    r["macro_leak"] = macro_leak / 1e6  # nW to mW
    r["logic_leak"] = (total_leak - macro_leak) / 1e6
    r["lookup"] = path(run / "extra" / "lookup.rpt")
    r["reg2reg"] = path(run / "extra" / "reg2reg.rpt")
    r["read_pj"] = r["write_pj"] = r["access_ns"] = r["cycle_ns"] = None
    if pt.banks:
        out = root / pt.name / "sram_generator-rundir" / "results" / pt.macro_name / "cacti.cfg.out"
        f = [x.strip() for x in out.read_text().splitlines()[-1].split(",")]
        n = pt.banks[0]
        r["access_ns"], r["cycle_ns"] = float(f[4]), float(f[5])
        r["read_pj"], r["write_pj"] = n * float(f[7]) * 1000, n * float(f[8]) * 1000
        # Genus reads the macros' area and leakage from fakeram's .lib, which copies
        # CACTI's (area snapped to the placement grid).
        cacti_leak, cacti_area = n * float(f[9]), n * float(f[10])
        if abs(macro_leak / 1e6 - cacti_leak) > 0.01 * cacti_leak or \
                abs(macro_area / 1e6 - cacti_area) > 0.02 * cacti_area:
            sys.exit(f"{pt.name}: macro area or leakage differs from cacti.cfg.out")
    return r


def path(rpt):
    text = rpt.read_text() if rpt.exists() else ""
    d = re.search(r"Data Path:-\s*(\d+)", text)
    s = re.search(r"Slack:=\s*(-?\d+)", text)
    if not d:
        return None
    return int(d.group(1)) / 1000, int(s.group(1)) / 1000


def fmt(x, digits=3):
    return "-" if x is None else f"{x:,.{digits}f}"


def area_mm2(r):
    return (r["macro_area"] + r["logic_area"]) / 1e6


def leak_mw(r):
    return r["macro_leak"] + r["logic_leak"]


KINDS = [
    ("Line table (line mode; dual's line table)", "line", 5),
    ("Region table (coarse region mode)", "region", 5),
    ("Dual region table", "dual_region", 5),
    ("Shared pool", "pool", 5),
    ("Sectored region table", "sectored", 5),
    ("MGD hand configurations (A = 16, 8 ways)", None, 16),
    ("Region buffer, per agent (8 ways)", "buffer", 5),
    ("Owner bypass table, per agent", "bypass", 5),
]


def point_tables(res):
    print(f"Label: {LABEL}. Paths: {PATH_LABEL}. At the 20 ns clock every path meets "
          "timing and Genus sizes for area, so the read path column shows how Genus "
          "happened to build each lookup, not how fast it can be: do not compare it "
          "across points (the 5 ns table does that). Areas are cell areas; net "
          "area (wire-load estimate) is apart. Logic includes the registered boundary "
          "(write word, key, outputs) and one tie cell per write-mask bit of each "
          "macro.\n")
    for title, kind, agents in KINDS:
        rows = [r for r in res.values()
                if (r["pt"].kind == kind and r["pt"].agents == agents) or
                (kind is None and r["pt"].agents == agents)]
        print(f"### {title}\n")
        print("| Point | Sets x ways | Word bits | Banks x depth x width | Macro bits | Tracking bits "
              "| Macro mm² | Logic mm² (lookup) | Net mm² | Total mm² | Read path ns (slack) "
              "| Worst reg-reg ns | Macro access / cycle ns | Leakage mW macro + logic | Read pJ "
              "| Write pJ |")
        print("| --- " * 16 + "|")
        for r in rows:
            pt = r["pt"]
            shape = f"{pt.banks[0]} x {pt.sets} x {pt.banks[1]}" if pt.banks else "flip-flops"
            lp = f"{r['lookup'][0]:.2f} ({r['lookup'][1]:+.2f})" if r["lookup"] else "- (no macro)"
            rr = f"{r['reg2reg'][0]:.2f} ({r['reg2reg'][1]:+.2f})" if r["reg2reg"] else "-"
            print(f"| {pt.name} | {pt.sets} x {pt.ways} | {pt.word_bits} | {shape} | "
                  f"{pt.macro_bits:,} | {pt.tracking_bits:,} | {fmt(r['macro_area'] / 1e6)} | "
                  f"{fmt(r['logic_area'] / 1e6, 4)} ({fmt(r['lookup_area'] / 1e6, 4)}) | "
                  f"{fmt(r['net_area'] / 1e6, 4)} | {fmt(area_mm2(r))} | {lp} | {rr} | "
                  f"{fmt(r['access_ns'], 2)} / {fmt(r['cycle_ns'], 2)} | {fmt(r['macro_leak'], 3)} + {fmt(r['logic_leak'], 4)} | "
                  f"{fmt(r['read_pj'], 1)} | {fmt(r['write_pj'], 1)} |")
        print()


def bracket(res, kind, budget):
    """The equal-bits set count and the point(s) at its power-of-two brackets.
    Line mode's own table defines B, so a point at exactly the budget is it."""
    exact = [r for r in res.values() if r["pt"].kind == kind and r["pt"].agents == 5
             and r["pt"].tracking_bits == budget]
    if exact:
        return exact[0]["pt"].sets, exact
    s_eq = P.equal_bits_sets(kind, budget)
    if s_eq == 0:
        return s_eq, []
    lo = 1 << (s_eq.bit_length() - 1)
    sets = [lo] if lo == s_eq else [lo, 2 * lo]
    pts = [r for r in res.values() if r["pt"].kind == kind and r["pt"].agents == 5
           and r["pt"].sets in sets]
    return s_eq, sorted(pts, key=lambda r: r["pt"].sets)


def interpolate(rs, bits, value):
    if len(rs) == 1:
        return value(rs[0])
    (a, b) = rs
    ta, tb = a["pt"].tracking_bits, b["pt"].tracking_bits
    return value(a) + (value(b) - value(a)) * (bits - ta) / (tb - ta)


def equal_bits(res):
    print("### Equal bits: brackets and interpolation\n")
    print("Each mode's table at the equal-bits set count S (metrics' equal-budget rule) "
          "lies between two power-of-two synthesized points. Area and leakage at S are "
          "linear interpolations in tracking bits between the brackets (labeled "
          "\"interp.\"); read and write energy per access and the read path are given per "
          "bracket only. Dual is its line table plus its region table, each at B/2. "
          "\"/ line\" divides by line mode's table at the same budget, which needs no "
          "interpolation. " + LABEL + ".\n")
    print("| Budget | Mode | Table | Target bits | S (tracking bits) | Bracket: sets, tracking / target, "
          "total mm², leakage mW, read pJ, write pJ, read path ns | Interp. total mm² | "
          "Interp. leakage mW | / line area | / line leakage |")
    print("| --- " * 10 + "|")
    for factor, label in ((1, "x1"), (0.5, "x0.5"), (0.25, "x0.25")):
        B = P.headline_budget(factor)
        line = [r for r in res.values() if r["pt"].name == f"line-s{int(factor * 32768) // 16}"][0]
        modes = [("line", [("line", B)]), ("region", [("region", B)]),
                 ("sectored", [("sectored", B)]),
                 ("dual", [("line", B / 2), ("dual_region", B / 2)]), ("pool", [("pool", B)])]
        for mode, tables in modes:
            area_sum = leak_sum = 0
            for kind, target in tables:
                s_eq, rs = bracket(res, kind, target)
                bits = P.Point("", kind, s_eq, 16).tracking_bits
                desc = "; ".join(
                    f"{r['pt'].sets}: {r['pt'].tracking_bits / target:.3f}, {area_mm2(r):.3f}, "
                    f"{leak_mw(r):.2f}, {fmt(r['read_pj'], 1)}, {fmt(r['write_pj'], 1)}, "
                    f"{r['lookup'][0]:.2f}" for r in rs)
                a = interpolate(rs, bits, area_mm2)
                l = interpolate(rs, bits, leak_mw)
                area_sum += a
                leak_sum += l
                print(f"| {label} | {mode} | {kind} | {target:,.0f} | {s_eq} ({bits:,}) | {desc} | "
                      f"{a:.3f} | {l:.2f} | | |")
            print(f"| {label} | {mode} | **sum** | {B:,} | | | **{area_sum:.3f}** | "
                  f"**{leak_sum:.2f}** | {area_sum / area_mm2(line):.3f} | "
                  f"{leak_sum / leak_mw(line):.3f} |")
    print()


def mgd(res, raw_csv):
    print("### MGD Table 3 row\n")
    rows = {n: res[n] for n in ("mgd-sparse1x", "mgd-sparse2x", "mgd-sparse0.5x", "mgd-dgd8way")}
    base = rows["mgd-sparse1x"]
    reads = None
    if raw_csv:
        data = [r for r in csv.DictReader(open(raw_csv))
                if r["mode"] == "dual_pool_merge_hash"
                and int(r["tracking_bits"]) == P.BY_NAME["mgd-dgd8way"].tracking_bits]
        per = [(int(r["directory_line_probes.demand"]) + int(r["directory_region_probes.demand"]))
               / int(r["directory_demand_lookups"]) for r in data]
        internal = [(int(r["directory_line_probes.internal"])
                     + int(r["directory_region_probes.internal"]))
                    / int(r["directory_demand_lookups"]) for r in data]
        reads = statistics.mean(per)
        print(f"Pool searches per demand, from {raw_csv} (mode dual_pool_merge_hash, "
              f"tracking bits {P.BY_NAME['mgd-dgd8way'].tracking_bits:,}, {len(data)} runs): "
              f"demand-class searches per demand {statistics.mean(per):.3f} "
              f"(min {min(per):.3f}, max {max(per):.3f}); internal searches (lazy merge) per "
              f"demand {statistics.mean(internal):.3f} (min {min(internal):.3f}, max "
              f"{max(internal):.3f}), not included. Model-only counters on synthetic "
              "workloads. Each search is counted as one set read, an upper bound: a pool "
              "demand whose line and region entries share a set reads it once.\n")
    print("| Config | Sets x ways | Total mm² | Macro mm² | Read pJ / access | Reads / demand "
          "| Read pJ / demand | Leakage mW | Area / Sparse1x | Read energy / access / Sparse1x "
          "| Read energy / demand / Sparse1x | Leakage / Sparse1x | MGD Table 3 (area / energy / leakage) |")
    print("| --- " * 14 + "|")
    paper = {"mgd-sparse1x": "1 / 1 / 1", "mgd-sparse2x": "1.75 / 1.55 / 1.64",
             "mgd-sparse0.5x": "not in Table 3", "mgd-dgd8way": "0.59 / 0.65 / 0.67"}
    for name, r in rows.items():
        rd = (reads if name == "mgd-dgd8way" else 1.0) if reads is not None else None
        per_demand = rd * r["read_pj"] if rd is not None else None
        base_demand = base["read_pj"]
        print(f"| {name} | {r['pt'].sets} x {r['pt'].ways} | {area_mm2(r):.3f} | "
              f"{r['macro_area'] / 1e6:.3f} | {r['read_pj']:.1f} | {fmt(rd, 3)} | {fmt(per_demand, 1)} | "
              f"{leak_mw(r):.2f} | {area_mm2(r) / area_mm2(base):.2f} | "
              f"{r['read_pj'] / base['read_pj']:.2f} | "
              f"{fmt(per_demand / base_demand if per_demand else None, 2)} | "
              f"{leak_mw(r) / leak_mw(base):.2f} | {paper[name]} |")
    print(f"\n{LABEL}. Read energy per access is CACTI's, summed over the banks; per demand "
          "it is reads per demand times that (line mode reads one set per demand). "
          f"Sparse2x's 16,384-word macro has a CACTI cycle of {rows['mgd-sparse2x']['cycle_ns']:.2f} "
          "ns, within the 20 ns clock and a 10 ns one.\n")


def hsc(res):
    print("### HSC storage comparison\n")
    print("region_buffer_charged: one coarse region table within B minus the five agents' "
          "region buffers (metrics \"Region buffer storage\"), interpolated as above, plus "
          "five buffers. HSC's own ratio is 238 KB over 820 KB = 0.290 (Table 1; not "
          f"iso-storage). {LABEL}.\n")
    line_x1 = res["line-s2048"]
    B1 = P.headline_budget(1)
    region_x1 = None
    s_eq, rs = bracket(res, "region", B1)
    region_x1 = interpolate(rs, P.Point("", "region", s_eq, 16).tracking_bits, area_mm2)
    print("| Buffer entries | Budget | Region table B - buffers | Region S (tracking bits) | "
          "Brackets (sets: total mm²) | Region table mm² (interp.) | Five buffers mm² | Total mm² "
          "| Tracking bits / line x1 B | Area / line x1 | Area / line same budget | Area / region x1 (interp.) |")
    print("| --- " * 12 + "|")
    for entries in (1024, 4096):
        buf = res[f"buffer-e{entries}"]
        buf_bits = 5 * buf["pt"].tracking_bits
        for factor, label in ((0.25, "x0.25"), (0.75, "x0.75")):
            B = P.headline_budget(factor)
            table_budget = B - buf_bits
            s_eq, rs = bracket(res, "region", table_budget) if table_budget > 0 else (0, [])
            if s_eq == 0 or not rs:
                print(f"| {entries} | {label} | {table_budget:,} | no set fits | | | | | | | | |")
                continue
            bits = P.Point("", "region", s_eq, 16).tracking_bits
            table = interpolate(rs, bits, area_mm2)
            total = table + 5 * area_mm2(buf)
            same = P.Point("", "line", int(factor * 32768) // 16, 16)
            same_area = None
            if same.sets & (same.sets - 1) == 0:
                same_area = area_mm2(res[f"line-s{same.sets}"])
            desc = "; ".join(f"{r['pt'].sets}: {area_mm2(r):.3f}" for r in rs)
            print(f"| {entries} | {label} | {table_budget:,} | {s_eq} ({bits:,}) | {desc} | "
                  f"{table:.3f} | {5 * area_mm2(buf):.3f} | {total:.3f} | "
                  f"{(bits + buf_bits) / B1:.3f} | {total / area_mm2(line_x1):.3f} | "
                  f"{fmt(total / same_area if same_area else None)} | {total / region_x1:.3f} |")
    print("\nx0.75's line table (1,536 sets) is not a power of two, so it has no synthesized "
          "point for the same-budget column.\n")


def tight_paths(res, root):
    """The points rebuilt at a tighter clock: their lookup paths, which Genus then
    shortens as far as it can, beside the 20 ns build's area."""
    names = [pt.name for pt in P.POINTS if (root / pt.name / "syn-rundir" / "reports" / "extra"
                                            / "lookup.rpt").exists()]
    sdc = next((root / names[0] / "syn-rundir").glob("*.mapped.sdc")).read_text()
    clock = float(re.search(r"-period ([\d.]+)", sdc).group(1))
    print(f"### Lookup paths at a {clock:g} ns clock\n")
    print(f"The same points rebuilt at {clock:g} ns (`TABLE_CLOCK_NS`), so Genus shortens "
          "the lookup until it meets the clock or can do no more; negative slack means it "
          "could not. Paths only: the tighter clock upsizes logic, so areas stay the 20 ns "
          f"build's. {PATH_LABEL}. {LABEL}.\n")
    print("| Point | Read path ns (slack) | Worst reg-reg ns (slack) | Macro access ns | "
          "Logic mm² at this clock / at 20 ns |")
    print("| --- " * 5 + "|")
    for name in names:
        r = read_point(root, P.BY_NAME[name])
        print(f"| {name} | {r['lookup'][0]:.2f} ({r['lookup'][1]:+.2f}) | "
              f"{r['reg2reg'][0]:.2f} ({r['reg2reg'][1]:+.2f}) | {r['access_ns']:.2f} | "
              f"{r['logic_area'] / 1e6:.4f} / {res[name]['logic_area'] / 1e6:.4f} |")
    print()


def main():
    root = Path(sys.argv[1])
    raw_csv = sys.argv[2] if len(sys.argv) > 2 else None
    res = {pt.name: read_point(root, pt) for pt in P.POINTS}
    point_tables(res)
    if len(sys.argv) > 3:
        tight_paths(res, Path(sys.argv[3]))
    equal_bits(res)
    mgd(res, raw_csv)
    hsc(res)


if __name__ == "__main__":
    main()
