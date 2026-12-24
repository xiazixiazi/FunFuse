# BCSD model setup — sources and provided files

The evaluation uses eight BCSD models. **Third-party pretrained weights are
not redistributed here** (size / license); fetch them from the official
sources below. For the three models that have no officially published
checkpoint (GraphEmb, ProTST, ORCAS) this directory contains the wrapper
and training code, and for GraphEmb/ORCAS the trained weights as well.

Set `BCSD_MODELS_DIR=/path/to/bcsd_model` so that each model directory is
`$BCSD_MODELS_DIR/<model>` (or set `BCSD_<MODEL>_DIR` individually). After
setup run `../scripts/check_models.py` to verify.

Overall dependencies: IDA Pro 8.2 `idat64` (`IDA_PATH`) for CLAP / jTrans /
Gemini; radare2 4.5.1 (`RADARE2_BIN`, `RADARE2_LIB`; `../scripts/setup_radare2.sh`
downloads it) for SAFE / Asm2Vec / GraphEmb / ORCAS; Python packages from
`../requirements.txt`.

---

## CLAP — https://github.com/Hustcw/CLAP

Weights: Hugging Face `hustcw/clap-asm` (assembly encoder) and
`hustcw/clap-text`.

```bash
git clone https://github.com/Hustcw/CLAP "$BCSD_MODELS_DIR/clap"
# download the assembly encoder snapshot (includes clap_modeling.py + weights)
huggingface-cli download hustcw/clap-asm \
    --local-dir "$BCSD_MODELS_DIR/clap/model/asm"
cp models/clap/obj_2_vec_clap.py "$BCSD_MODELS_DIR/clap/"
mkdir -p "$BCSD_MODELS_DIR/clap/scripts"
cp models/clap/scripts/process_asm.py "$BCSD_MODELS_DIR/clap/scripts/"
export IDA_PATH=/path/to/idat64
```

## jTrans — https://github.com/vul337/JTrans

Weights: follow the repo README to download `models.tar.gz` /
`experiments.tar.gz`; the model directory is `model/jTrans-finetune/` and
the tokenizer is `jtrans_tokenizer/`.

```bash
git clone https://github.com/vul337/JTrans "$BCSD_MODELS_DIR/jtrans"
# ...fetch/extract models.tar.gz as described in the repo README...
cp models/jtrans/obj_2_vec_jtrans.py models/jtrans/data.py \
   models/jtrans/readidadata.py "$BCSD_MODELS_DIR/jtrans/"
cp -r models/jtrans/datautils/. "$BCSD_MODELS_DIR/jtrans/datautils/"
export IDA_PATH=/path/to/idat64
```

## SAFE — https://github.com/gadiluna/SAFE

Weights: the repo's `download_model.sh` fetches `data/safe.pb` and
`data/i2v/` (instruction embeddings + word2id).

```bash
git clone https://github.com/gadiluna/SAFE "$BCSD_MODELS_DIR/safe"
cd "$BCSD_MODELS_DIR/safe" && chmod +x download_model.sh && ./download_model.sh
cp models/safe/obj_2_vec_safe.py "$BCSD_MODELS_DIR/safe/"
```

## Gemini — https://github.com/xiaojunxu/dnn-binary-code-similarity

The repo ships `saved_model/graphnn-model_best.*`. Our `graphnnSiamese.py`
only changes the default device to `/cpu:0` so TensorFlow-CPU works.

```bash
git clone https://github.com/xiaojunxu/dnn-binary-code-similarity "$BCSD_MODELS_DIR/gemini"
cp models/gemini/obj_2_vec_gemini.py models/gemini/graphnnSiamese.py \
   "$BCSD_MODELS_DIR/gemini/"
cp -r models/gemini/featureExtractor/. "$BCSD_MODELS_DIR/gemini/featureExtractor/"
export IDA_PATH=/path/to/idat64
```

## Asm2Vec

No standalone official code (the original lives in Kam1n0); we use the
PyTorch implementation https://github.com/oalieno/asm2vec-pytorch. Place its
pretrained `model.pt` in the model directory.

```bash
git clone https://github.com/oalieno/asm2vec-pytorch "$BCSD_MODELS_DIR/asm2vec"
# put the pretrained weights as $BCSD_MODELS_DIR/asm2vec/model.pt
cp models/asm2vec/bin2vec_asm2vec.py models/asm2vec/bin2asm_wr.py \
   models/asm2vec/asm2vec_wr.py "$BCSD_MODELS_DIR/asm2vec/"
```

## GraphEmb — https://github.com/lucamassarelli/Unsupervised-Features-Learning-For-Binary-Similarity

The official repo has code but no pretrained checkpoint. Trained weights for
this evaluation are provided in `models/graphemb/model/`. The i2v
instruction-embedding files (`data/i2v/embedding_matrix.npy`,
`data/i2v/word2id.json`) come from the repo's `downloader.py -i2v`, or can be
copied from the SAFE model directory (`$BCSD_MODELS_DIR/safe/data/i2v/`).

```bash
git clone https://github.com/lucamassarelli/Unsupervised-Features-Learning-For-Binary-Similarity \
    "$BCSD_MODELS_DIR/graphemb"
cp models/graphemb/obj_2_vec_graphemb.py "$BCSD_MODELS_DIR/graphemb/"
mkdir -p "$BCSD_MODELS_DIR/graphemb/model"
cp models/graphemb/model/weights.npz models/graphemb/model/config.json \
   "$BCSD_MODELS_DIR/graphemb/model/"
# i2v data:
#   cd $BCSD_MODELS_DIR/graphemb && python downloader.py -i2v
#   or: cp -r $BCSD_MODELS_DIR/safe/data/i2v $BCSD_MODELS_DIR/graphemb/data/
```

Training scripts (optional, to reproduce the weights): `models/graphemb/scripts/`
(`build_train_db.py --spec <json>`, `train_graphemb.py`, `export_weights.py`).

## ProTST — https://github.com/purseclab/ProTST

The official repo publishes code only — no pretrained checkpoint. This
directory contains the complete inference wrapper and the training /
data-builder scripts; running them creates `model/pytorch_model.bin`.

```bash
cp -r models/protst "$BCSD_MODELS_DIR/protst"
cd "$BCSD_MODELS_DIR/protst"

python3 scripts/make_tokenizers.py       # data/tokenizer.json, architecture_tokenizer.json
# build base trees for zlib + libpcap at O0/O2/O3 (dataset_src has their tarballs):
#   bash <repo>/experiments/coverage/build_pkg.sh zlib O0 base
#   ... (zlib/libpcap x O0/O2/O3); also the 10 base trees for the MLM corpus
python3 scripts/build_dataset.py --work <repo>/work
HF_ENDPOINT=https://hf-mirror.com python3 scripts/train_protst.py \
    --mlm-steps 800 --mlm-batch 32 --mlm-lr 2e-5 --epochs 12 --batch-size 16 --lr 2e-5
# -> model/pytorch_model.bin
```

## ORCAS — https://github.com/Cao-Wuhui/ORCAS

The official repository contains only the vulnerability dataset (no model
code or weights). `models/orcas/` provides the implementation from the paper
and the trained checkpoint (7.8 MB).

```bash
cp -r models/orcas "$BCSD_MODELS_DIR/orcas"
export RADARE2_BIN=/path/to/radare2/bin RADARE2_LIB=/path/to/radare2/lib
```

Training scripts (optional): `models/orcas/scripts/build_dataset.py`,
`models/orcas/scripts/train_orcas.py` (build trees under `<repo>/work` for
zlib/libpcap at O0/O2/O3, same as ProTST).
