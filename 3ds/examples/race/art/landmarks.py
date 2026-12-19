# SPDX-License-Identifier: GPL-3.0-only
"""The light well below the cliffs and the counter-rotating orbital accelerator."""

from math import cos, sin, tau

from path import track


def gallery(group, poly):
    group("gallery")

    # A bright, slit roof over a nearly black core, with the light grazing
    # alternate sides of the polished guard rail as the segment banks.
    def point(z, side, x, y):
        return track(z, x * side, y)

    def panel(s, t, e, a, b, c):
        poly([point(s, e, *a), point(s, e, *b), point(t, e, *b), point(t, e, *a)], c)

    for s in range(292, 524, 8):
        slot = (s - 292) // 8
        t = s + 8
        for e in (-1, 1):
            base = "071023"
            warm = (e == 1) != (slot >= 15)
            core = "ffb768" if warm else "65faff"
            glow = "e3582e" if warm else "138aca"
            dark = "421b36" if warm else "092953"
            # Side walls and lower emitters.
            for a, b, c in [
                ((6.18, -0.6), (7.4, 1.32), [base, dark, dark, base]),
                ((7.38, 1.32), (7.5, 1.52), core),
                ((7.5, 1.52), (7.8, 2.04), [glow, dark, dark, glow]),
                ((7.8, 2.04), (8.46, 5.2), [dark, base, base, dark]),
                ((8.46, 5.2), (7.2, 7.8), "131c34"),
                ((7.2, 7.8), (3.1, 10.3), ["1d3453", "080f24", "080f24", "1d3453"]),
                ((3.1, 10.3), (0.2, 10.4), ["172248", "090e24", "090e24", "172248"]),
                ((3.0, 10.29), (0.0, 10.37), "161f35"),
            ]:
                panel(s, t, e, a, b, c)
            # The dark ribs frame a deep blue light well. Leave a bright,
            # offset skylight between the last two ribs of each bay.
            for a, b, c in [
                ((6.28, 0), (7.2, 2.36), "192c44"),
                ((7.2, 2.36), (7.9, 5.2), "25354f"),
                ((7.9, 5.2), (6.64, 7.48), "2c4862"),
                ((6.64, 7.48), (3.0, 9.76), "334761"),
                ((3, 9.76), (0, 9.82), "171f34"),
            ]:
                panel(s, s + 0.85, e, a, b, c)
                poly(
                    [
                        point(s, e, *a),
                        point(s, e, *b),
                        point(s, e, b[0] * 1.08, b[1] + 0.64),
                        point(s, e, a[0] * 1.08, a[1] + 0.64),
                    ],
                    "0a142b",
                )
            panel(s + 1, s + 7.75, e, (7.35, 2.15), (7.48, 2.55), [core, glow, dark, glow])
            panel(s + 1, s + 7.5, e, (6.88, 7.60), (6.71, 7.72), core)
            panel(s + 1, s + 6, e, (7.84, 4.11), (7.91, 4.26), glow)
            if slot % 3 == 1 or slot > 25:
                panel(
                    s + 1, s + 6.6, e, (6.87, 7.98), (0.1, 9.95), [glow, "edffff", "a9faff", dark]
                )
            else:
                panel(s + 1, s + 7.8, e, (3.27, 9.68), (3.51, 9.54), glow)
            # Raised directional marks on the outside of the turn.
            if (slot < 9) == (e == 1) or slot >= 19:
                for j in range(2):
                    z = s + 2 + j * 2.2
                    poly(
                        [
                            point(z, e, 7.55, 2.95),
                            point(z + 0.65, e, 7.55, 2.95),
                            point(z + 1.63, e, 7.64, 3.79),
                            point(z + 0.98, e, 7.64, 3.79),
                        ],
                        "ffefbd",
                    )
                    poly(
                        [
                            point(z + 0.98, e, 7.64, 3.79),
                            point(z + 1.63, e, 7.64, 3.79),
                            point(z + 0.65, e, 7.76, 4.65),
                            point(z, e, 7.76, 4.65),
                        ],
                        core,
                    )

    group("gallery_mirror")
    for s in range(292, 524, 8):
        for e in (-1, 1):
            cold = (e < 0) != (s >= 412)
            panel(s, s + 8, e, (7, 0.1), (8, 6), "14203d")
            panel(s, s + 8, e, (8, 6), (0, 10.4), "0a1529")
            panel(s, s + 7, e, (6.8, 1.6), (7.2, 2.28), "61feff" if cold else "ff833d")
            if (s - 292) // 8 % 3 == 1:
                panel(s + 1, s + 6.6, e, (6, 7.32), (0, 9.7), "bffcff")


def halo(group, poly):
    group("halo")

    def node(r, a, z):
        return (r * cos(a), r * sin(a), z)

    def arc(r, s, u, v, z, color):
        poly([node(r, u, z), node(r, v, z), node(s, v, z), node(s, u, z)], color)

    def barrel(r, u, v, z, w, color):
        poly([node(r, u, z), node(r, v, z), node(r, v, w), node(r, u, w)], color)

    for k in range(32):
        u = k * tau / 32
        v = (k + 1) * tau / 32
        arc(11.8, 12.34, u, v, -0.2, "ffeec5")
        arc(12.34, 13.6, u, v, 0, "203047")
        barrel(11.82, u, v, -0.20, 2.4, ["e44611", "ffab53", "422f4d", "3b2642"])
        barrel(11.77, u, v, 0.32, 0.7, "fffbd5")
        if k % 4 == 0:
            continue
        arc(12.58, 15.94, u + 0.008, v - 0.008, -0.33, ["446c88", "517c92", "accbd3", "e2d5b3"])
        arc(13.3, 14.1, u + 0.013, v - 0.013, -0.50, "111e3c")
        arc(14.57, 15.2, u + 0.038, v - 0.038, -0.52, "fd551b")
        barrel(15.94, u + 0.008, v - 0.008, -0.33, 2.7, "6496a6")
        if k % 4 == 2:
            arc(12.06, 19.5, u, v, -0.68, ["ed4410", "ff7827", "ffb923", "ff6f16"])
            arc(16.9, 18.8, u + 0.04, v - 0.04, -0.74, "213752")
            arc(13.2, 16.2, u + 0.02, u + 0.052, -0.74, "fff7c7")
            barrel(19.5, u, v, -0.68, 2.8, "d74011")
    group("halo_outer")
    for k in range(48):
        u, v = k * tau / 48, (k + 1) * tau / 48
        arc(21, 21.38, u, v, 0, "40fefe")
        barrel(21.4, u, v, -0.14, 2.2, "205881")
        arc(21.4, 22.4, u, v, -0.15, "151d3a")
        if k % 6 not in (0, 5):
            arc(22.5, 25.1, u + 0.008, v - 0.008, -0.28, ["385675", "91d4ed", "effaff", "abe9ea"])
            arc(24.8, 25.44, u, v, -0.44, "f8fff0")
        if k % 6 == 3:
            arc(20.2, 26.5, u - 0.02, v + 0.02, -0.7, "203954")
            arc(21.6, 25.1, u, v, -0.92, "6bffff")
