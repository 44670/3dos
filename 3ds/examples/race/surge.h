// SPDX-License-Identifier: GPL-3.0-only
// Oblique breakers sweep across the road. The water clock never follows a
// vehicle or the camera. The visible lip and the five hulls use the same phase.
#pragma once
enum { REEF_IN = 3904, REEF_OUT = 4416, SURF_FRAMES = 256 };

typedef struct {
    float age, amplitude, velocity;
} Breaker;

// Time in ticks since the wave front crossed the centerline. The opposite
// bank breaks half a period later. A little refraction bends the front.
static Breaker swell_at(float d, unsigned tick, int bank) {
    float z = d - REEF_IN;
    float bend = sinf(z * .076f);
    float age = (tick % SURF_FRAMES) + (bank > 0 ? SURF_FRAMES / 2 : 0) + 21.f + .30f * z +
                9.4f * bend + 2.9f * sinf(z * .195f) + 1.2f * sinf(z * .331f);
    while (age >= 96)
        age -= SURF_FRAMES;
    float fade = saturate((d - 3934) / 66) * saturate((4389 - d) / 67);
    float strength = fade * fade * (3 - 2 * fade);
    return (Breaker){age, strength * (1 + .14f * bend), .307f + .028f * bend};
}

typedef struct {
    float depth, foam, flow;
} Runup;

// Water overtops the rail and fans across the banking. The steep front
// carries most of the momentum. A longer, shallower tail follows it.
static Runup runup(Breaker b, float x) {
    float q = x + b.age * b.velocity;
    float peak = falloff(q * (q < 0 ? .39f : .23f));
    float wash = falloff((q - 2.85f) * .13f) * saturate((q + 2.55f) * .36f);
    float height = b.amplitude * (1.14f + .071f * x) * (.95f * peak + .51f * wash);
    return (Runup){height, peak, b.velocity / dt * (.52f + .48f * peak)};
}

static Breaker nearest_front(float d, unsigned t, int *bank) {
    Breaker b = swell_at(d, t, -1);
    *bank = -1;
    if (b.age < -64 || b.age > 64) {
        *bank = 1;
        b.age += b.age < 0 ? 128 : -128;
    }
    return b;
}

static void wave_force(Craft *v, unsigned tick) {
    Motion *m = &v->water;
    float d = v->distance - COURSE * (int)(v->distance / COURSE);
    if (d < REEF_IN || d >= REEF_OUT) {
        *m = (Motion){0};
        return;
    }
    float force = 0, drag = 0, roll = 0, lift = 0, wet = 0, torque = 0;
    float yaw = .12f * v->steer + m->yaw;
    int source = 0;
    float center_x = 0, center_z = 0;
    // Sample the two pontoons near the bow and stern. Pressure opposes
    // relative motion. Differential immersion supplies the roll moment.
    for (int end = -1; end <= 1; end += 2) {
        float z = end * 1.32f;
        int bank;
        Breaker b = nearest_front(d + z, tick, &bank);
        if (b.age < -34 || b.age > 64 || !b.amplitude)
            continue;
        for (int sign = -1; sign <= 1; sign += 2) {
            float x = sign * (end < 0 ? 1.42f : .98f);
            Runup w = runup(b, bank * (v->side + x + yaw * z));
            float bottom = .51f + m->heave + x * (m->bank - .235f * v->steer);
            float load = saturate((w.depth - bottom) * 1.63f);
            if (!load)
                continue;
            float u = -bank * w.flow - v->velocity;
            float down = w.foam * saturate((bank * x + 1) * .5f);
            float vertical = load * (33 - 52 * down - 2.3f * m->rise);
            force += load * u * fabsf(u);
            drag += load * sq(v->speed + .08f * w.flow);
            roll += vertical * x;
            lift += vertical;
            wet += load;
            center_x += x * load;
            center_z += z * load;
            source = bank;
            torque += z * load * u;
        }
    }
    // Integrate the cross-current before the usual steering and rail solve.
    float push = .054f * force;
    v->velocity += push * dt;
    v->speed = fmaxf(0, v->speed - .00195f * drag * dt);
    m->spin += dt * (.31f * roll + .17f * push - 163 * m->bank - 14 * m->spin);
    m->bank = clamp(m->bank + dt * m->spin, -.31f, .31f);
    m->rise += dt * (.25f * lift - 124 * m->heave - 11 * m->rise);
    m->heave = clamp(m->heave + dt * m->rise, -.16f, .36f);
    m->yaw += dt * (.041f * torque + push * .045f - 12 * m->yaw);
    m->yaw = clamp(m->yaw, -.105f, .105f);
    m->load = .25f * wet;
    // The center of pressure travels across the hull as each pontoon
    // submerges. Use it to locate both the departing spray and the rebound.
    if (wet > 0) {
        m->contact_x = center_x / wet;
        m->contact_z = center_z / wet;
    }
    if (wet > .12f) {
        if (!m->hit || tick - m->hit > 51) {
            m->hit = tick;
            m->bank_hit = source;
        }
        m->spray = fmaxf(m->spray, saturate(.47f * wet) * (.52f + .48f * saturate(v->speed / 91)));
    }
    m->spray *= .925f;
}
