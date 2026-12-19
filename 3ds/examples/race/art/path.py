# SPDX-License-Identifier: GPL-3.0-only
"""Arc-length track authoring and samples shared with the runtime chase camera."""

from bisect import bisect_right
from math import cos, exp, hypot, pi, radians, sin, tanh
from pathlib import Path

LENGTH = 5120
SECTORS = LENGTH // 128
STEP = 4
FALLS = (1, 4, 8, 38)
FLOOD_IN, FLOOD_OUT = 1296, 1824
DIVE_IN, DIVE_OUT = 2970, 3684
SKYLIGHTS = (1344, 1440, 1584, 1680)
# Roof break center, side, racing lap. Each opening stays until the race resets.
BREACHES = (
    (1320, -1, 1),
    (1376, 1, 2),
    (1424, -1, 2),
    (1472, 1, 3),
    (1568, -1, 3),
    (1616, 1, 1),
    (1640, -1, 2),
    (1712, -1, 3),
    (1736, 1, 2),
)
# One boost pad per 128 m sector, grouped by quarter lap.
LANES = (
    (0, -1, 1, 0, 1, 0, -1, 1, 0, -1),
    (-1, 1, 0, 1, -1, 1, 0, -1, 0, 1),
    (-1, 0, 1, -1, 0, 1, 0, -1, 1, 0),
    (0, 1, -1, 0, 1, 1, 0, -1, 1, -1),
)
PADS = tuple(2.35 * lane for quarter in LANES for lane in quarter)
assert len(PADS) == SECTORS
CORE = (4610, 38, 38)
RAILS = ((4517, 34, 22), (4692, -48, 21), (4768, -36, 27))


def gate_radius(sector):
    return 18 if sector % 4 == 0 else 11 + sector % 6


# Interpolate the bearing rather than XYZ to preserve speed through bends.
# Opposite headings half a lap apart close the loop exactly.
BEARINGS = [
    (0, -2),
    (96, 24),
    (236, 88),
    (314, 106),
    (438, 62),
    (550, 99),
    (674, 122),
    (777, 99),
    (905, 94),
    (1030, 117),
    (1140, 165),
    (1236, 147),
    (1330, 119),
    (1448, 137),
    (1570, 181),
    (1700, 163),
    (1834, 192),
    (1950, 249),
    (2128, 276),
    (2268, 236),
    (2388, 160),
    (2474, 144),
]


def bearing(i):
    turn, k = divmod(i, len(BEARINGS))
    distance, angle = BEARINGS[k]
    return distance + turn * (LENGTH // 2), angle + turn * 180


def heading(s):
    turn, d = divmod(s, LENGTH // 2)
    i = bisect_right(BEARINGS, (d, 360)) - 1
    (a, b), (x, y), (u, v), (c, e) = (bearing(j) for j in range(i - 1, i + 3))
    k = (d - x) / (u - x)
    start = (v - b) * (u - x) / (u - a)
    end = (e - y) * (u - x) / (c - x)
    bend = (v - y) * (3 - 2 * k) * k * k + (start * (1 - k) - end * k) * k * (1 - k)
    return radians(y + bend + 180 * turn)


def hill(s, center, width):
    return exp(-((((s - center + LENGTH / 2) % LENGTH - LENGTH / 2) / width) ** 2))


def height(s):
    return (
        0.85
        + 0.36 * sin(40 * pi * s / LENGTH)
        + 19 * hill(s, 343, 114)
        + 9 * hill(s, 655, 83)
        + 52 * hill(s, 928, 157)
        + 12 * hill(s, 1230, 89)
        + 4 * hill(s, 1474, 44)
        + 8 * hill(s, 1663, 60)
        + 30 * hill(s, 1970, 120)
        + 4 * hill(s, 2225, 72)
        + 12 * hill(s, 2487, 112)
        + 21 * hill(s, 2826, 122)
        + 10 * hill(s, 3290, 95)
        + 26 * hill(s, 3848, 124)
        + 1.3 * hill(s, 4140, 108)
        + 11 * hill(s, 4465, 84)
        + 14 * hill(s, 4733, 98)
        + 20 * hill(s, 4967, 89)
    )


def bank(s):
    bend = heading(s + 14) - heading(s - 14)
    # Ease the banking onto the grid and the flat flood channel.
    tilt = -0.38 * tanh(4.4 * bend) + 0.045 * sin(s * 16 * pi / LENGTH)
    ramp = min(max(0, FLOOD_IN - s, s - FLOOD_OUT), max(0, 3910 - s, s - 4370)) / 69
    return tilt * (1 - hill(s, 8, 44)) * (0.12 + 0.88 * min(1, ramp) ** 2)


ax, az = 0, 0
knots = []
for n in range(0, LENGTH, STEP):
    a = heading(n)
    # Preserve the banking with enough clearance for the highest wave.
    slope = bank(n)
    y = max(height(n), 0.52 + 6.35 * abs(slope))
    # The course crosses sea level twice. Leave the regular bank clearance
    # intact everywhere else, including the shallow flood in the ice cavern.
    y -= 24 * (tanh((n - 3060) / 90) - tanh((n - 3585) / 97))
    knots.append((ax - 439, y, az + 488, sin(a), cos(a), slope))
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
        print(f"enum {{ DIVE_IN={DIVE_IN}, DIVE_OUT={DIVE_OUT} }};", file=f)
        print(f"enum {{ FLOOD_IN={FLOOD_IN}, FLOOD_OUT={FLOOD_OUT} }};", file=f)
        print(
            "static const int vents[] = {" + ",".join(str(x + 8) for x in SKYLIGHTS) + "};", file=f
        )
        print(f"#define BREAK_COUNT {len(BREACHES)}", file=f)
        print(
            "static const struct Breach {int along, side, lap;} breaches[BREAK_COUNT] = {", file=f
        )
        for row in BREACHES:
            print("    {%d,%d,%d}," % row, file=f)
        print("};", file=f)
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
        print(
            "static const float pad_lane[COURSE / 128]={" + ",".join(str(x) for x in PADS) + "};",
            file=f,
        )
        print("static const Track path[COURSE/STEP] = {", file=f)
        for k in knots:
            print("    {" + ", ".join(f"{a:.7f}f" for a in k) + "},", file=f)
        print("};", file=f)


def validate():
    # Check the vertex quantizer range and nonadjacent sections of the loop.
    for i, (x, y, z, *_) in enumerate(knots):
        assert max(abs(x), abs(z)) < 900
        assert all(
            hypot(x - knots[j % len(knots)][0], z - knots[j % len(knots)][2]) > 68
            for j in range(i + 24, i + len(knots) - 24, 4)
        )
