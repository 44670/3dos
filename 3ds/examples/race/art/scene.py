# SPDX-License-Identifier: GPL-3.0-only
"""Offline mesh authoring. World +Z follows the racing line, X is starboard."""

import struct
import sys
import zlib
from array import array
from collections import OrderedDict
from math import sqrt
from pathlib import Path

from course import world
from harbor import harbor
from landmarks import gallery, halo
from leviathan import glassback
from path import SECTORS, path_header, validate
from rift import fault, lantern
from sight import spans
from sky_ray import generate_ray
from vehicle import finish_panel, generate

groups = {}


def group(name):
    global points, ix, material
    material = name
    groups[name] = (OrderedDict(), [])
    points, ix = groups[name]


def color(c):
    if isinstance(c, str):
        return tuple(bytes.fromhex(c)) + (255,) * (len(c) == 6)
    return c


def tint(c, g):
    r, green, b, alpha = color(c)
    return tuple(max(0, min(255, round(i * g))) for i in (r, green, b)) + (alpha,)


def mix(a, b, t):
    t = max(0, min(1, t))
    return tuple(round(x + (y - x) * t) for x, y in zip(color(a), color(b)))


def vertex(p, c, uv=(0, 0)):
    xyzw = (*[round(x * 32) for x in p], 32)
    v = struct.pack("<4h4B2h", *xyzw, *color(c), *[round(q * 4096) for q in uv])
    return points.setdefault(v, len(points))


def poly(verts, cs, uv=None):
    if not isinstance(cs, list):
        cs = [cs] * len(verts)
    if material == "hero":
        cs, uv = finish_panel(verts, [color(c) for c in cs])
    if uv is None:
        uv = [(0, 0)] * len(verts)
    idx = [vertex(p, c, t) for p, c, t in zip(verts, cs, uv)]
    for i in range(len(idx) - 2):
        ix.extend((idx[0], idx[i + 1], idx[i + 2]))


def beam(p, q, w, h, top, side=None, base=None):
    x, y, z = p
    X, Y, Z = q
    if side is None:
        side = tint(top, 0.66)
    if base is None:
        base = tint(top, 0.39)
    r = sqrt((X - x) ** 2 + (Z - z) ** 2)
    wx, wz = (w * 0.5 * (Z - z) / r, w * 0.5 * (x - X) / r) if r > 0.0001 else (w * 0.5, 0)

    def section(x, y, z):
        return [
            (x + wx, y, z + wz),
            (x - wx, y, z - wz),
            (x - wx, y - h, z - wz),
            (x + wx, y - h, z + wz),
        ]

    s = section(*p)
    t = section(*q)
    for i, c in enumerate((top, side, base, side)):
        j = (i + 1) & 3
        poly([s[i], s[j], t[j], t[i]], c)
    poly(s, side)
    poly(t, side)


def box(x, y, z, w, h, d, c, front=None, side=None):
    a, b = x - w / 2, x + w / 2
    u, v = z - d / 2, z + d / 2
    f = y + h
    front = front or tint(c, 0.67)
    side = side or tint(c, 0.47)
    L = [(a, y, u), (a, f, u), (b, f, u), (b, y, u)]
    R = [(a, y, v), (a, f, v), (b, f, v), (b, y, v)]
    for i, g in enumerate((side, c, side, tint(c, 0.21))):
        j = (i + 1) & 3
        poly([L[i], L[j], R[j], R[i]], g)
    poly(L, front)
    poly(R, side)


def save():
    data = bytearray()
    macros = ["// SPDX-License-Identifier: GPL-3.0-only"]
    for name, (vertices, indices) in groups.items():
        assert len(vertices) < 65536 and len(indices) % 3 == 0
        data += bytes((-len(data)) % 32)
        pos = len(data)
        data += b"".join(vertices.keys())
        data += bytes((-len(data)) % 32)
        start = len(data)
        data += struct.pack("<%dH" % len(indices), *indices)
        symbol = name.upper()
        macros.append(f"#define {symbol}_VERTICES {len(vertices)}")
        macros.append(f"#define {symbol}_INDICES {len(indices)}")
        macros.append(
            f"#define {symbol} ((Mesh){{(const Vertex *)(data+{pos}),(const u16 *)(data+{start}),{len(indices)}}})"
        )
    spans(groups, data, macros)
    macros.append(f"_Alignas(32) static u8 data[{len(data)}];")
    for n in ("coast", "proxy"):
        macros.append(
            f"static const Mesh {n}[{SECTORS}] = {{"
            + ",".join(n.upper() + str(i) for i in range(SECTORS))
            + "};"
        )
    Path("build/meshes.h").write_text("\n".join(macros) + "\n")
    # Vertices are eight 16-bit lanes. Delta coding each lane also works
    # across index blocks without separate headers or a lossy quantizer.
    words = array("H", data)
    if sys.byteorder != "little":
        words.byteswap()
    for i in range(len(words) - 1, 7, -1):
        words[i] = (words[i] - words[i - 8]) & 65535
    if sys.byteorder != "little":
        words.byteswap()
    Path("build/world.z").write_bytes(zlib.compress(words, 9))


if __name__ == "__main__":
    validate()
    path_header()
    world(group, poly, beam, tint, mix, color, box)
    gallery(group, poly)
    halo(group, poly)
    fault(group, poly, mix, tint)
    lantern(group, poly)
    generate_ray(group, poly, mix)
    glassback(group, poly, mix)
    harbor(group, poly, box, beam)
    # The far ocean also samples the shared reflection. Its glancing
    # angle makes it more reflective than the displacing foreground grid.
    group("horizon")
    for x in range(-7, 7):
        for a, b in ((42, 64), (64, 96), (96, 174), (174, 292), (292, 490)):

            def far(i, z):
                return i * z / 4, -0.8, z

            def sea(z):
                return mix("08476450", "062757c2", (z - 27) / 119)

            poly(
                [far(x, a), far(x + 1, a), far(x + 1, b), far(x, b)],
                [sea(a), sea(a), sea(b), sea(b)],
            )
    generate(group, poly, tint, mix)
    save()
