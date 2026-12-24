# FunFuse v3.1 — LLVM Function-Fusion Obfuscation Pass

FunFuse is an LLVM 14 pass plugin for function-level code obfuscation. It
combines pairs of functions into a shared implementation, reuses compatible
parameters and stack slots, and introduces opaque cross-function control-flow
edges while preserving program behavior.

This repository contains the complete v3.1 plugin: source code, a prebuilt
`FuncFuseV31.so`, and a self-contained functional test.

## Repository contents

```
.
├── FuncFuseV31Pass.cpp   pass implementation
├── FuncFuseV31Pass.h     new-pass-manager wrapper declaration
├── CMakeLists.txt        build configuration (produces FuncFuseV31.so)
├── FuncFuseV31.so        prebuilt plugin (see "Using the prebuilt plugin")
├── test/
│   ├── fuse_test.c       functional test program (exercise all features)
│   └── run_test.sh       builds/tests the fused program, checks correctness
├── attacks/              attacker scripts for the paper's §5.5/§5.6
│   ├── attacks.py        A1 min-cut, A2 spectral, A3a/A3b, scoring
│   ├── llparser.py       fused-IR parser (CFG, provenance, fake edges)
│   ├── evalutils.py      per-pair evaluation entry point
│   ├── stats.py          paired statistics
│   ├── configs.py        injection ratios, seeds, data-sharing variants
│   ├── analyze_exp1.py   §5.5 driver
│   ├── analyze_exp2.py   §5.6 driver
│   ├── data/pairs_v3.json  selected function pairs (576 pairs)
│   └── README.md         attack model, inputs, how to run
├── experiments/
│   ├── coverage/         fusion-coverage / data-sharing experiment
│   │   ├── cc-wrapper.sh / cxx-wrapper.sh  per-TU compile wrappers
│   │   ├── build_pkg.sh                    build one benchmark variant
│   │   ├── run_coverage.sh                 build + aggregate all packages
│   │   ├── aggregate_fusion_stats.py       parse per-TU pass stats
│   │   ├── summarize_coverage.py           cross-package table
│   │   └── README.md
│   ├── overhead/         program-size (CER) and runtime overhead experiment
│   │   ├── gen_inputs.py                   deterministic benchmark inputs
│   │   ├── measure_fused_objs.py           per-fused-.o .text ratio
│   │   ├── measure_all_elfs.py             per-ELF .text / stripped-size ratio
│   │   ├── aggregate_size.py               cross-package size table
│   │   ├── measure_runtime.py              representative-ELF runtime ratios
│   │   ├── measure_multitool_runtime.py    coreutils/binutils multi-tool ratios
│   │   ├── runtime_elfs.json / runtime_programs.json
│   │   ├── leveldb_driver.cc
│   │   ├── run_overhead.sh
│   │   └── README.md
│   ├── baselines/        OLLVM, Tigress and Khaos comparison experiment
│   │   ├── compare_baselines.py            comparison table (C_B / C_T)
│   │   ├── data/comparison_table.csv
│   │   ├── ollvm/                          OLLVM plugin, scripts, v4 dataset
│   │   │   └── data/                       combined dataset + source tables
│   │   ├── tigress/                        Tigress pipeline scripts, results
│   │   │   └── data/tigress_results.csv    reported aggregate results
│   │   ├── khaos/                          Khaos-Fus plugin, scripts, results
│   │   │   └── data/khaos_results.csv      reported comparison values
│   │   └── README.md
│   └── bcsd/             binary code similarity detection experiment
│       ├── scripts/                        model adapters, embedding extraction,
│       │                                   retrieval evaluation (MRR / Recall@1)
│       ├── data/results_pool32.csv         paper Table 9 values
│       ├── data/results_pool1000.csv       paper Table 10 values
│       ├── data/results_bindiff_v4.csv     BinDiff similarity, O2 (35.0%)
│       ├── data/model_manifest.json        model sources / dirs / deps / dims
│       ├── models/                         provided wrappers, small trained weights,
│       │                                   and training/data-builder scripts
│       └── README.md
└── README.md
```

## Quick test — verify the bundled plugin

```bash
bash test/run_test.sh        # general fusion / correctness test
```

The script automatically picks an `opt` that can load the plugin: the bundled
`FuncFuseV31.so` links a shared `libLLVM-14.so`, so a statically linked `opt`
from a different LLVM build cannot load it. When `OPT` is not set, the script
uses `$LLVM_BIN/opt` if it loads the same library, otherwise it switches to
the `opt` from the LLVM installation that provides the plugin's
`libLLVM-14.so`. Set `OPT`/`CLANG` explicitly to override the choice.

