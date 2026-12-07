#!/usr/bin/env python3
"""Minimal, spec-based reader for NNabla C Runtime binary networks (.nnb).

The layout implemented here follows nnabla-c-runtime
(https://github.com/sony/nnabla-c-runtime), specifically:

  include/nnablart/network.h
      nn_network_t   = { u32 version; u32 api_level;
                         nn_list_t buffers, variables, functions, inputs, outputs;
                         nn_memory_t memory; }                    (56 bytes)
      nn_list_t      = { u32 size; i32 list; }                   (list = index id)
      nn_memory_t    = { u32 num_of_data; u32 data_size; }
      nn_variable_t  = { u32 id; nn_list_t shape;
                         {type:4, fp_pos:4} (packed in one u32);
                         i32 data_index; }                       (20 bytes)
      nn_function_t  = { {type:16, impl:16} (one u32);
                         nn_list_t inputs; nn_list_t outputs; }  (20 bytes) + args
  src/runtime/runtime_internal.h
      index area  : i32[num_of_data] directly after nn_network_t
      data area   : directly after the index area
      NN_GET(n,i) : data_area + index[i]
  src/runtime/runtime.c
      buffers list holds buffer sizes; for NNB version 2 the size is in
      *floats*, for version >= 3 in bytes.
      variable.data_index < 0  -> buffer[-data_index-1]
      variable.data_index >= 0 -> parameter data at NN_GET(n, data_index)
  src/runtime/function_context.c
      Legacy function ids (api_level 1) map onto the current argument structs:
      NN_FUNCTION_CONVOLUTION_0 (1)  -> nn_function_convolution_t
      NN_FUNCTION_MAX_POOLING_0 (5)  -> nn_function_max_pooling_t

Affine weights are stored TRANSPOSED in .nnb files: the exporter
(nnabla python/src/nnabla/utils/converter/nnablart/utils.py,
affine_transpose_weight, applied via NNB_PREPROCESS_LIST) rewrites the
[in, out] parameter as [out, in] data while keeping the declared shape
[in, out]; the C runtime then reads w[j * in + i]
(src/functions/implements/neural_network/affine/affine_generic.c).
load() undoes this so Variable.data is always in the logical [in, out]
layout; Variable.stored_transposed records it.

Only the functions needed by the Spresense magic-wand model are decoded in
detail; anything else is reported with its raw type id so nothing is guessed.
"""
from __future__ import annotations

import struct
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np

# Function type ids from include/nnablart/network.h (nn_function_type_t)
FUNC_NAMES = {
    0: "Affine",
    1: "Convolution_0",   # api_level legacy id, args [iiIiIiIi]
    265: "Convolution",
    5: "MaxPooling_0",    # legacy id, args [iIiIBiI]
    266: "MaxPooling",
    6: "AveragePooling_0",
    267: "AveragePooling",
    14: "ReLU",
    16: "Softmax",
    83: "Reshape_0",
    126: "Reshape",
}

DATA_TYPES = {0: "FLOAT", 1: "INT16", 2: "INT8", 3: "SIGN"}


@dataclass
class Variable:
    id: int
    shape: list[int]
    dtype: int
    fp_pos: int
    data_index: int
    data: np.ndarray | None = None  # parameters only (logical layout)
    stored_transposed: bool = False

    @property
    def buffer_index(self) -> int | None:
        return (-self.data_index - 1) if self.data_index < 0 else None


@dataclass
class Function:
    type: int
    impl: int
    inputs: list[int]
    outputs: list[int]
    args: dict = field(default_factory=dict)

    @property
    def name(self) -> str:
        return FUNC_NAMES.get(self.type, f"Unknown({self.type})")


@dataclass
class Network:
    version: int
    api_level: int
    buffers: list[int]           # sizes in bytes (normalised)
    variables: list[Variable]
    functions: list[Function]
    inputs: list[int]
    outputs: list[int]
    num_of_data: int
    data_size: int
    raw: bytes

    def var(self, vid: int) -> Variable:
        return self.variables[vid]


