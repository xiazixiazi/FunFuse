#!/usr/bin/env python3
"""Rebuild v3 runtime summaries from runs CSVs and write data/runtime_v3.csv.

The runs CSVs are the source of truth. For every program we compute
mean/median per variant and ratio_mean = mean_obf/mean_base,
ratio_median = median_obf/median_base (same definition as v1/v2).
"""
import csv
import json
import os
import statistics as st

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, ".."))
RUNT = os.path.join(ROOT, "results", "runtime")
DATA = os.path.join(ROOT, "data")
OLD = os.path.abspath(os.path.join(ROOT, "..", "ollvm_all_package_date",
                                   "data", "summary_table.csv"))
OLDRUNT = os.path.abspath(os.path.join(ROOT, "..", "results", "runtime"))

VARIANTS = ["base", "bcf", "ollvm", "sub", "fla"]


def load_runs(pkg):
    """Return {program: {variant: [[runs session 0], [session 1], ...]}}.

    measure_runtime.py APPENDS 100-run sessions to the runs CSVs. Each
    variant session was interleaved with one base session of the same
    order: session 0 of base <-> bcf/ollvm (measured first), session 1 of
    base <-> sub/fla (measured later). Ratios must pair matching sessions,
    otherwise machine-state differences between sessions distort them
    (e.g. session-1 base runs were ~7x slower on curl than session-2's).
    """
    data = {}
    for v in VARIANTS:
        p = os.path.join(RUNT, f"{pkg}.O2.{v}.runs.csv")
        if not os.path.exists(p):
            continue
        per_prog = {}
        for r in csv.DictReader(open(p)):
            per_prog.setdefault(r["program"], []).append(float(r["t_sec"]))
        for prog, ts in per_prog.items():
            n_sessions = max(1, len(ts) // 100)
            sessions = [ts[i*100:(i+1)*100] for i in range(n_sessions)]
            data.setdefault(prog, {})[v] = sessions
    return data


# variant -> which base session it was interleaved with
SESSION_OF = {"bcf": 0, "ollvm": 0, "sub": 1, "fla": 1}


def base_session_for(prog_data, variant):
    """Pick the base 100-run session that matches `variant`'s runs."""
    base_sessions = prog_data.get("base")
    if not base_sessions:
        return []
    var_sessions = prog_data.get(variant)
    if not var_sessions:
        return []
    if len(var_sessions) == len(base_sessions):
        return base_sessions[-1]  # same number: pair the latest session
    idx = SESSION_OF.get(variant, len(base_sessions) - 1)
    idx = max(0, min(idx, len(base_sessions) - 1))
    return base_sessions[idx]


def main():
    pkgs = sorted({fn.split(".")[0] for fn in os.listdir(RUNT)
                   if fn.endswith(".runs.csv")})
    old = {}
    if os.path.exists(OLD):
        old = {(r["pkg"], r["variant"]): r.get("runtime_ratio", "")
               for r in csv.DictReader(open(OLD))}
    rows = []
    prog_rows = []
    for pkg in pkgs:
        data = load_runs(pkg)
        if not data:
            continue
        overall = []
        old_prog = {}
        op = os.path.join(OLDRUNT, f"{pkg}.O2.summary.json")
        if os.path.exists(op):
            try:
                for e in json.load(open(op)):
                    if isinstance(e, dict) and "program" in e:
                        old_prog[e["program"]] = e
            except Exception:
                pass
        for prog in sorted(data):
            d = data[prog]
            if "base" not in d:
                continue
            entry = {"pkg": pkg, "level": "O2", "program": prog}
            for v in ("bcf", "ollvm", "sub", "fla"):
                if v not in d:
                    continue
                ts = d[v][-1]           # the variant's own (latest) session
                base = base_session_for(d, v)
                if not base:
                    continue
                if "base" not in entry:
                    entry["base"] = {"mean": st.mean(base),
                                     "median": st.median(base),
                                     "ratio_mean": 1.0, "ratio_median": 1.0}
                entry[v] = {
                    "mean": st.mean(ts), "median": st.median(ts),
                    "ratio_mean": st.mean(ts) / st.mean(base),
                    "ratio_median": st.median(ts) / st.median(base),
                    "pct_overhead": (st.mean(ts) / st.mean(base) - 1) * 100,
                }
            overall.append(entry)
            pr = {"pkg": pkg, "program": prog}
            if "base" in entry:
                pr["base_mean_s"] = round(entry["base"]["mean"], 6)
            for v in ("bcf", "ollvm", "sub", "fla"):
                if v in entry:
                    pr[f"{v}_mean_ratio"] = round(entry[v]["ratio_mean"], 4)
                    pr[f"{v}_median_ratio"] = round(entry[v]["ratio_median"], 4)
                    oe = old_prog.get(prog, {})
                    pr[f"{v}_v1_mean_ratio"] = (oe.get(v) or {}).get("ratio_mean", "")
            prog_rows.append(pr)
        if not overall:
            continue
        with open(os.path.join(RUNT, f"{pkg}.O2.summary.json"), "w") as f:
            json.dump(overall, f, indent=2)
        for v in ("bcf", "ollvm", "sub", "fla"):
            means = [e[v]["ratio_mean"] for e in overall if v in e]
            meds = [e[v]["ratio_median"] for e in overall if v in e]
            if means:
                rows.append({"pkg": pkg, "variant": v,
                             "n_programs": len(means),
                             "v3_runtime_mean_ratio": round(st.mean(means), 4),
                             "v3_runtime_median_ratio": round(st.median(meds), 4),
                             "v1_runtime_mean_ratio": old.get((pkg, v), "")})
        print(f"[{pkg}] programs={len(overall)} " +
              " ".join(f"{v}={st.mean([e[v]['ratio_mean'] for e in overall if v in e]):.3f}"
                       for v in ("bcf", "ollvm", "sub", "fla")
                       if any(v in e for e in overall)))
    out = os.path.join(DATA, "runtime_v3.csv")
    with open(out, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)
    print(f"wrote {out} ({len(rows)} rows)")
    pout = os.path.join(DATA, "runtime_v3_programs.csv")
    if prog_rows:
        cols = ["pkg", "program", "base_mean_s"]
        for _v in ("bcf", "ollvm", "sub", "fla"):
            cols += [f"{_v}_mean_ratio", f"{_v}_median_ratio",
                     f"{_v}_v1_mean_ratio"]
        with open(pout, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=cols)
            w.writeheader()
            w.writerows(prog_rows)
        print(f"wrote {pout} ({len(prog_rows)} rows)")


if __name__ == "__main__":
    main()
