# SPDX-License-Identifier: GPL-3.0-only
"""The submerged fault, its skylights and the mineral spires at either end."""

from math import cos, exp, pi, sin
from random import Random

from path import BREACHES, FLOOD_IN, FLOOD_OUT, SKYLIGHTS, pose

ENTRANCE, EXIT = 1248, 1776


def closed(d):
    return ENTRANCE <= d < EXIT and all(not s <= d < s + 16 for s in SKYLIGHTS)


def locate(d, side, height):
    x, y, z, s, c, _ = pose(d)
    return (x + c * side, y + height, z - s * side)


def bell(d, width):
    return exp(-((d / width) ** 2))


def wall(d, sign):
    """Cross sections meet exactly, even at sector and skylight boundaries."""
    rng = Random(4771 + d + sign)
    chamber = bell(d - 1540, 70)
    outer = max(0, ENTRANCE - d, d - EXIT)
    a = 14 + rng.uniform(0, 4) + 4 * sin(d * 0.071 + sign) + 14 * chamber
    b = 19 + rng.uniform(-1, 7) + 7 * sin(d * 0.042) + 24 * chamber
    shoulder = min(outer, 75) * 0.24
    crown = b + 8 * sin(d * 0.09 + sign) + min(outer, 40) * 0.63
    return [
        (a * 1.23 + shoulder, -pose(d)[1] - 3),
        (a + shoulder, 1.8),
        (a + rng.uniform(-1, 3) + shoulder, 7.7 + rng.uniform(-2, 2)),
        (a * 1.11 + shoulder, b * 0.70),
        (a * 0.47 + shoulder, max(11, crown * 0.82)),
        (sin(d * 0.057) * sign * 3.5, 26 + 7 * sin(d * 0.042) + 24 * chamber),
    ]


