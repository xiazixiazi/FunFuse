#!/usr/bin/env python3
"""protst_model.py — shared code for the ProTST BCSD model.

ProTST (Lu et al., SANER 2025): raw-byte RoBERTa encoder with 256 byte tokens
+ 5 special tokens (vocab 261). Function embedding = mean of the encoder's
last hidden states over non-pad tokens, passed through a 2-layer MLP decoder
and L2-normalised (same architecture as src/finetune_linear_evaluation/
funcsim/funcsimcls.py in the official repository).
"""

import os

import torch
import torch.nn as nn
import torch.nn.functional as F
from transformers import RobertaConfig, RobertaModel

# vocabulary
PAD, UNK, CLS, SEP, MASK = 0, 1, 2, 3, 4
BYTE_OFFSET = 5
VOCAB_SIZE = 261            # 256 byte tokens + 5 special tokens
MAX_BYTES = 510             # [CLS] + 510 bytes + [SEP] = max_length 512
MAX_LEN = 512


def encode_bytes(bs):
    """bytes -> (ids[512] LongTensor, attention_mask[512] LongTensor)."""
    b = bs[:MAX_BYTES]
    ids = torch.full((MAX_LEN,), PAD, dtype=torch.long)
    ids[0] = CLS
    ids[1:1 + len(b)] = torch.frombuffer(bytearray(b), dtype=torch.uint8).long() + BYTE_OFFSET
    ids[1 + len(b)] = SEP
    mask = torch.zeros(MAX_LEN, dtype=torch.long)
    mask[:2 + len(b)] = 1
    return ids, mask


def make_config():
    return RobertaConfig(
        vocab_size=VOCAB_SIZE,
        hidden_size=768,
        num_hidden_layers=12,
        num_attention_heads=12,
        intermediate_size=3072,
        max_position_embeddings=MAX_LEN + 2,
        type_vocab_size=1,
    )


class ProTSTEmbedder(nn.Module):
    """funcsimcls from the official ProTST repo."""

    def __init__(self, config=None):
        super().__init__()
        self.config = config or make_config()
        self.roberta = RobertaModel(self.config, add_pooling_layer=False)
        h = self.config.hidden_size
        self.decoder = nn.Sequential(
            nn.Linear(h, h), nn.Tanh(), nn.Linear(h, h)
        )

    def forward(self, input_ids, attention_mask):
        input_embeddings = self.roberta.embeddings(input_ids=input_ids)
        outputs = self.roberta(inputs_embeds=input_embeddings,
                               attention_mask=attention_mask)
        hidden = outputs.last_hidden_state
        m = attention_mask.unsqueeze(-1).to(hidden.dtype)
        mean = (hidden * m).sum(dim=1) / m.sum(dim=1).clamp(min=1.0)
        return F.normalize(self.decoder(mean), p=2, dim=1)


def load_roberta_base_into(roberta_model, init_word_embeddings=True):
    """Copy matching-shape weights from roberta-base into roberta_model.

    The word-embedding matrix differs in vocabulary size (50265 vs 261 byte
    tokens) and is left randomly initialised (N(0, 0.02)).
    """
    os.environ.setdefault("HF_ENDPOINT", "https://hf-mirror.com")
    base = RobertaModel.from_pretrained("roberta-base", add_pooling_layer=False)
    bsd = base.state_dict()
    msd = roberta_model.state_dict()
    good = {k: v for k, v in bsd.items() if k in msd and msd[k].shape == v.shape}
    skipped = [k for k in bsd if k not in good]
    roberta_model.load_state_dict(good, strict=False)
    if init_word_embeddings:
        nn.init.normal_(roberta_model.embeddings.word_embeddings.weight, mean=0.0, std=0.02)
    return len(good), skipped


def extract_elf_functions(path, max_bytes=510):
    """Return {func_name: bytes} from an ELF file's function symbols."""
    from elftools.elf.elffile import ELFFile
    out = {}
    try:
        with open(path, "rb") as f:
            elf = ELFFile(f)
            symtab = elf.get_section_by_name(".symtab")
            if symtab is None:
                symtab = elf.get_section_by_name(".dynsym")
            if symtab is None:
                return out
            etype = elf.header.e_type
            for sym in symtab.iter_symbols():
                if sym["st_info"]["type"] != "STT_FUNC":
                    continue
                size = sym["st_size"]
                shndx = sym["st_shndx"]
                if size <= 0 or not isinstance(shndx, int):
                    continue
                sec = elf.get_section(shndx)
                data = sec.data()
                val = sym["st_value"]
                off = val if etype == "ET_REL" else (val - sec["sh_addr"] if sec["sh_addr"] else val)
                if off < 0 or off + size > len(data):
                    continue
                out.setdefault(sym.name, data[off:off + min(size, max_bytes)])
    except Exception:  # noqa: BLE001
        pass
    return out
