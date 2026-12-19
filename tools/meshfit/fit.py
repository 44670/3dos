# SPDX-License-Identifier: MIT OR GPL-3.0-only
"""Fit a triangle mesh with a small set of editable cross sections."""

import argparse
import itertools
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np


def read_obj(path):
    """Read positions and faces. Fan triangulation assumes convex polygons."""
    points, faces = [], []
    for number, line in enumerate(path.read_text(encoding="utf-8-sig").splitlines(), 1):
        fields = line.partition("#")[0].split()
        if not fields:
            continue
        if fields[0] == "v":
            if len(fields) < 4:
                raise ValueError(f"Missing coordinates on line {number}")
            points.append([float(x) for x in fields[1:4]])
        elif fields[0] == "f":
            raw = [int(x.split("/")[0]) for x in fields[1:]]
            if len(raw) < 3 or any(i == 0 or abs(i) > len(points) for i in raw):
                raise ValueError(f"Invalid face on line {number}")
            ids = [i - 1 if i > 0 else len(points) + i for i in raw]
            faces.extend((ids[0], a, b) for a, b in itertools.pairwise(ids[1:]))
    if not faces:
        raise ValueError("No faces in the input")
    return np.asarray(points), np.asarray(faces)


def read_model(path):
    if path.suffix.lower() == ".obj":
        return read_obj(path)
    if path.suffix.lower() not in {".glb", ".gltf", ".fbx"}:
        raise ValueError("Expected an OBJ, GLB, glTF or FBX file")
    blender = shutil.which("blender")
    if not blender:
        raise ValueError("Install Blender or export a triangulated OBJ")
    with tempfile.TemporaryDirectory() as tmp:
        dest = Path(tmp) / "mesh.obj"
        # Match the interpreter shipped with Blender, even inside a Python venv.
        env = os.environ.copy()
        env.pop("PYTHONHOME", None)
        env.pop("PYTHONPATH", None)
        env["PATH"] = str(Path(blender).parent) + os.pathsep + env["PATH"]
        subprocess.run(
            [
                blender,
                "--background",
                "--factory-startup",
                "--disable-autoexec",
                "--python-exit-code",
                "1",
                "--python",
                Path(__file__).with_name("extract.py"),
                "--",
                path.resolve(),
                dest,
            ],
            check=True,
            stdout=sys.stderr,
            env=env,
        )
        return read_obj(dest)


def profile(segments, mirror):
    """Measure the lower and upper envelopes of a plane intersection."""
    a, b = segments[:, 0], segments[:, 1]
    if mirror:
        # Split crossing segments at the symmetry plane before folding.
        cross = a[:, 0] * b[:, 0] < 0
        x, y = a[cross], b[cross]
        mid = x + (y - x) * (x[:, :1] / (x[:, :1] - y[:, :1]))
        mid[:, 0] = 0
        a = np.concatenate([a[~cross], x, y])
        b = np.concatenate([b[~cross], mid, mid])
        for v in (a, b):
            v[:, 0] = abs(2 * v[:, 0])
    start = min(a[:, 0].min(), b[:, 0].min())
    stop = max(a[:, 0].max(), b[:, 0].max())
    u = np.linspace(start, stop, 65)
    du = b[:, 0] - a[:, 0]
    t = (u[None, :] - a[:, :1]) / np.where(du == 0, 1, du)[:, None]
    valid = (t >= -1e-8) & (t <= 1 + 1e-8) & (du != 0)[:, None]
    heights = a[:, 1:2] + t * (b[:, 1:2] - a[:, 1:2])
    low = np.min(heights, where=valid, axis=0, initial=np.inf)
    high = np.max(heights, where=valid, axis=0, initial=-np.inf)
    if not np.isfinite(low).any():
        raise ValueError("Empty cross section. Choose a different axis.")
    # A loft spans internal gaps. Fit separate pieces to preserve through holes.
    for edge in (low, high):
        ok = np.flatnonzero(np.isfinite(edge))
        edge[:] = np.interp(np.arange(len(u)), ok, edge[ok])
    return np.column_stack((u, low, high))


