#!/usr/bin/env python3
"""
Generates a high-resolution multi-size Windows 11 desktop/app icon
(assets/recko_mr303.ico) featuring the exact geometric [R] RECKO hardware emblem
and wordmark on a crisp rounded dark-chassis & silver-header hardware tile.
"""
import os
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ASSETS_DIR = os.path.join(SCRIPT_DIR, "..", "assets")
os.makedirs(ASSETS_DIR, exist_ok=True)

FONT_BOLD = "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"


def draw_recko_emblem_and_wordmark(draw, x0, y0, h, ink, bg):
    """Exact matching geometric [R] square emblem + bold squared RECKO wordmark."""
    s = h
    sw = max(3, int(round(s * 0.11)))
    draw.rounded_rectangle([x0, y0, x0 + s, y0 + s], radius=s * 0.09, outline=ink, width=sw)
    ix0, iy0 = x0 + s * 0.23, y0 + s * 0.19
    ix1, iy1 = x0 + s * 0.77, y0 + s * 0.81
    ym = (iy0 + iy1) * 0.50
    stem = s * 0.15
    draw.rectangle([ix0, iy0, ix0 + stem, iy1], fill=ink)
    draw.rounded_rectangle([ix0, iy0, ix1, ym + s * 0.06], radius=s * 0.08, outline=ink, width=max(2, int(round(sw * 0.92))))
    draw.line([(ix0 + stem * 1.1, ym + s * 0.02), (ix1 - s * 0.02, iy1 - s * 0.02)], fill=ink, width=max(2, int(round(sw * 1.15))))

    bx = x0 + s * 1.16
    lw = s * 0.82
    gap = s * 0.12
    t = s * 0.22
    r = s * 0.13

    def draw_R(x):
        draw.rounded_rectangle([x, y0, x + lw * 0.96, y0 + s * 0.56], radius=r, fill=ink)
        draw.rectangle([x, y0 + s * 0.42, x + t, y0 + s], fill=ink)
        draw.rectangle([x + t, y0 + t * 0.88, x + lw * 0.96 - t * 0.92, y0 + s * 0.44], fill=bg)
        draw.polygon([
            (x + t * 1.45, y0 + s * 0.52),
            (x + t * 2.50, y0 + s * 0.52),
            (x + lw, y0 + s),
            (x + lw - t * 1.15, y0 + s)
        ], fill=ink)

    def draw_E(x):
        draw.rounded_rectangle([x, y0, x + lw * 0.92, y0 + s], radius=r, fill=ink)
        draw.rectangle([x + t, y0 + t * 0.90, x + lw + 2, y0 + s * 0.41], fill=bg)
        draw.rectangle([x + t, y0 + s * 0.59, x + lw + 2, y0 + s - t * 0.90], fill=bg)
        draw.rectangle([x + lw * 0.78, y0 + s * 0.40, x + lw + 2, y0 + s * 0.60], fill=bg)

    def draw_C(x):
        draw.rounded_rectangle([x, y0, x + lw * 0.95, y0 + s], radius=r * 1.35, fill=ink)
        draw.rounded_rectangle([x + t, y0 + t * 0.90, x + lw + 2, y0 + s - t * 0.90], radius=r * 0.45, fill=bg)

    def draw_K(x):
        draw.rectangle([x, y0, x + t, y0 + s], fill=ink)
        draw.polygon([
            (x + t * 0.90, y0 + s * 0.52),
            (x + lw - t * 1.05, y0),
            (x + lw, y0),
            (x + t * 1.95, y0 + s * 0.52)
        ], fill=ink)
        draw.polygon([
            (x + t * 1.05, y0 + s * 0.46),
            (x + t * 2.15, y0 + s * 0.46),
            (x + lw, y0 + s),
            (x + lw - t * 1.12, y0 + s)
        ], fill=ink)

    def draw_O(x):
        draw.rounded_rectangle([x, y0, x + lw, y0 + s], radius=r * 1.4, fill=ink)
        draw.rounded_rectangle([x + t, y0 + t * 0.90, x + lw - t, y0 + s - t * 0.90], radius=r * 0.5, fill=bg)

    draw_R(bx)
    draw_E(bx + (lw + gap) * 1)
    draw_C(bx + (lw + gap) * 2)
    draw_K(bx + (lw + gap) * 3)
    draw_O(bx + (lw + gap) * 4)


