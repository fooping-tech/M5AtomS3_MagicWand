#!/usr/bin/env python3
"""Long-running stability / leak test.

Sends 'd' every --interval seconds and checks, over --minutes:
  * heap allocated bytes do not grow (leak)
  * thread stack high-water marks stay below their size
  * IMU errors, pose drops and sensor overruns stay at 0
  * sampling period stays within --jitter-us of the nominal period
  * the canvas keeps being updated (strokes increase)

Usage: soak_test.py --port /dev/cu.usbmodem1101 --minutes 20 --out soak.json
"""
import argparse
import json
import sys
import time

import serial


def kv(s):
    return {k: v for k, v in (t.split("=", 1) for t in s.split() if "=" in t)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", required=True)
    ap.add_argument("--minutes", type=float, default=20)
    ap.add_argument("--interval", type=float, default=60)
    ap.add_argument("--period-us", type=int, default=100000)
    ap.add_argument("--jitter-us", type=int, default=1000)
    ap.add_argument("--out", default="soak.json")
    a = ap.parse_args()

    s = serial.Serial(a.port, 115200, timeout=0.1)
    samples = []
    end = time.time() + a.minutes * 60
    buf = b""
    cur = None
    next_d = time.time() + 2
    while time.time() < end or cur is not None:
        if time.time() >= next_d and time.time() < end:
            s.write(b"d")
            next_d = time.time() + a.interval
        buf += s.read(4096)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            line = line.decode(errors="replace").strip()
            tag, _, rest = line.partition(" ")
            if tag == "#DIAG":
                cur = {"host_t": time.time(), "diag": kv(rest), "stacks": {}}
            elif cur is not None and tag == "#TIMING":
                cur["timing"] = kv(rest)
            elif cur is not None and tag == "#STACK":
                d = kv(rest)
                name = rest.split()[0]
                cur["stacks"][name] = d
            elif cur is not None and tag == "#HEAP":
                cur["heap"] = kv(rest)
                samples.append(cur)
                d = cur["diag"]
                t = cur.get("timing", {})
                print(f"[{len(samples):3d}] up={int(d['uptime_ms']) / 1000:7.1f}s "
                      f"strokes={d['strokes']} imu_err={d['imu_errors']} drops={d['pose_drops']} "
                      f"overruns={d['sensor_overruns']} period={t.get('period_min_us')}..{t.get('period_max_us')}us "
                      f"heap_alloc={cur['heap']['allocated']}", flush=True)
                cur = None
            elif line.startswith("[") and ("<err>" in line or "<wrn>" in line):
                print("LOG:", line, flush=True)
        if time.time() > end + 10:
            break

    problems = []
    if len(samples) < 2:
        problems.append("not enough samples")
    else:
        h = [int(x["heap"]["allocated"]) for x in samples]
        if max(h) > h[0]:
            problems.append(f"heap allocated grew {h[0]} -> {max(h)}")
        for x in samples:
            d, t = x["diag"], x.get("timing", {})
            for k in ("imu_errors", "pose_drops", "sensor_overruns"):
                if int(d[k]) != 0:
                    problems.append(f"{k}={d[k]} at {d['uptime_ms']}")
            if t and int(t["periods"]) > 0:
                if abs(int(t["period_min_us"]) - a.period_us) > a.jitter_us or \
                        abs(int(t["period_max_us"]) - a.period_us) > a.jitter_us:
                    problems.append(f"period out of range {t}")
            for name, st in x["stacks"].items():
                if "size" in st and int(st["used"]) >= int(st["size"]):
                    problems.append(f"stack {name} exhausted")
        st0 = [int(samples[0]["diag"]["strokes"]), int(samples[-1]["diag"]["strokes"])]
        if st0[1] <= st0[0]:
            problems.append("canvas not updated")
    res = {"minutes": a.minutes, "samples": samples, "problems": problems,
           "result": "PASS" if not problems else "FAIL"}
    with open(a.out, "w") as f:
        json.dump(res, f, indent=1)
    print("RESULT:", res["result"], problems)
    sys.exit(0 if not problems else 1)


if __name__ == "__main__":
    main()
