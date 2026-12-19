# SPDX-License-Identifier: GPL-3.0-only
"""Author the ringed planet, ice and water directly in native PICA texture order."""

import zlib
from math import cos, sin
from pathlib import Path

import numpy as np
from scipy.ndimage import gaussian_filter, map_coordinates

build = Path("build")
build.mkdir(exist_ok=True)
rng = np.random.default_rng(32844)


def sat(x):
    return np.clip(x, 0, 1)


def color(text):
    return np.array(list(bytes.fromhex(text)), dtype=float)


def mix(a, b, u):
    return a + (b - a) * np.asarray(u)[..., None]


def noise(v, u, h, w):
    field = rng.uniform(-1, 1, (h, w))
    return map_coordinates(field, [v * h, u * w], mode="grid-wrap", order=3)


def save(file, im):
    h, w = im.shape[:2]
    c = np.clip(im, 0, 255).astype(np.uint16)
    if im.shape[2] == 3:
        p = ((c[:, :, 0] >> 3) << 11) | ((c[:, :, 1] >> 2) << 5) | (c[:, :, 2] >> 3)
    else:
        p = (
            ((c[:, :, 0] >> 4) << 12)
            | ((c[:, :, 1] >> 4) << 8)
            | ((c[:, :, 2] >> 4) << 4)
            | (c[:, :, 3] >> 4)
        )
    n = np.arange(w * h)
    x = (n >> 6) % (w // 8) * 8 + ((n & 1) | ((n >> 1) & 2) | ((n >> 2) & 4))
    y = (n >> 6) // (w // 8) * 8 + (((n >> 1) & 1) | ((n >> 2) & 2) | ((n >> 3) & 4))
    (build / (file + ".z")).write_bytes(zlib.compress(p[y, x].astype("<u2").tobytes(), 9))


def space():
    # A wide sky texture gives a small amount of headroom for banking.
    y, x = np.mgrid[:512, :1024].astype(float)
    u, v = x / 1024, y / 512
    x = (x + 0.5 - 512) * (192.5 * 2 * np.pi / 1024) + 200
    y = (y + 0.5) * 295 / 512 - 110
    f = noise(v, u, 7, 4) + noise(v, u, 12, 8) * 0.6 + noise(v, u, 25, 17) * 0.3
    p = sat((y + 14) / 135)
    c = mix(color("080e31"), color("1379b0"), sat(p * 1.45 + f * 0.077))
    c = mix(c, color("9afafa"), sat((p - 0.45) * 1.8 + f * 0.055))
    c += np.maximum(0, f[..., None]) ** 2 * color("0b0a23")
    # A colder moon and a blue comet on the far side of the circuit.
    for cx, cy, radius in [(-225, 11, 49), (-289, 45, 11), (650, 2, 16)]:
        sx, sy = (x - cx) / radius, (y - cy) / radius
        rr = np.sqrt(sx * sx + sy * sy)
        zz = np.sqrt(sat(1 - rr * rr))
        face = mix(
            color("112955"), color("4abdec"), sat(-sx * 0.71 - sy * 0.42 + zz * 0.22 + 0.05 * f)
        )
        face += np.exp(-abs(rr - 1) * 14)[..., None] * color("96f1ff")
        c += np.exp(-abs(rr - 1) * 6)[..., None] * color("3c87c4")
        c = mix(c, face, sat((1 - rr) * 100))
    stars = rng.uniform(0, 1, x.shape)
    c += np.where(stars > 0.994, np.exp((stars - 1) * 320) * 145, 0)[..., None]
    for _ in range(114):
        ix, iy = rng.integers(8, 1014), rng.integers(20, 318)
        sub = c[iy - 4 : iy + 5, ix - 4 : ix + 5]
        yy, xx = np.mgrid[-4:5, -4:5]
        sub[:] += np.exp(-(0.8 * xx**2 + 0.35 * yy**2))[..., None] * rng.uniform(100, 310)
    # Perspective Moon and ring plane, including a shadow on the disc.
    a = -0.315
    dx = x - 162
    dy = y - 39
    q = (dx * cos(a) + dy * sin(a)) / 89
    t = (-dx * sin(a) + dy * cos(a)) / 89
    r = np.sqrt(q * q + t * t)
    z = np.sqrt(sat(1 - r * r))
    band = np.arcsin(np.clip(t * 0.85 + z * 0.50, -0.999, 0.999))
    haze = noise(v, u, 32, 16) * 0.024 + noise(v, u, 12, 14) * 0.06 + noise(v, u, 128, 24) * 0.007
    b = band + haze
    sw = (
        np.sin(b * 46) * 0.18
        + np.sin(b * 115) * 0.065
        + np.cos(b * 11) * 0.33
        + np.cos(b * 25) * 0.18
        + np.sin(b * 320) * 0.05
    )
    shade = sat(q * 0.8 - t * 0.43 + z * 0.04 + 0.29)
    cold = mix(color("192557"), color("4d619c"), sat(0.53 + sw * 0.44 + z * 0.25))
    warm = mix(color("b86274"), color("ffebbf"), sat(0.54 + sw * 0.74))
    disc = mix(cold, warm, sat(shade**0.92))
    disc = mix(disc, color("201844"), sat((0.3 - shade) * 1.9) * z**0.8)
    disc += color("ffcc99") * (sat(shade) * sat(1 - z) ** 2)[..., None]
    disc *= (1 - 0.46 * sat((0.115 - abs(t - 0.146 * z + 0.005 * q)) * 50) * sat((0.85 - q) * 2))[
        ..., None
    ]
    edge = np.exp(-abs(1 - r) * 66)
    c += ((np.exp(-abs(r - 1) * 11) * 0.43 + edge * 0.78) * (0.3 + sat(q + 0.3)))[
        ..., None
    ] * color("bfedff")
    c = mix(c, disc, sat((1 - r) * 160))
    c += (np.exp(-abs(r - 1) * 78) * (0.6 + shade * 0.6))[..., None] * color("c6eeff")
    # Fine ice lanes with broad clear gaps and a bright sunlit rim.
    R = np.sqrt(q * q + ((t - 0.015) / 0.195) ** 2)
    lane = np.zeros_like(x)
    for inner, outer, opacity in [
        (1.17, 1.20, 0.28),
        (1.24, 1.51, 0.59),
        (1.52, 1.84, 0.95),
        (1.86, 1.89, 0.7),
        (1.96, 2.09, 0.85),
        (2.095, 2.35, 0.43),
        (2.42, 2.45, 0.7),
        (2.68, 2.695, 0.45),
    ]:
        lane += sat((np.minimum(R - inner, outer - R) + 0.007) * 110) * opacity
    lane *= (
        0.69
        + 0.18 * np.sin(R * 204)
        + 0.09 * np.sin(R * 75)
        + 0.06 * np.sin(R * 617)
        + rng.random(x.shape) * 0.15
    )
    lane *= np.where((r < 1) & (t < 0), 0, 1)
    ice = mix(color("82acdb"), color("fff2cd"), sat((q + 0.77) * 0.67))
    c = mix(c, ice * 1.25, sat(lane))
    c += color("92d5ff") * gaussian_filter(lane, 5)[..., None] * 0.32
    # A narrow blue limb and two late afternoon suns.
    for sx, sy, radius in [(321, 50, 7.0), (345, 44, 1.65)]:
        d = np.hypot(x - sx, y - sy) / radius
        c += (np.exp(-d * 0.42) * 0.53 + sat((1 - d) * 16) + np.exp(-abs(d - 1) * 3) * 0.6)[
            ..., None
        ] * color("ffb254")
        c += np.exp(-d * 1.7)[..., None] * color("ffedbf") * 4
        c += np.exp(-abs(y - sy) * 0.72 - abs(x - sx) * 0.017)[..., None] * color("ffae44") * 0.81
    c = mix(c, color("b4eefe"), sat((y - 56) / 58) ** 1.56 * 0.89)
    c += np.exp(-abs(y - 98) / 24 - abs(x - 324) / 145)[..., None] * color("ffdf85") * 0.47
    c += rng.uniform(-3, 3, x.shape)[..., None]
    save("sky", gaussian_filter(c, (0.48, 0.29, 0)))
    return c


if __name__ == "__main__":
    space()
