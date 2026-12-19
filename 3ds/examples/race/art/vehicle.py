# SPDX-License-Identifier: GPL-3.0-only
"""SKIMMER 09. +Z points into the turn. All dimensions are in meters."""

from math import cos, pi, sin


def generate(group, poly, tint, mix):
    white = "fff7de"
    cool = "9cc2d9"
    red = "ff3816"
    iron = "314665"
    carbon = "0c192e"
    dark = "020817"
    ice = "32faff"
    light = "edffff"

    def loft(stations, colors, end=iron, nose=None):
        # A station is (z, x, half width, bottom, top, shear).
        def cross(z, x, r, l, h, d=0):
            g = h - l
            return [
                (x + u * r + t * d, l + t * g, z)
                for u, t in [
                    (-0.62, 0),
                    (-1, 0.3),
                    (-0.86, 0.78),
                    (-0.5, 1),
                    (0.5, 1),
                    (0.86, 0.78),
                    (1, 0.3),
                    (0.62, 0),
                ]
            ]

        rings = [cross(*s) for s in stations]
        poly(rings[0], end)
        for n, (p, q) in enumerate(zip(rings, rings[1:])):
            for i, c in enumerate(colors):
                j = (i + 1) % len(p)
                a, b = c if not callable(c) else (c(n), c(n + 1))
                poly([p[i], p[j], q[j], q[i]], [a, a, b, b])
        poly(rings[-1], nose or carbon)

    def palette(*cs):
        return [(c, c) if not callable(c) else c for c in cs]

    def mirror(s, vs, c):
        poly([(s * x, y, z) for x, y, z in vs], c)

    def core(x, h, w, z, base, scale=1):
        pos = [(-0.50, -0.69), (-1, -0.25), (-0.70, 0.61), (0.54, 0.78), (1, 0.31), (0.77, -0.61)]

        def ring(k, depth):
            return [(x + u * w * k, h + v * scale * k * 0.28, z + depth) for u, v in pos]

        p = ring(1, 0)
        for k, d, c in [
            (1.045, -0.115, base),
            (0.835, -0.19, "638292"),
            (0.674, -0.11, "011832"),
            (0.56, -0.13, "00aee1"),
        ]:
            q = ring(k, d)
            for j in range(6):
                poly([p[j - 1], p[j], q[j], q[j - 1]], c)
            p = q
        poly(p, light)

    group("hero")
    # Structural keel. The two recesses aft keep the track visible through the hull.
    loft(
        [
            (-1.67, 0, 0.31, -0.35, 0.1),
            (-1.15, 0, 0.49, -0.40, 0.32),
            (0.15, 0, 0.58, -0.32, 0.38),
            (1.39, 0, 0.43, -0.23, 0.25),
            (2.69, 0, 0.115, -0.06, 0.05),
        ],
        palette(carbon, iron, cool, white, white, "54718b", carbon, dark),
        dark,
        red,
    )
    loft(
        [
            (-0.81, 0, 0.32, 0.24, 0.43),
            (-0.24, 0, 0.405, 0.28, 0.78),
            (0.46, 0, 0.38, 0.28, 0.74),
            (1.43, 0, 0.22, 0.14, 0.32),
        ],
        palette(carbon, "103052", "196180", "123051", "478fb1", "0b2b52", carbon, dark),
        "091128",
    )
    # Warm stripe along the long cowl.
    poly([(-0.13, 0.375, 1.17), (0.13, 0.375, 1.17), (0.09, 0.09, 2.68), (-0.09, 0.09, 2.68)], red)
    for s in (-1, 1):
        # Recessed intake bridges.
        mirror(
            s,
            [(0.21, -0.09, 1.81), (1.27, 0.01, 0.14), (1.31, 0.10, -1.17), (0.27, 0.04, -0.28)],
            iron,
        )
        mirror(
            s,
            [(0.31, 0.02, 1.8), (1.29, 0.13, 0.24), (1.27, 0.11, -0.42), (0.47, 0.22, 0.13)],
            cool if s < 0 else white,
        )
        mirror(
            s,
            [(0.31, 0.035, 1.81), (1.29, 0.14, 0.24), (1.08, 0.195, 0.33), (0.35, 0.11, 1.56)],
            red,
        )
        mirror(
            s,
            [(0.32, 0.21, -0.42), (1.2, 0.21, -1.16), (1.18, 0.18, -1.47), (0.33, 0.17, -0.72)],
            "76bed4",
        )

        # Long planing hull with recessed exhaust and a swept dorsal fin.
        def shell_color(n):
            return [red, "ff5e19", white, white, "ffa021", red][n]

        cols = palette(carbon, "415b79", "93b3c3", shell_color, "ffd799", "314363", carbon, dark)
        loft(
            [
                (-2.09, s * 1.35, 0.42, -0.23, 0.34, s * 0.10),
                (-1.57, s * 1.34, 0.475, -0.29, 0.42, s * 0.08),
                (-1.29, s * 1.30, 0.47, -0.29, 0.43, s * 0.07),
                (-0.27, s * 1.14, 0.43, -0.31, 0.34, s * 0.09),
                (1.08, s * 0.89, 0.30, -0.18, 0.16, s * 0.03),
                (2.14, s * 0.63, 0.075, -0.04, 0.065),
            ],
            cols,
            carbon,
            white,
        )
        core(1.37 * s, 0.03, 0.38, -2.10, carbon)
        # One continuous foil splits in two at the narrow red tip.
        A = (1.52, 0.32, -1.6)
        B = (1.44, 0.22, 0.39)
        C = (1.91, 0.83, -1.63)
        D = (1.98, 0.89, -2.21)
        mirror(s, [A, B, C, D], ["aa0906", red, "ff4d17", "81101c"])
        mirror(
            s,
            [(1.42, 0.35, -1.59), (1.36, 0.22, 0.39), (1.81, 0.83, -1.63), (1.88, 0.89, -2.21)],
            ["9bdae2", white, "fffefa", white],
        )
        mirror(s, [(1.42, 0.35, -1.59), A, D, (1.88, 0.89, -2.21)], "fa421b")
        mirror(s, [(1.88, 0.89, -2.21), D, C, (1.81, 0.83, -1.63)], light)
        mirror(s, [(1.36, 0.22, 0.39), B, C, (1.81, 0.83, -1.63)], red)
        for i in range(3):
            z = -1.19 + i * 0.21
            x = 1.37 - i * 0.032
            h = 0.46 - i * 0.016
            mirror(
                s,
                [
                    (x - 0.165, h, z),
                    (x + 0.165, h, z),
                    (x + 0.15, h, z + 0.12),
                    (x - 0.12, h, z + 0.10),
                ],
                carbon,
            )
        # Tail lamps are pitched toward the high camera.
        mirror(
            s,
            [(1.11, 0.32, -2.13), (1.74, 0.34, -2.11), (1.74, 0.42, -2.06), (1.11, 0.40, -2.07)],
            "ff1807",
        )
        mirror(
            s,
            [(1.17, 0.35, -2.16), (1.67, 0.36, -2.16), (1.67, 0.39, -2.15), (1.17, 0.38, -2.15)],
            "fff4dd",
        )
        mirror(
            s,
            [(0.12, 0.15, -1.75), (0.49, 0.24, -1.30), (0.50, 0.32, -1.27), (0.10, 0.25, -1.75)],
            red,
        )
        mirror(
            s,
            [(0.12, 0.21, -1.77), (0.49, 0.28, -1.33), (0.49, 0.32, -1.31), (0.14, 0.25, -1.77)],
            "ffe291",
        )
    poly(
        [(-0.21, 0.38, -0.78), (0.21, 0.38, -0.78), (0.11, 0.15, -1.70), (-0.11, 0.15, -1.70)], red
    )
    for i in range(-2, 3):
        x = i * 0.095
        poly(
            [
                (x - 0.031, -0.31, -1.68),
                (x + 0.031, -0.31, -1.68),
                (x + 0.031, 0.0, -1.68),
                (x - 0.031, 0.0, -1.68),
            ],
            iron,
        )
    poly([(-0.21, 0.063, -1.7), (0.21, 0.063, -1.7), (0.21, 0.12, -1.7), (-0.21, 0.12, -1.7)], ice)
    group("exhaust")
    for s in (-1, 1):
        x = s * 1.37
        for dx, dy, z, c, end in [
            (0.48, 0.27, -3.59, "00eaf2b0", "197fff00"),
            (0.18, 0.11, -3.29, "f8ffffee", "2eeeff00"),
        ]:
            poly(
                [
                    (x - dx, 0.06 - dy, -2.22),
                    (x + dx, 0.06 - dy, -2.22),
                    (x + dx * 0.33, 0.04, z),
                    (x - dx * 0.33, 0.04, z),
                ],
                [c, c, end, end],
            )
            poly([(x, 0.06 - dy, -2.22), (x, 0.06 + dy, -2.22), (x, 0.09, z)], [c, c, end])
        for r, g in [(1.12, "00bddd60"), (0.65, "00ffef78")]:
            for i in range(8):
                a, b = pi * i / 4, pi * (i + 1) / 4
                poly(
                    [
                        (x, 0.06, -2.38),
                        (x + r * cos(a), 0.06 + 0.59 * r * sin(a), -2.38),
                        (x + r * cos(b), 0.06 + 0.59 * r * sin(b), -2.38),
                    ],
                    [g, "00deff00", "00deff00"],
                )
    group("shadow")
    for x, r, mid, length, alpha in [
        (0, 2.10, -0.25, 2.90, "01081c9a"),
        (0, 0.82, 0.1, 2.8, "030b1bd9"),
        (1.22, 0.84, -0.72, 2.21, "030b1bed"),
        (-1.22, 0.84, -0.72, 2.21, "030b1bed"),
    ]:
        for i in range(14):

            def p(a):
                return (x + r * cos(a * pi / 7), 0.145, mid + length * sin(a * pi / 7))

            poly([(x, 0.145, mid), p(i), p(i + 1)], [alpha, "04143a00", "04143a00"])
    group("shine")
    for s in (-1, 1):
        for r, mid, length, c in [(0.65, -2.08, 2.6, "0bdaf5b5"), (0.23, -2.38, 1.65, "3cf9ffb5")]:
            for i in range(10):

                def p(a):
                    return (s * 1.32 + r * cos(a * pi / 5), 0.162, mid + length * sin(a * pi / 5))

                poly([(s * 1.32, 0.162, mid), p(i), p(i + 1)], [c, "0958bf00", "0958bf00"])
    for name, body, trim, jet in [
        ("manta", "ffac0e", "ff5611", "ffd082"),
        ("ray", "be51ff", "193ae3", "c5fffd"),
        ("kite", "24f8a9", "087ebe", "ecffdf"),
        ("eel", "ff2852", "bb2042", "ffe494"),
    ]:
        group(name)
        loft(
            [
                (-1.58, 0, 0.59, -0.31, 0.1),
                (-0.08, 0, 0.62, -0.28, 0.74),
                (2.39, 0, 0.11, -0.1, 0.16),
            ],
            palette(iron, trim, body, carbon, body, trim, carbon, dark),
            carbon,
        )
        for s in (-1, 1):
            mirror(
                s, [(0, 0.17, -0.6), (1.71, 0.32, -1.23), (0.95, 0.21, 1.18), (0, 0.25, 1.9)], body
            )
            mirror(
                s,
                [
                    (0.42, 0.16, -0.66),
                    (1.92, 0.58, -1.30),
                    (1.51, 0.18, -1.58),
                    (0.33, -0.02, -1.21),
                ],
                trim,
            )
            mirror(
                s,
                [(0.91, 0.18, -0.41), (1.91, 0.91, -1.65), (1.68, 0.87, -2.0), (1.06, 0.14, -1.6)],
                body,
            )
            mirror(
                s,
                [
                    (0.66, -0.22, -1.41),
                    (1.54, -0.22, -1.41),
                    (1.59, 0.28, -1.41),
                    (0.74, 0.28, -1.41),
                ],
                carbon,
            )
            mirror(
                s,
                [
                    (0.84, -0.09, -1.46),
                    (1.33, -0.09, -1.46),
                    (1.38, 0.15, -1.46),
                    (0.9, 0.15, -1.46),
                ],
                light,
            )
            mirror(s, [(0.85, 0.0, -1.49), (1.39, 0.0, -1.49), (1.2, 0.0, -3.54)], [jet, jet, trim])


