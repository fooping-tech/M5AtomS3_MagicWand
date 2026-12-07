"""Tests of the PC tools (run with: python -m pytest tests/python)."""
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import nnb  # noqa: E402
import wand_sim  # noqa: E402

MODEL = ROOT / "models/original/model.nnb"          # public 2-class model (parser tests)
TRAINED = ROOT / "models/trained/model.nnb"         # retrained 4-class model (firmware)


def test_nnb_structure():
    net = nnb.load(MODEL)
    assert net.version == 2 and net.api_level == 1
    assert [f.name for f in net.functions] == ["Convolution_0", "MaxPooling_0", "ReLU", "Affine", "Softmax"]
    assert net.var(net.inputs[0]).shape == [1, 1, 28, 28]
    assert net.var(net.outputs[0]).shape == [1, 2]
    assert sum(v.data.size for v in net.variables if v.data is not None) == 1002


def test_affine_weights_untransposed():
    """The exporter stores affine weights transposed; load() must undo it."""
    net = nnb.load(MODEL)
    aff = net.functions[3]
    w = net.var(aff.inputs[1])
    assert w.stored_transposed and w.data.shape == (250, 2)


def test_zero_image_matches_official_runtime():
    # value obtained from `nnablart infer` (official C runtime), docs/inference_report.md
    net = nnb.load(MODEL)
    p = nnb.forward(net, np.zeros((28, 28))).ravel()
    assert abs(p[0] - 0.00868) < 1e-5 and abs(p[1] - 0.99132) < 1e-5


def test_trained_model_structure():
    """Same layout as the original, only the class count differs."""
    net, orig = nnb.load(TRAINED), nnb.load(MODEL)
    assert [f.name for f in net.functions] == [f.name for f in orig.functions]
    assert [f.args for f in net.functions] == [f.args for f in orig.functions]
    assert net.var(net.outputs[0]).shape == [1, 4]
    assert net.var(3).data.shape == (250, 4) and net.var(3).stored_transposed


def test_golden_npz_consistent():
    g = np.load(ROOT / "tests/golden/wand_golden.npz")
    net = nnb.load(TRAINED)
    for img, prob in zip(g["images"], g["prob"]):
        p = nnb.forward(net, img.astype(np.float64)).ravel()
        assert np.abs(p - prob).max() < 1e-6


def test_canvas_c_semantics():
    # first point is drawn from the centre; negative virtual coords truncate toward 0
    c = wand_sim.Canvas28()
    c.draw(90.0, 0.0)       # vx = 120 - 126 = -6 -> cell 0 (C truncation, not -1)
    assert c.pixels[14, 0] == 1
    assert wand_sim._cdiv(-6 * 28, 240) == 0
    assert c.pixels.sum() >= 5
