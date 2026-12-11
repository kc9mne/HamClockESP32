#!/usr/bin/env python3
"""Draws the small icons (status, sun/moon, and the credits' tiger and otter) as 8-bit alpha images
for LVGL.

The UI tints them with image_recolor, so one bitmap serves for every state colour.
Usage: python3 -I tools/gen_icons.py main/icons.c
"""
import sys
from pathlib import Path

import numpy as np

SS = 4  # supersampling for smooth edges


def canvas(w, h):
    ys, xs = np.mgrid[0:h * SS, 0:w * SS]
    return (xs + 0.5) / SS, (ys + 0.5) / SS


def downsample(mask, w, h):
    return (mask.reshape(h, SS, w, SS).mean(axis=(1, 3)) * 255).round().astype(np.uint8)


def cloud(w=26, h=18):
    x, y = canvas(w, h)
    m = np.zeros_like(x, dtype=bool)
    # Three bumps on a flat base.
    for cx, cy, r in [(7.5, 11.5, 4.3), (13.5, 7.5, 5.3), (19.5, 10.5, 4.6)]:
        m |= (x - cx) ** 2 + (y - cy) ** 2 <= r * r
    m |= (x >= 7.5) & (x <= 19.5) & (y >= 10) & (y <= 15.8)
    m &= y <= 15.8
    return downsample(m, w, h)


def satellite(w=22, h=22):
    x, y = canvas(w, h)
    # Body with two solar panels, drawn on a 45-degree diagonal.
    cx, cy = w / 2, h / 2
    u = ((x - cx) + (y - cy)) / np.sqrt(2)
    v = (-(x - cx) + (y - cy)) / np.sqrt(2)
    body = (abs(u) <= 2.4) & (abs(v) <= 2.4)
    panels = (abs(v) <= 2.6) & (abs(u) >= 4.2) & (abs(u) <= 10.2)
    arms = (abs(v) <= 0.7) & (abs(u) <= 4.2)
    return downsample(body | panels | arms, w, h)


def sun(w=17, h=17):
    x, y = canvas(w, h)
    cx, cy = w / 2, h / 2
    r = np.hypot(x - cx, y - cy)
    ang = np.arctan2(y - cy, x - cx)
    disk = r <= 3.8
    # Eight short rays, separated from the disk by a small gap.
    ray_dir = np.abs(((ang + np.pi / 8) % (np.pi / 4)) - np.pi / 8) * r <= 0.75
    rays = ray_dir & (r >= 5.3) & (r <= 8.0)
    return downsample(disk | rays, w, h)


MOON_PHASES = 16


def moon(phase, w=17, h=17):
    """Moon at a fraction `phase` of the synodic month (0 new, 0.5 full), lit side as seen from
    the northern hemisphere (waxing on the right). The dark side is kept faintly visible."""
    x, y = canvas(w, h)
    cx, cy, r = w / 2, h / 2, 7.2
    dx, dy = x - cx, y - cy
    disk = dx * dx + dy * dy <= r * r
    half = np.sqrt(np.clip(r * r - dy * dy, 0, None))   # half-width of the disk on this row
    edge = half * np.cos(2 * np.pi * phase)              # where the terminator crosses the row
    lit = (dx >= edge) if phase <= 0.5 else (dx <= -edge)
    alpha = np.where(disk & lit, 1.0, np.where(disk, 0.22, 0.0))
    return (alpha.reshape(h, SS, w, SS).mean(axis=(1, 3)) * 255).round().astype(np.uint8)


def ellipse(x, y, cx, cy, rx, ry):
    return ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2 <= 1


def shade(levels, w, h):
    """levels: list of (mask, alpha) painted in order; later ones win."""
    alpha = np.zeros_like(levels[0][0], dtype=float)
    for m, a in levels:
        alpha = np.where(m, a, alpha)
    return (alpha.reshape(h, SS, w, SS).mean(axis=(1, 3)) * 255).round().astype(np.uint8)


