#!/usr/bin/env python3
"""Retrain the magic-wand CNN on data collected with tools/collect_dataset.py.

Topology is the original one (Conv 10x7x7 valid -> MaxPool 4 -> ReLU ->
Affine -> Softmax); only the number of outputs is set by the data
(EIGHT=0, CIRCLE=1, MINUS=2, NON=3 as in Spresense_magic_wand.ino labels[]).
The result is written as a .nnb with the layout of the original model
(tools/nnb_write.py), so the firmware converter, the official NNabla C
Runtime and Spresense DNNRT can all use it.

Augmentation: every recorded sample carries the heading/roll time series
since the canvas reset, so new training images are produced by replaying the
series through the bit-accurate canvas model (tools/wand_sim.py) with random
scale, rotation, offset and noise. The recorded image itself is checked
against the replay first (samples that do not reproduce are reported).

Validation is by sample (all augmentations of a sample stay in its split).

Requires tensorflow (separate venv). Usage:
  train_model.py --data dataset/real --base models/original/model.nnb \
      --out models/trained/model.nnb --report docs/reports/train_report.json
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import nnb  # noqa: E402
import nnb_write  # noqa: E402
import wand_sim  # noqa: E402

LABELS = ["EIGHT", "CIRCLE", "MINUS", "NON"]


def load_samples(dirs):
    out = []
    for d in dirs:
        for f in sorted(Path(d).glob("*.json")):
            m = json.loads(f.read_text())
            cols = m["imu_columns"]
            imu = np.array(m["imu"], dtype=np.float64).reshape(-1, len(cols))
            out.append(dict(name=f"{Path(d).name}/{f.stem}", label=int(m["label"]),
                            image=np.array(m["image"], dtype=np.uint8),
                            heading=imu[:, cols.index("heading")] if len(imu) else np.zeros(0),
                            roll=imu[:, cols.index("roll")] if len(imu) else np.zeros(0)))
    return out


def replay(heading, roll):
    return wand_sim.render(list(zip(heading, roll)))


def augment(s, rng):
    h, r = s["heading"].copy(), s["roll"].copy()
    if len(h) == 0:
        return s["image"]
    k = rng.uniform(0.7, 1.35)                       # gesture size
    a = np.deg2rad(rng.uniform(-15, 15))             # drawing rotation
    hh, rr = k * (h * np.cos(a) - r * np.sin(a)), k * (h * np.sin(a) + r * np.cos(a))
    hh += rng.normal(0, 0.6, len(h))                 # jitter
    rr += rng.normal(0, 0.6, len(r))
    # offset of the whole drawing, but keep the first point (canvas starts at the centre)
    dh, dr = rng.uniform(-8, 8), rng.uniform(-8, 8)
    ramp = np.minimum(np.arange(len(h)) / 3.0, 1.0)
    hh += dh * ramp
    rr += dr * ramp
    if len(h) > 12 and rng.random() < 0.3:           # speed change: drop / repeat samples
        idx = np.sort(rng.choice(len(h), size=int(len(h) * rng.uniform(0.8, 1.2)), replace=True))
        hh, rr = hh[idx], rr[idx]
    return replay(hh, rr)


def derive_non(s, rng):
    """Extra NON images from real motion: MINUS rotated to vertical / diagonal
    lines, CIRCLE cut to an arc. Returns None if not applicable."""
    h, r = s["heading"], s["roll"]
    if not s["replay_ok"] or len(h) < 6:
        return None
    if s["label"] == 2:                                   # MINUS -> rotated line
        a = np.deg2rad(rng.uniform(40, 90) * rng.choice([-1, 1]))
        hh, rr = h * np.cos(a) - r * np.sin(a), h * np.sin(a) + r * np.cos(a)
    elif s["label"] == 1:                                 # CIRCLE -> arc
        n = max(3, int(len(h) * rng.uniform(0.3, 0.55)))
        hh, rr = h[:n], r[:n]
    else:
        return None
    k = rng.uniform(0.8, 1.2)
    return replay(k * hh, k * rr)


def build(n_out, init=None):
    import tensorflow as tf
    inp = tf.keras.Input(shape=(28, 28, 1), name="image")
    x = tf.keras.layers.Conv2D(10, 7, padding="valid", name="conv")(inp)
    x = tf.keras.layers.MaxPool2D(4, 4, padding="valid", name="pool")(x)
    x = tf.keras.layers.ReLU(name="relu")(x)
    x = tf.keras.layers.Flatten(name="flatten")(x)
    x = tf.keras.layers.Dropout(0.2)(x)
    x = tf.keras.layers.Dense(n_out, name="fc")(x)
    out = tf.keras.layers.Softmax(name="softmax")(x)
    m = tf.keras.Model(inp, out)
    if init is not None:
        m.get_layer("conv").set_weights([init[0].transpose(2, 3, 1, 0), init[1]])
    return m


def perm_hwc_to_chw(C=10, PH=5, PW=5):
    """perm[keras_index] = nnabla_index (Keras flattens H,W,C, NNabla C,H,W)."""
    p = np.empty(C * PH * PW, dtype=int)
    for c in range(C):
        for h in range(PH):
            for w in range(PW):
                p[h * PW * C + w * C + c] = c * PH * PW + h * PW + w
    return p


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", nargs="+", default=["dataset/real"])
    ap.add_argument("--base", default="models/original/model.nnb")
    ap.add_argument("--out", default="models/trained/model.nnb")
    ap.add_argument("--report")
    ap.add_argument("--aug", type=int, default=40, help="augmented copies per training sample")
    ap.add_argument("--epochs", type=int, default=60)
    ap.add_argument("--val", type=float, default=0.2)
    ap.add_argument("--seed", type=int, default=0)
    ap.add_argument("--final", action="store_true", help="train on all samples (no hold-out)")
    ap.add_argument("--derive-non", type=int, default=6,
                    help="NON images derived per MINUS/CIRCLE sample (rotated lines, arcs); 0 = off")
    a = ap.parse_args()

    import tensorflow as tf
    tf.keras.utils.set_random_seed(a.seed)
    rng = np.random.default_rng(a.seed)

    samples = load_samples(a.data)
    if not samples:
        sys.exit("no samples")
    n_out = len(LABELS)
    counts = {LABELS[i]: sum(s["label"] == i for s in samples) for i in range(n_out)}
    print("samples per class:", counts)

    for s in samples:
        s["replay_ok"] = bool(len(s["heading"])) and np.array_equal(replay(s["heading"], s["roll"]),
                                                                     s["image"])
    # e.g. ring buffer overflow (> CONFIG_APP_DATALOG_RECORDS since the reset): image only
    mismatch = [s["name"] for s in samples if not s["replay_ok"]]
    print(f"replay check: {len(samples) - len(mismatch)}/{len(samples)} reproduce the recorded image")

    # split by sample, stratified
    tr, va = [], []
    for c in range(n_out):
        cs = [s for s in samples if s["label"] == c]
        rng.shuffle(cs)
        nv = 0 if a.final else max(1, int(round(len(cs) * a.val))) if len(cs) > 3 else 0
        va += cs[:nv]
        tr += cs[nv:]

    NON = LABELS.index("NON")

    def make(ss, n_aug, n_derive):
        X, Y = [], []
        for s in ss:
            X.append(s["image"]); Y.append(s["label"])
            for _ in range(n_aug if s["replay_ok"] else 0):
                X.append(augment(s, rng)); Y.append(s["label"])
            for _ in range(n_derive):
                im = derive_non(s, rng)
                if im is not None:
                    X.append(im); Y.append(NON)
        return np.array(X, np.float32)[..., None], np.array(Y)

    Xtr, Ytr = make(tr, a.aug, a.derive_non * a.aug // 10)
    print(f"train {len(tr)} samples -> {len(Xtr)} images, val {len(va)} samples")

    base = nnb.load(a.base)
    m = build(n_out, (base.var(1).data, base.var(2).data))
    m.compile(optimizer=tf.keras.optimizers.Adam(3e-3),
              loss="sparse_categorical_crossentropy", metrics=["accuracy"])
    cw = {c: len(Ytr) / (n_out * max(1, (Ytr == c).sum())) for c in range(n_out)}
    m.fit(Xtr, Ytr, epochs=a.epochs, batch_size=64, shuffle=True, class_weight=cw, verbose=2)

    report = {"samples": counts, "train_samples": len(tr), "val_samples": len(va),
              "train_images": int(len(Xtr)), "replay_mismatch": mismatch,
              "epochs": a.epochs, "aug": a.aug, "seed": a.seed}
    if va:
        Xva = np.array([s["image"] for s in va], np.float32)[..., None]
        Yva = np.array([s["label"] for s in va])
        P = m.predict(Xva, verbose=0)
        pred = P.argmax(1)
        cm = np.zeros((n_out, n_out), int)
        for t, p in zip(Yva, pred):
            cm[t, p] += 1
        acc = float((pred == Yva).mean())
        print(f"validation accuracy {acc:.3f} ({(pred == Yva).sum()}/{len(Yva)})")
        print("confusion (rows=true, cols=pred)", LABELS)
        print(cm)
        # derived NON shapes from the held-out samples (not seen in training)
        Xd, Yd = make([s for s in va if s["label"] != NON], 0, 5)
        sel = Yd == NON
        if sel.any():
            pd = m.predict(Xd[sel], verbose=0).argmax(1)
            dn = float((pd == NON).mean())
            print(f"derived NON (rotated lines / arcs) from val samples: {dn:.3f} ({(pd == NON).sum()}/{sel.sum()})")
            report["val_derived_non_accuracy"] = dn
        report.update(val_accuracy=acc, confusion=cm.tolist(),
                      val_errors=[{"sample": s["name"], "true": LABELS[t], "pred": LABELS[p]}
                                  for s, t, p in zip(va, Yva, pred) if t != p])

    # export to .nnb (NNabla layout)
    kw, kb = m.get_layer("conv").get_weights()
    fw, fb = m.get_layer("fc").get_weights()
    conv_w = kw.transpose(3, 2, 0, 1).astype(np.float32)          # [10,1,7,7]
    fc_w = np.empty_like(fw)
    fc_w[perm_hwc_to_chw()] = fw                                   # rows in C,H,W order
    Path(a.out).parent.mkdir(parents=True, exist_ok=True)
    out_vars = [f.outputs[0] for f in base.functions[3:]]          # affine, softmax outputs
    nnb_write.write(a.base, a.out,
                    {1: conv_w, 2: kb.astype(np.float32), 3: fc_w.astype(np.float32),
                     4: fb.astype(np.float32)},
                    {v: [1, n_out] for v in out_vars})

    # the exported file must give the Keras result
    net = nnb.load(a.out)
    chk = np.array([s["image"] for s in samples[:16]], np.float32)
    ref = m.predict(chk[..., None], verbose=0)
    got = np.stack([nnb.forward(net, x.reshape(1, 1, 28, 28), dtype=np.float32).ravel() for x in chk])
    d = float(np.abs(ref - got).max())
    print(f"exported {a.out}: max |keras - nnb| = {d:.2e}")
    report["export_max_abs_diff"] = d
    if a.report:
        Path(a.report).parent.mkdir(parents=True, exist_ok=True)
        Path(a.report).write_text(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
