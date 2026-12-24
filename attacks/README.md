# Attack scripts — function-boundary recovery experiments

These scripts implement the reverse-engineering experiments of the paper:

- **Section 5.5 — CFG-partitioning attacks** (`analyze_exp1.py`)
- **Section 5.6 — effect of data sharing** (`analyze_exp2.py`)

The attacker reads the **fused function's LLVM IR** (not a disassembled
binary) and tries to recover the bipartition of basic blocks that belongs to
the two original functions. Ground-truth provenance (`A`/`B` block labels)
is used only for scoring, never by the attacker.

## Files

| File | Contents |
|---|---|
| `attacks.py` | Attack implementations: A1 seeded min-cut, A2 spectral clustering, A3a adaptive GF(2) pruning, A3b oracle; CSA / ARI / BR-F1 scoring |
| `llparser.py` | Parser for the fused `.ll`: CFG, A/B provenance labels, fake cross edges and their GF(2) predicates |
| `evalutils.py` | Per-pair evaluation entry point (runs all attackers and collects metrics) |
| `stats.py` | Wilcoxon signed-rank, Cliff's delta, Spearman (numpy only) |
| `configs.py` | Experiment configurations: injection ratios p, seeds, data-sharing variants |
| `analyze_exp1.py` | Section 5.5 driver: every (pair, p, seed) → per-pair CSV + aggregated summary |
| `analyze_exp2.py` | Section 5.6 driver: every (pair, variant, seed) → per-pair CSV + aggregated summary |
| `data/pairs_v3.json` | Selected function pairs used in both experiments (576 pairs, included) |

The fused LLVM IR and per-pair result CSVs are not included; the fused IR is
regenerated from the bitcode dataset as described under **Inputs** below.

## Attack model in brief

- **A1 (minimum-cut).** The attack graph is the CFG restricted to blocks
  originating from the two fused functions (dispatcher/exit/scaffolding
  removed). The two known entry blocks are constrained to different sides; the
  partition is the minimum s-t cut.
- **A2 (spectral clustering).** Binary, unweighted, undirected adjacency of
  the same graph; Fiedler vector of the symmetric normalized Laplacian
  `L = I - D^(-1/2) W D^(-1/2)` (full eigendecomposition up to 2,500 nodes,
  deflated power iteration beyond). A2 is unseeded; labels are aligned with
  the ground truth only at scoring time.
- **A3a (adaptive).** Each cross-function fake edge is guarded by an opaque
  predicate that is a linear XOR form over the unknown 32-bit control state.
  The attacker derives the predicate's coefficient vector from the dispatcher
  masks and prunes an edge only if the form is provably constant; it reports
  how many predicates it examined and how many it pruned, then re-runs A1.
- **A3b (oracle).** Removes every fake edge and re-runs A1 — the attacker's
  best case.

Metrics: CSA, ARI, BR-F1, SR@0.95, `|E_cross|`, `R_cross` (Section 5.5);
CSA/BR-F1 for CFG-only and CFG+data attackers, DCR, VOE (Section 5.6).

## Inputs

Both drivers read `FUNFUSE_DATA/pairs_v3.json` (default: `./data`, i.e. the
included `data/pairs_v3.json`). Each entry has the fields:

| Field | Meaning |
|---|---|
| `pkg` | benchmark package |
| `file` | pre-fusion bitcode file, relative to the dataset root (`FUNFUSE_DATASET`, default `./dataset`), e.g. `coreutils/1199650308_parse-datetime.c.bc` |
| `a`, `b` | names of the two original functions |
| `blocks_a`, `blocks_b` | basic-block counts of the two functions |
| `bucket` | size bucket (`small`/`medium`/`large`) used for stratified selection |

The 576 pairs cover 10 packages (50–60 pairs per package). The underlying
bitcode dataset has the layout `<dataset>/<pkg>/*.bc`.

Both drivers also need the fused IR:

```
FUNFUSE_WORK/                 # default: ./work
└── fused/
    ├── 0000_cfg_p000_s12345.ll       # Section 5.5: <pair index>_<config id>.ll
    └── ...
```

The fused `.ll` files are produced by applying the pass to each pair's
bitcode (extract the two functions, run `-instnamer` so the provenance
suffixes survive, then run `func-fuse-v3.1`). Every file must contain the
fused function `<a>_vs_<b>_fusion`.

Run:

```bash
# Section 5.5 (writes results/exp1_per_pair.csv and exp1_summary.json)
python3 analyze_exp1.py

# Section 5.6 (writes results/exp2_per_pair.csv and exp2_summary.json)
python3 analyze_exp2.py
```

`FUNFUSE_RESULTS` overrides the output directory; `FUNFUSE_WORKERS` sets the
number of worker processes (default 8).

## Pass configuration used by the experiments

All configurations are expressed through the pass's environment-variable
interface:

| Environment knob | Used by |
|---|---|
| `FUSION_DISABLE_CROSS_EDGES=1` | p = 0; U/P/L/PL variants (no fake edges) |
| `FUSION_SHARE_PARAMS=0` | U and L variants (no parameter sharing) |
| `FUSION_SHARE_LOCALS=0` | U and P variants (no stack-slot sharing) |
| `FUSION_SEED` | 12345 / 23456 / 34567 (three randomized instances per pair) |
| `FUSION_CROSS_FAKE_EDGE_PERCENT` / `FUSION_CROSS_FAKE_EDGE_MAX` | injection density for p > 0 (cap removed) |

The plugin shipped in this repository supports all of them; the test script
`test/run_test.sh` additionally exercises the two experiment-specific knobs
(no cross edges, no parameter sharing) and verifies that program behavior is
preserved.
