# -*- coding: utf-8 -*-
"""
gen_avatar.py — render the app icon (from the "App Avatar" design) to PNGs.

A rounded dark-teal tech tile with the faceted navigation-arrow mark, an inner
teal border, and a subtle orbit arc. Rendered once at high resolution and
downscaled (LANCZOS) to every icon size the app + window use.

    python tools/gen_avatar.py
"""
import os
from PIL import Image, ImageDraw

N = 2048                       # master render size (supersampled)
RAD = int(N * 0.22)            # rounded-corner radius
F = N / 400.0                  # 400-viewBox -> pixels


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def vgradient(size, stops):
    # stops: list of (pos0..1, (r,g,b)); vertical top->bottom.
    img = Image.new("RGBA", (size, size))
    px = img.load()
    for y in range(size):
        tt = y / (size - 1)
        # find segment
        c = stops[-1][1]
        for i in range(len(stops) - 1):
            p0, c0 = stops[i]
            p1, c1 = stops[i + 1]
            if p0 <= tt <= p1:
                c = lerp(c0, c1, (tt - p0) / (p1 - p0) if p1 > p0 else 0)
                break
        row = (c[0], c[1], c[2], 255)
        for x in range(size):
            px[x, y] = row
    return img


def P(px, py):
    return (px * F, py * F)


def main():
    base = Image.new("RGBA", (N, N), (0, 0, 0, 0))

    # Rounded tile with a near-vertical dark-teal gradient.
    grad = vgradient(N, [(0.0, (0x0e, 0x1a, 0x24)),
                         (0.6, (0x07, 0x0d, 0x13)),
                         (1.0, (0x05, 0x0a, 0x0f))])
    mask = Image.new("L", (N, N), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, N - 1, N - 1], RAD, fill=255)
    base.paste(grad, (0, 0), mask)

    d = ImageDraw.Draw(base)

    # Orbit arc above the mark (subtle). Bounding box for a circle of r=140
    # centered so the arc crowns the tile.
    cx140, cy140 = 200 * F, 347 * F
    r140 = 140 * F
    d.arc([cx140 - r140, cy140 - r140, cx140 + r140, cy140 + r140],
          start=219, end=321, fill=(0x3e, 0xe6, 0xd0, 110), width=int(3 * F))

    # Faceted navigation arrow.
    apex  = P(200, 84)
    notch = P(200, 258)
    baseL = P(112, 300)
    baseR = P(288, 300)
    d.polygon([apex, notch, baseL], fill=(0x1f, 0x8f, 0x86, 255))   # left (dark)
    d.polygon([apex, notch, baseR], fill=(0x5f, 0xe0, 0xd0, 255))   # right (light)
    d.line([apex, baseL, baseR, apex], fill=(0x3e, 0xe6, 0xd0, 235),
           width=int(3.2 * F), joint="curve")
    # White base dot.
    wr = 10 * F
    wx, wy = P(200, 300)
    d.ellipse([wx - wr, wy - wr, wx + wr, wy + wr], fill=(0xea, 0xf6, 0xf5, 255))

    # Inner teal border, just inside the rounded edge.
    inset = int(N * 0.02)
    d.rounded_rectangle([inset, inset, N - 1 - inset, N - 1 - inset],
                        int(RAD * 0.92), outline=(0x3e, 0xe6, 0xd0, 110),
                        width=int(2.4 * F))

    out_dir = "assets/textures"
    os.makedirs(out_dir, exist_ok=True)
    for sz in (512, 256, 64, 48, 32, 16):
        img = base.resize((sz, sz), Image.LANCZOS)
        path = os.path.join(out_dir, "app_icon_%d.png" % sz)
        img.save(path)
        print("wrote", path)


if __name__ == "__main__":
    main()
