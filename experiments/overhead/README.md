# Program-size and runtime overhead experiment

These scripts reproduce the **code-size overhead** (Code Expansion Ratio, CER)
and **runtime overhead** (execution-time ratio) measurements of the ten
benchmark packages.

## Files

| File | Purpose |
|---|---|
| `gen_inputs.py` | Deterministic benchmark inputs (`bench_inputs/`: SQL/Lua/XML/text/PNG/pcap) |
| `measure_fused_objs.py` | Per-fused-`.o` `.text` ratio (CER metric 1) |
| `measure_all_elfs.py` | Per-ELF `.text` ratio, stripped and unstripped file-size ratios |
| `aggregate_size.py` | Cross-package size table (`summary_size.csv`, `report_size.md`) |
| `measure_runtime.py` | Runtime ratio on one representative ELF per package |
| `measure_multitool_runtime.py` | Runtime ratio over the tools of coreutils / binutils |
| `runtime_elfs.json` | Workload definitions for `measure_runtime.py` |
| `runtime_programs.json` | Workload definitions for `measure_multitool_runtime.py` |
| `leveldb_driver.cc` | Benchmark driver linked against `libleveldb.a` (built by `experiments/coverage/build_pkg.sh`) |
| `run_overhead.sh` | Runs build (if needed), size and runtime measurements and aggregates |

## Requirements

- Build trees for the packages under `work/<pkg>-<level>-{base,fused}`. These
  are produced by the same wrappers as the coverage experiment
  (`experiments/coverage/build_pkg.sh`); `run_overhead.sh` builds any missing
  ones automatically.
- Benchmark source archives in `dataset_src/` (see
  `experiments/coverage/README.md` for the archive names).
- LLVM 14 toolchain (`clang`, `clang++`, `opt` able to load `FuncFuseV31.so`)
  and binutils' `size` (plus `strip` or `llvm-strip`).
- Python 3.9+ (standard library only).

## Usage

```bash
# generate the deterministic workloads (default: <repo>/bench_inputs)
python3 experiments/overhead/gen_inputs.py

# size + runtime for all ten packages
bash experiments/overhead/run_overhead.sh

# subset
bash experiments/overhead/run_overhead.sh curl lua
```

The script reuses existing build trees; if a package has not been built yet it
calls `experiments/coverage/build_pkg.sh` for the `base` and `fused` variants.
Sizes are measured from the build trees (no rebuild needed); runtime runs the
representative ELF from each tree with the same workload, checks that stdout
and exit status match (correctness gate), then measures CPU time (user+sys) of
child processes over interleaved base/fused runs.

Individual steps:

```bash
# code size for one package
python3 experiments/overhead/measure_fused_objs.py \
  --pkg curl --base-tree work/curl-O2-base --obf-tree work/curl-O2-fused \
  --outdir results/overhead/size/obj_ratio
python3 experiments/overhead/measure_all_elfs.py \
  --pkg curl --base-tree work/curl-O2-base --obf-tree work/curl-O2-fused \
  --outdir results/overhead/size/elf_ratio
python3 experiments/overhead/aggregate_size.py --root results/overhead/size

# runtime
python3 experiments/overhead/measure_runtime.py --level O2 \
  --packages curl,lua --outdir results/overhead/runtime
python3 experiments/overhead/measure_multitool_runtime.py \
  --pkg coreutils --level O2 --outdir results/overhead/runtime/multitool/coreutils
```

## Outputs

```
results/overhead/
├── size/
│   ├── obj_ratio/<pkg>/objs.csv      per-.o .text sizes and ratio
│   ├── obj_ratio/<pkg>/summary.csv
│   ├── elf_ratio/<pkg>/elfs.csv      per-ELF .text / file sizes (+ stripped)
│   ├── elf_ratio/<pkg>/summary.csv
│   ├── summary_size.csv
│   └── report_size.md
└── runtime/
    ├── <pkg>.base.runs.csv / <pkg>.obf.runs.csv
    ├── summary_runtime.csv
    ├── report_runtime.md
    └── multitool/<pkg>/{summary.csv,<tool>.runs.csv}
```

Size metrics:

- **fused .o `.text` CER**: byte-weighted `sum .text(fused .o) /
  sum .text(base .o)` over object files whose `.text` the pass changed
  (untouched host/probe objects are excluded).
- **ELF `.text` CER**: mean per-ELF `.text(fused)/.text(base)` over matched
  executables/shared libraries (untransformed ELFs excluded).
- **stripped ELF CER**: mean per-ELF `size(strip(fused))/size(strip(base))`.

Runtime metrics:

- `cpu_ratio_med` = median CPU time of fused / median CPU time of base over
  `n` interleaved runs (per-package `n` in `runtime_elfs.json`; `measure_multitool_runtime.py`
  uses 30 runs per tool, 100 for short binutils tools).
- `correct` = 1 when the ground-truth gate (exit code and stdout SHA-256)
  matches; failing pairs are reported but not timed.
- `summary_runtime.csv` reports both CPU and wall-clock ratios; CPU time is
  the primary metric (wall time is scheduler-quantized on some machines).

## Environment variables

| Variable | Default | Meaning |
|---|---|---|
| `LLVM_BIN` | `/usr/local/bin` | clang/clang++ bin dir |
| `OPT_BIN` | `$LLVM_BIN/opt` | opt able to load the plugin |
| `FUSE_PLUGIN` | `<repo>/FuncFuseV31.so` | pass plugin |
| `DATASET_SRC` | `<repo>/dataset_src` | benchmark source archives |
| `FUNFUSE_WORK` | `<repo>/work` | build trees (`<pkg>-<level>-{base,fused}`) |
| `FUNFUSE_INPUTS` | `<repo>/bench_inputs` | workload inputs |
| `FUNFUSE_RESULTS` | `<repo>/results/overhead` | output directory |
| `LEVEL` | `O2` | bitcode optimization level |
| `STRIP_BIN` | `llvm-strip`/`strip` | strip tool used for stripped-ELF ratios |
| `JOBS` | `nproc` | parallel make jobs when building |
