# Meshfit

Turn a solid mesh into editable cross sections. The offline tool writes a JSON recipe, a preview OBJ and a C header. Only the generated header and [meshfit.h](meshfit.h) are needed at runtime.

Use Python 3.10+ with NumPy and Pillow. Blender on PATH adds GLB, glTF and FBX import in world coordinates. For OBJ, triangulate concave faces before export.

```sh
python3 tools/meshfit/fit.py hull.obj --axes xyz --mirror --sections 16 --samples 7 -o tmp/hull
python3 tools/meshfit/fit.py tmp/hull.json --compare hull.obj -o tmp/revised
python3 -m unittest discover -s tools/meshfit
```

Choose axes in length, width, height order. Mirroring folds both sides around the middle of the width. The fitter samples 256 sections and selects up to the requested number of stations and lateral samples. Inspect the preview from the intended camera angle. The reported scores are silhouette intersection over union at 192 px, with the chase camera looking from the positive length axis, elevated 20°.

Each row stores a station followed by triples of width, lower height and upper height. All values are bytes normalized to the bounds. Mirrored widths start at the symmetry plane. Stations must increase. Widths may repeat. A 16 × 7 grid takes 352 bytes plus the shape descriptor.

```c
#include "hull.h"

static float points[448][3];
static uint16_t indices[2664];

size_t build_hull(void) {
    return meshfit_expand(&hull, points, 448, indices, 2664);
}
```

The example allows 16 sections, 7 samples and two halves. For other sizes, use `meshfit_vertex_count` and `meshfit_index_capacity` to size the buffers. The C99 decoder allocates nothing and returns an index count. Zero means an empty mesh or insufficient space.

The fit preserves one height interval per sample. Separate overlapping decks, tunnels, detached fins and other parts before fitting. A central gap can survive mirroring. Materials, UVs, rigs and internal cavities are outside this format.
