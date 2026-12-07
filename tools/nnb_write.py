#!/usr/bin/env python3
"""Write a new .nnb by replacing parameters (and shapes) of an existing one.

Used to turn retrained weights into a model file with exactly the layout of
the original Spresense `model.nnb` (same functions, arguments, buffers), so
that the official NNabla C Runtime, Spresense DNNRT and tools/convert_model.py
can all use it.

Approach: the data area is split into the chunks addressed by the index area
(nn_network_t + index + data, see tools/nnb.py). Replaced parameters and
changed shape lists are written as *new* chunks appended to the data area and
the referencing structures are re-pointed, so chunks shared with other
variables are never modified. Offsets are rebuilt, 4-byte aligned.

Affine weights are given in the logical [in, out] layout and stored
transposed ([out, in] data), like the nnabla exporter does.
"""
from __future__ import annotations

import struct
from pathlib import Path

import numpy as np

import nnb


def write(src: str | Path, dst: str | Path, params: dict[int, np.ndarray],
          shapes: dict[int, list[int]] | None = None) -> None:
    """params: variable id -> new data (logical layout).
    shapes: variable id -> new shape (parameter or activation variables)."""
    raw = Path(src).read_bytes()
    r = nnb._Reader(raw)
    net = nnb.load(src)
    shapes = dict(shapes or {})
    for vid, arr in params.items():
        shapes.setdefault(vid, list(np.asarray(arr).shape))

    # chunks addressed by the index area
    offs = sorted(set(r.index))
    end = {o: (offs[i + 1] if i + 1 < len(offs) else r.data_size) for i, o in enumerate(offs)}
    data = raw[r.data_off:]
    chunks = [bytearray(data[o:end[o]]) for o in r.index]   # one copy per index entry
    shared = {}
    for i, o in enumerate(r.index):
        shared.setdefault(o, []).append(i)
    # entries sharing an offset must stay shared (same bytes); remember the owner
    owner = {i: shared[o][0] for i, o in enumerate(r.index)}

    def new_chunk(b: bytes) -> int:
        chunks.append(bytearray(b))
        owner[len(chunks) - 1] = len(chunks) - 1
        return len(chunks) - 1

    var_index = r.ilist(r.var_n, r.var_l)            # index id of each variable struct
    for v in net.variables:
        vchunk = owner[var_index[v.id]]
        vs = chunks[vchunk]
        if v.id in shapes:
            shp = [int(s) for s in shapes[v.id]]
            if len(shp) != len(v.shape):
                raise ValueError(f"variable {v.id}: rank change {v.shape} -> {shp}")
            idx = new_chunk(struct.pack(f"<{len(shp)}i", *shp))
            struct.pack_into("<Ii", vs, 4, len(shp), idx)
        if v.id in params:
            if v.data_index < 0:
                raise ValueError(f"variable {v.id} is not a parameter")
            a = np.asarray(params[v.id], dtype="<f4")
            if v.stored_transposed:
                a = a.T
            idx = new_chunk(np.ascontiguousarray(a).tobytes())
            struct.pack_into("<i", vs, 16, idx)

    # rebuild: only chunks that are owners get bytes; aliases reuse the owner's offset
    out_data = bytearray()
    new_off = {}
    for i in range(len(chunks)):
        if owner[i] != i:
            continue
        while len(out_data) % 4:
            out_data += b"\0"
        new_off[i] = len(out_data)
        out_data += chunks[i]
    while len(out_data) % 4:
        out_data += b"\0"
    index = [new_off[owner[i]] for i in range(len(chunks))]

    hdr = list(struct.unpack_from("<14I", raw, 0))
    hdr[12] = len(index)          # num_of_data
    hdr[13] = len(out_data)       # data_size
    blob = struct.pack("<14I", *hdr) + struct.pack(f"<{len(index)}i", *index) + bytes(out_data)
    Path(dst).write_bytes(blob)

    # self check
    chk = nnb.load(dst)
    for vid, arr in params.items():
        if not np.array_equal(chk.var(vid).data, np.asarray(arr, dtype=np.float32)):
            raise RuntimeError(f"variable {vid} did not round-trip")
    for vid, shp in shapes.items():
        if chk.var(vid).shape != list(shp):
            raise RuntimeError(f"variable {vid} shape did not round-trip")