class _Reader:
    HEADER = struct.Struct("<16I")  # 14 u32 used; struct is 56 bytes

    def __init__(self, raw: bytes):
        self.raw = raw
        h = struct.unpack_from("<14I", raw, 0)
        (self.version, self.api_level,
         self.buf_n, self.buf_l, self.var_n, self.var_l, self.fn_n, self.fn_l,
         self.in_n, self.in_l, self.out_n, self.out_l,
         self.num_of_data, self.data_size) = h
        self.index_off = 56
        self.data_off = self.index_off + 4 * self.num_of_data
        expected = self.data_off + self.data_size
        if expected != len(raw):
            raise ValueError(f"NNB size mismatch: header says {expected}, file is {len(raw)}")
        self.index = struct.unpack_from(f"<{self.num_of_data}i", raw, self.index_off)

    def addr(self, idx: int) -> int:
        return self.data_off + self.index[idx]

    def ilist(self, size: int, idx: int) -> list[int]:
        if size == 0:
            return []
        return list(struct.unpack_from(f"<{size}i", self.raw, self.addr(idx)))

    def nnlist(self, off: int) -> list[int]:
        size, idx = struct.unpack_from("<Ii", self.raw, off)
        return self.ilist(size, idx)


def _decode_args(r: _Reader, ftype: int, off: int) -> dict:
    """Decode function arguments. off points just after the common part."""
    raw = r.raw
    if ftype in (1, 265):  # nn_function_convolution_t
        base_axis, = struct.unpack_from("<i", raw, off)
        pad = r.nnlist(off + 4)
        stride = r.nnlist(off + 12)
        dilation = r.nnlist(off + 20)
        group, = struct.unpack_from("<i", raw, off + 28)
        a = dict(base_axis=base_axis, pad=pad, stride=stride, dilation=dilation, group=group)
        if ftype == 265:
            a["channel_last"] = raw[off + 32]
        return a
    if ftype in (5, 266):  # nn_function_max_pooling_t
        kernel = r.nnlist(off)
        stride = r.nnlist(off + 8)
        ignore_border = raw[off + 16]          # uint8_t, then 3 bytes padding
        pad = r.nnlist(off + 20)
        a = dict(kernel=kernel, stride=stride, ignore_border=ignore_border, pad=pad)
        if ftype == 266:
            a["channel_last"] = raw[off + 28]
        return a
    if ftype == 0:  # nn_function_affine_t
        return dict(base_axis=struct.unpack_from("<i", raw, off)[0])
    if ftype == 14:  # nn_function_relu_t
        return dict(inplace=raw[off])
    if ftype == 16:  # nn_function_softmax_t
        return dict(axis=struct.unpack_from("<i", raw, off)[0])
    return {}


def load(path: str | Path) -> Network:
    raw = Path(path).read_bytes()
    r = _Reader(raw)

    buf_sizes = r.ilist(r.buf_n, r.buf_l)
    if r.version == 2:
        buf_bytes = [s * 4 for s in buf_sizes]   # version 2: size in floats
    else:
        buf_bytes = list(buf_sizes)

    variables = []
    for vidx in r.ilist(r.var_n, r.var_l):
        off = r.addr(vidx)
        vid, = struct.unpack_from("<I", raw, off)
        shape = r.nnlist(off + 4)
        bits, = struct.unpack_from("<I", raw, off + 12)
        data_index, = struct.unpack_from("<i", raw, off + 16)
        v = Variable(vid, shape, bits & 0xF, (bits >> 4) & 0xF, data_index)
        if data_index >= 0:
            if v.dtype != 0:
                raise NotImplementedError(f"variable {vid}: dtype {DATA_TYPES.get(v.dtype)} not supported")
            n = int(np.prod(shape))
            v.data = np.frombuffer(raw, dtype="<f4", count=n, offset=r.addr(data_index)).reshape(shape).copy()
        variables.append(v)

    functions = []
    for fidx in r.ilist(r.fn_n, r.fn_l):
        off = r.addr(fidx)
        word, = struct.unpack_from("<I", raw, off)
        ftype, impl = word & 0xFFFF, word >> 16
        ins = r.nnlist(off + 4)
        outs = r.nnlist(off + 12)
        functions.append(Function(ftype, impl, ins, outs, _decode_args(r, ftype, off + 20)))

    # Undo the exporter's affine weight transpose (see module docstring).
    for f in functions:
        if f.type == 0:
            v = variables[f.inputs[1]]
            if v.data is not None and not v.stored_transposed:
                n_in = v.shape[0]
                n_out = int(np.prod(v.shape[1:]))
                v.data = v.data.reshape(n_out, n_in).T.reshape(v.shape).copy()
                v.stored_transposed = True

    return Network(r.version, r.api_level, buf_bytes, variables, functions,
                   r.ilist(r.in_n, r.in_l), r.ilist(r.out_n, r.out_l),
                   r.num_of_data, r.data_size, raw)


