// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <3dos.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <3ds/types.h>
#include <3ds/gpu/gpu.h>
#include <3ds/gpu/shaderProgram.h>
#include <c3d/maths.h>

typedef struct {
    s16 x, y, z, one;
    u8 r, g, b, a;
    s16 u, v;
} Vertex;
_Static_assert(sizeof(Vertex) == 16, "vertex size");
typedef struct {
    const Vertex *v;
    const u16 *indices;
    unsigned count;
} Mesh;
typedef struct {
    u32 color, depth, width, height;
} Surface;
typedef struct {
    u32 address, width, height, flags, format;
} Texture;
static shaderProgram_s program;
static int camera, projector, parallax;
static unsigned calls, triangles;

extern const u8 shader_start[], shader_end[];
#define A0 0x18000000u
#define DONE_FILLS (D3_GPU_FILL0 | D3_GPU_FILL1)
#define DONE_COPY D3_GPU_TRANSFER
#define DONE_LIST D3_GPU_DRAW
// All addresses are in the 6 MiB common VRAM. Keep the loader's two
// 0x7e900-byte pairs at 0x18300000 and 0x18400000 intact.
// Two scanout pairs allow one PPF transfer to overlap the following eye.
#define PIXELS_W 240
#define PIXELS_H 400
#define PAGE_BYTES (PIXELS_W * PIXELS_H * 2)
#define SCAN(i) ((i) ? 0x18540000u : 0x18380000u)
#define BLACK 0x185a0000u
static Surface eye_target[2] = {{A0, 0x18480000, PIXELS_W, PIXELS_H},
                                {A0 + 0x30000, 0x18480000, PIXELS_W, PIXELS_H}};
static const Surface reflection_target = {0x183e0000, A0 + 0x60000, 256, 128};
static const Texture orbit = {0x18100000, 1024, 512, 6, GPU_RGB565};
static const Texture reflection = {0x183e0000, 256, 128, 6 | GPU_TEXTURE_MODE(GPU_TEX_PROJECTION),
                                   GPU_RGB565};
