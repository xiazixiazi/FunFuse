# Baseline comparison (OLLVM, Tigress and Khaos)

This folder contains the comparison with other obfuscation methods
reported in the evaluation (OLLVM, Tigress and Khaos baselines): the
measurement scripts, the reported datasets, and the comparison tables with
`C_B` / `C_T` cost-effectiveness metrics.

## Configurations

| Method | Configuration | Meaning |
|---|---|---|
| OLLVM | `FLA` | control-flow flattening |
| OLLVM | `BCF` | bogus control flow (30% of eligible basic blocks) |
| OLLVM | `SUB` | instruction substitution |
| OLLVM | `FLA+BCF+SUB` | combined OLLVM configuration |
| Tigress | `Opaque` | opaque predicates |
| Tigress | `Flatten` | control-flow flattening |
| Tigress | `Flatten+Opaque` | combined Tigress configuration |
| Khaos | `Khaos-Fus` | Khaos fission (Fis) + fusion (Fus), Deep Fusion |

OLLVM and Tigress are measured with the same three metrics:

- **`.text` CER** — code-size expansion ratio (obfuscated / original).
- **Runtime ratio** — execution-time ratio (geometric mean protocol).
- **BinDiff similarity (%)** — whole-ELF similarity of stripped binaries
  (lower means less similar to the original).

Cost-effectiveness metrics:

    C_B = (R_B - 1) / (1 - S)        C_T = (R_T - 1) / (1 - S)

where `R_B` is the `.text` CER, `R_T` the runtime ratio and `S` the BinDiff
similarity (0–1). Lower `C_B` / `C_T` mean lower resource cost per unit
decrease in structural similarity.

## Layout

```
experiments/baselines/
├── README.md                     this file
├── compare_baselines.py          builds the comparison table CSV + Markdown
├── data/
│   └── comparison_table.csv      reported comparison values (Table 7)
├── ollvm/
│   ├── README.md                 OLLVM baseline details
│   ├── plugin/                   OLLVM pass plugin source (bcf/flattening/sub)
│   ├── scripts/                  build, size, runtime and BinDiff scripts
│   └── data/                     v4 combined dataset + v3 source tables
├── tigress/
│   ├── README.md                 Tigress baseline details
│   ├── scripts/                  obfuscation, size, runtime and BinDiff pipeline
│   └── data/tigress_results.csv  reported aggregate results
└── khaos/
    ├── README.md                 Khaos-Fus baseline details
    ├── plugin/                   Khaos Fis/Fus pass source (LLVM 14)
    ├── scripts/                  build, size and runtime scripts
    └── data/khaos_results.csv    reported comparison values
```

## Reported comparison

| Method | Configuration | .text CER | Runtime ratio | BinDiff similarity (%) | C_B | C_T |
|---|---|---:|---:|---:|---:|---:|
| FunFuse | Function Fusion | 1.213 | 1.037 | 35.0 | 0.328 | 0.057 |
| OLLVM | FLA | 1.795 | 5.451 | 36.1 | 1.245 | 6.966 |
| OLLVM | BCF | 1.447 | 1.057 | 70.2 | 1.499 | 0.190 |
| OLLVM | FLA+BCF+SUB | 2.398 | 6.544 | 30.9 | 2.022 | 8.023 |
| Tigress | Opaque | 1.495 | 1.026 | 79.2 | 2.380 | 0.125 |
| OLLVM | SUB | 1.052 | 1.026 | 97.9 | 2.432 | 1.232 |
| Tigress | Flatten | 2.288 | 1.262 | 60.2 | 3.236 | 0.658 |
| Tigress | Flatten+Opaque | 2.489 | 1.304 | 57.9 | 3.537 | 0.722 |

The table above is stored in `data/comparison_table.csv`; the generated copy
with recomputed cost checks is written by:

```bash
python3 experiments/baselines/compare_baselines.py
# -> results/baselines/comparison_table.csv
#    results/baselines/comparison_table.md
```

## Sub-experiments

- **`ollvm/`** — the OLLVM pass plugin (`plugin/`), the OLLVM measurement
  pipeline (`scripts/`) and the v4 combined dataset (`data/v4_results.csv`,
  `data/v4_aggregates.csv`, `data/v4_unit_cost.csv`). Aggregates over 11
  packages (sqlite excluded); `.text` ratio is object-level, runtime is the
  geometric mean over packages, BinDiff is whole-ELF similarity.
  See `ollvm/README.md`.
- **`tigress/`** — the Tigress obfuscation pipeline (`scripts/`) and the
  reported aggregate results (`data/tigress_results.csv`). Tigress 4.0.10,
  seed 2025, C source level, partial translation-unit coverage.
  See `tigress/README.md`.
- **`khaos/`** — the Khaos-Fus baseline: Khaos Fis/Fus pass plugin source
  (`plugin/`), build/size/runtime scripts (`scripts/`) and the reported
  comparison with FunFuse (`data/khaos_results.csv`). See `khaos/README.md`.

## Comparison with Khaos-Fus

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

## Requirements

- LLVM 14 toolchain (`clang`, `clang++`, `opt` able to load the plugins) for
  the OLLVM builds; the OLLVM plugin is built from `ollvm/plugin/`.
- Tigress 4.0.10 and gcc for the Tigress pipeline.
- IDA Pro 8.2 + BinDiff 7 for the BinDiff similarity measurements
  (`IDAT`/`IDA_PATH`, `BINDIFF`/`BINDIFF_PATH`).
- Python 3.9+ (`numpy`/`matplotlib` for figures, `pandas`/`seaborn` for
  `tigress/scripts/ds_summary.py`).
- Benchmark source archives (the same versions as listed in
  `experiments/coverage/README.md`).