def knots(curve, count):
    """Give a wide bend more weight than a narrow spike of the same height."""
    curve = curve.reshape(len(curve), -1)
    chosen = [0, len(curve) - 1]
    while len(chosen) < count:
        errors = []
        for i, j in itertools.pairwise(chosen):
            t = np.arange(1, j - i)[:, None] / (j - i)
            residual = curve[i + 1 : j] - curve[i] - t * (curve[j] - curve[i])
            if len(residual):
                sq = residual**2
                score = sq.mean(axis=1) + 0.04 * sq.max(axis=1)
                distance = np.arange(1, j - i)
                score *= np.minimum(distance, distance[::-1])
                k = int(score.argmax())
                errors.append((float(score[k]), i + k + 1))
        score, index = max(errors)
        if score < 1e-9:
            break
        chosen.append(index)
        chosen.sort()
    return np.asarray(chosen)


def fit(mesh, axes="xyz", mirror=False, sections=16, samples=7):
    if sorted(axes) != list("xyz"):
        raise ValueError("Axes must be a permutation of xyz")
    if not 2 <= sections <= 128 or not 2 <= samples <= 64:
        raise ValueError("Use 2..128 sections and 2..64 samples")
    order = ["xyz".index(axis) for axis in axes]
    points, faces = mesh
    tris = points[faces][:, :, order]
    lo = tris.min(axis=(0, 1))
    hi = tris.max(axis=(0, 1))
    if not np.isfinite(tris).all() or np.any(hi <= lo):
        raise ValueError("Expected a finite mesh with nonzero extent on every axis")
    tris = (tris - lo) / (hi - lo)
    if mirror:
        tris[:, :, 1] -= 0.5
    mins, maxs = tris[:, :, 0].min(axis=1), tris[:, :, 0].max(axis=1)
    rows = []
    for k in range(256):
        # A half-open edge rule keeps vertices on the plane from counting twice.
        t = max(0.00001, min(0.99999, k / 255))
        part = tris[(mins <= t) & (maxs > t)]
        if not len(part):
            continue
        a, b = part.reshape(-1, 3), np.roll(part, 1, axis=1).reshape(-1, 3)
        keep = (a[:, 0] <= t) != (b[:, 0] <= t)
        a, b = a[keep], b[keep]
        intersections = a[:, 1:] + (b[:, 1:] - a[:, 1:]) * (
            (t - a[:, :1]) / (b[:, :1] - a[:, :1])
        )
        rows.append(profile(intersections.reshape(-1, 2, 2), mirror))
    if len(rows) != 256:
        raise ValueError(
            "Disconnected sections. Fit each part separately or change axes."
        )
    grid = np.stack(rows)
    # Score in object units. A sharp tip can be significant in just one view.
    weights = (hi - lo)[[1, 2, 2]]
    if mirror:
        weights[0] *= 0.5
    longitudinal = knots(grid * weights / weights.max(), sections)
    lateral = knots(
        (grid[longitudinal] * weights / weights.max()).swapaxes(0, 1), samples
    )
    selected = grid[longitudinal][:, lateral]
    encoded = np.rint(np.clip(selected, 0, 1) * 255).astype(int)
    return {
        "axes": axes,
        "mirror": mirror,
        "low": lo.tolist(),
        "high": hi.tolist(),
        "rows": [
            [int(i), *row.flatten().tolist()] for i, row in zip(longitudinal, encoded)
        ],
    }


