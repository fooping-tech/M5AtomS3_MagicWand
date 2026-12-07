#!/usr/bin/env python3
"""Method B evaluation (PC side): rebuild the CNN in TensorFlow/Keras with the
trained NNabla weights, convert it to a TFLite flatbuffer (FP32, optionally
INT8) and compare it with the golden outputs of the official NNabla C Runtime.

Layout conversion (NNabla is NCHW, TFLite is NHWC):
  conv  W[oc, ic, kh, kw] -> Keras kernel[kh, kw, ic, oc]
  dense W[k, n] with k = c*25 + h*5 + w (NNabla C,H,W flatten)
        -> rows reordered to k' = h*50 + w*10 + c (Keras H,W,C flatten)
  MaxPool2D(4, 4, 'valid') drops the trailing rows/cols like ignore_border.

Requires tensorflow (not part of the firmware toolchain):
  python convert_tflite.py --model models/original/model.nnb --golden tests/golden/wand_golden.npz \
      --out models/converted/wand_model.tflite [--int8]
"""
import argparse
import json
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import nnb  # noqa: E402


def build_keras(net):
    import tensorflow as tf

    cw = net.var(1).data          # [10,1,7,7]
    cb = net.var(2).data          # [10]
    fw = net.var(3).data          # [250,2] logical (in,out)
    fb = net.var(4).data
    C, _, K, _ = cw.shape
    PH = PW = 5
    perm = np.empty(C * PH * PW, dtype=int)
    for c in range(C):
        for h in range(PH):
            for w in range(PW):
                perm[h * PW * C + w * C + c] = c * PH * PW + h * PW + w
    inp = tf.keras.Input(shape=(28, 28, 1), batch_size=1, name="image")
    x = tf.keras.layers.Conv2D(C, K, padding="valid", name="conv")(inp)
    x = tf.keras.layers.MaxPool2D(4, 4, padding="valid", name="pool")(x)
    x = tf.keras.layers.ReLU(name="relu")(x)
    x = tf.keras.layers.Flatten(name="flatten")(x)
    x = tf.keras.layers.Dense(fw.shape[1], name="fc")(x)
    out = tf.keras.layers.Softmax(name="softmax")(x)
    m = tf.keras.Model(inp, out)
    m.get_layer("conv").set_weights([cw.transpose(2, 3, 1, 0), cb])
    m.get_layer("fc").set_weights([fw[perm], fb])
    return m


def run_tflite(blob, images):
    import tensorflow as tf
    it = tf.lite.Interpreter(model_content=blob)
    it.allocate_tensors()
    ind, outd = it.get_input_details()[0], it.get_output_details()[0]
    res = []
    for img in images:
        x = img.astype(np.float32).reshape(1, 28, 28, 1)
        if ind["dtype"] == np.int8:
            s, z = ind["quantization"]
            x = np.clip(np.round(x / s + z), -128, 127).astype(np.int8)
        it.set_tensor(ind["index"], x)
        it.invoke()
        y = it.get_tensor(outd["index"]).astype(np.float32).ravel()
        if outd["dtype"] == np.int8:
            s, z = outd["quantization"]
            y = (y - z) * s
        res.append(y)
    return np.stack(res)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--model", default="models/original/model.nnb")
    ap.add_argument("--golden", default="tests/golden/wand_golden.npz")
    ap.add_argument("--out", default="models/converted/wand_model.tflite")
    ap.add_argument("--report")
    a = ap.parse_args()

    import tensorflow as tf
    net = nnb.load(a.model)
    g = np.load(a.golden)
    images, ref = g["images"], g["prob"]

    m = build_keras(net)
    keras_out = m.predict(images.reshape(-1, 28, 28, 1).astype(np.float32), verbose=0)

    conv = tf.lite.TFLiteConverter.from_keras_model(m)
    fp32 = conv.convert()
    Path(a.out).write_bytes(fp32)
    tfl = run_tflite(fp32, images)

    def rep():
        for img in images:
            yield [img.reshape(1, 28, 28, 1).astype(np.float32)]
    conv8 = tf.lite.TFLiteConverter.from_keras_model(m)
    conv8.optimizations = [tf.lite.Optimize.DEFAULT]
    conv8.representative_dataset = rep
    conv8.target_spec.supported_ops = [tf.lite.OpsSet.TFLITE_BUILTINS_INT8]
    conv8.inference_input_type = tf.int8
    conv8.inference_output_type = tf.int8
    int8 = conv8.convert()
    out8 = Path(a.out).with_name(Path(a.out).stem + "_int8.tflite")
    out8.write_bytes(int8)
    t8 = run_tflite(int8, images)

    report = {"tensorflow": tf.__version__,
              "fp32_tflite_bytes": len(fp32), "int8_tflite_bytes": len(int8),
              "keras_max_abs_diff": float(np.abs(keras_out - ref).max()),
              "tflite_fp32_max_abs_diff": float(np.abs(tfl - ref).max()),
              "tflite_fp32_argmax_agree": int((tfl.argmax(1) == ref.argmax(1)).sum()),
              "tflite_int8_max_abs_diff": float(np.abs(t8 - ref).max()),
              "tflite_int8_argmax_agree": int((t8.argmax(1) == ref.argmax(1)).sum()),
              "images": int(len(images)),
              "note": "INT8 calibrated only on the 16 golden images (no real dataset available)"}
    for k, v in report.items():
        print(f"{k:28} {v}")
    if a.report:
        Path(a.report).write_text(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