def make_icon_master(size=1024):
    """Render super-sampled 1024x1024 rounded Windows 11 hardware icon featuring [R] RECKO."""
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)

    pad = int(size * 0.045)
    rad = int(size * 0.19)
    x0, y0, x1, y1 = pad, pad, size - pad, size - pad

    # 1. Outer charcoal ABS chassis bevel
    d.rounded_rectangle([x0, y0, x1, y1], radius=rad, fill=(24, 25, 28, 255), outline=(64, 68, 74, 255), width=int(size * 0.014))

    # 2. Inner bright silver-white hardware faceplate top zone (matches faceplate header!)
    in_pad = int(size * 0.088)
    in_rad = int(size * 0.145)
    ix0, iy0, ix1, iy1 = in_pad, in_pad, size - in_pad, size - in_pad

    # Clip rounded inner tile using mask for ultra-crisp edges
    tile = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    td = ImageDraw.Draw(tile)
    # Upper brushed silver-white header zone (top 54%)
    td.rectangle([ix0, iy0, ix1, int(size * 0.57)], fill=(242, 244, 242, 255))
    # Subtle horizontal brushed metallic lines on top white-silver bar
    for yy in range(iy0, int(size * 0.57), 6):
        c = 236 if ((yy // 6) % 2 == 0) else 245
        td.line([(ix0, yy), (ix1, yy)], fill=(c, c + 1, c, 255), width=2)

    # Lower deep satin black control deck (bottom 43%)
    td.rectangle([ix0, int(size * 0.57), ix1, iy1], fill=(16, 17, 20, 255))
    # Iconic crimson hardware divider stripe
    stripe_h = int(size * 0.026)
    td.rectangle([ix0, int(size * 0.56), ix1, int(size * 0.56) + stripe_h], fill=(176, 24, 46, 255))

    # Draw prominent [R] RECKO emblem + wordmark centered in the crisp silver-white upper zone!
    # Total width of draw_recko_emblem_and_wordmark is h * (1.16 + 5*0.82 + 4*0.12) = h * 5.74
    usable_w = (ix1 - ix0) * 0.88
    logo_h = usable_w / 5.74
    logo_w = logo_h * 5.74
    lx = (ix0 + ix1 - logo_w) * 0.5
    ly = iy0 + ((int(size * 0.56) - iy0) - logo_h) * 0.52
    draw_recko_emblem_and_wordmark(td, lx, ly, logo_h, ink=(20, 21, 24, 255), bg=(242, 244, 242, 255))

    # Draw glowing warm amber-orange LED pad trio + bold "MR303" on the bottom black deck!
    pad_y0 = int(size * 0.655)
    pad_y1 = int(size * 0.835)
    # 3 glowing olive/orange SP-303 micro pads on left, bold MR303 red LED text on right
    font_mr = ImageFont.truetype(FONT_BOLD, int(size * 0.145))
    text = "MR303"
    bb = td.textbbox((0, 0), text, font=font_mr)
    tw, th = bb[2] - bb[0], bb[3] - bb[1]
    tx = (ix0 + ix1 - tw) * 0.5 - bb[0]
    ty = (int(size * 0.585) + iy1 - th) * 0.5 - bb[1]
    # Subtle red LED glow behind MR303
    td.text((tx, ty + 4), text, font=font_mr, fill=(90, 12, 20, 255))
    td.text((tx, ty), text, font=font_mr, fill=(255, 58, 42, 255))

    # Apply rounded mask to inner tile
    mask = Image.new("L", (size, size), 0)
    md = ImageDraw.Draw(mask)
    md.rounded_rectangle([ix0, iy0, ix1, iy1], radius=in_rad, fill=255)
    img.paste(tile, (0, 0), mask)

    # Crisp inner metallic rim highlight
    d.rounded_rectangle([ix0, iy0, ix1, iy1], radius=in_rad, outline=(96, 100, 108, 190), width=int(size * 0.008))

    return img


def main():
    master = make_icon_master(1024)
    preview_path = "/tmp/recko_icon_preview.png"
    master.resize((256, 256), Image.Resampling.LANCZOS).save(preview_path)

    ico_path = os.path.join(ASSETS_DIR, "recko_mr303.ico")
    sizes = [(256, 256), (128, 128), (64, 64), (48, 48), (32, 32), (16, 16)]
    master.save(ico_path, format="ICO", sizes=sizes)
    print(f"Saved multi-resolution Windows icon: {ico_path} ({os.path.getsize(ico_path)} bytes)")


if __name__ == "__main__":
    main()
