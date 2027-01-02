"""Writes the lit lamp as 88 x 88 RGBA bytes: a white-hot core in a red glow (radius, colour, alpha)."""

import sys

STOPS = [
    (0.00, (255, 217, 196), 1.0),
    (0.07, (255, 217, 196), 1.0),
    (0.14, (255, 58, 34), 1.0),
    (0.24, (255, 50, 25), 0.45),
    (0.66, (255, 50, 25), 0.0),
    (2.00, (255, 50, 25), 0.0),
]
SIZE = 88


def at(r: float) -> bytes:
    for (r0, c0, a0), (r1, c1, a1) in zip(STOPS, STOPS[1:]):
        if r <= r1:
            t = (r - r0) / (r1 - r0)
            rgb = [round(a + (b - a) * t) for a, b in zip(c0, c1)]
            return bytes([*rgb, round(255 * (a0 + (a1 - a0) * t))])
    raise ValueError(r)


half = SIZE / 2
# The gradient's radius reaches the corner of the square, as in CSS.
reach = half * 2**0.5
for y in range(SIZE):
    for x in range(SIZE):
        d = ((x + 0.5 - half) ** 2 + (y + 0.5 - half) ** 2) ** 0.5
        sys.stdout.buffer.write(at(d / reach) if d < half else bytes(4))
