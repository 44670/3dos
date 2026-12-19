// SPDX-License-Identifier: GPL-3.0-only
static void landmarks(const C3D_Mtx *view, bool reflected) {
    float d = gap(race.craft[0].distance, 292);
    if (d > -225 && d < 252)
        draw_mesh(view, reflected ? GALLERY_MIRROR : GALLERY);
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
static void mirror(void) {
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
    depth(false, false);
    set_material(&orbit);
    draw_mesh(&p, SKY);
    Mtx_Translate(&p, -race.x, race.y, -race.z, true);
    depth(true, true);
    set_material(NULL);
    landmarks(&p, true);
    for (int i = 0; i < 3; i++)
        draw_mesh(&p, proxy[(race.zone + i) & 15]);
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
static void render(int eye) {
    const Craft *player = &race.craft[0];
    opaque(true);
    flat_uv();
    C3D_Mtx lens;
    Mtx_PerspTilt(&lens, 1.115f + player->boost * .049f, 5.0f / 3.0f, 1.3f, 525, true);
    eye_depth(stereo ? (eye ? -depth_level : depth_level) : 0);
    lens.r[0].z += race.dy;
    C3D_Mtx sky = lens;
    Mtx_RotateY(&sky, -race.yaw, true);
    depth(false, false);
    set_material(&orbit);
    draw_mesh(&sky, SKY);
    set_material(NULL);
    depth(true, true);
    C3D_Mtx ocean = lens;
    Mtx_Translate(&ocean, 0, -race.y, 0, true);
    C3D_Mtx m = ocean;
    Mtx_RotateY(&m, -race.yaw, true);
    draw_mesh(&m, DISTANT);
    Mtx_Translate(&m, -race.x, 0, -race.z, true);
    landmarks(&m, false);
    for (int i = 0; i < 3; i++)
        draw_mesh(&m, coast[(race.zone + i) & 15]);
    set_material(&reflection);
    project(race.yaw, race.x, race.y - 2 * player->pose.road, race.z);
    draw_road(&m);
    C3D_Mtx water = ocean;
    float wx = water_offset(race.x), wz = water_offset(race.z);
    Mtx_RotateY(&water, -race.yaw, true);
    Mtx_Translate(&water, -wx, 0, -wz, true);
    project(race.yaw, wx, race.y, wz);
    unsigned f = (unsigned)(race.clock * 30) & (WAVE_FRAMES - 1);
    draw_mesh(&water, (Mesh){waves[f], sea_indices, 6 * CELLS * CELLS});
    flat_uv();
    set_material(NULL);
    draw_mesh(&ocean, HORIZON);
    window(&m, LIGHTS, race.chunk, 13, 128);
    window(&m, CHEVRONS, race.zone, 3, 16);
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
        tail[i] = place(&m, v->pose, 0, true);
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
    flat_uv();
    depth(true, false);
    blend(true);
    set_material(&sunlight);
    draw_mesh(&water, (Mesh){glints, quads, 6});
    set_material(NULL);
    draw_mesh(&m, wakes);
    draw_mesh(&tail[0], SHINE);
    C3D_Mtx jet = hull[0];
    float jet_length =
        .46f + .007f * player->speed + player->boost * .49f + .048f * sinf(44 * race.clock);
    Mtx_Translate(&jet, 0, 0, 2.22f * (jet_length - 1), true);
    Mtx_Scale(&jet, 1, 1, jet_length);
    draw_mesh(&jet, EXHAUST);
    draw_falls(&m);
    blend(false);
    eye_depth(0);
    draw_hud();
}
