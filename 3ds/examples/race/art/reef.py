# SPDX-License-Identifier: GPL-3.0-only
"""Submerged basalt shelves, sea fans and little colonies of plate coral."""

from math import cos, sin, tau
from random import Random

from path import pose, track


def reef(t, poly, tint):
    if not 2816 <= t < 3840:
        return
    rng = Random(823 + t)

    def out(s, side, y):
        x, _, z, a, b, _ = pose(s)
        return x + side * b, y, z - side * a

    # Leave a wide window above the central reach.
    def cliff(d, e, k):
        r = Random(int(d + k * 173 + e * 257))
        dx = (6.2, 10, 22, 36, 66, 113)[k]
        floor = (-6, -17, -22, -18, -8, 18)[k]
        y = min(-1.1, pose(d)[1] + floor + r.uniform(-5, 4))
        return out(d, e * (dx + (0 if not k else r.uniform(-1.7, 1.7))), y)

    def basalt(x, y, z, r, h, lean):
        top = (x, y, z)
        twist = rng.random()
        lip = rng.uniform(0.68, 0.96)
        points = []
        for j in range(6):
            u = tau * j / 6 + twist
            w = rng.uniform(0.79, 1.11) * r
            a, b = w * cos(u), w * sin(u)
            points.append(
                (
                    (x + a - lean, y - h, z + b),
                    (x + a, y - r * 0.31, z + b * 0.94),
                    (x + a * lip, y + 0.16 * r * sin(2 * u), z + b * lip),
                )
            )
        for j in range(6):
            a, b, c = points[j - 1]
            d, e, f = points[j]
            g = rng.uniform(0.47, 1.24)
            hue = tint("19396a", g)
            rim = tint("228894", g)
            poly([a, d, e, b], ["040d2d", "061642", hue, hue])
            poly([b, e, f, c], [hue, hue, rim, rim])
            poly([c, f, top], [rim, rim, "2ee1bd"])
        return top

    def plate(p, w, j):
        x, y, z = p
        u = rng.random()
        shade = ("da2873", "284bcb", "ed4835")[j % 3]
        edge = ("ffbc9f", "5fffc4", "ffe599")[j % 3]
        points = []
        for k in range(7):
            a = k * tau / 7 + u
            r = w * rng.uniform(0.77, 1.14)
            dx, dy, dz = r * cos(a), w * (0.25 + 0.16 * sin(a * 3)), r * sin(a)
            points.append(
                [(x + dx * scale, y + dy * scale, z + dz * scale) for scale in (0.83, 1.0)]
            )
        for k in range(7):
            a, b = points[k - 1]
            c, d = points[k]
            poly([a, c, p], [shade, shade, "340d7a"])
            poly([a, c, d, b], [shade, shade, edge, edge])

    def fan(s, side, y, w, k):
        hues = [
            ("8c2454", "fe4243", "fff771"),
            ("601698", "ff4eaa", "ffe1c5"),
            ("084679", "19d5cd", "baffff"),
        ]
        a, b, c = hues[k % 3]
        h = rng.uniform(0.84, 1.27) * w

        def twig(x, v, z, angle, size, r, level):
            u = x + size * sin(angle)
            l = v + size * cos(angle)
            dz = z + rng.uniform(-0.16, 0.16) * size
            low, high = ((a, b), (b, b), (b, c))[level]
            poly(
                [
                    out(s + z, x - r, v),
                    out(s + z, x + r, v),
                    out(s + dz, u + r * 0.56, l),
                    out(s + dz, u - r * 0.56, l),
                ],
                [low, low, high, high],
            )
            if level == 2:
                return
            for e in (-1, 1):
                twig(
                    u,
                    l,
                    dz,
                    angle + e * rng.uniform(0.31, 0.91),
                    size * rng.uniform(0.51, 0.87),
                    r * 0.62,
                    level + 1,
                )

        for angle in (-0.95, -0.36, 0.19, 0.81):
            twig(side, y - 0.34, 0, angle, h * rng.uniform(0.40, 0.64), w * 0.091, 0)

    for e in (-1, 1):
        colors = ["091534", "071132", "0a1538", "102650", "08275a", "12517c"]
        for s in range(t, t + 128, 8):
            for k in range(5):
                points = [
                    cliff(d, e, j) for d, j in ((s, k), (s + 8, k), (s + 8, k + 1), (s, k + 1))
                ]
                a, b = colors[k : k + 2]
                poly(points, [a, a, b, b])
            poly(
                [track(s, e * 6), track(s + 8, e * 6), cliff(s + 8, e, 0), cliff(s, e, 0)],
                ["143f68", "124a73", "090c36", "090b31"],
            )
        for j in range(24):
            s = t + rng.uniform(0, 128)
            if not 2990 < s < 3660:
                continue
            close = j < 8
            side = e * (rng.uniform(13, 24) if close else rng.uniform(30, 65))
            r = rng.uniform(2.1, 5.4) if close else rng.uniform(3.1, 10.4)
            y = pose(s)[1]
            h = rng.uniform(-4, 5) if close else rng.uniform(-5, 40)
            if 3136 < s < 3432:
                h *= 0.55
            x, y, z = out(s, side, min(-1.9, y + h))
            basalt(x, y, z, r, 66, e * r * 0.29)
            if close:
                if j % 3 and y < -8:
                    fan(s, side, y, r * 1.22, j + (t // 128))
                for i in range(3):
                    plate(
                        (
                            x - e * (0.67 + 0.14 * i) * r,
                            y - i * r * 0.31,
                            z + sin(i * 3.77) * r * 0.6,
                        ),
                        r * (0.65 - i * 0.09),
                        j + (t // 128),
                    )
            if j in (1, 4, 16):
                basalt(
                    x - e * r * 0.66,
                    y + r * 0.91 if y < -10 else y,
                    z + r * 0.38,
                    r * 0.44,
                    49,
                    e * r * 0.29,
                )