The script compiles `test/fuse_test.c` to `-O2` bitcode, applies
`func-fuse-v3.1`, runs the LLVM verifier, builds the baseline and fused
binaries, runs both, and checks that the outputs, the exit status and the
program's own self-checks are unchanged. It also reports how many functions
were fused and which fusion features were exercised:

```
[PASS] compile test/fuse_test.c to -O2 bitcode
[PASS] run func-fuse-v3.1
[PASS] LLVM verifier accepts the fused module

fused function definitions         : 5
call sites rewritten to fused fns  : 10
fusion pairs reported              : 5 (ok: 5)
GF(2) dispatcher markers           : 85
cross-function edge markers        : 100
return-unification categories      :
        1 ret=same
        4 ret=struct
...
[PASS] fused binary produces identical output
[PASS] identical exit status (both 0)
[PASS] program self-check passes after fusion

== summary: 10 passed, 0 failed ==
RESULT: PASS
```

Useful environment variables:

| Variable | Default | Meaning |
|---|---|---|
| `LLVM_BIN` | `/usr/local/bin` | directory with `clang`, `opt` |
| `CLANG`, `OPT` | `$LLVM_BIN/clang`, `$LLVM_BIN/opt` | individual tool overrides |
| `FUNFUSE_SO` | `<repo>/FuncFuseV31.so` | plugin to test |
| `FUSION_SEED` | `12345` | pairing seed (pairing is reproducible) |
| `KEEP=1` | — | keep the temporary work directory |
| `LLVM_DIR` | — | LLVM 14 CMake dir, needed by `--rebuild` |

To rebuild the plugin from source and test that build instead:

```bash
LLVM_DIR=/path/to/llvm-14/lib/cmake/llvm bash test/run_test.sh --rebuild
```

### Using the prebuilt plugin

`FuncFuseV31.so` is prebuilt for **LLVM 14.0.6, x86-64 Linux**, linked
against a shared `libLLVM-14.so`. It must be loaded by an `opt` that loads the
same library. `test/run_test.sh` detects this automatically; to choose a tool
explicitly:

```bash
CLANG=/usr/local/bin/clang OPT=/path/to/shared-llvm-14/bin/opt \
  bash test/run_test.sh
```

Loading the plugin into a statically linked `opt` from a different LLVM build
aborts at startup with `Option ... registered more than once`; the test script
prints the matching `OPT=...` command in that case. Alternatively, rebuild the
plugin against the LLVM installation whose `opt` you use
(`bash test/run_test.sh --rebuild` with `LLVM_DIR` set).

## Attack experiments (§5.5 and §5.6)

`attacks/` contains the attacker implementation and the two experiment
drivers used to evaluate boundary-recovery resistance: seeded min-cut,
spectral clustering, an adaptive GF(2) pruning attacker, and the data-sharing
study. The scripts read the fused LLVM IR of the original function pairs and
score the recovered partitions with CSA / ARI / BR-F1 / SR@0.95 (and DCR / VOE
for the data-sharing study). The selected pair list used by both experiments
is included at `attacks/data/pairs_v3.json` (576 pairs); the fused LLVM IR is
regenerated from the bitcode dataset as described in `attacks/README.md`. The
two knobs required by
the experiment configurations — `FUSION_DISABLE_CROSS_EDGES` (p = 0 baseline)
and `FUSION_SHARE_PARAMS` (U/L variants) — are supported by this plugin and
listed in the configuration table above.

## Coverage and data-sharing experiment

`experiments/coverage/` contains the scripts that reproduce the fusion
coverage, parameter/local-variable reduction, and return-value unification
statistics for the ten benchmark packages. They compile each package with
the pass run last and `FUSION_COVERAGE_STATS=1 FUSION_COVERAGE_DETAIL=1`,
collect the pass's per-TU statistics, and aggregate them into per-package
CSVs and a cross-package summary. See `experiments/coverage/README.md` for
the benchmark archives, environment variables, and the output layout.

## Overhead experiment

`experiments/overhead/` contains the scripts that measure the program-size
overhead (Code Expansion Ratio of fused object files and final ELFs, .text
and stripped binary) and runtime overhead (execution-time ratio on
representative ELFs and on the coreutils/binutils tool sets). They reuse the
build trees produced by the coverage experiment. See
`experiments/overhead/README.md` for usage and outputs.

## Baseline comparison experiment

