# SPDX-License-Identifier: GPL-3.0-only
"""A gliding reef animal. +Z points from tail to mouth."""

from math import sin


def generate_ray(group, poly, mix):
    group("sky_ray")
    # Span, leading and trailing edges, neutral dihedral, thickness.
    fins = [
        (0, 9.6, -10.4, 0, 2.4),
        (2.4, 9.4, -8.7, 0.03, 2.04),
        (4.4, 8.8, -6.2, 0.09, 1.41),
        (7.8, 6.2, -4.6, 0.32, 0.81),
        (11.3, 3.6, -4.4, 0.40, 0.57),
        (15.2, 1.4, -5.1, 0.28, 0.42),
        (19.3, -0.3, -6.3, -0.54, 0.33),
        (23.8, -1.9, -7, -1.23, 0.21),
        (27.1, -4.7, -7.4, -1.2, 0.12),
        (29.3, -7.9, -8, -0.4, 0.06),
    ]

    for side in (-1, 1):

        def wing(i, t, bottom):
            x, l, r, y, thick = fins[i]
            return (
                side * x,
                y + thick * (1.15 * sin(3.14 * t**0.66) + 0.05) * bottom,
                l + (r - l) * t,
            )

        def surface(i, t, normal):
            x = fins[i][0] / 29
            if t <= 0.04:
                return "c0ffff"
            if t >= 0.91:
                return "23f7fd" if i < 8 else "ff9d29"
            if t <= 0.10:
                return "ffcf54" if i >= 6 else "059bf4"
            if t >= 0.79:
                return "053688"
            if i == 9:
                return "fe633d"
            if normal < 0:
                return mix("fffbe7", "087dbb", 0.66 * x + 0.63 * t)
            return mix("1f72c7", "101645", 0.51 * x + 0.9 * t)

        profile = (0, 0.04, 0.10, 0.39, 0.66, 0.79, 0.91, 1)
        for normal in (-1, 1):
            for i in range(len(fins) - 1):
                for a, b in zip(profile, profile[1:]):
                    face = [(i, a), (i + 1, a), (i + 1, b), (i, b)]
                    poly(
                        [wing(j, t, normal) for j, t in face],
                        [surface(j, t, normal) for j, t in face],
                    )
                if 1 <= i <= 7:
                    # Fine luminous ribs on both sides of the pectoral fins.
                    stripe = []
                    for j in (i, i + 1):
                        s = 0.62 - 0.34 * j / 8
                        for t in (s - 0.17, s) if j == i else (s, s - 0.09):
                            x, y, z = wing(j, t, normal)
                            stripe.append((x, y + normal * 0.13, z))
                    poly(stripe, ["e2ffff", "10a0fc", "9ffbff", "34dcff"])

        # Five gill pairs, the dark eye socket and the two rolled head fins.
        for k in range(5):
            x0 = side * (1.3 + k * 0.15)
            x1 = side * (3.43 + k * 0.20)
            z = 6.1 - k * 1.14
            poly(
                [(x0, -2.86, z), (x1, -2.2, z - 0.61), (x1, -2.2, z - 1), (x0, -2.86, z - 0.13)],
                "0a549b",
            )
        head = [
            (2.4, 8.35, -1.65),
            (5, 7.6, -1.02),
            (5.7, 10, -1.33),
            (5.5, 13, -0.43),
            (3.9, 14.1, -0.74),
        ]
        for k in range(len(head) - 1):
            x, y, h = head[k]
            a, b, t = head[k + 1]
            poly(
                [
                    (side * x, h, y),
                    (side * a, t, b),
                    (side * a, t + 1.33, b),
                    (side * x, h + 1.39, y),
                ],
                ["5efbff", "a8fbff", "153e8a", "0b2f6c"],
            )
        poly(
            [
                (side * 2.4, -1.65, 8.35),
                (side * 5, -1.02, 7.6),
                (side * 5.7, -1.33, 10),
                (side * 3.9, -0.74, 14.1),
            ],
            "61e9ff",
        )
        for h, r, color in ((0, 1.48, "111d41"), (-0.06, 0.92, "ffd141"), (-0.11, 0.35, "fffceb")):
            poly(
                [
                    (side * 4, -1.7 + h, 8.5 - r),
                    (side * (4 + r * 0.52), -1.7 + h, 8.5),
                    (side * 4, -1.7 + h, 8.5 + r),
                    (side * (4 - r * 0.52), -1.7 + h, 8.5),
                ],
                color,
            )

        for i in range(14):

            def barb(j, k):
                t = j / 14
                return (
                    side * (0.58 + 1.74 * t + k * (0.05 + 0.45 * (1 - t) ** 2)),
                    0.24 + 1.3 * t,
                    -8.3 - 32 * t,
                )

            poly(
                [barb(i, -1), barb(i, 1), barb(i + 1, 1), barb(i + 1, -1)],
                "ffb345" if i > 10 else "56fcff",
            )
