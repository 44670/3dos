# SPDX-License-Identifier: GPL-3.0-only
"""Split ice spires, submerged shelves and a distant mountain range."""

from math import cos, sin, tau
from random import Random


def frost(poly, mix, x, z, r, height, angle, lean, distant):
    """Bright fractures sit between a deep blue foot and a frosted cap."""
    rim = []
    crest = []
    for i in range(5):
        a = angle + i * tau / 5
        outer = r * (0.94 + 0.15 * cos(3 * a))
        rim.append((x + outer * cos(a), -1, z + outer * sin(a)))
        h = height * (0.57 + 0.25 * cos(a - 0.38) + 0.13 * sin(2 * a))
        crest.append((x + 0.66 * r * cos(a) + lean * 0.86, h, z + 0.65 * r * sin(a) + lean * 0.51))
    tip = (x + lean * 0.94 + r * 0.28, height, z + lean * 0.65)
    for i in range(5):
        a = angle + (i - 0.5) * tau / 5
        sun = max(0.0, cos(a - 0.56))
        frost = 0.46 + 0.43 * sun + 0.07 * sin(a * 4)
        side = mix("103661", "2495ca", sun)
        rimlight = mix("24cce1", "edfffd", sun)
        top = mix("5783b7", "fffde8", frost)
        if distant:
            side = mix(side, "a5dbff", 0.36)
            rimlight = mix(rimlight, "91ecff", 0.52)
        floor = mix(side, "08fff3", 0.50 if not distant else 0.22)
        p, q, t, u = rim[i - 1], rim[i], crest[i], crest[i - 1]
        # A submerged shelf catches aquamarine light from below.
        if distant:
            poly([p, q, t, u], [floor, side, rimlight, side])
        else:
            left = tuple(a + (b - a) * 0.24 for a, b in zip(p, u))
            right = tuple(a + (b - a) * 0.24 for a, b in zip(q, t))
            poly([p, q, right, left], [floor, rimlight, side, side])
            poly([left, right, t], [side, side, rimlight])
            poly([left, t, u], [mix(side, "68edff", 0.22), rimlight, top])
        poly([u, t, tip], [top, mix(top, "eaffff", 0.5), "fff8e4"])


def mountains(poly, mix):
    # Continuous silvery snowline, with two elevations of haze in front.
    rng = Random(625)
    count = 88

    def ridge(i, offset, height, radius):
        a = (i + offset) * tau / count
        return (sin(a) * radius, height, cos(a) * radius)

    peaks = [rng.uniform(22, 65) * (0.78 + 0.42 * sin(i * 0.46)) for i in range(count)]
    for i, h in enumerate(peaks):
        a = ridge(i, -1.46, -18, 345)
        e = ridge(i, 1.56, -18, 345)
        b = ridge(i, -0.45, h * 0.68, 333)
        c = ridge(i, 0.15, h, 335)
        d = ridge(i, 0.57, h * 0.68, 328)
        f = ridge(i, -0.31, h * 0.21, 312)
        mist = mix("7cdcf6", "ecfbff", rng.random() * 0.58)
        poly([a, b, c, f], [mist, "6f9cc3", "aecfe8", "71adc7"])
        poly([c, d, f], ["fffef2", "c4f6ff", "74c5eb"])
        poly([f, d, e], ["83c3db", "b1d7ec", mist])
        poly([a, f, e], [mist, "8cc3e1", mist])
