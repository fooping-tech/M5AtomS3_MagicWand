#!/usr/bin/env python3
"""On-target CNN benchmark: sends 'b' (golden images x CONFIG_APP_BENCH_REPEAT)
and 'd' to the firmware and prints / stores a summary.

Usage: benchmark.py --port /dev/cu.usbmodem1101 [--json out.json] [--log file]
       benchmark.py --log captured.txt        (parse an existing capture)
"""
import argparse
import json
import time


def kv(s):
    return {k: v for k, v in (t.split("=", 1) for t in s.split() if "=" in t)}


def capture(port, seconds):
    import serial
    s = serial.Serial(port, 115200, timeout=0.1)
    s.reset_input_buffer()
    s.write(b"b")
    out = b""
    t0 = time.time()
    while time.time() - t0 < seconds:
        out += s.read(4096)
        if b"#SELFTEST" in out and out.rstrip().endswith(b"\n") is False:
            pass
        if out.count(b"#SELFTEST") >= 1 and b"cyc_hz" in out.split(b"#SELFTEST")[-1]:
            break
    s.write(b"d")
    t1 = time.time()
    while time.time() - t1 < 2:
        out += s.read(4096)
    return out.decode(errors="replace")


def parse(text):
    res = {"images": [], "summary": None, "stacks": {}, "timing": None, "heap": None}
    for line in text.splitlines():
        line = line.strip()
        tag, _, rest = line.partition(" ")
        if tag == "#BENCHIMG":
            res["images"].append(kv(rest))
        elif tag == "#SELFTEST":
            res["summary"] = {"result": rest.split()[0], **kv(rest)}
        elif tag == "#STACK":
            res["stacks"][rest.split()[0]] = kv(rest)
        elif tag == "#TIMING":
            res["timing"] = kv(rest)
        elif tag == "#HEAP":
            res["heap"] = kv(rest)
    return res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port")
    ap.add_argument("--log")
    ap.add_argument("--json")
    ap.add_argument("--seconds", type=float, default=30)
    a = ap.parse_args()
    if a.port:
        text = capture(a.port, a.seconds)
        if a.log:
            open(a.log, "w").write(text)
    else:
        text = open(a.log).read()
    r = parse(text)
    print(f"{'image':<12}{'px':>5}{'cls':>5}{'avg us':>9}")
    for i in r["images"]:
        print(f"{i['name']:<12}{i['px']:>5}{i['cls']:>5}{i.get('t_us_avg', '?'):>9}")
    if r["summary"]:
        s = r["summary"]
        print(f"\n{s['result']}: runs={s['runs']} min={s['t_us_min']}us avg={s['t_us_avg']}us "
              f"max={s['t_us_max']}us max|diff|={int(s['max_abs_diff_e9']) * 1e-9:.1e}")
    if a.json:
        json.dump(r, open(a.json, "w"), indent=1)


if __name__ == "__main__":
    main()
