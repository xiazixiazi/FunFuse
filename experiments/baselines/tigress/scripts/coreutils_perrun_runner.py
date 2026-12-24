#!/usr/bin/env python3
"""
coreutils-8.30 per-program per-run runtime measurement (62 tools x 4 trees x
100 runs) on the CURRENT campaign trees (tigress_test_10_package/
coreutils-8.30 + coreutils-8.30_obf_{flatten,opaque,flatten_opaque}).

The old per-program harness (used for the 1.001 campaign means in
REPORT_tigress.md Table 8) was lost, so the per-tool workloads are
reconstructed here: each tool gets one tiny deterministic command. Tools are
exec'd directly (no shell) where the workload is repeatable on fixed paths;
file-creating tools and pipes use bash with a per-run unique prefix ($$) so
repeated runs never collide. Interleaved round-robin per tool so run i of
each tree sees the same machine state; ratio[i] = t_variant[i] / t_orig[i]
is the 逐轮配对比值 protocol. Runs with rc!=0 are counted as bad but their
timing is kept (same as the original campaign).

Output: <out>/<tool>.{orig|flatten|opaque|flatten_opaque}.runs.csv
(columns: program,run_id,variant,t_sec)
"""
import csv
import os
import time
import shlex
import argparse
import subprocess

BASE = os.environ.get("TIGRESS_BASE", os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TREES = {
    "orig": os.path.join(BASE, "coreutils-8.30"),
    "flatten": os.path.join(BASE, "coreutils-8.30_obf_flatten"),
    "opaque": os.path.join(BASE, "coreutils-8.30_obf_opaque"),
    "flatten_opaque": os.path.join(BASE, "coreutils-8.30_obf_flatten_opaque"),
}

# tool -> (argv without tool name | shell command with {bin} placeholder, use_shell)
CMDS = {
    "basename": (["/etc/hostname"], False),
    "cat": (["/etc/hostname"], False),
    "chcon": (["--version"], False),
    "chmod": (["755", "/tmp/cu_shred_base"], False),
    "chroot": (["--version"], False),
    "cksum": (["/etc/hostname"], False),
    "comm": (["/etc/hostname", "/etc/hostname"], False),
    "csplit": (["{bin} -f /tmp/cu_cs_$$ -n 1 /etc/hostname 1"], True),
    "date": (["+%s"], False),
    "dd": (["if=/dev/zero", "of=/dev/null", "bs=4096", "count=4"], False),
    "dircolors": (["-b"], False),
    "dirname": (["/etc/hostname"], False),
    "du": (["-s", "/etc/passwd"], False),
    "echo": (["hello"], False),
    "env": ([], False),
    "false": ([], False),
    "fmt": (["/etc/hostname"], False),
    "fold": (["-w", "10", "/etc/hostname"], False),
    "head": (["-n", "1", "/etc/hostname"], False),
    "hostid": ([], False),
    "join": (["/etc/hostname", "/etc/hostname"], False),
    "link": (["{bin} /tmp/cu_shred_base /tmp/cu_l_$$"], True),
    "logname": ([], False),
    "mkfifo": (["{bin} /tmp/cu_f_$$"], True),
    "mknod": (["--version"], False),
    "mktemp": (["/tmp/cu_m_XXXXXX"], False),
    "nice": (["-n", "1", "true"], False),
    "nl": (["/etc/hostname"], False),
    "nohup": (["true"], False),
    "nproc": ([], False),
    "paste": (["/etc/hostname", "/etc/hostname"], False),
    "pathchk": (["/tmp"], False),
    "pinky": ([], False),
    "pr": (["/etc/hostname"], False),
    "printenv": (["PATH"], False),
    "printf": (["%s", "hi"], False),
    "pwd": ([], False),
    "readlink": (["/etc/localtime"], False),
    "runcon": (["--version"], False),
    "shred": (["-n", "1", "-f", "/tmp/cu_shred_base"], False),
    "shuf": (["-i", "1-10"], False),
    "sleep": (["0.001"], False),
    "split": (["{bin} -l 1 /etc/hostname /tmp/cu_sp_$$"], True),
    "sum": (["/etc/hostname"], False),
    "sync": ([], False),
    "tac": (["/etc/hostname"], False),
    "tail": (["-n", "1", "/etc/hostname"], False),
    "tee": (["/tmp/cu_tee_"], False),
    "test": (["-f", "/etc/hostname"], False),
    "touch": (["/tmp/cu_touch_"], False),
    "tr": (["{bin} a-z A-Z < /etc/hostname"], True),
    "true": ([], False),
    "truncate": (["-s", "4", "/tmp/cu_trunc_"], False),
    "tsort": (["/tmp/cu_shred_base"], False),
    "tty": ([], False),
    "uniq": (["/etc/hostname"], False),
    "unlink": (["touch /tmp/cu_ul_$$ && {bin} /tmp/cu_ul_$$"], True),
    "uptime": ([], False),
    "users": ([], False),
    "wc": (["-l", "/etc/hostname"], False),
    "whoami": ([], False),
    "yes": (["{bin} | head -c 1000 > /dev/null"], True),
}

CLEANUP = ["/tmp/cu_cs_*", "/tmp/cu_l_*", "/tmp/cu_f_*", "/tmp/cu_m_*",
           "/tmp/cu_sp_*", "/tmp/cu_tee_*", "/tmp/cu_touch_*",
           "/tmp/cu_trunc_*", "/tmp/cu_ul_*"]


def setup():
    with open("/tmp/cu_shred_base", "w") as f:
        f.write("coreutils shred chmod link\n")
    subprocess.run(["rm", "-f"] + CLEANUP, check=False)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=100)
    ap.add_argument("--tools", default=None,
                    help="comma-separated subset (default: all 62)")
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    setup()

    tools = args.tools.split(",") if args.tools else sorted(CMDS)
    for tool in tools:
        argv, use_shell = CMDS[tool]
        if not all(os.path.isfile(os.path.join(t, "src", tool))
                   for t in TREES.values()):
            print(f"SKIP {tool}: binary missing in a tree")
            continue
        times = {v: [] for v in TREES}
        bad = {v: 0 for v in TREES}
        for i in range(args.runs):
            for v, tree in TREES.items():
                binpath = os.path.join(tree, "src", tool)
                env = dict(os.environ)
                env["LD_LIBRARY_PATH"] = tree + ":" + env.get("LD_LIBRARY_PATH", "")
                t0 = time.perf_counter()
                if use_shell:
                    p = subprocess.run(
                        ["bash", "-c", argv[0].replace("{bin}", shlex.quote(binpath))],
                        cwd=tree, stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL, env=env)
                else:
                    p = subprocess.run([binpath] + argv, cwd=tree,
                                       stdout=subprocess.DEVNULL,
                                       stderr=subprocess.DEVNULL, env=env)
                dt = time.perf_counter() - t0
                if p.returncode != 0:
                    bad[v] += 1
                times[v].append(dt)
        subprocess.run(["rm", "-f"] + CLEANUP, check=False)
        for v in TREES:
            fn = os.path.join(args.out, f"{tool}.{v}.runs.csv")
            with open(fn, "w", newline="") as f:
                w = csv.writer(f)
                w.writerow(["program", "run_id", "variant", "t_sec"])
                for i, t in enumerate(times[v]):
                    w.writerow([tool, i, v, f"{t:.9f}"])
        m = {v: sum(times[v]) / len(times[v]) for v in TREES}
        print(f"{tool}: orig={m['orig'] * 1000:.2f}ms  "
              f"bad={bad}  flatten={m['flatten'] / m['orig']:.3f}  "
              f"opaque={m['opaque'] / m['orig']:.3f}  "
              f"f+o={m['flatten_opaque'] / m['orig']:.3f}", flush=True)
    print("COR_UTILS_ALL_DONE")


if __name__ == "__main__":
    main()