static _Alignas(128) u32 words[4][4096];
static inline void drain(void) {
    __asm__ volatile("mcr p15,0,%0,c7,c10,4" ::"r"(0) : "memory");
}
_Noreturn static void fault(const char *tag) {
    (void)d3_3ds_set_top_mode(D3_TOP_2D);
    d3_debug_log(tag);
    d3_debug_log("\n");
    _Exit(1);
}
void __wrap_svcBreak(int why) {
    (void)why;
    fault("Command list overflow");
}
static inline void wait(u32 mask) {
    if (!d3_3ds_gpu_wait(mask, 50000))
        fault("GPU timeout");
}
static inline void clear_surface(Surface s) {
    u32 size = s.width * s.height * 2;
    if (!d3_3ds_gpu_fill(0, (void *)s.color, size, 0x18111811) ||
        !d3_3ds_gpu_fill(1, (void *)s.depth, size, 0))
        fault("Fill failed");
}
static inline void transfer(Surface surface, u32 dest) {
    u32 src = surface.color;
    u32 dim = surface.height << 16 | surface.width;
    if (!d3_3ds_gpu_transfer((void *)src, (void *)dest, dim, dim, 0x2200))
        fault("PPF failed");
}
static inline void submit(unsigned pass, unsigned bytes) {
    if (!d3_3ds_gpu_submit(words[pass], bytes))
        fault("Submit failed");
}
static inline void configure(void) {
    if (!d3_3ds_gpu_init())
        fault("GPU unavailable");
    DVLB_s *shader = DVLB_ParseFile((u32 *)shader_start, shader_end - shader_start);
    if (!shader || shaderProgramInit(&program) || shaderProgramSetVsh(&program, &shader->DVLE[0]))
        fault("Shader error");
    projector = shaderInstanceGetUniformLocation(program.vertexShader, "projector");
    camera = shaderInstanceGetUniformLocation(program.vertexShader, "camera");
    parallax = shaderInstanceGetUniformLocation(program.vertexShader, "parallax");
    if (camera < 0 || projector < 0 || parallax < 0)
        fault("Missing shader uniforms");
}
#define send(reg, val) GPUCMD_AddWrite(GPUREG_##reg, (u32)(val))
#define mask(reg, bytes, val) GPUCMD_AddMaskedWrite(GPUREG_##reg, bytes, (u32)(val))
#define block(reg, ...)                                                                            \
    do {                                                                                           \
        const u32 temp_[] = {__VA_ARGS__};                                                         \
        GPUCMD_AddIncrementalWrites(GPUREG_##reg, temp_, sizeof(temp_) / 4);                       \
    } while (0)
static inline void blend(bool add) {
    send(BLEND_FUNC, (GPU_SRC_ALPHA << 16) | ((add ? GPU_ONE : GPU_ONE_MINUS_SRC_ALPHA) << 20) |
                         (GPU_ONE << 24));
}
static inline void opaque(bool enabled) {

    if (enabled) {
        send(BLEND_FUNC, (GPU_ONE << 16) | (GPU_ONE << 24));
        send(COLORBUFFER_READ, 0);
    } else {
        // Reading partially filled tiles before this boundary produces speckles.
        send(FRAMEBUFFER_FLUSH, 1);
        send(FRAMEBUFFER_INVALIDATE, 1);
        send(COLORBUFFER_READ, 15);
        blend(false);
    }
}
static inline void depth(bool test, bool store) {
    u32 op = test ? GPU_GREATER : GPU_ALWAYS;
    send(DEPTH_COLOR_MASK,
         (test ? 1 : 0) | (op << 4) | ((store ? GPU_WRITE_ALL : GPU_WRITE_COLOR) << 8));
    mask(GAS_DELTAZ_DEPTH, 8, GPU_MAKEGASDEPTHFUNC(op) << 24);
}
static void fog_tint(u32 color) {
    send(FOG_COLOR, color);
}
static void mist(bool enabled) {
    send(TEXENV_UPDATE_BUFFER, enabled ? GPU_FOG : GPU_NO_FOG);
}
static void ocean_mist(bool submerged) {
    static int last = -1;
    if (last == submerged)
        return;
    last = submerged;
    // Reversed perspective depth. Knots 1 and 2 are around 127 and 72 m.
    // Each PICA entry stores a Q11 base and a signed per-cell difference.
    const unsigned transmission[] = {812, 1659, 1911, 1994, 2031, 2047};
    const unsigned deep[] = {0,    58,   450,  908,  1160, 1410, 1530, 1630, 1710,
                             1790, 1840, 1880, 1920, 1950, 1980, 2010, 2030, 2047};
    u32 lut[128];
    for (int i = 0; i < 128; i++) {
        unsigned start = i < 5 ? transmission[i] : 2047;
        unsigned end = i < 5 ? transmission[i + 1] : 2047;
        if (submerged && i < 17) {
            start = deep[i];
            end = deep[i + 1];
        }
        lut[i] = (start << 13) | (end - start);
    }

    send(FOG_LUT_INDEX, 0);
    GPUCMD_AddWrites(GPUREG_FOG_LUT_DATA0, lut, 128);
}
static void format(void) {
    shaderProgramUse(&program);
    // Three streams in one 16-byte vertex. Position is Q5 short4,
    // color is ubyte4 and projective offsets are Q12 short2.
    send(VSH_NUM_ATTR, 2);
    mask(VSH_INPUTBUFFER_CONFIG, 0xb, 0xa0000002);
    block(VSH_ATTRIBUTES_PERMUTATION_LOW, 0x210, 0);
    block(ATTRIBBUFFERS_FORMAT_LOW, 0x6de, 0x2ff80000);
    send(ATTRIBBUFFERS_LOC, A0 >> 3);
    const u32 loaders[36] = {0, 0x210, 0x30100000};
    GPUCMD_AddIncrementalWrites(GPUREG_ATTRIBBUFFER0_OFFSET, loaders, 36);
    send(FACECULLING_CONFIG, GPU_CULL_NONE);
    send(DEPTHMAP_ENABLE, 1);
    block(DEPTHMAP_SCALE, f32tof24(-1.f), 0);
    send(EARLYDEPTH_TEST1, 0);
    send(EARLYDEPTH_TEST2, 0);
    send(FRAGOP_CLIP, 0);
    block(SCISSORTEST_MODE, GPU_SCISSOR_DISABLE, 0, 0);
    block(FRAGOP_ALPHA_TEST, 0x10, 0xff000010, 0);
    send(BLEND_COLOR, 0);
    send(LOGIC_OP, 0);
    mask(COLOR_OPERATION, 7, 0xe40100);
    blend(false);
    send(LIGHTING_ENABLE0, 0);
    send(LIGHTING_ENABLE1, 1);
    send(TEXENV_UPDATE_BUFFER, 0);

    for (u32 i = 1; i < 6; ++i) {
        const u32 pass[] = {GPU_PREVIOUS | (GPU_PREVIOUS << 16), 0, 0, 0xffffffff, 0};
        GPUCMD_AddIncrementalWrites(GPUREG_TEXENV0_SOURCE + 8 * (i < 4 ? i : i + 2), pass, 5);
    }
    send(VERTEX_OFFSET, 0);
}
static void begin(unsigned pass, Surface s, bool init) {
    GPUCMD_SetBuffer(words[pass], sizeof(words[pass]) / 4, 0);
    u32 dim = 0x01000000u | ((s.height - 1) << 12) | s.width;
    send(FRAMEBUFFER_INVALIDATE, 1);
    block(DEPTHBUFFER_LOC, s.depth >> 3, s.color >> 3, dim);
    send(RENDERBUF_DIM, dim);
    send(FRAMEBUFFER_BLOCK32, 0);
    send(DEPTHBUFFER_FORMAT, GPU_RB_DEPTH16);
    send(COLORBUFFER_FORMAT, GPU_RB_RGB565 << 16);
    block(COLORBUFFER_READ, 15, 15, 3, 3);
    block(VIEWPORT_WIDTH, f32tof24(s.width * .5f), f32tof31(2.f / s.width) << 1,
          f32tof24(s.height * .5f), f32tof31(2.f / s.height) << 1);
    send(VIEWPORT_XY, 0);
    if (init)
        format();
}
static inline void uniform(int start, const C3D_Mtx *m, unsigned rows) {
    send(VSH_FLOATUNIFORM_CONFIG, 0x80000000u | start);
    GPUCMD_AddWrites(GPUREG_VSH_FLOATUNIFORM_DATA, (const u32 *)m->m, 4 * rows);
}
// Full depth is 24 pixels of crossed disparity at 6.25 m, zero at
// 15.625 m and 16 pixels of uncrossed disparity at infinity.
static inline void projection(float eye, bool road, float scale) {
    C3D_Mtx p = {0};
    p.r[0] = FVec4_New(.04f * eye, -.10f * eye, scale, road ? 0.f : 1.f / 4096);
    uniform(parallax, &p, 1);
}
static inline void eye_depth(float eye) {
    projection(eye, false, 0);
}
static void sized_detail_map(u32 address, float eye, unsigned width) {
    projection(eye, address != 0, 0);
    if (address) {
        block(TEXUNIT1_BORDER_COLOR, 0, (width << 16) | 128,
              6 | (width == 128
                       ? 0
                       : (GPU_TEXTURE_WRAP_S(GPU_REPEAT) | GPU_TEXTURE_WRAP_T(GPU_REPEAT))),
              0, address >> 3, GPU_L8);
        mask(TEXUNIT_CONFIG, 0xb, 0x1003);
        mask(TEXUNIT_CONFIG, 4, 0x10000);
        block(TEXENV1_SOURCE, GPU_PREVIOUS | (GPU_TEXTURE1 << 4) | (GPU_PREVIOUS << 16), 0,
              GPU_ADD_SIGNED, 0xffffffff, 0);
    } else {
        mask(TEXUNIT_CONFIG, 0xb, 0x1001);
        block(TEXENV1_SOURCE, GPU_PREVIOUS | (GPU_PREVIOUS << 16), 0, 0, 0xffffffff, 0);
    }
}
static inline void detail_map(u32 address, float eye) {
    sized_detail_map(address, eye, 128);
}
// One pass combines the displaced projective reflection and tiled caustics.
// The LA4 alpha channel controls the intensity of the scattered blue light.
static void ripple_map(const Texture *map, float eye) {
    projection(eye, false, .078125f);
    block(TEXUNIT1_BORDER_COLOR, 0, (map->width << 16) | map->height, map->flags, 0,
          map->address >> 3, map->format);
    mask(TEXUNIT_CONFIG, 0xb, 0x1003);
    mask(TEXUNIT_CONFIG, 4, 0x10000);
    block(TEXENV1_SOURCE,
          GPU_TEXTURE1 | (GPU_CONSTANT << 4) | (GPU_PREVIOUS << 8) | (GPU_PREVIOUS << 16),
          GPU_TEVOP_RGB_SRC_ALPHA, GPU_MULTIPLY_ADD, 0xffad893a, 0);
}
// Keep the reflection projective. A second texture supplies both white
// water and per-pixel coverage of the road under the wave.
static void foam_map(const u8 *pixels, float eye) {
    projection(eye, true, 0);
    block(TEXUNIT1_BORDER_COLOR, 0, (128 << 16) | 128, 6, 0, (u32)pixels >> 3, GPU_LA4);
    mask(TEXUNIT_CONFIG, 0xb, 0x1003);
    mask(TEXUNIT_CONFIG, 4, 0x10000);
    block(TEXENV1_SOURCE,
          GPU_TEXTURE1 | (GPU_CONSTANT << 4) | (GPU_PREVIOUS << 8) | (GPU_TEXTURE1 << 16), 0,
          GPU_MULTIPLY_ADD, 0xfffff8d4, 0);
}
static inline void flat_uv(void) {
    C3D_Mtx p = {0};
    p.r[2].w = 1;
    uniform(projector, &p, 3);
}
static void set_material(const Texture *tex) {
    if (tex) {
        block(TEXUNIT0_BORDER_COLOR, 0, (tex->width << 16) | tex->height, tex->flags, 0,
              tex->address >> 3);
        send(TEXUNIT0_TYPE, tex->format);
        mask(TEXUNIT_CONFIG, 0xb, 0x1001);
        mask(TEXUNIT_CONFIG, 4, 0x10000);
        send(TEXUNIT0_SHADOW, 1);
        if (tex->flags & GPU_TEXTURE_MODE(GPU_TEX_PROJECTION)) {
            // Vertex alpha is reflectance. Add the material color after sampling.
            block(TEXENV0_SOURCE, GPU_TEXTURE0 | (GPU_CONSTANT << 16), GPU_TEVOP_RGB_SRC_ALPHA << 4,
                  GPU_MULTIPLY_ADD, 0xffffffff, 0);
        } else {
            block(TEXENV0_SOURCE, GPU_TEXTURE0 | (GPU_TEXTURE0 << 16), 0,
                  GPU_MODULATE | (GPU_MODULATE << 16), 0xffffffff, 0);
        }
    } else {
        mask(TEXUNIT_CONFIG, 0xb, 0x1000);
        block(TEXENV0_SOURCE, 0, 0, 0, 0xffffffff, 0);
    }
}
static void surface_alpha(u32 alpha) {
    send(TEXENV0_COLOR, (alpha << 24) | 0xffffff);
}
static void draw_mesh(const C3D_Mtx *m, Mesh q) {
    if (!q.count)
        return;
    uniform(camera, m, 4);
    send(ATTRIBBUFFER0_OFFSET, (u32)q.v - A0);
    mask(PRIMITIVE_CONFIG, 2, GPU_GEOMETRY_PRIM);
    send(RESTART_PRIMITIVE, 1);
    send(INDEXBUFFER_CONFIG, 0x80000000 | ((u32)q.indices - A0));
    send(NUMVERTICES, q.count);
    send(VERTEX_OFFSET, 0);
    mask(GEOSTAGE_CONFIG, 2, 0x100);
    mask(GEOSTAGE_CONFIG2, 2, 0x100);
    mask(START_DRAW_FUNC0, 1, 0);
    send(DRAWELEMENTS, 1);
    mask(START_DRAW_FUNC0, 1, 1);
    mask(GEOSTAGE_CONFIG, 2, 0);
    mask(GEOSTAGE_CONFIG2, 2, 0);
    send(VTX_FUNC, 1);
    mask(PRIMITIVE_CONFIG, 8, 0);
    mask(PRIMITIVE_CONFIG, 8, 0);
    ++calls;
    triangles += q.count / 3;
}
static inline unsigned finish(void) {
    send(FRAMEBUFFER_FLUSH, 1);
    send(FRAMEBUFFER_INVALIDATE, 1);
    send(EARLYDEPTH_CLEAR, 1);
    u32 *p, n;
    GPUCMD_Split(&p, &n);

    return n * 4;
}
