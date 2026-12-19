# SPDX-License-Identifier: GPL-3.0-only
"""Tidelock, a closed ribbon lifted over an equatorial sea."""

from math import cos, pi, sin
from random import Random

from path import FALLS, LENGTH, PADS, gate_radius, pose, track


def world(group, poly, beam, tint, mix, color, box):
    rng = Random(901)

    # The console projects this one module onto every 16 m of road in RAM.
    def module(s, w, h=0):
        return (w, h, s)

    def ribbon(s, t, x, w, h, c, d=None):
        poly(
            [module(s, x, h), module(s, w, h), module(t, w, h), module(t, x, h)],
            c if d is None else [c, d, d, c],
        )

    group("tile")

    def wet(c, a):
        return (*color(c)[:3], a)

    for s in range(0, 16, 2):
        t = s + 2
        for e in (-1, 1):
            for x, w, c, d, g in [
                (0, 0.084, "12f4fb", "117eae", 8),
                (0.084, 0.27, "385880", "1d344d", 11),
                (0.27, 4.68, "132342", "263657", 64),
                (4.68, 4.84, "fff3c1", "e5a168", 8),
                (4.84, 5.45, "253b55", "0d1735", 5),
                (5.45, 5.74, "afffff", "10d3e9", 9),
                (5.74, 6.25, "677f99", "1d3249", 4),
            ]:
                if s % 8 >= 4:
                    c, d = tint(c, 1.13), tint(d, 1.10)
                ribbon(s, t, e * x, e * w, 0, wet(c, g), wet(d, g))
            if s % 8 == 4:
                ribbon(s, t + 1, e * 2.6, e * 2.68, 0.06, wet("6d899d", 6))
            # Keep the expansion seams on the uphill edge.
            if s % 4 == 0:
                ribbon(s, s + 0.10, e * 0.27, e * 5.45, 0.049, wet("506580", 0))
            if s % 16 == 0:
                ribbon(s, s + 0.6, e * 4.91, e * 5.36, 0.094, wet("ffebd8", 3))
                ribbon(s + 0.83, s + 1.21, e * 4.91, e * 5.36, 0.094, wet("e85930", 1))
            p = module(s, e * 6, 0.39)
            q = module(t, e * 6, 0.39)
            poly([module(s, e * 6, 0.0), p, q, module(t, e * 6, 0.0)], wet("344566", 3))
            poly([module(s, e * 6.28, 0.39), p, q, module(t, e * 6.28, 0.39)], wet("dfecf1", 3))
    group("lights")
    for s in range(0, LENGTH, 16):
        for e in (-1, 1):
            # Split red and white facets catch the light as they pass.
            v = [
                track(s, e * a, h)
                for a, h in [(5.86, 0.36), (6.35, 0.36), (6.35, 1.48), (5.86, 1.48)]
            ]
            poly(v, "ff5524")
            poly(
                [
                    track(s - 0.04, e * a, h)
                    for a, h in [(5.86, 1.19), (6.35, 1.19), (6.35, 1.4), (5.86, 1.4)]
                ],
                "ecffff",
            )
            poly(
                [
                    track(s, 5.86 * e, 0.36),
                    track(s, 5.86 * e, 1.48),
                    track(s + 0.48, 5.86 * e, 1.48),
                    track(s + 0.48, 5.86 * e, 0.36),
                ],
                "9c3420",
            )
            poly(
                [
                    track(s, 5.86 * e, 1.48),
                    track(s + 0.48, 5.86 * e, 1.48),
                    track(s + 0.48, 6.35 * e, 1.48),
                    track(s, 6.35 * e, 1.48),
                ],
                "fff1db",
            )
    group("chevrons")
    for s in range(0, LENGTH, 128):
        x = PADS[(s // 128) % 8]
        for e in (-1, 1):
            for i in range(3):
                u = s + 21 + i * 1.84
                poly(
                    [
                        track(u, x + e * 1.89, 0.13),
                        track(u + 1, x, 0.13),
                        track(u + 1.69, x, 0.13),
                        track(u + 0.68, x + e * 1.89, 0.13),
                    ],
                    ["18ceee", "b6ffff", "f5feff", "24fff3"],
                )
    # One gate every 128 units. Each sector has its own two-sided landmarks.
    for sec in range(16):
        group("coast%d" % sec)
        t = 128 * sec

        def here(s, u, h, w=0):
            x, y, z, sa, ca, b = pose(s)
            return (x + ca * u + sa * w, y + h, z - sa * u + ca * w)

        def gate(s, r, solid, orange, pulse):
            x, y, z, sa, ca, b = pose(s)

            def pt(rad, angle, d):
                u = rad * cos(angle)
                v = rad * sin(angle)
                return (x + ca * u + sa * d, y + v + 1, z - sa * u + ca * d)

            def arc(c, d, u, v, g, h):
                poly([pt(c, u, h), pt(d, u, h), pt(d, v, h), pt(c, v, h)], g)

            for k in range(23):
                a = (k - 1) * pi / 21
                bb = a + pi / 21
                arc(r, r + 2.64, a, bb, tint(solid, 0.79 + 0.25 * cos(a - 1)), 0)
                poly([pt(r, a, 0), pt(r, a, 3.21), pt(r, bb, 3.21), pt(r, bb, 0)], "233956")
                arc(r + 0.19, r + 0.47, a, bb, orange, -0.08)
                arc(r + 2.25, r + 2.63, a, bb, "f4ffff", -0.08)
                poly(
                    [
                        pt(r - 0.14, a, 2),
                        pt(r - 0.14, a, 2.37),
                        pt(r - 0.14, bb, 2.37),
                        pt(r - 0.14, bb, 2),
                    ],
                    pulse,
                )
                arc(r + 0.69, r + 1.67, a, a + 0.041, "34475c", -0.14)
                if k % 4 == 2:
                    arc(r + 0.58, r + 2.95, a + 0.063, a + 0.134, orange, -0.17)
            for e in (-1, 1):
                x1, y1, z1 = here(s, e * (r + 1), -y - 1)
                box(x1, y1, z1, 4.6, y + 7.5, 5, "ddeef4", "a6c8cf", "4f7c93")
                x1, y1, z1 = here(s, e * (r + 1), -y, -3.9)
                box(x1, y1, z1, 0.94, y + 5.6, 1, "faffff", orange, "ffdd86")

        shade = ("ff6629", "ff592a", "fd3e21", "ffc534")[(sec // 4) % 4]
        if sec not in (2, 3, 7):
            gate(t + 55, gate_radius(sec), "eceee6", shade, "61faff")
        if sec in FALLS:
            # Seven spillway vanes on the wet arches. Their undersides emit the ice.
            r = gate_radius(sec)
            for n in range(-3, 4):
                x = n * r * 0.235
                y = 1 + (r * r - x * x) ** 0.5
                beam(
                    here(t + 55, x - 1, y + 0.38, -0.34),
                    here(t + 55, x + 1, y + 0.38, -0.34),
                    1.8,
                    1.30,
                    "1c3b63",
                    "235079",
                )
                beam(
                    here(t + 55, x - 0.81, y - 0.32, -1.41),
                    here(t + 55, x + 0.81, y - 0.32, -1.41),
                    0.34,
                    0.48,
                    "ddffff",
                    "36f8ff",
                )
        if sec == 0:
            for i in range(-11, 15):

                def fly(t, q, k=0):
                    return (t * 7, 13 + 0.045 * t * t + 1.7 * sin(t * 0.5) + k, 85 - t * 4.2 + q)

                for a, b, c in [
                    (-2, -0.55, "16324d"),
                    (-0.55, -0.19, "f49347"),
                    (-0.19, 0.26, "eaf9ed"),
                ]:
                    poly([fly(i, -5, a), fly(i, -5, b), fly(i + 1, -5, b), fly(i + 1, -5, a)], c)
                poly(
                    [fly(i, -5, -2), fly(i, 6, -2), fly(i + 1, 6, -2), fly(i + 1, -5, -2)], "0c1b37"
                )
                if i % 5 == 0 and i != 0:
                    x, y, z = fly(i, 0)
                    box(x, -2, z, 1.6, y + 1, 3, "7599ad", "51718d")
                    beam((x - 4, y - 1, z + 2), (x, y - 7, z), 1.4, 0.85, "7faebe")
                    beam((x + 4, y - 1, z - 2), (x, y - 7, z), 1.4, 0.85, "c1d7d6")
        for j in (-1, 1):
            for k in range(2):
                i = t + 62 + k * 29 + j * 6
                x, y, z = here(i, j * (28 + 15 * k), 0)
                w = rng.uniform(2.3, 4.4)
                h = y + rng.uniform(24, 71)
                if (sec + k) % 3:
                    box(x, -1, z, w, h, w, "c8f3ff", "728aa9", "bddce4")
                    box(
                        x - w * 0.20,
                        -1,
                        z - w * 0.31,
                        0.42 * w,
                        h + 3,
                        w * 0.61,
                        "fdf2cd",
                        "d4e6e0",
                        "63879b",
                    )
                    box(
                        x + w * 0.25,
                        -1,
                        z - w * 0.48,
                        0.33 * w,
                        h * 0.84,
                        w * 0.4,
                        "52679e",
                        "203255",
                    )
                    box(x - 0.2, h - 1, z, 0.23, 224, 0.23, "def9ff", "e7fcff")
                    for m in range(3):
                        y = h * (0.52 + m * 0.12)
                        box(x, y, z, w * 1.55, 0.46, w * 1.8, "f8f0bf", "eca04e")
            for k in range(24):
                u = j * (rng.uniform(14, 36) if k < 6 else rng.uniform(42, 110))
                cx, y, cz = here(t + rng.uniform(0, 128), u, 0)
                r = min(abs(u) - 10, rng.uniform(1.7, 9))
                h = r * (rng.uniform(1.3, 4.2) if sec % 4 != 2 else rng.uniform(3, 9))
                if k < 6:
                    h = min(12, h)
                a = rng.uniform(-0.5, 0.5)
                rim = [
                    (cx + r * cos(a + p * 2 * pi / 5), -1, cz + r * sin(a + p * 2 * pi / 5))
                    for p in range(5)
                ]
                lean = min(h * 0.32, abs(u) - r - 8)
                end = [
                    (x + lean * 0.86, h * (0.93 + 0.16 * (x - cx) / r), z + lean * 0.51)
                    for x, _, z in rim
                ]
                for p in range(5):
                    g = mix("152945", "6683aa", max(0, cos(0.5 + a + p * 2 * pi / 5)))
                    g = mix(g, "b8e8f6", 0.11 + abs(u) * 0.0036)
                    poly(
                        [rim[p - 1], rim[p], end[p], end[p - 1]],
                        [mix(g, "1f98bf", 0.42)] * 2 + [g] * 2,
                    )
                poly(end, mix("86cee6", "fff2d8", rng.random()))
    # Reflection proxies reject geometry below the water in the local forward cone.
    for sec in range(16):
        group("proxy%d" % sec)
        t = sec * 128
        r = gate_radius(sec)
        for k in range(0 if sec in (2, 3, 7) else 14):
            a = k * pi / 14
            b = a + pi / 14

            def point(r, a):
                return here(t + 55, r * cos(a), 1 + r * sin(a))

            for w, c in [(0, "eceede"), (2.1, "ff5c21")]:
                poly(
                    [
                        point(r + w, a),
                        point(r + w + 2.12, a),
                        point(r + w + 2.12, b),
                        point(r + w, b),
                    ],
                    c,
                )
        for j in (-1, 1):
            for k in range(2):
                x, y, z = here(t + 62 + 29 * k + j * 6, j * (28 + 15 * k), 0)
                box(x, 0, z, 3.6, 42 + y, 4, "cee6df", "6b94aa")
    group("sky")
    for i in range(64):

        def sky(j, v):
            a = (j / 64 - 0.5) * 2 * pi
            return (64 * sin(a), 64 * (94.5 - v) / 192.5, 64 * cos(a))

        poly(
            [sky(i, -110), sky(i + 1, -110), sky(i + 1, 185), sky(i, 185)],
            "ffffff",
            [(i / 64, 1), ((i + 1) / 64, 1), ((i + 1) / 64, 0), (i / 64, 0)],
        )
    group("distant")
    for i in range(112):
        a = i * pi / 56
        w = rng.uniform(14, 62)
        z = 340
        h = rng.uniform(26, 102)

        def front(u, v):
            return (sin(a) * z + cos(a) * u, v, cos(a) * z - sin(a) * u)

        peak = front(0.2 * w, h)
        poly(
            [front(-w, -20), front(-0.18 * w, h * 0.72), peak, front(w * 0.5, -20)],
            ["81c6df", "5787a5", "7bb5c6", "aae0e4"],
        )
        poly([front(w * 0.5, -20), peak, front(w, -20)], ["8be2ea", "d0ebed", "afe8fa"])