def validate(recipe):
    if (
        not isinstance(recipe["axes"], str)
        or sorted(recipe["axes"]) != list("xyz")
        or not isinstance(recipe["mirror"], bool)
    ):
        raise ValueError("Invalid axes or mirror flag")
    lo, hi = np.asarray(recipe["low"], float), np.asarray(recipe["high"], float)
    if (
        lo.shape != (3,)
        or hi.shape != (3,)
        or not np.isfinite([lo, hi]).all()
        or np.max(np.abs([lo, hi])) > np.finfo(np.float32).max / 2
        or not (hi > lo).all()
        or not (hi.astype(np.float32) > lo.astype(np.float32)).all()
    ):
        raise ValueError("Invalid model bounds")
    rows = np.asarray(recipe["rows"])
    if (
        rows.ndim != 2
        or not 2 <= len(rows) <= 128
        or not 7 <= rows.shape[1] <= 193
        or (rows.shape[1] - 1) % 3
        or not np.issubdtype(rows.dtype, np.integer)
        or rows.min() < 0
        or rows.max() > 255
    ):
        raise ValueError("Expected a table of byte-sized sections")
    rows = rows.astype(int)
    if (
        np.any(np.diff(rows[:, 0]) <= 0)
        or np.any(np.diff(rows[:, 1::3], axis=1) < 0)
        or np.any(rows[:, 2::3] > rows[:, 3::3])
    ):
        raise ValueError("Sections, widths and heights must be ordered")
    return rows


def expand(recipe):
    rows = validate(recipe)
    n = (rows.shape[1] - 1) // 3
    order = ["xyz".index(c) for c in recipe["axes"]]
    reverse = order not in ([0, 1, 2], [1, 2, 0], [2, 0, 1])
    points, faces = [], []
    for half in range(1 + recipe["mirror"]):

        def quad(a, b, c, d, flip=False, half=half):
            if reverse ^ bool(half) ^ flip:
                b, d = d, b
            faces.extend([(a, b, c), (a, c, d)])

        for j, row in enumerate(rows):
            base = len(points)
            for u, low, high in row[1:].reshape(n, 3):
                width = (255 + (-u if half else u)) / 2 if recipe["mirror"] else u
                for z in (low, high):
                    points.append([row[0], width, z])
            for k in range(n - 1):
                i = base + 2 * k
                if j in (0, len(rows) - 1):
                    quad(i, i + 2, i + 3, i + 1, j == 0)
                if j:
                    p = i - 2 * n
                    quad(p, p + 2, i + 2, i)
                    quad(p + 3, p + 1, i + 1, i + 3)
            if j:
                p = base - 2 * n
                if not recipe["mirror"] or rows[j - 1, 1] or row[1]:
                    quad(p + 1, p, base, base + 1)
                i = base + 2 * n - 2
                quad(base - 2, base - 1, i + 1, i)
    lo, hi = np.asarray(recipe["low"], float), np.asarray(recipe["high"], float)
    codes = (np.asarray(points) * 2).astype(np.int32)
    v = (lo + codes / 510 * (hi - lo))[:, np.argsort(order)]
    f = np.asarray(faces)
    a, b, c = codes[f].transpose(1, 0, 2)
    f = f[np.any(np.cross(b - a, c - a) != 0, axis=1)]
    return v, f


def silhouettes(source, reduced, resolution=192):
    """Compare orthographic masks at a shared scale in four directions."""
    from PIL import Image, ImageDraw

    result = {}
    for name, view in [
        ("top", [[1, 0, 0], [0, 1, 0]]),
        ("side", [[1, 0, 0], [0, 0, 1]]),
        ("end", [[0, 1, 0], [0, 0, 1]]),
        ("chase", [[0, 1, 0], [-0.342, 0, 0.93969]]),
    ]:
        masks = []
        meshes = [(p @ np.asarray(view).T, f) for p, f in (source, reduced)]
        used = np.vstack([p[f.ravel()] for p, f in meshes])
        low = used.min(axis=0)
        extent = (used.max(axis=0) - low).max()
        if not np.isfinite(extent) or extent <= 0:
            raise ValueError("Invalid silhouette bounds")
        for projected, faces in meshes:
            pixel = np.rint((projected - low) * ((resolution - 3) / extent) + 1).astype(
                int
            )
            img = Image.new("1", (resolution, resolution))
            draw = ImageDraw.Draw(img)
            for tri in pixel[faces].reshape(-1, 6).tolist():
                draw.polygon(tri, fill=1)
            masks.append(np.asarray(img))
        a, b = masks
        result[name] = round(float((a & b).sum() / (a | b).sum()), 4)
    return result