`experiments/baselines/` contains the OLLVM, Tigress and Khaos baseline
comparison: the OLLVM pass plugin and measurement scripts (`ollvm/`), the
Tigress obfuscation/measurement pipeline (`tigress/`), the Khaos-Fus pass
plugin and scripts (`khaos/`), the reported datasets, and the comparison
tables with the cost-effectiveness metrics C_B / C_T (`compare_baselines.py`).
See `experiments/baselines/README.md`.

## BCSD experiment

`experiments/bcsd/` contains the scripts for the binary-code similarity
detection evaluation (eight BCSD models, O0–O3, target pools of 32 and
1,000 functions, MRR / Recall@1): model adapters, embedding extraction,
retrieval evaluation, and the reported result tables. Third-party model
weights are not redistributed (size/licensing; three models require IDA Pro):
`data/model_manifest.json` and `models/README.md` give the official sources and
setup steps; for GraphEmb/ProTST/ORCAS (no official pretrained checkpoint) the
wrapper, training scripts and, for GraphEmb/ORCAS, the trained weights are
included under `experiments/bcsd/models/`. See `experiments/bcsd/README.md`.

## How the pass works

For each eligible pair of functions, FunFuse:

1. **Selects a function pair.** Eligible functions are paired automatically.
   Pair selection can be reproduced with a fixed random seed.
2. **Shares parameters.** Compatible LLVM IR parameters are mapped to common
   argument slots using minimum-cost, maximum-cardinality bipartite matching
   (cost classes: exact 0, integer width 2, floating-point precision 4,
   pointer bitcast 5, pointer-integer 8). Necessary type conversions are
   inserted; incompatible parameters remain separate. Pointer-integer
   sharing uses `inttoptr` at the call site and `ptrtoint` back in the
   fused body.
3. **Shares local storage.** Compatible `alloca` objects from the two function
   bodies may reuse stack slots when their size, alignment, lifetime, and
   access semantics permit it.
4. **Unifies return types.** The fused function handles identical and
   compatible returns, `void`/non-`void` combinations, and otherwise
   incompatible returns using an aggregate representation.
5. **Dispatches with GF(2) encoding.** A 32-bit control state is interpreted
   using a 2×32 binary matrix. Different control values can identify the same
   original function, while an invariant-based predicate selects the correct
   body.
6. **Interleaves control flow.** Opaque predicates add infeasible
   cross-function edges to the fused control-flow graph. The extra edges are
   visible to static analysis but do not change which original function
   executes.
7. **Rewrites call sites.** Direct calls are redirected to the fused function.
   Where an externally visible function interface must be preserved, a
   trampoline wrapper forwards calls to the fused implementation.

The fused implementation is marked `optnone` by default to prevent subsequent
optimization from simplifying the obfuscation.

## Build the shared library

### Requirements

- LLVM 14, including development headers and LLVM CMake configuration
- CMake 3.13 or later
- Ninja and a C++14 compiler

### Build

From the repository root:

```bash
cmake -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DLLVM_DIR=/path/to/llvm-14/lib/cmake/llvm \
  -S . -B build

ninja -C build
```

The CMake target produces **`build/FuncFuseV31.so`**.

## Apply the pass

```bash
# 1. Compile source code to optimized LLVM bitcode.
clang -O2 -emit-llvm -c src.c -o src.bc

# 2. Load the plugin and run function fusion.
opt -load-pass-plugin=build/FuncFuseV31.so \
  -passes=func-fuse-v3.1 src.bc -o fused.bc

# 3. Generate the object file without re-optimizing the fused IR.
clang -O0 -c fused.bc -o src.o

# 4. Link with the rest of the program as usual.
```

For multi-file projects, apply this sequence to each translation unit and link
the resulting object files normally. Perform optimization before fusion
rather than running another IR optimization pipeline afterward.

### Configuration

Pass settings are supplied through environment variables (LLVM 14 loads pass
plugins only after `opt` has parsed its command line, so the plugin's
`cl::opt` values cannot come from argv):

