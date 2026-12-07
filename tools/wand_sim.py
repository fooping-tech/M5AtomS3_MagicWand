#!/usr/bin/env python3
"""Bit-accurate Python model of the original Spresense trajectory pipeline.

Mirrors (in float32, with C truncation semantics):
  * CANVAS::WandDraw28 / CANVAS::DrawPointsOnLine  (CANVAS.cpp)
  * CheckCommand() input packing                    (Spresense_magic_wand.ino)

and provides synthetic heading/roll trajectories (circle, figure eight,
minus) for golden tests.  The real gesture data set of the original
project is not part of the public repository, so the synthetic shapes are
*test stimuli*, not ground-truth training samples.
"""
from __future__ import annotations

import math

import numpy as np

F = np.float32

VIRT_W = 240          # original CANVAS(240,240,0,0)
VIRT_H = 240
IMG = 28
GAIN = F(1.4)         # CANVAS::a
LINE_POINTS = 5       # DrawPointsOnLine(..., 5)


def _trunc(v) -> int:
    """C float->int conversion (truncate toward zero)."""
    return int(math.trunc(float(v)))


def _cdiv(a: int, b: int) -> int:
    """C integer division (truncate toward zero)."""
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b > 0) else -q


class Canvas28:
    """Equivalent of the original CANVAS object restricted to WandDraw28.

    pixels[y][x] == the value that ends up in the CNN input at index y*28+x.
    (CANVAS stores output[x*28+y]; CheckCommand() transposes while copying,
    so the network sees a row-major image whose rows are the roll axis.)
    """

    def __init__(self):
        self.reset()

    def reset(self):
        self.x0 = VIRT_W // 2
        self.y0 = VIRT_H // 2
        self.pixels = np.zeros((IMG, IMG), dtype=np.uint8)

    def _draw_line(self, x1, y1, x2, y2, n):
        t_step = F(1.0 / (n - 1))
        t = F(0.0)
        for _ in range(n):
            x = _trunc(F(x1) + t * F(x2 - x1))
            y = _trunc(F(y1) + t * F(y2 - y1))
            if 0 <= x < IMG and 0 <= y < IMG:
                self.pixels[y, x] = 1
            t = F(t + t_step)

    def draw(self, heading_deg: float, roll_deg: float):
        x = F(heading_deg)
        y = F(roll_deg)
        x1 = _trunc(F(F(-1.0) * x) * GAIN + F(VIRT_W // 2))
        y1 = _trunc(F(F(-1.0) * y) * GAIN + F(VIRT_H // 2))
        _x1 = _cdiv(x1 * IMG, VIRT_W)
        _y1 = _cdiv(y1 * IMG, VIRT_H)
        _x0 = _cdiv(self.x0 * IMG, VIRT_W)
        _y0 = _cdiv(self.y0 * IMG, VIRT_H)
        self._draw_line(_x0, _y0, _x1, _y1, LINE_POINTS)
        self.x0, self.y0 = x1, y1


def render(points) -> np.ndarray:
    c = Canvas28()
    for h, r in points:
        c.draw(h, r)
    return c.pixels.copy()


# ---------------------------------------------------------------------------
# Synthetic gestures (heading, roll in degrees, sampled at 10 Hz)
# ---------------------------------------------------------------------------

def gesture(kind: str, n: int = 30, amp: float = 40.0, phase: float = 0.0, noise: float = 0.0,
            seed: int = 0) -> list[tuple[float, float]]:
    rng = np.random.default_rng(seed)
    t = np.linspace(0, 2 * np.pi, n) + phase
    if kind == "circle":
        h, r = amp * np.sin(t), amp * (1 - np.cos(t))
        r -= amp
    elif kind == "eight":
        h, r = amp * np.sin(2 * t) / 1.5, amp * np.sin(t)
    elif kind == "minus":
        h, r = amp * np.linspace(-1, 1, n), np.zeros(n)
    elif kind == "still":
        h, r = np.zeros(n), np.zeros(n)
    else:
        raise ValueError(kind)
    h = h + rng.normal(0, noise, n)
    r = r + rng.normal(0, noise, n)
    return [(float(a), float(b)) for a, b in zip(h, r)]


def ascii_art(img: np.ndarray) -> str:
    return "\n".join("".join("#" if v else "." for v in row) for row in img)


if __name__ == "__main__":
    for k in ("circle", "eight", "minus"):
        print(k)
        print(ascii_art(render(gesture(k))))
