# SPDX-License-Identifier: GPL-3.0-only
"""Tidelock, a closed ribbon lifted over an equatorial sea."""

from math import cos, pi, sin
from random import Random

from glacier import frost, mountains
from path import FALLS, FLOOD_IN, FLOOD_OUT, LENGTH, PADS, SECTORS, gate_radius, pose, track
from reef import reef
from rift import pools


def world(group, poly, beam, tint, mix, color, box):
    rng = Random(901)

    def has_gate(sector):
        return sector in (0, 1, 4, 5, 8, 22, 30, 38, 39)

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
    # Continue the silhouette out to the fog limit. The detailed 16 m
    # modules stop before bends where the rider can still see the road.
    group("causeway")
    for s in range(0, LENGTH, 8):
        for side in (-1, 1):
            for i, j, a, b in ((0, 5.62, "204161", "305b89"), (5.62, 6.22, "a2ffff", "64b6df")):
                poly(
                    [
                        track(s, side * i),
                        track(s, side * j),
                        track(s + 8, side * j),
                        track(s + 8, side * i),
                    ],
                    [a, b, b, a],
                )
            poly(
                [
                    track(s, side * 6.22),
                    track(s, side * 6.22, -1.5),
                    track(s + 8, side * 6.22, -1.5),
                    track(s + 8, side * 6.22),
                ],
                ["b0e2e7", "25365d", "25365d", "b0e2e7"],
            )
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
        x = PADS[s // 128]
        h = 0.45 if FLOOD_IN < s + 23 < FLOOD_OUT else 0.13
        for e in (-1, 1):
            for i in range(3):
                u = s + 21 + i * 1.84
                poly(
                    [
                        track(u, x + e * 1.89, h),
                        track(u + 1, x, h),
                        track(u + 1.69, x, h),
                        track(u + 0.68, x + e * 1.89, h),
                    ],
                    ["18ceee", "b6ffff", "f5feff", "24fff3"],
                )
    # Each sector has its own two-sided landmarks.
    for sec in range(SECTORS):
        group("coast%d" % sec)
        t = 128 * sec

        pools(t, poly, track)
        reef(t, poly, tint)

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
                # Beveled nacelles around the arch feet, with recessed lamps.
                def mount(i, h, w):
                    return here(s, e * (r + i), h, w)

                outline = [
                    (-1, -y - 2),
                    (-1, 3.8),
                    (-0.27, 5.6),
                    (2.92, 5.6),
                    (3.93, 1.3),
                    (3.93, -y - 2),
                ]
                front = [mount(i, h, -1.12) for i, h in outline]
                rear = [mount(i, h, 4.3) for i, h in outline]
                poly(front, ["222852", "4a7697", "b5e7ea", "effffd", "2f5676", "0b1540"])
                poly(rear, "1a3255")
                for i in range(5):
                    hi = "dfefe9" if i in (1, 2) else "162546"
                    poly(
                        [front[i], front[i + 1], rear[i + 1], rear[i]], [hi, hi, "73a7bd", "414c67"]
                    )

                def badge(x1, x2, b, t, c, w=-1.18):
                    poly([mount(x1, b, w), mount(x2, b, w), mount(x2, t, w), mount(x1, t, w)], c)

                badge(-0.18, 2.97, -y - 1, 5.41, ["082142", "314469", "193253", "183359"])
                badge(0.18, 0.49, -y - 1, 5.03, pulse, -1.25)
                badge(2.31, 2.83, -y - 1, 5.03, orange, -1.26)
                badge(0.86, 1.91, 0.13, 2.43, orange, -1.24)
                badge(1.24, 1.56, 0.13, 2.43, "ffedc7", -1.3)
                for j in range(3):
                    badge(0.84, 1.94, 3 + j * 0.55, 3.19 + j * 0.55, "fdfeff", -1.23)
                poly(
                    [
                        mount(-1.07, 0.12, -1.15),
                        mount(-1.07, 2.67, -1.15),
                        mount(-1.07, 2.28, 4.4),
                        mount(-1.07, 0.12, 4.4),
                    ],
                    "081a39",
                )
                poly(
                    [
                        mount(-1.13, 1, -1.15),
                        mount(-1.13, 1.39, -1.15),
                        mount(-1.13, 1.39, 4.4),
                        mount(-1.13, 1, 4.4),
                    ],
                    pulse,
                )

        shade = ("ff6629", "ff592a", "fd3e21", "ffc534")[(sec // 4) % 4]
        if has_gate(sec):
            gate(t + 55, gate_radius(sec), "eceee6", shade, "61faff")
        # Outside of fast turns. Keep the open side free for the sea view.
        for bend, side in [
            (89, -1),
            (216, -1),
            (612, -1),
            (1040, -1),
            (1200, 1),
            (1460, -1),
            (1770, -1),
            (1860, -1),
            (2170, 1),
            (2280, 1),
            (2450, -1),
            (2680, -1),
            (2950, 1),
            (3110, -1),
            (3320, 1),
            (3610, -1),
            (3830, 1),
            (3990, -1),
            (4320, -1),
            (4410, -1),
            (4740, 1),
            (4860, 1),
            (5050, -1),
        ]:
            if bend // 128 != sec:
                continue

            def rail(z, h, offset=0):
                return track(z, side * (6.46 + offset), h)

            for i in range(7):
                s = bend + i * 6
                for a, b, c in [
                    (0.18, 1.88, "102343"),
                    (1.88, 2.09, "ff7025"),
                    (2.09, 2.18, "fff2a8"),
                ]:
                    poly([rail(s, a), rail(s, b), rail(s + 6, b), rail(s + 6, a)], c)
                for z in (s + 0.2, s + 2.85):
                    for h in (0.42, 1.74):
                        poly(
                            [
                                rail(z, h, -0.09),
                                rail(z + 1, h, -0.09),
                                rail(z + 2.22, 1.08, -0.09),
                                rail(z + 1.22, 1.08, -0.09),
                            ],
                            "ffdb7b",
                        )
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
            for i in range(2):
                for k in range(16):
                    u = (k - 8) * 0.6
                    z = 7.4 + i * 0.60
                    poly(
                        [
                            track(z, u, 0.066),
                            track(z, u + 0.6, 0.066),
                            track(z + 0.6, u + 0.6, 0.066),
                            track(z + 0.6, u, 0.066),
                        ],
                        "f2fdff" if (i + k) % 2 else "0a1233",
                    )
            for i in range(-11, 15):

                def fly(t, q, k=0):
                    return (
                        pose(0)[0] + t * 7,
                        13 + 0.045 * t * t + 1.7 * sin(t * 0.5) + k,
                        pose(0)[2] + 85 - t * 4.2 + q,
                    )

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
        if 9 <= sec <= 29 or 31 <= sec <= 37:
            continue
        for j in (-1, 1):
            for k in range(2):
                i = t + 62 + k * 29 + j * 6
                x, y, z = here(i, j * (28 + 15 * k), 0)
                w = rng.uniform(2.3, 4.4)
                h = y + rng.uniform(24, 71)
                if (sec + k) % 3 and sec != 6:
                    box(x, -1, z, w, h, w, "c8f3ff", "294276", "82aac6")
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
                    box(x - 0.2, h - 1, z, 0.28, 8 + k * 5, 0.28, "def9ff", "e7fcff")
                    for m in range(3):
                        y = h * (0.52 + m * 0.12)
                        box(x, y, z, w * 1.55, 1.28, w * 1.8, "f8f0bf", "172449", "1f3a62")
                        box(x, y + 0.55, z, w * 1.57, 0.34, w * 1.82, "d9ffff", "ff8531", "52ffff")
            for k in range(21):
                u = j * (rng.uniform(14, 36) if k < 6 else rng.uniform(42, 110))
                cx, y, cz = here(t + rng.uniform(0, 128), u, 0)
                r = min(abs(u) - 10, rng.uniform(1.7, 9))
                h = r * (rng.uniform(1.3, 4.2) if sec % 4 != 2 else rng.uniform(3, 9))
                if k < 6:
                    h = min(12, h)
                a = rng.uniform(-0.5, 0.5)
                lean = min(h * 0.38, abs(u) - r - 8)
                frost(poly, mix, cx, cz, r, h * 1.33, a, lean, k >= 7)
    # Reflection proxies reject geometry below the water in the local forward cone.
    for sec in range(SECTORS):
        group("proxy%d" % sec)
        t = sec * 128
        r = gate_radius(sec)
        for k in range(14 if has_gate(sec) else 0):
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
        if 9 <= sec <= 29 or 31 <= sec <= 37:
            continue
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
    group("trench")
    for i in range(64):

        def point(j, y):
            a = (j / 64 - 0.5) * 2 * pi
            return 84 * sin(a), y, 84 * cos(a)

        a, b = i * 3 / 64, (i + 1) * 3 / 64
        poly(
            [point(i, 84), point(i + 1, 84), point(i + 1, -84), point(i, -84)],
            "ffffff",
            [(a, 1), (b, 1), (b, 0), (a, 0)],
        )
    group("distant")
    mountains(poly, mix)
