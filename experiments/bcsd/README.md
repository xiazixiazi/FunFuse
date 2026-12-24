# BCSD evaluation (effectiveness against binary code similarity detection)

This folder contains the scripts for the BCSD experiment of Section 5.3
(Tables 9–10): eight representative binary-code similarity detection models
are used to retrieve the original functions from the fused binaries at
optimization levels O0–O3, with target pools of 32 and 1,000 functions,
measured by MRR and Recall@1.

## Models

| Model | Embedding | Disassembler | Python deps | Reference |
|---|---:|---|---|---|
| CLAP | 768 | IDA Pro | torch, transformers | Wang et al. 2024 |
| jTrans | 768 | IDA Pro | torch, transformers | Wang et al. 2022 |
| SAFE | 100 | radare2 | tensorflow | Massarelli et al. 2019 |
| Gemini | 64 | IDA Pro | tensorflow | Xu et al. 2017 |
| Asm2Vec | 200 | radare2 | torch | Ding et al. 2019 |
| GraphEmb | 64 | radare2 | numpy | Massarelli et al. 2019 (BAR) |
| ProTST | 768 | none (ELF bytes) | torch, pyelftools | Lu et al. 2025 |
| ORCAS | 128 | radare2 | torch | Wang et al. 2025 |

**Model weights are not redistributed for the third-party models** (CLAP,
jTrans, SAFE, Gemini, Asm2Vec): they are large (100 MB – 1.1 GB each), have
their own releases/licenses, and two of them require the proprietary IDA Pro.
`data/model_manifest.json` gives the official code/weights URL, expected
directory layout and wrapper entry point for each model; `models/README.md`
has step-by-step setup commands. Place each model directory under
`$BCSD_MODELS_DIR/<model>` (or set `BCSD_<MODEL>_DIR`, e.g. `BCSD_CLAP_DIR`)
and run `scripts/check_models.py` to verify.

For the three models trained for this evaluation (GraphEmb, ProTST, ORCAS),
where no official pretrained checkpoint is available:

- `models/graphemb/` — inference wrapper, trained `weights.npz` + config, and
  training scripts; the i2v instruction embeddings come from the official
  SAFE/GraphEmb downloader (or the SAFE model directory).
- `models/protst/` — inference wrapper, model code and the complete
  **training script + data-builder** (`scripts/build_dataset.py`,
  `scripts/make_tokenizers.py`, `scripts/train_protst.py`) so the checkpoint
  `model/pytorch_model.bin` can be retrained.
- `models/orcas/` — implementation from the paper, trained checkpoint
  (7.8 MB) and training scripts (the official ORCAS repo has dataset only).

