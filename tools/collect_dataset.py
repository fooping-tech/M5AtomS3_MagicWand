#!/usr/bin/env python3
"""Training-data collection over USB serial (replaces the original SD card CSV).

The firmware answers 's' with one record (see src/datalog/datalog.c).  Each
record is stored as

  <out>/<label><number:03d>.csv   28x28 image, same format as the original
                                  SaveCSV() (rows = image rows, comma separated)
  <out>/<label><number:03d>.json  image, label, CNN output, pose, raw IMU time
                                  series, firmware timestamp, host timestamp

Interactive keys (stdin): s = save sample, l = next label, p = print image,
r = reset trajectory, q = quit.  Non-interactive: --auto N saves N samples,
one every --interval seconds (useful for scripted tests).

Usage
  collect_dataset.py --port /dev/cu.usbmodem1101 --out dataset/
  collect_dataset.py --port /dev/cu.usbmodem1101 --out dataset/ --auto 3 --interval 2
"""
from __future__ import annotations

import argparse
import json
import sys
import threading
import time
import zlib
from pathlib import Path

import serial


def parse_kv(s: str) -> dict:
    out = {}
    for tok in s.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


class Collector:
    def __init__(self, port, baud, outdir: Path):
        self.ser = serial.Serial(port, baud, timeout=0.05)
        self.out = outdir
        self.out.mkdir(parents=True, exist_ok=True)
        self.rec = None
        self.records = []
        self.lock = threading.Lock()
        self.running = True
        self.buf = b""
        self.force_label = None   # host-side label (button mode)

    def send(self, c: str):
        self.ser.write(c.encode())

    def next_number(self, label: int) -> int:
        n = 0
        while (self.out / f"{label}{n:03d}.csv").exists():
            n += 1
        return n

    def handle_line(self, line: str):
        if not line.startswith("#"):
            if line.strip():
                print(line)
            return
        tag, _, rest = line.partition(" ")
        if tag == "#BEGIN":
            self.rec = {"header": parse_kv(rest), "imu": [], "host_time": time.time()}
        elif self.rec is None:
            print(line)
        elif tag == "#IMG":
            self.rec["img"] = rest.strip()
        elif tag == "#CNN":
            self.rec["cnn"] = parse_kv(rest)
        elif tag == "#POSE":
            self.rec["pose"] = {k: float(v) for k, v in parse_kv(rest).items()}
        elif tag == "#IMU":
            self.rec["imu_columns"] = rest.strip().split(",")
        elif tag == "#S":
            self.rec["imu"].append([float(x) for x in rest.strip().split(",")])
        elif tag == "#END":
            end = parse_kv(rest)
            self.finish(self.rec, end)
            self.rec = None

    def finish(self, rec, end):
        img = rec.get("img", "")
        ok = len(img) == 784 and set(img) <= {"0", "1"}
        crc_ok = ok and f"{zlib.crc32(img.encode()) & 0xffffffff:08x}" == end.get("crc")
        n_imu = int(rec["header"].get("n_imu", -1))
        if not (ok and crc_ok and n_imu == len(rec["imu"])):
            print(f"!! corrupted record seq={end.get('seq')} (img ok={ok} crc ok={crc_ok} "
                  f"imu {len(rec['imu'])}/{n_imu}) - discarded")
            return
        label = int(rec["header"]["label"]) if self.force_label is None else self.force_label
        num = self.next_number(label)
        rows = [img[i * 28:(i + 1) * 28] for i in range(28)]
        csv = "\n".join(",".join(r) for r in rows) + "\n"
        stem = f"{label}{num:03d}"
        (self.out / f"{stem}.csv").write_text(csv)
        cnn = rec.get("cnn", {})
        meta = {
            "label": label,
            "number": num,
            "fw_seq": int(end["seq"]),
            "fw_time_ms": int(rec["header"]["t"]),
            "host_time": rec["host_time"],
            "image": [[int(c) for c in r] for r in rows],
            "cnn": {"class": int(cnn.get("cls", -1)),
                    "prob": [float(x) for x in cnn.get("p", "").split(",") if x],
                    "infer_us": int(cnn.get("t_us", 0)),
                    "infer_seq": int(cnn.get("infer_seq", 0))},
            "pose": rec.get("pose"),
            "imu_columns": rec.get("imu_columns"),
            "imu": rec["imu"],
            "dropped_imu_records": int(end.get("dropped", 0)),
        }
        (self.out / f"{stem}.json").write_text(json.dumps(meta))
        with self.lock:
            self.records.append(stem)
        print(f"saved {stem}.csv/.json  label={label} px={img.count('1')} "
              f"cnn={meta['cnn']['class']} imu={len(rec['imu'])}")

    def reader(self):
        while self.running:
            try:
                d = self.ser.read(4096)
            except serial.SerialException as e:
                print(f"serial error: {e}")
                self.running = False
                break
            if not d:
                continue
            self.buf += d
            while b"\n" in self.buf:
                line, self.buf = self.buf.split(b"\n", 1)
                self.handle_line(line.decode(errors="replace").rstrip("\r"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", required=True)
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--out", default="dataset")
    ap.add_argument("--auto", type=int, default=0, help="save N samples automatically")
    ap.add_argument("--interval", type=float, default=3.0)
    ap.add_argument("--label", type=int, help="press 'l' until this label is selected (0..5)")
    ap.add_argument("--button", help="button mode: class name or index (EIGHT=0 CIRCLE=1 MINUS=2 NON=3); "
                    "every short press on the device saves the drawing since the previous press")
    ap.add_argument("--count", type=int, default=30, help="button mode: samples to collect")
    ap.add_argument("--timeout", type=float, default=900, help="button mode: give up after N seconds")
    a = ap.parse_args()

    c = Collector(a.port, a.baud, Path(a.out))
    t = threading.Thread(target=c.reader, daemon=True)
    t.start()
    time.sleep(0.3)

    if a.label is not None:
        # firmware cycles 0..5 on 'l'; query current label by pressing until it matches
        print("label selection uses 'l' presses; watch the 'label=' replies")
        for _ in range(6):
            c.send("l")
            time.sleep(0.3)

    if a.button is not None:
        names = ["EIGHT", "CIRCLE", "MINUS", "NON"]
        lab = names.index(a.button.upper()) if not a.button.isdigit() else int(a.button)
        c.force_label = lab
        c.send("c")                      # firmware: collect mode on
        time.sleep(0.3)
        c.send("r")                      # start from an empty canvas
        time.sleep(0.3)
        print(f"button mode: label {lab} ({names[lab]}), {a.count} samples - draw, then short-press")
        t_end = time.time() + a.timeout
        try:
            while len(c.records) < a.count and time.time() < t_end and c.running:
                time.sleep(0.2)
        finally:
            c.send("C")                  # collect mode off
            time.sleep(0.3)
            c.running = False
            t.join(timeout=1)
        print(f"{len(c.records)} records saved to {a.out}")
        sys.exit(0 if len(c.records) >= a.count else 1)

    if a.auto:
        for i in range(a.auto):
            c.send("r")
            time.sleep(a.interval)
            c.send("s")
            time.sleep(1.5)
        c.running = False
        t.join(timeout=1)
        print(f"{len(c.records)} records saved to {a.out}")
        sys.exit(0 if len(c.records) == a.auto else 1)

    print("keys: s=save l=label p=print r=reset q=quit (then Enter)")
    try:
        for line in sys.stdin:
            for ch in line.strip():
                if ch == "q":
                    raise KeyboardInterrupt
                if ch in "slpr":
                    c.send(ch)
    except KeyboardInterrupt:
        pass
    c.running = False
    t.join(timeout=1)
    print(f"{len(c.records)} records saved to {a.out}")


if __name__ == "__main__":
    main()