def write_header(path, recipe, symbol):
    rows = validate(recipe)
    axes = ["xyz".index(c) for c in recipe["axes"]]

    def row(data):
        return "{" + ", ".join(map(str, data)) + "}"

    def bounds(key):
        return row(f"{float(x):.9e}f" for x in recipe[key])

    with path.open("w", encoding="utf8") as out:
        print('#pragma once\n#include "meshfit.h"\n', file=out)
        print(f"static const uint8_t {symbol}_rows[] = {{", file=out)
        for r in rows:
            print("    " + ", ".join(map(str, r)) + ",", file=out)
        print("};", file=out)
        print(f"static const meshfit_shape {symbol} = {{", file=out)
        print(f"    {symbol}_rows, {bounds('low')}, {bounds('high')},", file=out)
        print(
            f"    {row(axes)}, {len(rows)}, {(rows.shape[1] - 1) // 3}, {int(recipe['mirror'])}",
            file=out,
        )
        print("};", file=out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "input", type=Path, help="OBJ, GLB, glTF, FBX or an edited JSON recipe"
    )
    parser.add_argument(
        "-o", "--output", type=Path, required=True, help="Output prefix"
    )
    parser.add_argument(
        "--axes", default="xyz", help="Order of length, width and height"
    )
    parser.add_argument(
        "--mirror", action="store_true", help="Fold across the width midpoint"
    )
    parser.add_argument("--sections", type=int, default=16)
    parser.add_argument("--samples", type=int, default=7)
    parser.add_argument("--name", help="C symbol, defaults to the output prefix name")
    parser.add_argument(
        "--compare", type=Path, help="Optional reference mesh for an edited JSON recipe"
    )
    args = parser.parse_args()
    root = args.output
    name = args.name or re.sub("[^a-zA-Z0-9_]", "_", root.name)
    if not re.fullmatch("[A-Za-z_][A-Za-z0-9_]*", name):
        parser.error("Use --name with a valid C identifier")
    is_recipe = args.input.suffix.lower() == ".json"
    out = [Path(f"{root}.{suffix}") for suffix in ("h", "obj", "json")]
    if any(
        p.resolve() == q.resolve() for p in out for q in (args.input, args.compare) if q
    ):
        parser.error("Choose an output prefix distinct from the input")
    try:
        if is_recipe:
            recipe = json.loads(args.input.read_text())
            mesh = read_model(args.compare) if args.compare else None
        else:
            if args.compare:
                parser.error("--compare requires a JSON input")
            mesh = read_model(args.input)
            recipe = fit(mesh, args.axes, args.mirror, args.sections, args.samples)
        v, f = expand(recipe)
        if not len(f):
            parser.error("Empty result. Increase the sample count or change axes.")
        stats = {
            "parameter_bytes": int(validate(recipe).size),
            "vertices": len(v),
            "triangles": len(f),
        }
        if mesh is not None:
            order = ["xyz".index(c) for c in recipe["axes"]]
            stats["input_triangles"] = len(mesh[1])
            stats["silhouette_iou"] = silhouettes(
                (mesh[0][:, order], mesh[1]), (v[:, order], f)
            )
        root.parent.mkdir(parents=True, exist_ok=True)
        write_header(out[0], recipe, name)
        with out[1].open("w", encoding="utf8") as dest:
            for p in v:
                print("v", *p, file=dest)
            for face in f:
                print("f", *(face + 1), file=dest)
        out[2].write_text(json.dumps(recipe, indent=2) + "\n", encoding="utf8")
        print(json.dumps(stats, sort_keys=True))
    except (
        OSError,
        ValueError,
        KeyError,
        TypeError,
        subprocess.CalledProcessError,
    ) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