The wrapper scripts for the official models (the glue that calls each
model's embedding function) are also provided under `models/<model>/`.

## Dependencies

- **IDA Pro 8.2** headless (`idat64`) for CLAP, jTrans and Gemini. IDA is
  proprietary and cannot be redistributed; set `IDA_PATH=/path/to/idat64`.
  Without IDA the other five models can still be run. The BinDiff
  structural-similarity experiment (`run_bindiff_exp.py`) additionally needs
  **BinDiff 7** (`BINDIFF`, default `/usr/bin/bindiff`) and a `strip` tool
  (`STRIP_BIN` / `llvm-strip`).
- **radare2 4.5.1** (open source, used for SAFE/Asm2Vec/GraphEmb/ORCAS).
  `scripts/setup_radare2.sh` downloads the official 4.5.1 Linux build into
  `<repo>/tools/radare2`; then `export RADARE2_BIN=<repo>/tools/radare2/bin
  RADARE2_LIB=<repo>/tools/radare2/lib`. (If a model directory bundles its
  own `tools/radare2`, it is found automatically.)
- **Python**: `scripts/requirements.txt` (torch, transformers,
  tensorflow-cpu, numpy, scipy, networkx, r2pipe, pyelftools, click, tqdm,
  scikit-learn).

## Scripts

| File | Purpose |
|---|---|
| `scripts/make_bcsd_builds.sh` | Build base + fused binaries at O0–O3 via `experiments/coverage/build_pkg.sh` |
| `scripts/extract_embeddings.py` | Run each model on the base and fused ELF of every package/level; cache per-binary embeddings |
| `scripts/model_worker.py` | One (model, binary) extraction in a fresh process |
| `scripts/models_adapter.py` | Unified adapter resolving model dirs and calling each model's `*_get_embed` wrapper |
| `scripts/evaluate_retrieval.py` | Query→fused-target mapping, pools of 32/1,000, MRR / Recall@1 |
| `scripts/run_bcsd_all.sh` | Driver over optimization levels / models |
| `scripts/check_models.py` | Check model directories, files, disassembler and Python dependencies |
| `scripts/setup_radare2.sh` | Fetch radare2 4.5.1 locally |
| `scripts/run_bindiff_exp.py` | BinDiff similarity of base vs fused ELF (IDA + BinExport + BinDiff, stripped symbols) |
| `scripts/plot_bindiff.py` | Similarity / confidence bar figure from a summary CSV |
| `models/README.md` | Model sources, official URLs, copy/setup steps and provided artifacts |
| `models/<model>/` | Provided wrapper scripts; for GraphEmb/ORCAS the trained weights; for GraphEmb/ProTST/ORCAS the training scripts |

## Protocol implemented

1. Build base and fused binaries for the 10 packages at O0, O1, O2, O3:
   `bash scripts/make_bcsd_builds.sh O0 O1 O2 O3` →
   `work/<pkg>-<level>-base/` and `work/<pkg>-<level>-fused/`
   (representative ELF per package: `data/bcsd_artifacts.json`).
2. Embed every function of both binaries at each level with the evaluated
   model (`extract_embeddings.py`, results under `results/bcsd/embeddings/`).
3. The pass names a fused function `<a>_vs_<b>_fusion`; the two original
   functions `a` and `b` are queries whose ground-truth target is that fused
   function. All queries of the 10 packages at a level are shuffled with a
   fixed seed and grouped into target pools of 32 / 1,000; for each query
   the pool targets are ranked by cosine similarity of the embeddings and
   MRR / Recall@1 are averaged (`evaluate_retrieval.py`, output
   `results/bcsd/results_bcsd_measured.csv`).

## BinDiff structural similarity experiment

`scripts/run_bindiff_exp.py` measures the structural similarity between the
original and fused binaries (the BinDiff metric used in Section 5.2):

1. For each package the representative ELF (`data/bcsd_artifacts.json`) is
   taken from `<work>/<pkg>-<level>-base/` and `<work>/<pkg>-<level>-fused/`.
2. Both binaries are stripped (`llvm-strip --strip-all`), exported with IDA
   Pro 8.2 + BinExport, and compared with BinDiff 7 (base vs fused), plus a
   base-vs-base control run that validates the pipeline.
3. Outputs `results/bcsd/bindiff/summary_<level>.csv` and
   `report_bindiff_<level>.md` (similarity, confidence, matched functions,
   control similarity).

```bash
python3 scripts/run_bindiff_exp.py --level O0          # fused -O0 builds
python3 scripts/run_bindiff_exp.py --level O2 --packages curl lua
python3 scripts/plot_bindiff.py --csv results/bcsd/bindiff/summary_O0.csv
```

Reported reference results: `data/results_bindiff_v3.csv` (O2) and
`data/results_bindiff_v4.csv` (O0); overall mean similarity 35.0% at O0.

## Quick start

```bash
export PYTHON=/path/to/python        # env with requirements.txt installed
export IDA_PATH=/path/to/idat64
export RADARE2_BIN=/path/to/radare2/bin RADARE2_LIB=/path/to/radare2/lib
export BCSD_MODELS_DIR=/path/to/bcsd_model_dirs   # each model under <dir>/<model>

python3 scripts/check_models.py
bash scripts/make_bcsd_builds.sh O0
python3 scripts/extract_embeddings.py --model all --levels O0 --jobs 1
python3 scripts/evaluate_retrieval.py --model all --levels O0
```

Or the driver: `bash scripts/run_bcsd_all.sh` (all levels).

## Reported results

`data/results_pool32.csv` and `data/results_pool1000.csv` hold the paper's
Tables 9 and 10 (per model × optimization level, MRR and Recall@1, plus the
4-level average); `evaluate_retrieval.py` writes the measured values in the
same format so they can be compared directly.