# ---------------------------------------------------------------------------
# Reference (FP32, numpy) execution that mirrors nnabla-c-runtime semantics.
# ---------------------------------------------------------------------------

def _conv(x, w, b, pad, stride, dilation, group):
    n, c, h, wd = x.shape
    oc, icg, kh, kw = w.shape
    assert group == 1 and icg == c
    xp = np.pad(x, ((0, 0), (0, 0), (pad[0], pad[0]), (pad[1], pad[1])))
    oh = (h + 2 * pad[0] - (dilation[0] * (kh - 1) + 1)) // stride[0] + 1
    ow = (wd + 2 * pad[1] - (dilation[1] * (kw - 1) + 1)) // stride[1] + 1
    y = np.zeros((n, oc, oh, ow), dtype=np.float64)
    for i in range(kh):
        for j in range(kw):
            patch = xp[:, :, i * dilation[0]: i * dilation[0] + stride[0] * oh: stride[0],
                       j * dilation[1]: j * dilation[1] + stride[1] * ow: stride[1]]
            y += np.einsum("nchw,oc->nohw", patch, w[:, :, i, j])
    if b is not None:
        y += b.reshape(1, -1, 1, 1)
    return y


def _maxpool(x, kernel, stride, ignore_border, pad):
    # Same index arithmetic as src/functions/implements/neural_network/pooling.c
    n, c, hx, wx = x.shape
    kh, kw = kernel
    sh, sw = stride
    ph, pw = pad
    hy = (hx + ph - ((kh - ph) if ignore_border else 1)) // sh + 1
    wy = (wx + pw - ((kw - pw) if ignore_border else 1)) // sw + 1
    y = np.empty((n, c, hy, wy), dtype=x.dtype)
    for iy in range(hy):
        for jy in range(wy):
            hs, ws = iy * sh - ph, jy * sw - pw
            he, we = min(hs + kh, hx + ph), min(ws + kw, wx + pw)
            hs, ws, he, we = max(hs, 0), max(ws, 0), min(he, hx), min(we, wx)
            y[:, :, iy, jy] = x[:, :, hs:he, ws:we].max(axis=(2, 3))
    return y


def forward(net: Network, x: np.ndarray, dtype=np.float64, trace: dict | None = None) -> np.ndarray:
    """Run the network on input x (shape of input variable)."""
    vals: dict[int, np.ndarray] = {}
    in_var = net.var(net.inputs[0])
    vals[in_var.id] = np.asarray(x, dtype=dtype).reshape(in_var.shape)
    for v in net.variables:
        if v.data is not None:
            vals[v.id] = v.data.astype(dtype)
    for f in net.functions:
        a = f.args
        ins = [vals[i] for i in f.inputs]
        if f.type in (1, 265):
            y = _conv(ins[0], ins[1], ins[2] if len(ins) > 2 else None,
                      a["pad"], a["stride"], a["dilation"], a["group"])
        elif f.type in (5, 266):
            y = _maxpool(ins[0], a["kernel"], a["stride"], a["ignore_border"], a["pad"])
        elif f.type == 14:
            y = np.maximum(ins[0], 0)
        elif f.type == 0:
            ba = a["base_axis"]
            xin = ins[0].reshape(int(np.prod(ins[0].shape[:ba])), -1)
            w = ins[1].reshape(xin.shape[1], -1)
            y = xin @ w
            if len(ins) > 2:
                y = y + ins[2].reshape(1, -1)
        elif f.type == 16:
            ax = a["axis"]
            e = np.exp(ins[0] - ins[0].max(axis=ax, keepdims=True))
            y = e / e.sum(axis=ax, keepdims=True)
        else:
            raise NotImplementedError(f"function {f.name} not supported by reference")
        y = y.astype(dtype).reshape(net.var(f.outputs[0]).shape)
        vals[f.outputs[0]] = y
        if trace is not None:
            trace[f.outputs[0]] = y
    return vals[net.outputs[0]]


def mac_count(net: Network) -> list[tuple[str, int]]:
    res = []
    for f in net.functions:
        out = net.var(f.outputs[0]).shape
        if f.type in (1, 265):
            w = net.var(f.inputs[1]).shape
            res.append((f.name, int(np.prod(out)) * int(np.prod(w[1:]))))
        elif f.type == 0:
            w = net.var(f.inputs[1]).shape
            res.append((f.name, int(np.prod(w))))
        else:
            res.append((f.name, 0))
    return res