| Variable | Default | Purpose |
|---|---:|---|
| `FUSION_SEED` | `12345` | Random seed for reproducible function pairing |
| `FUSION_MAX_PAIRS` | `0` | Maximum pairs per module (`0` means all eligible pairs) |
| `FUSION_CROSS_FAKE_EDGES` | `2` | Infeasible cross-function edges per direction (`0` = density mode) |
| `FUSION_CROSS_FAKE_EDGE_PERCENT` | `25` | Density mode: percent of eligible split sites |
| `FUSION_CROSS_FAKE_EDGE_MAX` | `12` | Density-mode cap per direction (`0` = no cap) |
| `FUSION_MAX_FUNC_INSTRUCTIONS` | `1500` | Do not pair functions larger than this |
| `FUSION_SHARE_LOCALS` | `1` | Enable compatible local-storage sharing |
| `FUSION_SHARE_PARAMS` | `1` | `0` = disable parameter sharing (data-sharing experiments, U/L variants) |
| `FUSION_DISABLE_CROSS_EDGES` | `0` | `1` = disable cross-function edges (boundary-recovery baseline, p = 0) |
| `FUSION_ALLOW_VARARG` | `1` | Allow eligible local-linkage variadic functions |
| `FUSION_REFUSE` | `0` | `1` = allow re-fusing already-fused functions (cascade mode) |
| `FUSION_NO_OPTNONE` | `0` | `1` = do not mark fused functions `optnone` |
| `FUSION_EXCLUDE` | — | Semicolon-separated function names to exclude |
| `FUSION_EXCLUDE_TUS` | — | Semicolon-separated module basenames to exclude |
| `FUSION_COVERAGE_STATS` | `0` | Print per-module coverage statistics |
| `FUSION_COVERAGE_DETAIL` | `0` | Print per-function coverage and per-pair metrics |

Example:

```bash
FUSION_SEED=23456 FUSION_CROSS_FAKE_EDGES=2 \
opt -load-pass-plugin=build/FuncFuseV31.so \
  -passes=func-fuse-v3.1 src.bc -o fused.bc
```

## Experimental results

FunFuse was evaluated on ten C/C++ packages—SQLite, Lua, Coreutils, Binutils,
Curl, Libxml2, Libpng, Tcpdump, OpenSSL, and LevelDB—using `-O2` optimization
before fusion and `-O0` code generation after fusion. All transformed programs
passed their original project test suites.

### Overall results

| Metric | Result |
|---|---:|
| Functions fused | 21,922 of 23,153 (94.68%) |
| Fused function pairs | 10,961 |
| Formal parameters | 51,286 → 34,724 (32.29% fewer) |
| Local-storage objects | 10,750 → 9,636 (10.36% fewer) |
| Mean object-file `.text` expansion ratio | 1.2126× |
| Mean stripped-ELF expansion ratio | 1.1680× |
| Geometric-mean CPU-time ratio | 1.0368× |
| BinDiff similarity in the method comparison | 35.0% |

### Results by benchmark

Ratios compare transformed programs with their original versions; `1.0×`
indicates no change.

| Package | Fusion coverage | `.text` size ratio | Stripped ELF ratio | CPU-time ratio |
|---|---:|---:|---:|---:|
| SQLite | 98.50% | 1.1407× | 1.1399× | 1.0331× |
| Lua | 96.25% | 1.2522× | 1.1932× | 1.0073× |
| Coreutils | 91.55% | 1.1318× | 1.1854× | 1.0718× |
| Binutils | 94.70% | 1.1836× | 1.1227× | 1.0335× |
| Curl | 92.95% | 1.2456× | 1.1475× | 1.0189× |
| Libxml2 | 97.21% | 1.2089× | 1.1675× | 1.0847× |
| Libpng | 97.53% | 1.1772× | 1.1633× | 0.9851× |
| Tcpdump | 94.40% | 1.1080× | 1.0468× | 1.0473× |
| OpenSSL | 93.56% | 1.3235× | 1.2192× | 1.0247× |
| LevelDB | 95.22% | 1.3543× | 1.2944× | 1.0658× |
| **Overall** | **94.68%** | **1.2126×** | **1.1680×** | **1.0368× (GM)** |

### Binary-code similarity detection

The evaluation used eight binary-code similarity detection (BCSD) models at
optimization levels `-O0` through `-O3`. The table reports averages across
models and optimization levels, with lower values indicating more difficult
retrieval of original functions after fusion.

| Target-pool size | Mean reciprocal rank (MRR) | Recall@1 |
|---|---:|---:|
| 32 functions | 0.335 | 0.185 |
| 1,000 functions | 0.090 | 0.018 |

### Comparison with other obfuscation methods

| Method | `.text` size ratio | CPU-time ratio | BinDiff similarity |
|---|---:|---:|---:|
| **FunFuse** | **1.213×** | **1.037×** | **35.0%** |
| OLLVM-FLA | 1.795× | 5.451× | 36.1% |
| OLLVM-FLA+BCF+SUB | 2.398× | 6.544× | 30.9% |
| Tigress-Flatten+Opaque | 2.489× | 1.304× | 57.9% |
