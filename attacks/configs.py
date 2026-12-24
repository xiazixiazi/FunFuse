"""Fusion configurations for the two experiments."""

SEEDS = [12345, 23456, 34567]

# Experiment 1: CFG recovery vs fake-edge density
# fake percent p in {0,25,50,75,100}; p=0 uses the disable flag (true baseline)
EXP1_CONFIGS = []
for s in SEEDS:
    EXP1_CONFIGS.append({
        "id": f"cfg_p000_s{s}",
        "flags": ["-fusion-disable-cross-edges", f"-fusion-seed={s}"],
    })
    for p in (25, 50, 75, 100):
        EXP1_CONFIGS.append({
            "id": f"cfg_p{p:03d}_s{s}",
            "flags": ["-fusion-cross-fake-edges=0",
                      f"-fusion-cross-fake-edge-percent={p}",
                      "-fusion-cross-fake-edge-max=0",
                      f"-fusion-seed={s}"],
        })

# Experiment 2: data sharing variants (cross edges off for isolation)
EXP2_CONFIGS = []
for s in SEEDS:
    EXP2_CONFIGS.append({
        "id": f"data_U_s{s}",
        "flags": ["-share-compatible-params=0", "-share-compatible-locals=0",
                  "-fusion-disable-cross-edges", f"-fusion-seed={s}"],
    })
    EXP2_CONFIGS.append({
        "id": f"data_P_s{s}",
        "flags": ["-share-compatible-locals=0",
                  "-fusion-disable-cross-edges", f"-fusion-seed={s}"],
    })
    EXP2_CONFIGS.append({
        "id": f"data_L_s{s}",
        "flags": ["-share-compatible-params=0",
                  "-fusion-disable-cross-edges", f"-fusion-seed={s}"],
    })
    EXP2_CONFIGS.append({
        "id": f"data_PL_s{s}",
        "flags": ["-fusion-disable-cross-edges", f"-fusion-seed={s}"],
    })
# full method: data sharing + control-flow interleaving (default pass settings)
for s in SEEDS:
    EXP2_CONFIGS.append({
        "id": f"data_PLCF_s{s}",
        "flags": [f"-fusion-seed={s}"],
    })

ALL_CONFIGS = {c["id"]: c for c in EXP1_CONFIGS + EXP2_CONFIGS}
