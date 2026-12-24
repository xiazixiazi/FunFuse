# OLLVM baseline (FLA / BCF / SUB / combined)

This folder contains the OLLVM baseline used in the paper's comparison
with other obfuscation methods: the OLLVM pass plugin source, the
measurement/aggregation scripts, and the reported dataset.

## Configurations

The LD plugin (`plugin/`, built as `Obfuscation.so`) exposes the OLLVM passes
used in the evaluation:

| Variant | `-passes=` | Meaning |
|---|---|---|
| `sub` | `sub` | instruction substitution (loop=1) |
| `bcf` | `bcf` | bogus control flow, **30% of eligible basic blocks** |
| `fla` | `flattening` | control-flow flattening |
| `ollvm` | `bcf,flattening,sub` | combined OLLVM configuration |

`bcf` honours its `ratio = 0.3` per-basic-block probability (with the pass's
original `BB.size() > 10` and entry-block exclusions). This is the fix over
the "as-shipped" plugin where the probability filter was commented out and
every basic block was transformed. Pipeline: `clang -O2 -emit-llvm` →
`opt -load-pass-plugin=Obfuscation.so -passes=<variant>` → `clang -O0 -c`
(codegen always at `-O0`). `OBF_SEED=42`.

## Data (`data/`)

The combined v4 dataset (`v4_results.csv`, `v4_aggregates.csv`,
`v4_unit_cost.csv`) is assembled from the measurement tables:

| Metric | Source file |
|---|---|
| Object-level `.text` ratio | `data/text_ratio_v3.csv` (per-object detail in `data/text_ratio_v3/`) |
| Runtime ratio (geometric mean at program→package and package→aggregate levels) | `data/runtime_v3_1_jihe.csv` |
| BinDiff whole-ELF similarity (stripped binaries) | `data/bindiff_similarity_v3.csv` |
| Cost metrics (`C_B`, `C_T`) | `data/v4_unit_cost.csv` |

Coverage: 10 packages (lua, libpng, libxml2, libpcap, tcpdump, curl,
openssl, leveldb, coreutils, binutils); sqlite is excluded. Package-level
aggregates: `.text` ratio arithmetic mean, runtime geometric mean, BinDiff
arithmetic mean.

## Scripts (`scripts/`)

| Script | Purpose |
|---|---|
| `build_pkg.sh` | Build one `(package, level, variant)`; calls the wrappers and the size measurements |
| `cc-wrapper.sh` / `cxx-wrapper.sh` | Per-TU compile wrappers: bitcode → `opt -passes=<variant>` → `-O0` codegen |
| `run_v3_build.sh` | Build the `bcf` (30% BB) and `ollvm` variants for the 12 packages |
| `run_v3_build_subfla.sh` | Build `sub` and `fla` variants in the same tree |
| `measure_text_ratio_v3.py` | Object-level `.text` ratio per package × variant |
| `measure_runtime.py` | Interleaved runtime measurement (100 runs, 10 warm-ups) |
| `run_v3_runtime.sh` / `run_v3_runtime_subfla.sh` | Runtime campaign drivers |
| `make_runtime_v3.py`, `make_runtime_v3_1_jihe.py` | Rebuild runtime summaries (arithmetic / geometric mean) from the runs CSVs |
| `recover_runtime_summary.py` | Rebuild per-package summary JSON from raw runs |
| `measure_cer.py`, `measure_segments.py` | Function-level CER and final-ELF segment ratios |
| `run_v3_bindiff.py` | Strip + IDA Pro 8.2 BinExport + BinDiff 7 whole-ELF similarity |
| `make_v4.py` | Assemble the v4 combined dataset + `REPORT_V4.md` |
| `make_figures.py`, `plot_style.py` | `.text` ratio boxplot figure |

## Build the plugin

```bash
cmake -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=g++ \
  -DLLVM_DIR=/path/to/llvm-14/lib/cmake/llvm \
  -S experiments/baselines/ollvm/plugin -B experiments/baselines/ollvm/plugin/build_linux
ninja -C experiments/baselines/ollvm/plugin/build_linux
# -> experiments/baselines/ollvm/plugin/build_linux/Obfuscation.so
```

## Running

The scripts use paths relative to this folder; the source archives and build
trees are inputs (not shipped).

```bash
bash experiments/baselines/ollvm/scripts/run_v3_build.sh
bash experiments/baselines/ollvm/scripts/run_v3_runtime.sh
python3 experiments/baselines/ollvm/scripts/make_runtime_v3_1_jihe.py
python3 experiments/baselines/ollvm/scripts/run_v3_bindiff.py
python3 experiments/baselines/ollvm/scripts/make_v4.py
```

## Environment variables

| Variable | Default | Meaning |
|---|---|---|
| `LLVM_BIN` | `/usr/local/bin` | `clang`, `clang++` |
| `OPT_BIN` | `$LLVM_BIN/opt` | `opt` able to load `Obfuscation.so` |
| `OBF_PLUGIN` | `plugin/build_linux/Obfuscation.so` | plugin path |
| `DATASET_SRC` | `./dataset_src` | source archives (same versions as `experiments/coverage/README.md`) |
| `FUNFUSE_WORK` | `./work` | build trees |
| `FUNFUSE_RESULTS` | `./results` | logs / measurements |
| `FUNFUSE_INPUTS` | `./bench_inputs` | runtime workloads (generate with `experiments/overhead/gen_inputs.py`) |
| `IDAT` / `BINDIFF` | `idat64` / `/usr/bin/bindiff` | IDA Pro 8.2 and BinDiff 7 for the similarity metric |
| `OLD_BINDIFF` | `./prev_bindiff` | optional pre-existing base `.i64` databases |
