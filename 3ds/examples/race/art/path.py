# SPDX-License-Identifier: GPL-3.0-only
"""Arc-length track authoring and samples shared with the runtime chase camera."""

from math import cos, exp, hypot, pi, sin
from pathlib import Path

LENGTH = 2048
STEP = 4
FALLS = (1, 4, 9, 13)
PADS = (0, -2.35, 2.35, 0, 2.35, 0, -2.35, 2.35)
RAILS = ((1293, 34, 22), (1518, -48, 21), (1595, -36, 24))
CORE = (1446, 36, 37)


def gate_radius(sector):
    return 18 if sector % 4 == 0 else 11 + sector % 6


def heading(s):
    a = (s - 8) * 2 * pi / LENGTH
    return a + 0.51 * sin(2 * a) + 0.23 * (1 - cos(4 * a)) - 0.115 * (1 - cos(6 * a))


def hill(s, center, width):
    return exp(-((((s - center + LENGTH / 2) % LENGTH - LENGTH / 2) / width) ** 2))


def height(s):
    return (
        0.85
        + 0.36 * sin(24 * pi * s / LENGTH)
        + 19 * hill(s, 343, 114)
        + 9 * hill(s, 655, 83)
        + 46 * hill(s, 928, 162)
        + 14 * hill(s, 1518, 102)
        + 27 * hill(s, 1743, 121)
    )


def bank(s):
    return -0.11 * sin(s * 4 * pi / LENGTH) + 0.14 * sin(s * 12 * pi / LENGTH)


ax, az = 0, 0
knots = []
for n in range(0, LENGTH, STEP):
    a = heading(n)
    # Preserve the banking with enough clearance for the highest wave.
    knots.append((ax, max(height(n), 0.52 + 6.35 * abs(bank(n))), az, sin(a), cos(a), bank(n)))
    ax += STEP * sin(heading(n + STEP / 2))
    az += STEP * cos(heading(n + STEP / 2))
assert hypot(ax, az) < 0.01


def pose(s):
    k = (s % LENGTH) / STEP
    a, b = knots[int(k)], knots[(int(k) + 1) % len(knots)]
    return tuple(x + (y - x) * (k % 1) for x, y in zip(a, b))


def track(s, w=0, h=0):
    x, y, z, sin_a, cos_a, slope = pose(s)
    return (x + w * cos_a, y + h + slope * w, z - w * sin_a)


def path_header():
    with Path("build/path.h").open("w") as f:
        print("// SPDX-License-Identifier: GPL-3.0-only", file=f)
        print(f"#define COURSE {LENGTH}\n#define STEP {STEP}", file=f)
        print(f"#define FALL_COUNT {len(FALLS)}", file=f)
        print(
            f"enum {{ PORT_CENTER={CORE[0]}, PORT_SIDE={CORE[1]}, PORT_HEIGHT={CORE[2]} }};", file=f
        )
        print("static const struct { int d, dx, y; } rails[] = {", file=f)
        for rail in RAILS:
            print("    {%d,%d,%d}," % rail, file=f)
        print("};", file=f)
        print(
            "static const int falls[FALL_COUNT]={"
            + ",".join(str(128 * i + 55) for i in FALLS)
            + "};",
            file=f,
        )
        print(
            "static const int radius[FALL_COUNT]={"
            + ",".join(str(gate_radius(i)) for i in FALLS)
            + "};",
            file=f,
        )
        print("static const float pad_lane[8]={" + ",".join(str(x) for x in PADS) + "};", file=f)
        print("static const Track path[COURSE/STEP] = {", file=f)
        for k in knots:
            print("    {" + ", ".join(f"{a:.7f}f" for a in k) + "},", file=f)
        print("};", file=f)


def validate():
    # Check the vertex quantizer range and nonadjacent sections of the loop.
    for i, (x, y, z, *_) in enumerate(knots):
        assert max(abs(x), abs(z)) < 900
        assert all(
            hypot(x - knots[j % 512][0], z - knots[j % 512][2]) > 68
            for j in range(i + 24, i + 512 - 24, 4)
        )