def fault(group, poly, mix, tint):
    rng = Random(523)
    group("rift")
    # Midnight indigo and turquoise with a magenta chamber in the middle.
    ramp = ["04122d", "1592b9", "203d81", "11205a", "1362a2", "061339"]
    violet = ["110936", "6e4ddf", "391369", "1b0a49", "642897", "170c43"]

    def palette(d, e, n):
        open_air = min(1, max(0, ENTRANCE + 20 - d, d - EXIT + 16) / 53)
        distance = min(abs(s + 8 - d - 4 * e) for s in SKYLIGHTS)
        cold = bell(distance, 13) * (0.44 + n * 0.15)
        warm = bell(d - 1530 + 22 * e, 92)
        col = mix(ramp[n], violet[n], warm)
        col = mix(col, "d5ffff", cold)
        return mix(col, ["001731", "29d5eb", "09699e", "22b5e7", "e3ffff", "ffffff"][n], open_air)

    lids = {d + i for d, _, _ in BREACHES for i in (-8, 0)}
    assert len(lids) == 2 * len(BREACHES) and all(closed(d) for d in lids)
    for d in range(1120, 1888, 8):
        for e in (-1, 1):
            sections = [wall(t, e) for t in (d, d + 8)]
            for k in range(5 if closed(d) else 4):
                points, colors = [], []
                for j, n in ((0, k), (1, k), (1, k + 1), (0, k + 1)):
                    x, y = sections[j][n]
                    points.append(locate(d + j * 8, e * x, y))
                    colors.append(palette(d + j * 8, e, n))
                u, v = (d // 8 % 8) / 4, 1.71 - 0.44 * k
                tex = [(u, v), (u + 0.25, v), (u + 0.25, v - 0.44), (u, v - 0.44)]
                for ids in [(0, 1, 2), (2, 3, 0)]:
                    gain = rng.uniform(0.75, 1.29)
                    if k == 4 and d in lids:
                        continue
                    poly(
                        [points[j] for j in ids],
                        [tint(colors[j], gain) for j in ids],
                        [tex[j] for j in ids],
                    )

    def prism(d, x, y, width, height, lean, base, point):
        """Split a hexagonal spear into a translucent body and a cut crown."""
        top = locate(d + width * 0.85, x + lean, y + height)
        rings = []
        axis = rng.random()
        for t, r in ((0, 1), (0.77, 0.63)):
            shape = []
            for i in range(6):
                a = axis + i * pi / 3
                shape.append(
                    locate(
                        d + r * width * sin(a) + t * width * 0.85,
                        x + r * width * cos(a) + lean * t,
                        y + height * t,
                    )
                )
            rings.append(shape)
        for j in range(6):
            a, b = j, (j + 1) % 6
            face = rng.uniform(0.32, 1.2)
            bottom = tint(base, face)
            glass = tint(mix(base, point, 0.64), face)
            shine = tint(point, face * 1.82)
            u = j / 8
            poly(
                [rings[0][a], rings[0][b], rings[1][b], rings[1][a]],
                [bottom, bottom, glass, tint(glass, 1.31)],
                [(u, 0), (u + 0.21, 0), (u + 0.21, 0.64), (u, 0.70)],
            )
            poly(
                [rings[1][a], rings[1][b], top],
                [shine, glass, point],
                [(u, 0.70), (u + 0.21, 0.64), (u + 0.16, 0.95)],
            )

    for d in range(1120, 1896, 8):
        for e in (-1, 1):
            if d < ENTRANCE or d > EXIT:
                x = rng.uniform(14, 42)
                height = rng.uniform(25, 83) * (0.47 + 0.53 * bell(d - ENTRANCE, 122))
                prism(
                    d,
                    x * e,
                    -pose(d)[1] - 3,
                    rng.uniform(4, 9),
                    height,
                    -e * rng.uniform(-4, x - 10),
                    "022854",
                    "c9ffff",
                )
            else:
                if rng.random() < 0.52:
                    x = rng.uniform(11.4, 15)
                    prism(
                        d + 1,
                        e * x,
                        -2,
                        rng.uniform(0.8, 2.5),
                        rng.uniform(5, 13),
                        -e * (x - rng.uniform(8, 12)),
                        "060c2c",
                        "20eadd",
                    )
                if closed(d) and rng.random() < 0.70 and d not in lids:
                    y = wall(d, e)[5][1]
                    side, radius = e * rng.uniform(2, 9), rng.uniform(1.6, 4.2)
                    height = rng.uniform(4.5, 8) - y
                    if 1480 <= d < 1548:
                        height = max(height + 14, -9)
                    prism(d, side, y + 4, radius, height, rng.uniform(-5, 5), "080e36", "7bfbff")

    # Four roof quads per breach. The renderer selects one of two states.
    # Split the lit rim into irregular teeth. The two faces of each tooth
    # catch cold light from the cavern and warm light from the opening.
    chips = Random(141)

    def rim(p, q, inward):
        def at(f):
            return tuple(x + (y - x) * f for x, y in zip(p, q))

        for i in range(4):
            a, b, c = at(i * 0.25), at((i + 1) * 0.25), at((i + chips.uniform(0.15, 0.82)) * 0.25)
            drop = chips.uniform(0.55, 3.3)
            tip = tuple(x + (y - x) * chips.uniform(0.12, 0.36) for x, y in zip(c, inward))
            tip = (tip[0], c[1] - drop, tip[2])
            cut = (c[0], c[1] - 0.53 * drop, c[2])
            poly((a, tip, cut), ["214569", "c8ffff", "177fa3"])
            poly((b, tip, cut), ["75dce5", "fffbe4", "318ed6"])
            poly((a, b, cut), ["0f3854", "434384", "7adaff"])

    for opened in (False, True):
        group("daylight" if opened else "vault")
        for center, _, _ in BREACHES:
            for e in (-1, 1):
                for a in (center - 8, center):
                    points = []
                    colors = []
                    for t, k in ((a, 4), (a + 8, 4), (a + 8, 5), (a, 5)):
                        x, y = wall(t, e)[k]
                        points.append(locate(t, e * x, y))
                        colors.append(palette(t, e, k))
                    if opened:
                        poly(points, ["ffd18a", "fff2cd", "ffffff", "fff7df"])
                        p, q, r, t = points
                        rim(p, q, r)
                        if a < center:
                            rim(p, t, r)
                        else:
                            rim(r, q, t)
                    else:
                        poly(points, colors, [(0, 0.8), (0.25, 0.8), (0.25, 0.36), (0, 0.36)])

    group("apertures")
    for d in SKYLIGHTS:
        for e in (-1, 1):
            for a in (d, d + 8):
                points = []
                for t, k in ((a, 4), (a + 8, 4), (a + 8, 5), (a, 5)):
                    x, y = wall(t, e)[k]
                    points.append(locate(t, e * x, y))
                poly(points, ["67edff", "beffff", "fffff2", "ffffff"])

    # The reflected tunnel only needs the broad color and luminance bands.
    group("rift_echo")
    for d in range(1120, 1888, 16):
        for e in (-1, 1):
            for k, n in [(0, 2), (2, 4), (4, 5)]:
                if n == 5 and (not ENTRANCE <= d < EXIT or d in lids or d + 8 in lids):
                    continue
                pts, cs = [], []
                for t, j in ((d, k), (d + 16, k), (d + 16, n), (d, n)):
                    x, y = wall(t, e)[j]
                    pts.append(locate(t, x * e, y if j else -80))
                    cs.append(palette(t, e, j))
                poly(pts, "baffff" if n == 5 and not closed(d) else cs)


def pools(t, poly, track):
    """A submerged shoulder, a frosted guard rail and a shallow inner lip."""
    for d in range(t, t + 128, 4):
        if not 1200 <= d < FLOOD_OUT:
            continue
        for e in (-1, 1):

            def band(a, b, high, low, c, g, d=d, e=e):
                poly(
                    [
                        track(d, e * a, high),
                        track(d, e * b, low),
                        track(d + 4, e * b, low),
                        track(d + 4, e * a, high),
                    ],
                    [c, g, g, c],
                )

            if 1224 <= d < 1792:
                poly(
                    [
                        locate(d, e * 5.6, -0.8),
                        locate(d, e * 45, -1.4),
                        locate(d + 4, e * 45, -1.4),
                        locate(d + 4, e * 5.6, -0.8),
                    ],
                    ["143d75", "060c2c", "060c2c", "164475"],
                )
            if FLOOD_IN <= d < FLOOD_OUT:
                band(5.72, 6.1, 0.02, 0.51, "08456a", "31d8ff")
                band(6.1, 6.4, 0.51, 0.51, "f8ffff", "209deb")
                band(6.4, 6.4, 0.51, -1, "003586", "020727")


def lantern(group, poly):
    """An amber bell and a fringe of luminous, streaming filaments."""
    group("lantern")
    rings = [
        (0.0, 4.83, "fffd9de7"),
        (2.94, 4.12, "ff893582"),
        (4.75, 2.72, "ff371856"),
        (5.38, 1.58, "e5115363"),
        (5.49, 0.29, "ff4b2985"),
        (5.42, 0.04, "ffbd57f8"),
        (5.02, 0.07, "ff6f3274"),
        (2.59, 1.73, "ff233875"),
        (1.28, 0.92, "ffac40c5"),
        (0.0, 0.51, "fff490fa"),
    ]

    def cap(n, j):
        r, y, _ = rings[n]
        a = j * pi / 12
        y += r * 0.038 * cos(8 * a)
        r *= 1 + 0.038 * cos(8 * a)
        return (r * cos(a), y, r * sin(a))

    for i in range(24):
        for n in range(len(rings) - 1):
            a, b = rings[n][2], rings[n + 1][2]
            poly([cap(n, i), cap(n, i + 1), cap(n + 1, i + 1), cap(n + 1, i)], [a, a, b, b])
        if i % 3 == 0:
            for j in range(1, 5):
                poly([cap(j, i), cap(j + 1, i), cap(j + 1, i + 0.13), cap(j, i + 0.13)], "ffd778af")
    for i in range(16):
        a = i * pi / 8
        radius = 2.14 if i % 2 else 5
        length = 3.26 + 2.78 * sin(i * 7.31) ** 2 + (2.4 if i % 2 else 0)
        for j in range(11):
            strip = []
            for k, e in [(j, 1), (j, -1), (j + 1, -1), (j + 1, 1)]:
                t = k / 11
                r = radius + 0.64 * sin(i + t * 8.8) * t
                width = (0.04 + (i % 2) * 0.23) * (1.05 - t * 0.88)
                strip.append(
                    (r * cos(a) + e * width, (1 if i % 2 else 0.2) - t * length, r * sin(a) + 4 * t)
                )
            poly(strip, ("ff982bcd" if j < 5 else "ff3456ba") if i % 2 else "ffe597df")
