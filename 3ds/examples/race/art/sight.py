# SPDX-License-Identifier: GPL-3.0-only
"""Build conservative index spans for both eyes along the racing line."""

from math import cos, sin, tau
from struct import pack, unpack_from

from path import CORE, LENGTH, SECTORS, pose


def spans(groups, data, macros):
    # Each range names a contiguous run of indices in the original mesh.
    # Keeping runs in draw order also preserves depth ties on the PICA.
    streams = {}
    for name, (vertices, indices) in groups.items():
        if name.startswith("coast") or name in ("gallery", "harbor", "rift"):
            points = [unpack_from("<hxxh", v) for v in vertices]
            streams[name] = ([(x / 32, z / 32) for x, z in points], indices)
    data += bytes(-len(data) % 32)
    macros.append(f"#define VISTA_SPANS ((const u16 *)(data+{len(data)}))")
    needed = 0

    def append(runs):
        nonlocal needed
        data.extend(pack("<H", len(runs)))
        for start, count in runs:
            data.extend(pack("<HH", start, count))
        needed += (sum(n for _, n in runs) + 15) & ~15

    def at(name, horizon=9999):
        if not name:
            append([])
            return
        points, indices = streams[name]
        outside = []
        # Cover the widest boosted lens, turn, roll and stereo shift.
        # Allow a half-tile plus camera setback and the full lane width.
        for x, z in points:
            dx, dz = x - ox, z - oz
            forward = dx * s + dz * c
            edge = 2.06 * (forward + 19) + 8
            side = dx * c - dz * s
            outside.append(int(side < -edge) | int(side > edge) * 2 | int(forward > horizon) * 4)
        first = None
        runs = []
        for j in range(0, len(indices), 3):
            hidden = outside[indices[j]] & outside[indices[j + 1]] & outside[indices[j + 2]]
            if not hidden and first is None:
                first = j
            elif hidden and first is not None:
                runs.append((first, j - first))
                first = None
        if first is not None:
            runs.append((first, len(indices) - first))
        append(runs)

    for distance in range(8, LENGTH, 16):
        ox, _, oz, *_ = pose(distance)
        s, c = pose(distance + 6)[3:5]
        zone = (distance - 32) // 128
        for j in range(3):
            at(f"coast{(zone + j) % SECTORS}", 134 if 2930 < distance < 3690 else 9999)
        at("rift" if 824 <= distance <= 1928 else None, 315 if 1240 < distance < 1344 else 218)
        at("gallery" if 56 <= distance <= 552 else None)
        at("harbor" if -498 <= distance - CORE[0] <= 310 else None)

    # Quantize wave visibility by viewing direction and the quadrant of
    # the 64 m lattice. The margin covers a cell plus either camera offset.
    headings = 16
    cells = 48
    macros.append(f"enum {{ SEA_HEADINGS={headings}, SEA_CELLS={cells} }};")
    for i in range(headings):
        s, c = sin(i * tau / headings), cos(i * tau / headings)
        for ox, oz in [(-16, -16), (16, -16), (-16, 16), (16, 16)]:
            runs = []
            for row in range(cells):
                z = 4 * (row - cells // 2) + 2 - oz
                end = 0
                for column in range(cells):
                    x = 4 * (column - cells // 2) + 2 - ox
                    if abs(x * c - z * s) <= 2.19 * (x * s + z * c) + 64:
                        end = column + 1
                # Preserve the first column of each surviving row. Trimming
                # the left edge changed low RGB565 bits on the console.
                if end:
                    runs.append((row * cells * 6, end * 6))
            append(runs)
    macros.append(f"#define VISTA_INDICES {needed}")