def finish_panel(verts, colors):
    """Reflect the chase view about a face normal into the live mirror."""

    def diff(p, q):
        return tuple(a - b for a, b in zip(p, q))

    def unit(p):
        scale = sum(x * x for x in p) ** 0.5
        return tuple(x / max(scale, 1.0e-8) for x in p)

    a, b, c = diff(verts[1], verts[0])
    d, e, f = diff(verts[2], verts[0])
    normal = unit((b * f - c * e, c * d - a * f, a * e - b * d))
    uv = []
    paint = []
    for (x, y, z), (r, g, b, _) in zip(verts, colors):
        eye = unit((-x, 3.06 - y, -8.31 - z))
        dot = sum(n * v for n, v in zip(normal, eye))
        rx, ry, rz = (2 * n * dot - v for n, v in zip(normal, eye))
        # Compress the periphery so edge panels still pick up the moving sky.
        u = 0.5 + rx * 0.43 / (0.8 + 0.2 * abs(rz))
        v = 0.92 - 0.98 * ry
        uv.append((max(0.05, min(0.95, u)), max(0.06, min(0.94, v))))
        if r < 38 and 72 <= b <= 180 and g < 120:
            spec = 0.62  # canopy
        elif r < 50 or g > 225:
            spec = 0.045  # vents, lamps, white-hot emitters
        else:
            spec = 0.14 + 0.22 * (1 - abs(dot)) ** 2
        paint.append(tuple(round(q * (1 - 0.54 * spec)) for q in (r, g, b)) + (round(255 * spec),))
    return paint, uv
