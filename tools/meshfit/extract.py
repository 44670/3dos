# SPDX-License-Identifier: MIT OR GPL-3.0-only
"""Blender import bridge. Save only triangulated world-space positions."""

import sys
from pathlib import Path

import bpy

source, dest = map(Path, sys.argv[sys.argv.index("--") + 1 :])
bpy.ops.wm.read_factory_settings(use_empty=True)
if source.suffix.lower() == ".fbx":
    bpy.ops.import_scene.fbx(filepath=str(source))
else:
    bpy.ops.import_scene.gltf(filepath=str(source))
with dest.open("w", encoding="utf-8") as output:
    offset = 1
    for obj in bpy.context.scene.objects:
        if obj.type != "MESH":
            continue
        mesh = obj.data
        mesh.calc_loop_triangles()
        for v in mesh.vertices:
            print("v", *(obj.matrix_world @ v.co), file=output)
        for tri in mesh.loop_triangles:
            print("f", *(offset + i for i in tri.vertices), file=output)
        offset += len(mesh.vertices)
