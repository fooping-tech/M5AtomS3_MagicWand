#!/usr/bin/env python3
"""Print a human/machine readable description of an NNabla .nnb network.

Usage: inspect_nnb.py model.nnb [--json out.json]
"""
import argparse
import json
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import nnb  # noqa: E402


def describe(net):
    d = {
        "version": net.version, "api_level": net.api_level,
        "num_of_data": net.num_of_data, "data_size": net.data_size,
        "buffers_bytes": net.buffers,
        "inputs": net.inputs, "outputs": net.outputs,
        "variables": [], "functions": [],
    }
    for v in net.variables:
        e = {"id": v.id, "shape": v.shape, "type": nnb.DATA_TYPES.get(v.dtype), "fp_pos": v.fp_pos}
        if v.data is not None:
            e.update(kind="parameter", data_index=v.data_index, count=int(v.data.size),
                     min=float(v.data.min()), max=float(v.data.max()),
                     mean=float(v.data.mean()), std=float(v.data.std()))
        else:
            e.update(kind="buffer", buffer=v.buffer_index)
        d["variables"].append(e)
    macs = dict(enumerate(m for _, m in nnb.mac_count(net)))
    for i, f in enumerate(net.functions):
        d["functions"].append({"index": i, "type_id": f.type, "name": f.name, "impl": f.impl,
                               "inputs": f.inputs, "outputs": f.outputs, "args": f.args,
                               "out_shape": net.var(f.outputs[0]).shape, "macs": macs[i]})
    d["total_macs"] = int(sum(macs.values()))
    d["param_count"] = int(sum(v.data.size for v in net.variables if v.data is not None))
    d["param_bytes_fp32"] = d["param_count"] * 4
    d["activation_buffer_bytes"] = int(sum(net.buffers))
    return d


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("model")
    ap.add_argument("--json")
    a = ap.parse_args()
    net = nnb.load(a.model)
    d = describe(net)
    print(f"NNB version {d['version']}, api_level {d['api_level']}, "
          f"index entries {d['num_of_data']}, data area {d['data_size']} B")
    print(f"Buffers (bytes): {d['buffers_bytes']}  -> total {d['activation_buffer_bytes']} B")
    print(f"Inputs {d['inputs']}  Outputs {d['outputs']}")
    print("\nVariables:")
    for v in d["variables"]:
        if v["kind"] == "parameter":
            print(f"  v{v['id']:<2} {str(v['shape']):<16} param {v['count']:5d}  "
                  f"min {v['min']:+.4f} max {v['max']:+.4f} mean {v['mean']:+.4f}")
        else:
            print(f"  v{v['id']:<2} {str(v['shape']):<16} buffer[{v['buffer']}]")
    print("\nFunctions:")
    for f in d["functions"]:
        print(f"  f{f['index']} {f['name']:<14}(id {f['type_id']:3d}) in {f['inputs']} -> out {f['outputs']} "
              f"{f['out_shape']}  MACs {f['macs']:6d}  args {f['args']}")
    print(f"\nTotal MACs: {d['total_macs']}")
    print(f"Parameters: {d['param_count']} ({d['param_bytes_fp32']} B fp32)")
    if a.json:
        Path(a.json).write_text(json.dumps(d, indent=2))
        print(f"wrote {a.json}")


if __name__ == "__main__":
    main()
