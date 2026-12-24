# Khaos-Fus baseline

This folder contains the Khaos-Fus baseline used in the paper's comparison
with interprocedural function fusion: the Khaos Fis/Fus pass plugin source,
the build and measurement scripts, and the reported comparison values.

## Configuration

Khaos is a representative interprocedural function-fusion approach. The
baseline pipeline uses the Khaos passes ported to stock LLVM 14
(`KhaosBaseline.so`):

1. **Fission** — `opt -load-pass-plugin=KhaosBaseline.so -passes=khaos-fis`
   with `KH_FIS_INLINE=0` (extracted pieces are kept).
2. **Fusion** — `opt -load-pass-plugin=KhaosBaseline.so -passes=khaos-fus`
   with `KH_FUS_SEP=1` (fuse only the fissioned pieces).
3. Codegen at `-O0` (`clang -O0 -c`).

Bitcode generation is `clang -O2 -emit-llvm`; the base variant differs only
by the passes. Per-TU crash/timeout fallback TU's ship unobfuscated and are
logged (`OPT-FALLBACK` / `OPT-TIMEOUT`).

## Results (`data/khaos_results.csv`)

Comparison between Khaos-Fus and FunFuse:

| Metric | Khaos-Fus | FunFuse |
|---|---:|---:|
| BinDiff similarity | 0.723 | 0.350 |
| Runtime ratio | 1.060 | 1.037 |
| `.text` CER | 1.312 | 1.213 |
| Unit size cost `C_B` | 1.126 | 0.328 |
| Unit runtime cost `C_T` | 0.218 | 0.057 |
| MRR (pool = 1,000) | 0.098 | 0.090 |
| Recall@1 (pool = 1,000) | 0.024 | 0.018 |
| CFG recovery (median CSA) | 0.823 | 0.652 |
| Parameter reduction | 23.3% | 32.29% |
| Local-variable reduction | — | 10.36% |
| Variadic functions | ✗ | ✓ |

## Files

| Path | Contents |
|---|---|
| `plugin/src/` | Khaos LLVM 14 port: `Fis.cpp`, `FisPosition.cpp`, `Fus.cpp`, `KhaosCodeExtractor.cpp`, `Utils.cpp`, `NewPMPass.cpp`, `FusionUtils.cpp` |
| `plugin/include/` | Khaos headers |
| `plugin/CMakeLists.txt` | Builds `KhaosBaseline.so` |
| `scripts/build_pkg_khaos.sh` | Build one `(package, level, variant)` (`base` / `khaos`) |
| `scripts/cc-wrapper-khaos.sh`, `cxx-wrapper-khaos.sh` | Per-TU compile wrappers (Khaos Fis+Fus pipeline) |
| `scripts/run_all_khaos.sh` | Build + report driver for all packages |
| `scripts/run_report_khaos.sh` | Size (`.text` / stripped ELF) and runtime report for one package |
| `scripts/make_summary_khaos.py` | Cross-package summary table |
| `scripts/measure_segments.py` | `.text` / `.text+.data` / file-size ratio (stripped) |
| `scripts/measure_runtime.py` | Interleaved runtime measurement (base vs khaos) |
| `scripts/runtime_programs.json` | Runtime workload definitions |
| `data/khaos_results.csv` | Reported comparison values |

## Build the plugin

```bash
cmake -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DLLVM_DIR=/path/to/llvm-14-shared/install/lib/cmake/llvm \
  -S experiments/baselines/khaos/plugin \
  -B experiments/baselines/khaos/plugin/build_linux
ninja -C experiments/baselines/khaos/plugin/build_linux
# -> experiments/baselines/khaos/plugin/build_linux/KhaosBaseline.so
```

## Usage

```bash
# build + measure + report for the default package set
bash experiments/baselines/khaos/scripts/run_all_khaos.sh O2

# or a specific package subset
bash experiments/baselines/khaos/scripts/run_all_khaos.sh O2 lua curl

# single package report (after building base and khaos variants)
bash experiments/baselines/khaos/scripts/run_report_khaos.sh curl O2
```

## Requirements

- LLVM 14 toolchain (`clang`, `clang++`, `opt` able to load the plugins).
- Benchmark source archives in `$DATASET_SRC` (same versions as listed in
  `experiments/coverage/README.md`).
- Python 3.9+ (standard library only for these scripts).

## Environment variables

| Variable | Default | Meaning |
|---|---|---|
| `LLVM_BIN` | `/usr/local/bin` | `clang`, `clang++` |
| `OPT_BIN` | `$LLVM_BIN/opt` | `opt` able to load `KhaosBaseline.so` |
| `KH_PLUGIN` | `plugin/build_linux/KhaosBaseline.so` | Khaos plugin path |
| `DATASET_SRC` | `./dataset_src` | source archives |
| `FUNFUSE_WORK` | `./work_khaos` | build trees |
| `FUNFUSE_RESULTS` | `./results_khaos` | logs / measurements |
| `FUNFUSE_INPUTS` | `./bench_inputs` | runtime workloads (generate with `experiments/overhead/gen_inputs.py`) |
| `STRIP_BIN` | `llvm-strip` / `strip` | strip tool for stripped-ELF ratios |
| `N`, `WARMUP` | `20`, `5` | interleaved runtime runs / warm-ups |
