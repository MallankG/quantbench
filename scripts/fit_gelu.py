#!/usr/bin/env python3
"""Finds the numbers in kGeluTail (engine/include/qb/model/math.hpp).

GELU(x) = max(x, 0) - a * e^(-a*a/2) * h(a), with a = |x|. h has no short formula, so we
follow it with a polynomial in t = 1 / (1 + 0.3 a). Ordinary least squares makes the average
error small. We want the LARGEST error small, so we fit again and again, and give points
with a large error more weight each time (Lawson's method). Needs numpy.
"""
import math

import numpy as np

SLOPE, DEGREE, FARTHEST = 0.3, 8, 14.0


def h(a):
    return 0.5 * math.erfc(a / math.sqrt(2)) * math.exp(a * a / 2)


low = 1 / (1 + SLOPE * FARTHEST)
nodes = np.cos(np.pi * (np.arange(400) + 0.5) / 400)  # denser near both ends, where polynomials misbehave
t = low + (1 - low) * (nodes + 1) / 2
target = np.array([h((1 / v - 1) / SLOPE) for v in t])
powers = np.vander(t, DEGREE + 1) / target[:, None]  # so that errors are relative to h
weight = np.ones_like(t)
for _ in range(60):
    c = np.linalg.lstsq(powers * weight[:, None], weight, rcond=None)[0]
    error = np.abs(powers @ c - 1)
    weight *= np.sqrt(error / error.max() + 1e-3)
    weight /= weight.max()

for v in c:
    print(f"    {np.float32(v):.9g}F,")
a = np.linspace(0, FARTHEST, 20001)
truth = np.array([h(v) for v in a])
print(f"largest relative error: {np.abs(np.polyval(np.float32(c), 1 / (1 + SLOPE * a)) / truth - 1).max():.1e}")
