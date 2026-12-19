# SPDX-License-Identifier: GPL-3.0-only
"""Sunport, the power station on the far side of the ocean."""

from math import cos, sin, tau
from random import Random

from path import CORE, RAILS, pose


def harbor(group, poly, box, beam):
    def block(s, offset, width, height, near, mirror):
        x, y, z, a, c, _ = pose(s)
        x, z = x + c * offset, z - a * offset
        depth = width * 0.77
        cold = (int(s) // 30) % 3 == 0
        light = "65fcff" if cold else "ff9c44"
        inset = "16417c" if cold else "823449"
        if mirror:
            box(x, -1, z, width, height, depth, "f5edf4", "284064", inset)
            box(x, height * 0.62, z, width * 1.08, 1.6, depth * 1.12, light, light, light)
            return

        def panel(x0, z0, x1, z1, h, v, trim, tint):
            # Keep all UVs inside their atlas cell under linear filtering.
            u0, u1 = (97, 127) if trim else (49, 95) if cold else (2, 47)
            poly(
                [(x0, h, z0), (x1, h, z1), (x1, v, z1), (x0, v, z0)],
                tint,
                [(u0 / 128, 0.02), (u1 / 128, 0.02), (u1 / 128, 0.99), (u0 / 128, 0.99)],
            )

        def core(cx, cz, w, d, h):
            x0, x1 = cx - 0.5 * w, cx + 0.5 * w
            z0, z1 = cz - 0.5 * d, cz + 0.5 * d
            poly([(x0, h, z0), (x0, h, z1), (x1, h, z1), (x1, h, z0)], "eddfd9")
            # Leave the broad sides in cool shadow. The east windows face the core.
            panel(x1, z0, x1, z1, -2, h, False, ["b0ecff", "afcfff", "fffbd3", "fffdea"])
            panel(x0, z1, x0, z0, -2, h, False, "adbad6")
            for edge in (z0, z1):
                panel(x0, edge, x1, edge, -2, h, False, ["63aadb", "aacbfd", "ffdfc0", "bcc9e0"])
            for corner in (x0, x1):
                for k in (-1, 1):
                    dx = 0.047 * w
                    e = cz + k * 0.522 * d
                    poly(
                        [
                            (corner - dx, -2, e),
                            (corner + dx, -2, e),
                            (corner + dx, h + 1, e),
                            (corner - dx, h + 1, e),
                        ],
                        "7581a3",
                    )
            if near:
                side = cz + (0.513 if offset < 0 else -0.513) * d
                panel(cx - w * 0.27, side, cx - w * 0.018, side, -1, h + 1, True, "f4e2d3")
                panel(x1 + 0.05, cz + d * 0.26, x1 + 0.05, cz + d * 0.42, -2, h + 1, True, "ffefdb")

        core(x, z, width, depth, height)
        box(
            x - width * 0.15,
            height,
            z,
            width * 0.53,
            2.6,
            width * 0.46,
            "ffe5af",
            "925667",
            "654568",
        )
        # Recessed glazing, cantilevered floors and the observation deck.
        for i in range(3):
            f = height * (0.27 + i * 0.284)
            box(x, f, z, width * 1.08, 0.89, depth * 1.10, "f28a4d", "574567", "3b3458")
            box(x, f + 0.89, z, width * 1.08, 0.31, depth * 1.1, light, light, light)
        if near:
            core(
                x - width * 0.31,
                z + (-0.59 if offset < 0 else 0.59) * depth,
                width * 0.53,
                depth * 0.56,
                height * 0.78,
            )
            for i in range(2):
                px = x - width * 0.33 + width * 0.53 * i
                box(px, height, z, 0.48, 6 + i * 3, 0.52, "c3dcff", "8da4c3")
                box(px, height + 6 + i * 3, z, 0.7, 0.84, 0.7, "fff4db", light, light)

    for mirrored in (False, True):
        group("harbor_echo" if mirrored else "harbor")
        rng = Random(121)
        for side in (-1, 1):
            for k in range(14):
                s = CORE[0] - 160 + k * 29 + side * 6
                near = k % 2 == 0 or k in (3, 11)
                off = rng.uniform(21, 37) if near else rng.uniform(55, 73)
                # Keep an open approach to the core and a view of the sea.
                if side == 1 and -175 < s - CORE[0] < 60:
                    if near:
                        continue
                    off += 42
                if k in (4, 7, 9) and side < 0:
                    continue
                height = rng.uniform(23, 52) if near else rng.uniform(53, 93)
                if side > 0 and s < CORE[0] + 70:
                    height *= 0.47
                block(s, off * side, rng.uniform(7, 14), height + pose(s)[1], near, mirrored)
        # Elevated transit lines across the cold side of the power station.
        for s, dx, h in RAILS:
            x, y, z, a, c, _ = pose(s)
            p = x - dx * 1.3, y + h, z - 172
            q = x + dx * 1.3, y + h, z + 172
            beam(p, q, 5.3, 2.8, "96717b", "303455", "0a1734")
            beam(
                (p[0] + 2.8, p[1] - 0.44, p[2]),
                (q[0] + 2.8, q[1] - 0.44, q[2]),
                0.46,
                0.71,
                "fddfb4",
                "ff7d37",
                "ffb251",
            )
            if mirrored:
                continue
            beam(
                (p[0] - 1, p[1] - 0.2, p[2]),
                (q[0] - 1, q[1] - 0.2, q[2]),
                0.69,
                2.83,
                "151f44",
                "526588",
                "f85821",
            )
            for k in range(-7, 8):
                u = x + dx * k * 0.04167
                v = z + k * 5.5
                beam(
                    (u - 2.62, y + h - 2.76, v),
                    (u + 2.62, y + h - 2.76, v - dx * 0.04),
                    0.51,
                    0.39,
                    "64577f",
                    "5d5e81",
                    "c7905d",
                )
            for side in (-1, 1):
                px = x + dx * 0.21 * side
                pz = z + 27 * side
                box(px, -2, pz, 4.2, y + h + 2, 4.2, "817589", "5b4058", "253353")
                box(px + 2.13, 0, pz, 0.23, y + h - 1, 0.84, "e4eeee", "fc744a", "ffb55b")
                box(px, y + h - 9, pz, 4.86, 0.91, 4.9, "deccae", "ff8853", "ffbd6a")
                beam(
                    (px, y + h - 8, pz),
                    (px + dx * 0.09, y + h, pz + 12),
                    2.8,
                    2,
                    "deccae",
                    "975e63",
                )
                beam(
                    (px, y + h - 8, pz),
                    (px - dx * 0.09, y + h, pz - 12),
                    2.8,
                    2,
                    "deccae",
                    "975e63",
                )

    group("express")
    for k in (-1, 0, 1):
        z = k * 19
        box(0, 0.21, z, 3.85, 3.55, 18.5, "ffeeda", "f5f3e9", "bcd4eb")
        box(0, 1.29, z, 3.98, 1.49, 18.62, "121e36", "1a335a", "0a2247")
        box(0, 0.56, z, 3.93, 0.5, 18.56, "ff5811", "fa5427", "ed3321")
        for side in (-1, 1):
            for i in range(7):
                pos = z - 7.7 + i * 2.36
                px = side * 2.02
                poly(
                    [
                        (px, 1.46, pos),
                        (px, 1.46, pos + 1.97),
                        (px, 2.53, pos + 1.97),
                        (px, 2.53, pos),
                    ],
                    ["26adff", "26adff", "cefaff", "ccfaff"],
                )
    for end in (-1, 1):
        z = end * 28.25
        beam((0, 3.65, z), (0, 1.85, z + end * 4), 3.78, 1.49, "183f70", "a3bade", "0f1832")
        beam((0, 1.97, z), (0, 0.88, z + end * 5), 3.81, 0.78, "fffadc", "e77a56")

    # The reactor is modeled about its own origin. A stationary emitter sits
    # inside a horizontal flywheel. The ship flies below its outer rim.
    def pt(r, a, y):
        return r * cos(a), y, r * sin(a)

    def segment(u, v, r, y, s, h, color):
        poly([pt(r, u, y), pt(r, v, y), pt(s, v, h), pt(s, u, h)], color)

    group("pedestal")
    for k in range(24):
        a, b = k * tau / 24, (k + 1) * tau / 24
        segment(a, b, 8, -40, 7, -23, ["0f407d", "22608a", "321a2c", "342344"])
        segment(a, b, 7, -24, 15, -20, "29204a")
        segment(a, b, 15, -20, 16, -19, "ff5724")
        segment(a, b, 16, -19, 18, -16, ["411b4d", "69354a", "f3753a", "f39f4b"])
        segment(a, b, 18, -16, 4, -15, "ffdc71")
        segment(a, b, 3.2, -15, 1.1, 0, "ffeb83")
        if k % 2 == 0:
            segment(a, b, 11, -26, 17, -18, "ed6027")
            segment(a, b, 17, -18, 21, -10, ["791631", "cb3029", "ff9d21", "ffcc60"])
    group("flywheel")
    for k in range(60):
        u, v = k * tau / 60, (k + 1) * tau / 60
        # Broken bands and light slits read at speed from below the ring.
        segment(u, v, 29, -2, 30, -0.5, "ff7731")
        segment(u, v, 30, -0.5, 30, 1.6, "682142")
        segment(u, v, 29, -2, 33, -2, "381d42")
        segment(u, v, 33, -2, 34, -1.9, "ffdf9d")
        if k % 5 == 0:
            continue
        a, b = u + 0.004, v - 0.004
        segment(a, b, 34, -1.9, 44, -1.8, ["8a4658", "5d3656", "1a1e43", "252749"])
        segment(a, b, 44, -1.8, 45, 0, "d24a30")
        segment(a, b, 45, 0, 45, 3, ["ffe2a3", "ff9b45", "d03e38", "613153"])
        segment(a, b, 45.1, 0.37, 45.1, 1.35, "fff0af")
        if k % 5 in (1, 4):
            segment(a, b, 35, -2, 46, -3, "0b2245")
            segment(a, b, 46, -3, 46, 1.4, "355180")
            segment(a + 0.022, b - 0.022, 38, -2.68, 44, -3.12, "41e5ff")
        if k % 5 == 2:
            segment(a, b, 19, 0, 11, 24, ["ffbd52", "ff5d24", "7e2254", "9a314e"])
            segment(a, b, 20, 0, 14, 24, "4a2649")
            segment(a, b, 11, 24, 14, 24, "ffe5ae")
            segment(a + 0.018, b - 0.018, 19.78, 2, 14.6, 22, "fff38e")
    group("burner")
    for k in range(32):
        u, v = k * tau / 32, (k + 1) * tau / 32
        for r, y, s, h, col in (
            (14, 20, 14, 23, "8d3651"),
            (14, 20, 10, 19, "ff9638"),
            (10, 19, 9.5, 19, "fff4c5"),
            (4.6, 17, 2, 5, "ffb811"),
            (1.1, 20, 1.1, 160, "fff4bc"),
        ):
            segment(u, v, r, y, s, h, col)
        if k % 4 == 1:
            segment(u, v, 13, 22, 10, 36, "d8bec0")

    group("plasma")
    for i in range(36):
        a, b = i * tau / 36, (i + 1) * tau / 36

        def disk(t, r):
            return (cos(t) * r, sin(t) * r, 0)

        def uv(t):
            return (0.25 + 0.246 * cos(t), 0.5 + 0.49 * sin(t))

        poly([(0, 0, 0), disk(a, 17), disk(b, 17)], "ffffff", [(0.25, 0.5), uv(a), uv(b)])
    group("sunburst")
    for w, h, c in ((54, 51, "ff3a0dc3"), (104, 2, "ff9b37c2"), (26, 26, "ffc13ac3")):
        poly(
            [(-w, h, 0), (w, h, 0), (w, -h, 0), (-w, -h, 0)],
            c,
            [(0.504, 0.99), (0.996, 0.99), (0.996, 0.01), (0.504, 0.01)],
        )
