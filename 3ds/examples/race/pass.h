// SPDX-License-Identifier: GPL-3.0-only
#include "effects.h"
#include "rain.h"
#include "flood.h"
#include "lantern.h"
#include "pulse.h"
#include "flare.h"
#include "fracture.h"
#include "aurora.h"
#include "shoal.h"
#include "dive.h"
#include "breaker.h"
static bool in_port(void) {
    float d = gap(race.craft[0].distance, PORT_CENTER);
    return d > -476 && d < 275;
}
static C3D_Mtx reactor(const C3D_Mtx *view) {
    Track a = sample(PORT_CENTER);
    C3D_Mtx model = *view;
    Mtx_Translate(&model, a.x + PORT_SIDE * a.c, PORT_HEIGHT, a.z - PORT_SIDE * a.s, true);
    return model;
}
static void port_lights(const C3D_Mtx *view) {
    float d = gap(race.craft[0].distance, PORT_CENTER);
    if (d < -476 || d > 60)
        return;
    C3D_Mtx p = reactor(view);
    Mtx_RotateY(&p, race.yaw, true);
    Mtx_Translate(&p, 0, 0, -4, true);
    set_material(&radiance);
    blend(false);
    draw_mesh(&p, PLASMA);
    blend(true);
    draw_mesh(&p, SUNBURST);
    set_material(NULL);
}
static void transit(const C3D_Mtx *view) {
    for (unsigned i = 0; i < sizeof(rails) / sizeof(*rails); i++) {
        float d = gap(race.craft[0].distance, rails[i].d);
        if (d < -210 || d > 8)
            continue;
        Track track = sample(rails[i].d);
        C3D_Mtx p = *view;
        Mtx_Translate(&p, track.x, track.y + rails[i].y, track.z, true);
        Mtx_RotateY(&p, atan2f(rails[i].dx, 132), true);
        float t = race.clock * (.16f + .015f * i) + .172f * i;
        float z = 315 * (t - floorf(t) - .5f);
        Mtx_Translate(&p, 0, 0, i & 1 ? -z : z, true);
        draw_mesh(&p, EXPRESS);
    }
}
static void shoal(const C3D_Mtx *view) {
    float d = gap(race.craft[0].distance, 828);
    if (d < -255 || d > 118)
        return;
    // Choreograph the crossing by course distance so a slow racer can see
    // the same flyover. The wing phases advance with simulation time.
    Track a = sample(883 + .34f * d);
    float yaw = atan2f(a.s, a.c);
    unsigned cycle = (unsigned)(race.clock * 29.f);
    for (int i = 0; i < 3; i++) {
        float wing = i ? .37f : .83f;
        float side = .55f * d - (i == 1 ? 66 : i == 2 ? 23 : 0);
        float along = i == 1 ? 21 : i == 2 ? -11 : 0;
        C3D_Mtx p = *view;
        Mtx_Translate(&p, a.x + side * a.c + along * a.s,
                      64 + .113f * d + 1.7f * sinf(race.clock * 2 + i) +
                          (i == 1   ? 6
                           : i == 2 ? -5
                                    : 0),
                      a.z - side * a.s + along * a.c, true);
        Mtx_RotateY(&p, yaw + .77f, true);
        Mtx_RotateZ(&p, .36f + .07f * sinf(race.clock * 1.67f + i), true);
        Mtx_Scale(&p, wing, wing, wing);
        draw_mesh(&p, (Mesh){glider[(cycle + i * 19) & 63], SKY_RAY.indices, SKY_RAY.count});
    }
}
static void landmarks(const C3D_Mtx *view, bool reflected) {
    shoal(view);
    if (visible_ice_count) {
        if (!reflected)
            set_material(&crystal);
        for (unsigned i = 0; i < visible_ice_count; i++)
            draw_mesh(view, visible_ice[i].solid);
        set_material(NULL);
    }
    if (vista()->rift.count) {
        if (reflected) {
            draw_mesh(view, RIFT_ECHO);
            draw_mesh(view, vault);
            draw_mesh(view, skylight);
        } else {
            set_material(&crystal);
            Mesh cliff = vista()->rift;
            cliff.v = (const Vertex *)WALL_BASE;
            draw_mesh(view, cliff);
            draw_mesh(view, vault);
            set_material(NULL);
            draw_mesh(view, APERTURES);
            draw_mesh(view, skylight);
        }
    }
    float d = gap(race.craft[0].distance, 292);
    if (d > -225 && d < 252)
        draw_mesh(view, reflected ? GALLERY_MIRROR : vista()->gallery);
    if (in_port()) {
        if (!reflected)
            set_material(&facade);
        draw_mesh(view, reflected ? HARBOR_ECHO : vista()->harbor);
        if (!reflected)
            set_material(NULL);
        transit(view);
        C3D_Mtx p = reactor(view);
        draw_mesh(&p, PEDESTAL);
        draw_mesh(&p, BURNER);
        Mtx_RotateX(&p, .18f, true);
        Mtx_RotateZ(&p, -.07f, true);
        Mtx_RotateY(&p, race.clock * .21f, true);
        draw_mesh(&p, FLYWHEEL);
    }
    float offset = gap(race.craft[0].distance, 928);
    if (offset < -355 || offset > 35)
        return;
    Track a = sample(928);
    C3D_Mtx inner = *view;
    Mtx_Translate(&inner, a.x, a.y + 3.9f, a.z, true);
    Mtx_RotateY(&inner, atan2f(a.s, a.c), true);
    C3D_Mtx outer = inner;
    Mtx_RotateZ(&inner, race.clock * .54f, true);
    draw_mesh(&inner, HALO);
    Mtx_RotateX(&outer, .33f, true);
    Mtx_RotateZ(&outer, -race.clock * .26f, true);
    draw_mesh(&outer, HALO_OUTER);
}
static bool enclosed(void) {
    return fabsf(gap(race.craft[0].distance, 1484)) < 209;
}
static void mirror(void) {
    stage_road();
    ocean_mist(submerged());
    fog_tint(submerged() ? 0x896308 : horizon_light);
    eye_depth(0);
    flat_uv();
    C3D_Mtx p;
    Mtx_Zeros(&p);
    p.r[0].x = .9625f;
    p.r[1].y = -192.5f / 76;
    p.r[1].z = 1 - 7.f / 76;
    p.r[2].z = 1.3f / 523.7f;
    p.r[2].w = -1.3f * 525.f / 523.7f;
    p.r[3].z = 1;
    Mtx_RotateY(&p, -race.yaw, true);
    C3D_Mtx sky = p;
    if (!enclosed()) {
        depth(false, false);
        set_material(submerged() ? &depths : &orbit);
        draw_mesh(&p, submerged() ? TRENCH : firmament);
    }
    mist(true);
    Mtx_Translate(&p, -race.x, race.y, -race.z, true);
    depth(true, true);
    set_material(NULL);
    landmarks(&p, true);
    for (int i = 0; i < 3; i++)
        draw_mesh(&p, proxy[(race.zone + i) % SECTORS]);
    mist(false);
    depth(true, false);
    draw_curtain(&sky);
    gather_school();
    draw_school(&p);
    port_lights(&p);
    lanterns(&p);
    blend(false);
}
static void project(float yaw, float x, float y, float z) {
    C3D_Mtx m;
    Mtx_Zeros(&m);
    m.r[0] = FVec4_New(.48125f, 0, .5f, 0);
    m.r[1] = FVec4_New(0, -192.5f / 152, 1 - 7.f / 152, 0);
    m.r[2].z = 1;
    Mtx_RotateY(&m, -yaw, true);
    Mtx_Translate(&m, -x, y, -z, true);
    uniform(projector, &m, 3);
}
static void window(const C3D_Mtx *m, Mesh mesh, int start, int len, int total) {
    unsigned each = mesh.count / total;
    int n = (start + len > total) ? total - start : len;
    draw_mesh(m, (Mesh){mesh.v, mesh.indices + start * each, each * n});
    if (len > n)
        draw_mesh(m, (Mesh){mesh.v, mesh.indices, (len - n) * each});
}
static C3D_Mtx place(const C3D_Mtx *m, Pose a, float bank, bool floor) {
    C3D_Mtx p = *m;
    Mtx_Translate(&p, a.x, floor ? a.road : a.y, a.z, true);
    Mtx_RotateY(&p, a.yaw, true);
    Mtx_RotateX(&p, -a.pitch, true);
    Mtx_RotateZ(&p, a.bank + bank, true);
    return p;
}
static void render(int eye, bool split) {
    const Craft *player = &race.craft[0];
    opaque(true);
    flat_uv();
    C3D_Mtx lens;
    Mtx_PerspTilt(&lens, 1.115f + player->boost * .049f, 5.0f / 3.0f, 1.3f, 525, true);
    float offset = stereo ? (eye ? -depth_level : depth_level) : 0;
    eye_depth(offset);
    lens.r[0].z += race.dy;
    Mtx_RotateZ(&lens, race.roll, true);
    bool open = !enclosed();
    C3D_Mtx sky = lens;
    if (open) {
        Mtx_RotateY(&sky, -race.yaw, true);
        depth(false, false);
        set_material(submerged() ? &depths : &orbit);
        draw_mesh(&sky, submerged() ? TRENCH : firmament);
    }
    mist(true);
    set_material(NULL);
    depth(true, true);
    C3D_Mtx ocean = lens;
    Mtx_Translate(&ocean, 0, -race.y, 0, true);
    C3D_Mtx m = ocean;
    Mtx_RotateY(&m, -race.yaw, true);
    if (open && !submerged())
        draw_mesh(&m, DISTANT);
    Mtx_Translate(&m, -race.x, 0, -race.z, true);
    landmarks(&m, false);
    if (submerged())
        ripple_map(&sunlight, offset);
    for (int i = 0; i < 3; i++)
        draw_mesh(&m, vista()->coast[i]);
    if (submerged())
        cross_reef(&m, false);
    if (submerged())
        detail_map(0, offset);
    if (open && !submerged())
        window(&m, CAUSEWAY, (race.chunk + VISIBLE_TILES) % TILES, 17, TILES);
    set_material(&reflection);
    project(race.yaw, race.x, race.y - 2 * player->pose.road, race.z);
    detail_map(DECK, offset);
    draw_road(&m);
    if (split)
        queue_first();
    Mesh stream = undisturbed;
    if (stream.count || disturbed.count) {
        ripple_map(&sunlight, offset);
        draw_mesh(&m, disturbed);
        draw_mesh(&m, stream);
    }
    if (breakers.count || distant_surf.count) {

        sized_detail_map(BREAK_TEXTURE, offset, 512);
        draw_mesh(&m, breakers);
        draw_mesh(&m, distant_surf);
    }
    detail_map(0, offset);
    C3D_Mtx water = ocean;
    bool at_sea = !submerged() && fabsf(gap(player->distance, 1510)) > 245;
    // The camera follows several metres behind the hull. Keep the craft
    // visible through the surface until the camera has crossed it too.
    bool crossing = at_sea && diving() && race.y < 12;
    Mesh sea = {0};
    float wx = water_offset(race.x), wz = water_offset(race.z);
    if (at_sea) {
        Mtx_RotateY(&water, -race.yaw, true);
        Mtx_Translate(&water, -wx, 0, -wz, true);
        project(race.yaw, wx, race.y, wz);
        unsigned f = (unsigned)(race.clock * 30) & (WAVE_FRAMES - 1);
        int heading = nearest(race.yaw * (SEA_HEADINGS / 6.28318531f)) & (SEA_HEADINGS - 1);
        sea = sectors[heading][(wx >= 0) + 2 * (wz >= 0)];
        sea.v = waves[f];
        if (!crossing)
            draw_mesh(&water, sea);
    }
    if (open && !submerged()) {
        project(0, 0, race.y, 0);
        draw_mesh(&ocean, HORIZON);
    }
    flat_uv();
    set_material(NULL);
    window(&m, LIGHTS, race.chunk, 13, TILES);
    window(&m, CHEVRONS, race.zone, 3, SECTORS);
    mist(false);
    static const Mesh rival[PILOTS - 1] = {MANTA, RAY, KITE, EEL};
    // The chase camera is behind the cockpit. Cull craft that could pass
    // between it and the pilot. A lapped opponent still occupies the course.
    C3D_Mtx hull[PILOTS], tail[PILOTS];
    bool visible[PILOTS];
    opaque(false);
    depth(true, false);
    for (int i = 0; i < PILOTS; i++) {
        const Craft *v = &race.craft[i];
        float d = gap(v->distance, player->distance);
        visible[i] = d >= -2.7f && d <= 187;
        if (!visible[i])
            continue;
        Pose surface = v->pose;
        if (v->immersion > 0)
            surface.road += .12f + .18f * v->immersion;
        tail[i] = place(&m, surface, 0, true);
        hull[i] = place(&m, v->pose, -.235f * v->steer - .025f, false);
        draw_mesh(&tail[i], SHADOW);
    }
    depth(true, true);
    for (int i = 1; i < PILOTS; i++)
        if (visible[i])
            draw_mesh(&hull[i], rival[i - 1]);
    // Baked reflection vectors sample the same moving environment as the
    // wet track. Slide the lookup with the hull as it banks under the lights.
    C3D_Mtx gloss = {0};
    gloss.r[0].w = .105f * player->steer;
    gloss.r[1].w = player->pose.pitch * .32f;
    gloss.r[2].w = 1;
    uniform(projector, &gloss, 3);
    set_material(&reflection);
    draw_mesh(&hull[0], hull_mesh());
    if (whitewater.count) {
        project(race.yaw, race.x, race.y - 2 * player->pose.road, race.z);
        depth(true, false);
        foam_map(aeration, offset);
        draw_mesh(&m, whitewater);
        detail_map(0, offset);
    }
    if (crossing) {
        project(race.yaw, wx, race.y, wz);
        depth(true, false);
        surface_alpha(nearest(74 + 181 * saturate((race.y - 4) * .125f)));
        draw_mesh(&water, sea);
    }
    flat_uv();
    depth(true, false);
    blend(true);
    draw_curtain(&sky);
    if (at_sea) {
        set_material(&sunlight);
        draw_mesh(&water, (Mesh){glints, quads, 6});
    }
    set_material(&radiance);
    draw_mesh(&m, glitter);
    draw_mesh(&m, halos);
    draw_mesh(&m, salt);
    if (submerged())
        cross_reef(&m, true);
    set_material(NULL);
    draw_school(&m);
    port_lights(&m);
    for (unsigned i = 0; i < visible_ice_count; i++)
        draw_mesh(&m, visible_ice[i].luminous);
    draw_mesh(&m, beams);
    draw_mesh(&m, columns);

    lanterns(&m);
    draw_mesh(&m, wakes);
    draw_mesh(&m, streaks);
    draw_mesh(&tail[0], SHINE);
    C3D_Mtx jet = hull[0];
    float jet_length =
        .46f + .007f * player->speed + player->boost * .49f + .048f * sinf(44 * race.clock);
    Mtx_Translate(&jet, 0, 0, 2.22f * (jet_length - 1), true);
    Mtx_Scale(&jet, 1, 1, jet_length);
    draw_mesh(&jet, EXHAUST);
    draw_falls(&m);
    if (visible_ice_count) {
        blend(false);
        set_material(&foam);
        for (unsigned i = 0; i < visible_ice_count; i++)
            draw_mesh(&m, visible_ice[i].mist);
    }
    if (drift.count) {
        blend(false);
        set_material(&foam);
        draw_mesh(&m, drift);
    }
    if (bubbles.count) {
        blend(false);
        set_material(&bubble_map);
        draw_mesh(&m, bubbles);
    }
    if (spray.count) {
        blend(false);
        set_material(&foam);
        draw_mesh(&m, spray);
    }
    blend(false);
    eye_depth(0);
    if (!wet_lens())
        draw_hud(eye);
}
