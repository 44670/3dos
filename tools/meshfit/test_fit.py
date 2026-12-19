# SPDX-License-Identifier: MIT OR GPL-3.0-only
"""Exercise the offline fitter and the standalone C decoder on synthetic geometry."""

import itertools
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import fit
import numpy as np

HERE = Path(__file__).resolve().parent


def cuboid(lo, hi):
    points = np.array(list(itertools.product(*zip(lo, hi))), dtype=float)
    quads = (
        (0, 1, 3, 2),
        (4, 6, 7, 5),
        (0, 4, 5, 1),
        (2, 3, 7, 6),
        (0, 2, 6, 4),
        (1, 5, 7, 3),
    )
    faces = [tri for a, b, c, d in quads for tri in ((a, b, c), (a, c, d))]
    return points, np.array(faces)


def pair(axis):
    points, faces = cuboid((0, 0, 0), (1, 1, 1))
    second = points.copy()
    second[:, axis] += 2
    return np.vstack([points, second]), np.vstack([faces, faces + 8])


class MeshFit(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def test_obj_fan(self):
        path = self.folder / "patch.obj"
        path.write_text(
            "v 0 0 0\nv 0 1 0\nv 1 1 0\nv 1 0 0\nf -4 -3 -2 -1\nf 1//2 3/4/5 4 # tail\n"
        )
        _, faces = fit.read_obj(path)
        np.testing.assert_array_equal(faces, [[0, 1, 2], [0, 2, 3], [0, 2, 3]])
        path.write_text("v 1 0 0\nf 1 0 2")
        with self.assertRaises(ValueError):
            fit.read_obj(path)

    def test_outward_planes_under_all_axis_orders(self):
        box = cuboid((-3, 7, 0), (5, 9, 2))
        for order in itertools.permutations("xyz"):
            for mirror in [False, True]:
                recipe = fit.fit(box, "".join(order), mirror)
                v, f = fit.expand(recipe)
                self.assertEqual(len(recipe["rows"]), 2)
                self.assertEqual(len(f), 20 if mirror else 12)
                a, b, c = v[f].transpose(1, 0, 2)
                self.assertTrue(
                    np.all(
                        np.sum((a - v.mean(axis=0)) * np.cross(b - a, c - a), axis=1)
                        > 0
                    )
                )
                self.assertAlmostEqual(np.sum(a * np.cross(b, c)) / 6, 32)
                self.assertEqual(min(fit.silhouettes(box, (v, f)).values()), 1)

    def test_gap_and_disconnected_sections(self):
        mesh = pair(1)
        recipe = fit.fit(mesh, mirror=True)
        v, f = fit.expand(recipe)
        self.assertEqual(len(f), 24)
        self.assertTrue(np.all((v[f, 1] <= 1).all(axis=1) | (v[f, 1] >= 2).all(axis=1)))
        self.assertEqual(min(fit.silhouettes(mesh, (v, f)).values()), 1)
        with self.assertRaisesRegex(ValueError, "Disconnected"):
            fit.fit(pair(0))

    def test_reject_bad_recipes(self):
        good = fit.fit(cuboid((0, 0, 0), (1, 1, 1)))
        for bad in (
            {"axes": "xxz"},
            {"high": [0, 1, 2]},
            {"mirror": 1},
            {"rows": [good["rows"][0]] * 2},
        ):
            with self.assertRaises(ValueError):
                fit.expand(good | bad)
        for i, bad in ((1, 256), (3, -1), (2, 8), (1, 128)):
            recipe = json.loads(json.dumps(good))
            recipe["rows"][0][i] = bad
            if i == 2:
                recipe["rows"][0][3] = 2
            if bad == 128:
                recipe["rows"][0][4] = 0
            with self.assertRaises(ValueError):
                fit.expand(recipe)

    def test_header_matches_edited_shape_and_preview(self):
        recipe = {
            "axes": "zyx",
            "low": [-0.5, -2, 1],
            "high": [1, 3, 10],
            "mirror": True,
            "rows": [
                [0, 0, 120, 120, 0, 120, 120, 0, 120, 120],
                [100, 0, 1, 252, 128, 32, 198, 255, 125, 125],
                [255, 32, 47, 201, 180, 66, 170, 240, 128, 129],
            ],
        }
        (self.folder / "design.json").write_text(json.dumps(recipe))
        subprocess.run(
            [sys.executable, HERE / "fit.py", "design.json", "-o", "built"],
            cwd=self.folder,
            check=True,
            capture_output=True,
        )
        v, f = fit.expand(recipe)
        preview, indices = fit.read_obj(self.folder / "built.obj")
        np.testing.assert_allclose(preview, v)
        np.testing.assert_array_equal(indices, f)
        (self.folder / "expand.c").write_text(r"""
#include <stdio.h>
#include "built.h"
int main(void) {
    size_t n = meshfit_vertex_count(&built), k = meshfit_index_capacity(&built);
    float v[36][3] = {{0}};
    uint16_t ids[192] = {0};
    if (n != 36 || k != 192) return 1;
    if (meshfit_expand(&built, v, n-1, ids, k) ||
        meshfit_expand(&built, v, n, ids, k-1) || v[0][0] || ids[1]) return 2;
    size_t count = meshfit_expand(&built, v, n, ids, k);
    if (fwrite(v, sizeof(*v), n, stdout) != n ||
        fwrite(ids, sizeof(*ids), count, stdout) != count) return 3;
    return 0;
}
""")
        subprocess.run(
            [
                "cc",
                "-I",
                HERE,
                "-std=c99",
                "-pedantic",
                "-Wall",
                "-Wextra",
                "-Werror",
                "expand.c",
                "-o",
                "expand",
            ],
            cwd=self.folder,
            check=True,
        )
        raw = subprocess.check_output([self.folder / "expand"])
        np.testing.assert_allclose(
            np.frombuffer(raw, np.float32, count=v.size).reshape(-1, 3), v, atol=1e-6
        )
        np.testing.assert_array_equal(
            np.frombuffer(raw, np.uint16, offset=v.size * 4), f.ravel()
        )


if __name__ == "__main__":
    unittest.main()