def tiger(w=30, h=28):
    """Tiger face for the credits (KC9MNE): stripes and eyes cut out, a lighter muzzle."""
    x, y = canvas(w, h)
    cx = w / 2
    head = ellipse(x, y, cx, 15.5, 11.5, 10.5)
    ears = ellipse(x, y, cx - 8.5, 6.5, 4.2, 4.2) | ellipse(x, y, cx + 8.5, 6.5, 4.2, 4.2)
    inner_ears = ellipse(x, y, cx - 8.3, 6.8, 2.0, 2.0) | ellipse(x, y, cx + 8.3, 6.8, 2.0, 2.0)
    # Forehead stripes: three short bars; cheek stripes: wedges from the sides.
    fore = ((abs(x - cx) <= 0.8) & (y >= 6.5) & (y <= 10.5)) | \
           ((abs(x - cx + 3.6) <= 0.7) & (y >= 7.5) & (y <= 10.2)) | ((abs(x - cx - 3.6) <= 0.7) & (y >= 7.5) & (y <= 10.2))
    cheeks = np.zeros_like(head)
    for yy in (15.0, 18.5):
        cheeks |= (abs(y - yy) <= 0.75 - (abs(x - cx) - 7) * 0.08) & (abs(x - cx) >= 6.8)
    muzzle = ellipse(x, y, cx - 2.6, 19.5, 3.6, 3.0) | ellipse(x, y, cx + 2.6, 19.5, 3.6, 3.0)
    eyes = ellipse(x, y, cx - 4.6, 13.2, 1.5, 1.8) | ellipse(x, y, cx + 4.6, 13.2, 1.5, 1.8)
    nose = (y >= 16.2) & (y <= 18.2) & (abs(x - cx) <= (18.2 - y) * 0.9 + 0.2)
    return shade([(head | ears, 1.0), (inner_ears, 0.45), (fore | cheeks, 0.0), (muzzle, 0.55),
                  (eyes, 0.0), (nose, 0.0)], w, h)


def otter(w=30, h=28):
    """Otter face for the credits (KO7TER): round head, small ears, a big pale muzzle."""
    x, y = canvas(w, h)
    cx = w / 2
    head = ellipse(x, y, cx, 14.5, 12.0, 10.5)
    ears = ellipse(x, y, cx - 10.2, 8.0, 2.8, 2.6) | ellipse(x, y, cx + 10.2, 8.0, 2.8, 2.6)
    muzzle = ellipse(x, y, cx - 3.0, 18.5, 4.4, 3.6) | ellipse(x, y, cx + 3.0, 18.5, 4.4, 3.6)
    eyes = ellipse(x, y, cx - 5.0, 11.8, 1.6, 1.7) | ellipse(x, y, cx + 5.0, 11.8, 1.6, 1.7)
    nose = ellipse(x, y, cx, 15.6, 2.4, 1.6)
    mouth = (abs(y - 20.2) <= 0.45) & (abs(x - cx) <= 1.6)
    whiskers = np.zeros_like(head)
    for side in (-1, 1):
        for k, dy in enumerate((-0.8, 0.9)):
            whiskers |= (abs((y - 18.0 - dy) - (x - cx) * side * 0.12 * (k * 2 - 1)) <= 0.35) & \
                        (side * (x - cx) >= 7.6) & (side * (x - cx) <= 11.5)
    return shade([(head | ears, 1.0), (muzzle, 0.55), (eyes, 0.0), (nose, 0.0), (mouth, 0.0),
                  (whiskers, 0.0)], w, h)


def emit(name, a):
    h, w = a.shape
    data = ",".join(str(v) for v in a.ravel())
    return [
        f"static const uint8_t {name}_px[{w * h}] = {{{data}}};",
        f"const lv_image_dsc_t {name} = {{",
        f"    .header = {{.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A8, .w = {w}, .h = {h}, .stride = {w}}},",
        f"    .data_size = {w * h},",
        f"    .data = {name}_px,",
        "};",
        "",
    ]


def preview(a):
    for row in a:
        print("".join(" .:-=+*#%@"[min(9, int(v) * 10 // 256)] for v in row))


def main():
    out = Path(sys.argv[1])
    icons = {"icon_cloud": cloud(), "icon_satellite": satellite(), "icon_sun": sun(),
             "icon_tiger": tiger(), "icon_otter": otter()}
    lines = ["// Generated by tools/gen_icons.py. Do not edit.", '#include "icons.h"', ""]
    for name, a in icons.items():
        lines += emit(name, a)
        print(name)
        preview(a)
    # Moon phases, plus a table so the UI can index them.
    for i in range(MOON_PHASES):
        lines += emit(f"icon_moon_{i}", moon(i / MOON_PHASES))
    lines.append(f"const lv_image_dsc_t *const icon_moon_phases[{MOON_PHASES}] = {{")
    lines += [f"    &icon_moon_{i}," for i in range(MOON_PHASES)]
    lines += ["};", ""]
    for i in (0, 2, 4, 8, 12):
        print(f"moon phase {i}/{MOON_PHASES}")
        preview(moon(i / MOON_PHASES))
    out.write_text("\n".join(lines))


if __name__ == "__main__":
    main()
