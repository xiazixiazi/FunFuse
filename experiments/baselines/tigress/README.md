# Tigress baseline (Flatten / Opaque / Flatten+Opaque)

This folder contains the Tigress baseline used in the paper's comparison
with other obfuscation methods: the measurement pipeline scripts and the
reported results for the three Tigress configurations.

## Configurations

Tigress 4.0.10 (Seed=2025) is applied at the C source level, per translation
unit:

| Variant | Tigress transforms |
|---|---|
| `flatten` | `InitEntropy` + `Flatten` |
| `opaque` | `InitEntropy` + `InitOpaque` + `AddOpaque` |
| `flatten_opaque` | `InitEntropy` + `InitOpaque` + `AddOpaque` + `Flatten` |

Because Tigress is a whole-program C obfuscator, each translation unit is
preprocessed, given an anchor `main` (which also anchors `InitOpaque`), and
obfuscated file by file; a constructor calls the anchor at load time. C++
package LevelDB is out of scope (Tigress is C-only).

## Results (`data/tigress_results.csv`)

Reported aggregate results (ten benchmark packages):

| Variant | `.text` CER | Runtime ratio | BinDiff similarity (%) | C_B | C_T |
|---|---:|---:|---:|---:|---:|
| Flatten | 2.288 | 1.262 | 60.2 | 3.236 | 0.658 |
| Opaque | 1.495 | 1.026 | 79.2 | 2.380 | 0.125 |
| Flatten+Opaque | 2.489 | 1.304 | 57.9 | 3.537 | 0.722 |

Metric definitions:

- **`.text` CER** — `.text` size ratio of the obfuscated object files to the
  original objects (sum over obfuscated TUs), averaged across packages.
- **Runtime ratio** — `mean(t_obf) / mean(t_orig)` per workload over 100
  interleaved runs; package value is the geometric mean over its programs
  (coreutils: 62 tools), aggregate is the geometric mean over packages.
- **BinDiff similarity** — whole-ELF similarity of the stripped primary
  artifact (lower = less similar to the original).
- **C_B / C_T** — `(R - 1) / (1 - S)` cost per unit BinDiff-similarity drop.

## Scripts (`scripts/`)

| Script | Purpose |
|---|---|
| `pkg_tigress_pipeline.py` | Per-TU Tigress obfuscation pipeline (preprocess → anchor main → tigress → constructor), writes `<pkg>_obf_<variant>` trees |
| `build_orig_all.sh` | Build the original (unobfuscated) package trees |
| `run_all_packages.sh`, `run_all_v2.sh` | Pipeline drivers for all packages / variants |
| `ds_measure.py`, `ds_measure_all.sh`, `ds_runtime_all.sh` | Code expansion (`.text`, `.text+.data`, stripped ELF) and runtime ratios |
| `ds_bindiff.py` | BinDiff similarity of stripped ELFs (IDA Pro 8.2 + BinDiff 7) |
| `ds_summary.py` | Aggregate per-package results into figures + summary |
| `obj_text_ratio.py` | Per-object `.text` ratio for the obfuscated translation units |
| `bench_pcap.c` | libpcap benchmark driver |
| `ds_runtime_runs.py` | Per-run runtime measurement (interleaved round-robin, 100 runs) |
| `coreutils_perrun_runner.py` | Per-tool runtime runner for the 62 coreutils tools |
| `aggregate_tigress.py`, `export_runs_csv.py` | Aggregate per-run ratios; export run CSVs |
| `run_all.sh` | Per-package per-run runtime campaign driver |

## Requirements

- Tigress 4.0.10 (`TIGRESS` env var, default `tigress`), gcc.
- IDA Pro 8.2 (`IDA_PATH` env var, `idat64`) and BinDiff 7 (`BINDIFF_PATH`) for
  the similarity metric.
- Python 3 with `pandas`, `matplotlib`, `seaborn` for `ds_summary.py`
  (the other scripts use the standard library only).
- The benchmark source trees placed under `TIGRESS_BASE` (default: this
  folder), as `<pkg>/` (original) and `<pkg>_obf_<variant>/` (obfuscated).

## Environment variables

| Variable | Default | Meaning |
|---|---|---|
| `TIGRESS_BASE` | this folder | root containing `<pkg>/` and `<pkg>_obf_<variant>/` trees |
| `TIGRESS` | `tigress` | Tigress binary |
| `TIGRESS_OLD` | — | obfuscated build-tree directory for the per-run runtime driver |
| `TIGRESS_OLD_TABLE` | — | optional earlier comparison table for `aggregate_tigress.py` |
| `IDA_PATH`, `BINDIFF_PATH` | `idat64`, `/usr/bin/bindiff` | BinDiff toolchain |

## Usage

```bash
# build original trees, then obfuscate every package with all three variants
bash experiments/baselines/tigress/scripts/build_orig_all.sh
bash experiments/baselines/tigress/scripts/run_all_packages.sh

# code-size and runtime measurements
bash experiments/baselines/tigress/scripts/ds_measure_all.sh
bash experiments/baselines/tigress/scripts/ds_runtime_all.sh

# BinDiff similarity
python3 experiments/baselines/tigress/scripts/ds_bindiff.py --workers 4
```
