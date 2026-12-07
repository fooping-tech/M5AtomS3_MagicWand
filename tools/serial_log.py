#!/usr/bin/env python3
"""Capture the AtomS3 console (USB Serial/JTAG) and optionally send commands.

Examples
  serial_log.py --port /dev/cu.usbmodem1101 --reset --seconds 8
  serial_log.py --port /dev/cu.usbmodem1101 --send "t,d" --seconds 3 --out log.txt

--reset pulses RTS like esptool's hard reset (the ESP32-S3 USB Serial/JTAG
peripheral maps it to a chip reset) so the boot log is captured.
"""
import argparse
import sys
import time

import serial


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", required=True)
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--seconds", type=float, default=5.0)
    ap.add_argument("--reset", action="store_true")
    ap.add_argument("--send", default="", help="comma separated commands, e.g. 't,d'")
    ap.add_argument("--send-delay", type=float, default=0.5, help="seconds before first command")
    ap.add_argument("--gap", type=float, default=0.8, help="seconds between commands")
    ap.add_argument("--out")
    a = ap.parse_args()

    s = serial.Serial(a.port, a.baud, timeout=0.05)
    if a.reset:
        s.dtr = False
        s.rts = True
        time.sleep(0.1)
        s.rts = False
        s.close()
        time.sleep(0.5)
        for _ in range(50):  # USB device re-enumerates after reset
            try:
                s = serial.Serial(a.port, a.baud, timeout=0.05)
                break
            except serial.SerialException:
                time.sleep(0.1)
    cmds = [c for c in a.send.split(",") if c]
    t0 = time.time()
    next_cmd = t0 + a.send_delay
    buf = bytearray()
    while time.time() - t0 < a.seconds or cmds:
        if cmds and time.time() >= next_cmd:
            s.write(cmds.pop(0).encode())
            next_cmd = time.time() + a.gap
        try:
            d = s.read(4096)
        except serial.SerialException as e:
            print(f"[serial error: {e}]", file=sys.stderr)
            break
        if d:
            buf += d
            sys.stdout.write(d.decode(errors="replace"))
            sys.stdout.flush()
    s.close()
    if a.out:
        with open(a.out, "wb") as f:
            f.write(buf)


if __name__ == "__main__":
    main()
