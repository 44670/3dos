# SPDX-License-Identifier: GPL-3.0-only
"""A glassback. The long axis runs from the tail towards the nose."""

from itertools import pairwise
from math import cos, pi, sin, tau
from random import Random


def glassback(group, poly, mix):
    group("glassback")
    # Axial position, elevation, vertical and horizontal radii.
    rings = (
        (-52, 0.1, 0.3, 2.1),
        (-48, 0, 1.6, 3.0),
        (-42, -0.5, 2.4, 2.1),
        (-34, -0.4, 3.3, 2.6),
        (-26, 0, 4.7, 3.6),
        (-18, 0.6, 6.8, 5.1),
        (-10, 0.8, 8.4, 6.4),
        (-2, 1, 9.7, 8.1),
        (6, 1, 10.6, 9.2),
        (14, 0.8, 10.9, 9.7),
        (21, 0.64, 10.9, 9.5),
        (27, 0.37, 10.2, 8.7),
        (33, 0.16, 8.9, 7.8),
        (39, 0.29, 7.1, 6.6),
        (43, 0.48, 5.1, 5.3),
        (46, 0.38, 2.7, 3.5),
        (47, 0.17, 0, 0),
    )

    def skin(i, t, e, h=0):
        x, y, a, b = rings[i]
        return x, y + (a + h) * cos(t * pi), e * (b + h) * sin(t * pi)

    stars = []

    def half(e):
        # A dark crest, a blue lateral stripe and a pleated chin.
        def shade(t):
            if t < 0.22:
                return mix("398aad", "0f3376", t / 0.22)
            if t < 0.55:
                return mix("133260", "0b1240", (t - 0.22) / 0.33)
            return mix("366bac", "a0f4fb", (t - 0.55) / 0.45)

        for i in range(len(rings) - 1):
            steps = (0, 0.084, 0.16, 0.245, 0.34, 0.416, 0.48, 0.552, 0.58, 0.64, 0.72, 0.8, 0.9, 1)
            for a, b in pairwise(steps):
                strip = [(i, a), (i + 1, a), (i + 1, b), (i, b)]
                colors = [shade(t) for _, t in strip]
                if a == 0.552 and i >= 9:
                    colors = ["04091e", "050e31", "0c165b", "060c28"]
                if a == 0.48 and i >= 11:
                    colors = ["143471", "114370", "61fcf7", "26ccfb"]
                poly([skin(j, t, e) for j, t in strip], colors)
            if i in range(6, 15):
                for j in range(7):
                    t = 0.615 + 0.052 * j
                    poly(
                        [
                            skin(k, t + p, e, 0.115)
                            for k, p in ((i, 0), (i + 1, 0), (i + 1, 0.012), (i, 0.012))
                        ],
                        ["114176", "266ca4", "216699", "124497"],
                    )
            if 1 <= i < 10:
                # The two luminous lines converge towards the tail.
                def band(j, offset):
                    return skin(j, 0.452 + 0.057 * sin(j * 0.58) + offset, e, 0.115)

                poly(
                    [band(i, 0), band(i + 1, 0), band(i + 1, 0.022), band(i, 0.022)],
                    ["2dfbcf", "b2fff7", "0cb6fa", "0c98ee"],
                )
        # Scattered blue photophores follow the curved surface.
        rng = Random(439)

        def spot(i, p, t):
            a = skin(i, t, e, 0.19)
            b = skin(i + 1, t, e, 0.19)
            return tuple(x + (y - x) * p for x, y in zip(a, b))

        for star in range(75):
            i = rng.randrange(3, 14)
            angle = rng.uniform(0.12, 0.43)
            length = rng.uniform(0.082, 0.29)
            width = length * 0.19
            s = rng.uniform(0.15, 0.83)

            if star % 3 == 0:
                stars.append((spot(i, s, angle), 1.88, "3dedff"))
            poly(
                [
                    spot(i, s - length, angle),
                    spot(i, s, angle - width),
                    spot(i, s + length, angle),
                    spot(i, s, angle + width),
                ],
                ["2feae6", "f6ffff", "65fff0", "13e6ff"],
            )
        for i in range(2, 11):
            stars.append((skin(i, 0.448 + 0.057 * sin(i * 0.58), e, 0.31), 2.32, "10fce1"))
        stars.append(((23.2, -0.13, e * 9.75), 3.41, "ff8415"))

        def eye(j, r, w):
            x = 23.2 + r * cos(tau * j / 10) + (0.4 if r < 0.3 else 0)
            y = -0.13 + w * sin(tau * j / 10) + (0.34 if r < 0.3 else 0)
            return x, y, e * (9.81 - 0.119 * (x - 21) - 0.077 * r)

        for r, w, c in (
            (2.77, 1.61, "030d37"),
            (1.62, 1.18, "fda51b"),
            (1.28, 0.94, "ffed82"),
            (0.93, 0.76, "031545"),
            (0.29, 0.25, "f0ffff"),
        ):
            poly([eye(j, r, w) for j in range(10)], c)

        # A pair of swept pectoral fins and forked flukes.
        def fin(sections):
            def point(k, p):
                x, y, z, chord = sections[k]
                return x - p * chord, y + 0.73 * sin(pi * p), e * z

            bands = [
                (0, "b7fff2"),
                (0.07, "37e7ee"),
                (0.18, "065095"),
                (0.34, "192661"),
                (0.62, "060e3a"),
                (0.76, "073879"),
                (0.84, "7befff"),
                (0.88, "218ee4"),
                (1, "0b1547"),
            ]
            for i in range(len(sections) - 1):
                for (a, c), (b, d) in pairwise(bands):
                    poly([point(i, a), point(i + 1, a), point(i + 1, b), point(i, b)], [c, c, d, d])

        fin(
            [
                (13, -1.2, 6, 13),
                (10, -3.1, 11, 13),
                (4, -6.5, 16, 10),
                (-4, -9.1, 20, 7),
                (-11, -10.6, 23, 5),
                (-18, -10.7, 25.5, 2),
                (-22, -10, 26.4, 0.1),
            ]
        )
        fin(
            [
                (-44, 0, 0, 10),
                (-45, 0.6, 5, 11),
                (-47, 1.3, 10, 10),
                (-52, 2.2, 15, 7),
                (-58, 2.5, 18, 4),
                (-64, 3, 19.2, 0),
            ]
        )
        poly(
            [(-6, 8, e * 0.12), (-23, 15.2, 0), (-19, 7, e * 0.9), (-24, 3.8, e * 0.6)],
            ["249ac6", "7efeea", "121757", "11144c"],
        )

    half(-1)
    half(1)
    group("photophores")
    for (x, y, z), w, c in stars:
        poly(
            [(x - w, y + w, z), (x + w, y + w, z), (x + w, y - w, z), (x - w, y - w, z)],
            c,
            [(0.504, 0.99), (0.996, 0.99), (0.996, 0.01), (0.504, 0.01)],
        )
