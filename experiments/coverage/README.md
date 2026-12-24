# Coverage and data-sharing experiment

These scripts reproduce the **fusion coverage / correctness / data-sharing**
statistics reported for the ten benchmark packages (the "Correctness and
Data-Sharing Effectiveness" results, e.g. fused function pairs, parameter and
local-variable reduction, and return-type unification).

The numbers come from statistics printed by the pass itself per translation
unit when `FUSION_COVERAGE_STATS=1` and `FUSION_COVERAGE_DETAIL=1` are set:

```
[func-fusion-cov]   function=... status=... reason=... indirect_users=...
[func-fusion-pair]  a=... b=... a_args=... fused_args=... shared=... ret=...
[func-fusion-stats] module=... total=... eligible=... pairs=... instr_*=...
```

`aggregate_fusion_stats.py` parses those lines from the per-TU logs and writes
per-package CSV/Markdown summaries; `summarize_coverage.py` combines the
packages into one table.

## Files

| File | Purpose |
|---|---|
| `cc-wrapper.sh` | Per-TU compile driver: `clang -O2 -emit-llvm` → `opt -passes=func-fuse-v3.1` → `clang -O0 -c` |
| `cxx-wrapper.sh` | C++ entry point (delegates to `cc-wrapper.sh` with `clang++`) |
| `build_pkg.sh` | Builds one `(package, level, variant)` with per-TU pass logs |
| `run_coverage.sh` | Builds base + fused for the selected packages and aggregates everything |
| `aggregate_fusion_stats.py` | Parses per-TU logs → `coverage/`, `reduction/`, `return/` CSVs |
| `summarize_coverage.py` | Cross-package summary CSV + Markdown report |

## Requirements

- LLVM 14 `clang`/`clang++` and an `opt` that can load `FuncFuseV31.so`
  (the prebuilt plugin links a shared `libLLVM-14.so`, so use the matching
  shared build — see the top-level README).
- Python 3.9+ (standard library only for the aggregation scripts).
- A C/C++ build environment (`make`, `cmake`/`ninja` for LevelDB, `unzip`).
- Benchmark source archives in `dataset_src/` (or `$DATASET_SRC`). The
  scripts expect the following file names:

| Package | Archive |
|---|---|
| lua | `lua-5.4.0.tar.gz` |
| coreutils | `coreutils-8.32.tar.gz` |
| binutils | `binutils-2.30.tar.gz` |
| curl | `curl-8.15.0.tar.gz` |
| libxml2 | `libxml2-2.9.12.tar.gz` |
| libpng | `libpng-1.6.39.tar.xz` |
| libpcap | `libpcap-1.10.5.tar.gz` (static dep for tcpdump) |
| tcpdump | `tcpdump-4.99.5.tar.gz` |
| sqlite | `sqlite-src-3530400.zip` |
| openssl | `openssl-1.1.1.tar.gz` |
| leveldb | `leveldb-1.23.zip` |

The archives are not shipped in this repository; download them from their
upstream release pages. No source patches are applied — the wrappers only
change how each translation unit is compiled.

## Usage

```bash
# all ten packages (takes a while; each package is rebuilt from source)
bash experiments/coverage/run_coverage.sh

# subset
bash experiments/coverage/run_coverage.sh curl lua
```

For each package this builds `base` and `fused` at `-O2` (bitcode) with
`-O0` codegen, runs the pass last with the coverage statistics enabled, and
aggregates the per-TU logs. Builds are resumable: a `.done` marker under
`results/coverage/.done/` skips an already-built variant (`FORCE=--force`
rebuilds).

To run only the aggregation step on existing logs:

```bash
python3 experiments/coverage/aggregate_fusion_stats.py \
  --log results/coverage/logs/tu.curl.O2.fused \
  --outdir results/coverage/curl
python3 experiments/coverage/summarize_coverage.py --root results/coverage
```

## Outputs

```
results/coverage/
├── logs/
│   ├── <pkg>.O2.base.log            # build log (base)
│   ├── <pkg>.O2.fused.log           # build log + OPT-FALLBACK/OPT-TIMEOUT markers
│   └── tu.<pkg>.O2.fused/*.log      # per-TU pass stderr (coverage lines)
├── <pkg>/
│   ├── coverage/coverage_per_tu.csv
│   ├── coverage/coverage_totals.csv
│   ├── coverage/coverage_summary.md
│   ├── reduction/arg_local_per_pair.csv
│   ├── reduction/reduction_summary.md
│   ├── return/return_unification.csv
│   └── return/return_unification_summary.md
├── summary_coverage.csv             # one row per package + TOTAL
└── report_coverage.md
```

Column definitions (also in `coverage_summary.md` / `reduction_summary.md`):

- **defined**: functions with a body in all TUs (declarations/intrinsics excluded).
- **fused**: functions participating in a fusion pair (each pair counts 2).
- **pairs_ok**: successfully fused pairs.
- **vararg_pairs**: pairs where at least one function is variadic.
- **args_before → args_after**: original parameter totals → merged parameter
  count in the fused functions (the added `ctrl_state` parameter is excluded).
- **locals_before → locals_after**: constant-sized `alloca` objects (excluding
  reg2mem/shared slots) → locals in the fused functions.
- **return_unification**: pairs whose return types differ / total pairs, split
  into `same`, `void_one`, `int`, `ptr`, `fp`, `struct`.

## Environment variables

| Variable | Default | Meaning |
|---|---|---|
| `LLVM_BIN` | `/usr/local/bin` | directory with `clang`, `clang++` |
| `OPT_BIN` | `$LLVM_BIN/opt` | `opt` that can load the pass plugin |
| `FUSE_PLUGIN` | `<repo>/FuncFuseV31.so` | pass plugin |
| `DATASET_SRC` | `<repo>/dataset_src` | benchmark source archives |
| `FUNFUSE_WORK` | `<repo>/work` | extracted/build trees |
| `FUNFUSE_RESULTS` | `<repo>/results/coverage` | logs, markers, aggregated results |
| `JOBS` | `nproc` | parallel make jobs |
| `LEVEL` | `O2` | bitcode optimization level |
| `FORCE` | — | set to `--force` to rebuild variants |

Additional pass knobs used by the experiment: `FUSION_SEED` (default 12345,
fixed for reproducible pairing) and the pass's default pairing parameters.
The wrapper pins the module identifier to a deterministic path so pairing is
reproducible across rebuilds.
