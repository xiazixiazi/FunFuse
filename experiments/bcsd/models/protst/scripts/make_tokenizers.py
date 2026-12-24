#!/usr/bin/env python3
"""make_tokenizers.py — build the ProTST byte and architecture tokenizers.

Byte tokenizer (vocab 261): special tokens + 256 hex byte tokens ("00".."ff"),
Whitespace pre-tokenizer, [CLS]/[SEP] template — matches the paper
(256 byte values + [CLS],[SEP],[PAD],[MASK],[UNK]).
Architecture tokenizer (vocab 13): 8 architecture names + 5 special tokens,
as in src/prepare_tokenizer/train_arch_tokenizer.py of the official repo.
"""

import os

from tokenizers import Tokenizer
from tokenizers.models import WordLevel
from tokenizers.pre_tokenizers import Whitespace
from tokenizers.processors import TemplateProcessing

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DATA = os.path.join(ROOT, "data")


def make_byte_tokenizer():
    vocab = {"[PAD]": 0, "[UNK]": 1, "[CLS]": 2, "[SEP]": 3, "[MASK]": 4}
    for i in range(256):
        vocab[f"{i:02x}"] = 5 + i
    tok = Tokenizer(WordLevel(vocab=vocab, unk_token="[UNK]"))
    tok.pre_tokenizer = Whitespace()
    tok.post_processor = TemplateProcessing(
        single="[CLS] $A [SEP]",
        special_tokens=[("[CLS]", 2), ("[SEP]", 3)],
    )
    out = os.path.join(DATA, "tokenizer.json")
    tok.save(out)
    print(f"byte tokenizer vocab={tok.get_vocab_size()} -> {out}")


def make_arch_tokenizer():
    archs = ["x86_32", "x86_64", "arm_32", "arm_64",
             "mips_32", "mips_64", "mipseb_32", "mipseb_64"]
    special = ["[UNK]", "[CLS]", "[SEP]", "[PAD]", "[MASK]"]
    vocab = {t: i for i, t in enumerate(special + archs)}
    tok = Tokenizer(WordLevel(vocab=vocab, unk_token="[UNK]"))
    tok.pre_tokenizer = Whitespace()
    out = os.path.join(DATA, "architecture_tokenizer.json")
    tok.save(out)
    print(f"arch tokenizer vocab={tok.get_vocab_size()} -> {out}")


if __name__ == "__main__":
    os.makedirs(DATA, exist_ok=True)
    make_byte_tokenizer()
    make_arch_tokenizer()
