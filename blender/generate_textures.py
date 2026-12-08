#!/usr/bin/env python3
"""
Generates high-resolution 1:1 silkscreen, brushed-metal, roughness, metallic,
and button-cap textures for the BOSS SP-303 Dr. Sample Blender 3D model,
plus exports C++ header src/ui/sp303_layout.h.
"""
import os
import math
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter
from sp303_spec import CANVAS_W, CANVAS_H, KNOBS, PEAK_LED, DISPLAY_RECT, CONTROLS, EXTRA_CONTROLS, MFX_LIST_COLS

OUT_DIR = os.path.join(os.path.dirname(__file__), "textures")
os.makedirs(OUT_DIR, exist_ok=True)

# Work at 2x resolution for ultra-crisp silkscreen & anti-aliasing
TW = 2048
TH = int(round(TW * CANVAS_H / CANVAS_W))  # ~2950

FONT_BOLD = "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"
FONT_REG  = "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"
FONT_DEJA = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"

def load_font(path, size):
    return ImageFont.truetype(path, max(6, int(round(size))))

def px(nx): return nx * TW
def py(ny): return ny * TH

def draw_centered_text(draw, cx, cy, text, font, fill, tracking=0.0):
    if tracking == 0.0:
        bbox = draw.textbbox((0, 0), text, font=font)
        tw = bbox[2] - bbox[0]
        th = bbox[3] - bbox[1]
        draw.text((cx - tw / 2 - bbox[0], cy - th / 2 - bbox[1]), text, font=font, fill=fill)
    else:
        widths = [draw.textbbox((0, 0), ch, font=font)[2] for ch in text]
        total_w = sum(widths) + tracking * (len(text) - 1)
        bbox_all = draw.textbbox((0, 0), text, font=font)
        th = bbox_all[3] - bbox_all[1]
        x = cx - total_w / 2
        y = cy - th / 2 - bbox_all[1]
        for ch, w in zip(text, widths):
            draw.text((x, y), ch, font=font, fill=fill)
            x += w + tracking

def draw_rounded_rect(draw, x0, y0, x1, y1, r, fill=None, outline=None, width=1):
    draw.rounded_rectangle([x0, y0, x1, y1], radius=r, fill=fill, outline=outline, width=width)

def draw_recko_logo(draw, x0, y0, h):
    """Draw the bold geometric square [R] emblem + squared RECKO wordmark."""
    ink = (26, 26, 30, 255)
    bg = (244, 246, 245, 255)
    # Square emblem with stylized geometric 'R'
    s = h
    sw = max(2, int(s * 0.11))
    draw.rounded_rectangle([x0, y0, x0 + s, y0 + s], radius=s * 0.08, outline=ink, width=sw)
    ix0, iy0 = x0 + s * 0.23, y0 + s * 0.19
    ix1, iy1 = x0 + s * 0.77, y0 + s * 0.81
    ym = (iy0 + iy1) * 0.50
    stem = s * 0.15
    draw.rectangle([ix0, iy0, ix0 + stem, iy1], fill=ink)
    draw.rounded_rectangle([ix0, iy0, ix1, ym + s * 0.06], radius=s * 0.08, outline=ink, width=int(sw * 0.92))
    draw.line([(ix0 + stem * 1.1, ym + s * 0.02), (ix1 - s * 0.02, iy1 - s * 0.02)], fill=ink, width=int(sw * 1.15))

    # Geometric squared letters R E C K O matching original vintage hardware proportion
    bx = x0 + s * 1.18
    lw = s * 0.84
    gap = s * 0.13
    t = s * 0.22
    r = s * 0.13

    def draw_R(x):
        draw.rounded_rectangle([x, y0, x + lw * 0.96, y0 + s * 0.56], radius=r, fill=ink)
        draw.rectangle([x, y0 + s * 0.42, x + t, y0 + s], fill=ink)
        # Inner bowl hole
        draw.rectangle([x + t, y0 + t * 0.88, x + lw * 0.96 - t * 0.92, y0 + s * 0.44], fill=bg)
        # Diagonal leg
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
        # Trim middle bar slightly shorter
        draw.rectangle([x + lw * 0.78, y0 + s * 0.40, x + lw + 2, y0 + s * 0.60], fill=bg)

    def draw_C(x):
        draw.rounded_rectangle([x, y0, x + lw * 0.95, y0 + s], radius=r * 1.35, fill=ink)
        draw.rounded_rectangle([x + t, y0 + t * 0.90, x + lw + 2, y0 + s - t * 0.90], radius=r * 0.45, fill=bg)

    def draw_K(x):
        draw.rectangle([x, y0, x + t, y0 + s], fill=ink)
        # Upper diagonal arm
        draw.polygon([
            (x + t * 0.90, y0 + s * 0.52),
            (x + lw - t * 1.05, y0),
            (x + lw, y0),
            (x + t * 1.95, y0 + s * 0.52)
        ], fill=ink)
        # Lower diagonal leg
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

def draw_eurostile_digit(draw, cx, cy, digit_str, h, fill):
    """Draw chunky squared-off SP-303 pad numerals 1-8 matching hardware Eurostile Bold."""
    w = h * 0.72
    x0, y0 = cx - w / 2, cy - h / 2
    x1, y1 = cx + w / 2, cy + h / 2
    t = h * 0.22
    ym = cy
    r = h * 0.08

    if digit_str == "1":
        # Vertical stem + top-left serif
        sx = cx - t * 0.42
        draw.rectangle([sx, y0, sx + t * 1.05, y1], fill=fill)
        draw.polygon([(sx - t * 0.7, y0 + t * 0.75), (sx, y0), (sx, y0 + t * 0.95), (sx - t * 0.7, y0 + t * 1.35)], fill=fill)
        return

    # Use crisp rounded segments for 2-8 so they look authentically squared-off!
    def bar_top():    draw.rounded_rectangle([x0, y0, x1, y0 + t], radius=r, fill=fill)
    def bar_mid():    draw.rounded_rectangle([x0, ym - t * 0.5, x1, ym + t * 0.5], radius=r, fill=fill)
    def bar_bot():    draw.rounded_rectangle([x0, y1 - t, x1, y1], radius=r, fill=fill)
    def bar_tl():     draw.rounded_rectangle([x0, y0, x0 + t, ym + t * 0.4], radius=r, fill=fill)
    def bar_tr():     draw.rounded_rectangle([x1 - t, y0, x1, ym + t * 0.4], radius=r, fill=fill)
    def bar_bl():     draw.rounded_rectangle([x0, ym - t * 0.4, x0 + t, y1], radius=r, fill=fill)
    def bar_br():     draw.rounded_rectangle([x1 - t, ym - t * 0.4, x1, y1], radius=r, fill=fill)

    if digit_str == "2":
        bar_top(); bar_tr(); bar_mid(); bar_bl(); bar_bot()
    elif digit_str == "3":
        bar_top(); bar_tr(); bar_mid(); bar_br(); bar_bot()
    elif digit_str == "4":
        bar_tl(); bar_mid(); bar_tr(); bar_br()
    elif digit_str == "5":
        bar_top(); bar_tl(); bar_mid(); bar_br(); bar_bot()
    elif digit_str == "6":
        bar_top(); bar_tl(); bar_mid(); bar_bl(); bar_br(); bar_bot()
    elif digit_str == "7":
        bar_top(); bar_tr(); bar_br()
        # Slight top-left lip
        draw.rectangle([x0, y0, x0 + t * 0.85, y0 + t * 1.3], fill=fill)
    elif digit_str == "8":
        bar_top(); bar_tl(); bar_tr(); bar_mid(); bar_bl(); bar_br(); bar_bot()

def make_brushed_aluminum(w, h):
    """Procedural horizontal hairline brushed stainless/aluminum texture."""
    rng = np.random.default_rng(303)
    # Fine horizontal streaks: low horizontal freq noise + high vertical freq noise
    row_noise = rng.normal(0.0, 1.0, (h, 1)).astype(np.float32)
    fine = rng.normal(0.0, 1.0, (h, w // 8)).astype(np.float32)
    fine_img = Image.fromarray(np.clip((fine * 28 + 128), 0, 255).astype(np.uint8), mode="L")
    fine_stretched = np.array(fine_img.resize((w, h), Image.Resampling.BILINEAR), dtype=np.float32) - 128.0

    # Micro scratches
    micro = rng.normal(0.0, 1.0, (h, w // 32)).astype(np.float32)
    micro_img = Image.fromarray(np.clip((micro * 42 + 128), 0, 255).astype(np.uint8), mode="L")
    micro_stretched = np.array(micro_img.resize((w, h), Image.Resampling.BILINEAR), dtype=np.float32) - 128.0

    # Subtle natural overhead studio gradient (brighter top/mid, softly shaded toward bottom like Screenshot_(394).png)
    yv = np.linspace(0.0, 1.0, h, dtype=np.float32)[:, None]
    xv = np.linspace(-1.0, 1.0, w, dtype=np.float32)[None, :]
    grad = 16.0 * (1.0 - yv * 1.35) - 5.0 * (xv ** 2)

    base = 198.0 + grad + row_noise * 4.8 + fine_stretched * 0.30 + micro_stretched * 0.36
    # Warm natural nickel/champagne brushed aluminum tint matching Screenshot_(394).png
    r = np.clip(base * 1.015, 0, 255).astype(np.uint8)
    g = np.clip(base * 1.005, 0, 255).astype(np.uint8)
    b = np.clip(base * 0.955, 0, 255).astype(np.uint8)
    rgb = np.stack([r, g, b], axis=2)

    # Roughness map (0.34 - 0.48 range for smooth even metallic satin without blown-out center hotspot)
    rough = np.clip(110.0 - row_noise * 6.0 - fine_stretched * 0.25, 82, 148).astype(np.uint8)
    return Image.fromarray(rgb, mode="RGB"), Image.fromarray(rough, mode="L")

def generate_faceplate_textures():
    print(f"Generating faceplate textures at {TW}x{TH}...")
    alu_rgb, rough_l = make_brushed_aluminum(TW, TH)
    img = alu_rgb.convert("RGBA")
    rough = rough_l.copy()
    metal = Image.new("L", (TW, TH), 196)  # Realistic satin brushed aluminum

    d = ImageDraw.Draw(img)
    dr = ImageDraw.Draw(rough)
    dm = ImageDraw.Draw(metal)

    # Exact colors measured from Screenshot_(394).png
    C_WHITE_BAR  = (244, 246, 245, 255)
    C_DARK_PANEL = (12, 13, 14, 255)
    C_BOSS_RED   = (164, 22, 44, 255)   # Deep rich crimson
    C_TICK_RED   = (178, 36, 52, 255)
    C_WHITE_INK  = (232, 232, 226, 255)
    C_DARK_INK   = (20, 20, 22, 255)
    C_BANK_BOX   = (16, 16, 18, 255)

    # 1. Top bright silver-white header bar (y=0.045..0.087)
    hx0, hy0, hx1, hy1 = px(0.062), py(0.045), px(0.931), py(0.087)
    d.rectangle([hx0, hy0, hx1, hy1], fill=C_WHITE_BAR)
    dr.rectangle([hx0, hy0, hx1, hy1], fill=92)
    dm.rectangle([hx0, hy0, hx1, hy1], fill=18)

    # RECKO logo (left)
    draw_recko_logo(d, px(0.112), py(0.052), py(0.025))

    # Mr. Recko + MR303 (right)
    f_mr = load_font(FONT_REG, py(0.0235))
    f_model = load_font(FONT_BOLD, py(0.0245))
    draw_centered_text(d, px(0.618), py(0.0665), "Mr. Recko", f_mr, (30, 31, 34, 255), tracking=1.0)
    draw_centered_text(d, px(0.818), py(0.0665), "MR303", f_model, (18, 19, 22, 255), tracking=1.0)

    # 2. Upper Deep-Black Satin Polycarbonate Control Panel (x=0.112..0.878, y=0.087..0.433)
    px0, py0, px1, py1 = px(0.112), py(0.087), px(0.878), py(0.433)
    d.rectangle([px0, py0, px1, py1], fill=C_DARK_PANEL)
    dr.rectangle([px0, py0, px1, py1], fill=72)
    dm.rectangle([px0, py0, px1, py1], fill=0)

    # Subtle vertical hairline divider between VOLUME and EFFECTS CONTROL
    d.line([(px(0.300), py(0.095)), (px(0.300), py(0.254))], fill=(72, 74, 78, 255), width=2)

    # EFFECTS CONTROL red banner line + label
    ec_y = py(0.0965)
    d.line([(px(0.316), ec_y), (px(0.464), ec_y)], fill=C_BOSS_RED, width=5)
    d.line([(px(0.712), ec_y), (px(0.864), ec_y)], fill=C_BOSS_RED, width=5)
    f_ec = load_font(FONT_BOLD, py(0.0145))
    draw_centered_text(d, px(0.588), ec_y, "EFFECTS CONTROL", f_ec, C_BOSS_RED, tracking=1.2)

    # VOLUME & CTRL 1/2/3 titles
    f_vol = load_font(FONT_BOLD, py(0.0155))
    f_ctl = load_font(FONT_BOLD, py(0.0122))
    f_sub = load_font(FONT_BOLD, py(0.0112))
    f_tiny = load_font(FONT_BOLD, py(0.0098))

    draw_centered_text(d, px(0.207), py(0.102), "VOLUME", f_vol, C_WHITE_INK, tracking=1.0)
    draw_centered_text(d, px(0.402), py(0.110), "CTRL 1", f_ctl, C_WHITE_INK)
    draw_centered_text(d, px(0.591), py(0.110), "CTRL 2", f_ctl, C_WHITE_INK)
    draw_centered_text(d, px(0.778), py(0.110), "CTRL 3/MFX", f_ctl, C_WHITE_INK)

    # Radial Tick Rings around each knob (-135° to +135° where 0° = 12 o'clock)
    for kb in KNOBS:
        kcx, kcy = px(kb["cx"]), py(kb["cy"])
        r_in  = px(0.068)
        r_out = px(0.082)
        if kb["style"] == "volume":
            # 11 dots/ticks around volume knob in crisp white
            for i in range(11):
                ang = math.radians(-135.0 + i * 27.0 - 90.0)
                if i in (0, 5, 10):
                    r0, r1 = r_in * 1.02, r_out * 1.06
                    d.line([(kcx + math.cos(ang)*r0, kcy + math.sin(ang)*r0),
                            (kcx + math.cos(ang)*r1, kcy + math.sin(ang)*r1)], fill=C_WHITE_INK, width=5)
                else:
                    rm = (r_in + r_out) * 0.51
                    rr = 5
                    cx_d, cy_d = kcx + math.cos(ang)*rm, kcy + math.sin(ang)*rm
                    d.ellipse([cx_d - rr, cy_d - rr, cx_d + rr, cy_d + rr], fill=C_WHITE_INK)
            draw_centered_text(d, kcx - px(0.063), kcy + py(0.056), "MIN", f_tiny, C_WHITE_INK)
            draw_centered_text(d, kcx + px(0.063), kcy + py(0.056), "MAX", f_tiny, C_WHITE_INK)
        else:
            # 25 red ticks + white major ticks at min/center/max
            for i in range(25):
                ang = math.radians(-135.0 + i * (270.0 / 24.0) - 90.0)
                is_major = (i in (0, 12, 24))
                r0 = r_in * 1.01
                r1 = r_out * (1.07 if is_major else 1.01)
                col = C_WHITE_INK if is_major else C_TICK_RED
                w_line = 5 if is_major else 4
                d.line([(kcx + math.cos(ang)*r0, kcy + math.sin(ang)*r0),
                        (kcx + math.cos(ang)*r1, kcy + math.sin(ang)*r1)], fill=col, width=w_line)

    # Sub-labels under CTRL 1, 2, 3 and PEAK
    ctrl_subs = [
        (0.402, "CUTOFF",    "TIME/START"),
        (0.591, "RESONANCE", "BPM/END"),
        (0.778, "DRIVE",     "LEVEL"),
    ]
    for cx_n, top_lbl, bot_lbl in ctrl_subs:
        draw_centered_text(d, px(cx_n), py(0.240), top_lbl, f_sub, C_WHITE_INK)
        d.line([(px(cx_n - 0.044), py(0.247)), (px(cx_n + 0.044), py(0.247))], fill=(210, 212, 218, 255), width=2)
        draw_centered_text(d, px(cx_n), py(0.2535), bot_lbl, f_tiny, C_WHITE_INK)
    draw_centered_text(d, px(PEAK_LED["cx"]), py(0.2535), "PEAK", f_tiny, C_WHITE_INK)

    # Horizontal white rule separating knobs from Display / DSP Effects / Sample Edit
    d.line([(px(0.124), py(0.2625)), (px(0.866), py(0.2625))], fill=C_WHITE_INK, width=5)

    # Section Headers
    f_hdr = load_font(FONT_BOLD, py(0.0140))
    draw_centered_text(d, px(0.241), py(0.2735), "BPM/VALUE", f_hdr, C_WHITE_INK, tracking=0.8)
    draw_centered_text(d, px(0.549), py(0.2735), "DSP EFFECTS", f_hdr, C_WHITE_INK, tracking=0.8)
    draw_centered_text(d, px(0.797), py(0.2735), "SAMPLE EDIT", f_hdr, C_WHITE_INK, tracking=0.5)

    # Vertical white divider between DSP EFFECTS and SAMPLE EDIT
    d.line([(px(0.728), py(0.281)), (px(0.728), py(0.362))], fill=C_WHITE_INK, width=5)

    # Horizontal white rule above MFX 1-21 list + MFX pointer arrow under MFX button
    d.line([(px(0.124), py(0.3735)), (px(0.866), py(0.3735))], fill=C_WHITE_INK, width=4)
    # Little vertical tick down from MFX button to MFX list
    d.line([(px(0.438), py(0.362)), (px(0.438), py(0.3735))], fill=C_WHITE_INK, width=5)

    # MFX 1-21 Legend Table (6 columns)
    f_mfx = load_font(FONT_BOLD, py(0.0086))
    col_xs = [0.128, 0.245, 0.386, 0.487, 0.629, 0.761]
    row_ys = [0.3845, 0.3970, 0.4095, 0.4220]
    for ci, col in enumerate(MFX_LIST_COLS):
        for ri, text in enumerate(col):
            d.text((px(col_xs[ci]), py(row_ys[ri]) - py(0.0045)), text, font=f_mfx, fill=C_WHITE_INK)

    # 3. PATTERN SEQUENCER Red Rounded Banner (x=0.112..0.713, y=0.456..0.500)
    draw_rounded_rect(d, px(0.112), py(0.4555), px(0.713), py(0.5005), r=px(0.012), fill=C_BOSS_RED)
    dr.rounded_rectangle([px(0.112), py(0.4555), px(0.713), py(0.5005)], radius=px(0.012), fill=95)
    dm.rounded_rectangle([px(0.112), py(0.4555), px(0.713), py(0.5005)], radius=px(0.012), fill=15)

    f_pseq = load_font(FONT_BOLD, py(0.0135))
    draw_centered_text(d, px(0.205), py(0.471), "PATTERN", f_pseq, C_WHITE_INK, tracking=0.8)
    draw_centered_text(d, px(0.224), py(0.485), "SEQUENCER", f_pseq, C_WHITE_INK, tracking=0.6)

    # White CTRL 3 pill bar connecting LENGTH & QUANTIZE inside red banner
    draw_rounded_rect(d, px(0.440), py(0.4665), px(0.620), py(0.4895), r=px(0.006), fill=C_WHITE_BAR)
    f_c3 = load_font(FONT_BOLD, py(0.0085))
    draw_centered_text(d, px(0.472), py(0.478), "CTRL 3", f_c3, C_DARK_INK)

    # CTRL 2 = BPM ADJ below Pattern Sequencer banner
    f_lbl_sm = load_font(FONT_BOLD, py(0.0092))
    draw_centered_text(d, px(0.515), py(0.509), "CTRL 2 = BPM ADJ", f_lbl_sm, C_DARK_INK)

    # EFFECT GRAB above TAP TEMPO
    draw_centered_text(d, px(0.827), py(0.4535), "EFFECT GRAB", f_lbl_sm, C_DARK_INK)

    # 4. SAMPLE MODE Row Graphics
    # Labels above CANCEL & REMAIN
    draw_centered_text(d, px(0.162), py(0.540), "PATTERN STOP", f_lbl_sm, C_DARK_INK)
    draw_centered_text(d, px(0.273), py(0.540), "CURRENT PAD", f_lbl_sm, C_DARK_INK)

    # ● LONG / ◎ LO-FI indicator legend above LONG/LO-FI
    f_ll = load_font(FONT_BOLD, py(0.0082))
    d.ellipse([px(0.353), py(0.523), px(0.363), py(0.530)], fill=C_BOSS_RED)
    d.text((px(0.368), py(0.5215)), "LONG", font=f_ll, fill=C_DARK_INK)
    # Blinking dot icon
    d.ellipse([px(0.354), py(0.534), px(0.362), py(0.540)], outline=C_BOSS_RED, width=3)
    d.text((px(0.368), py(0.5325)), "LO-FI", font=f_ll, fill=C_DARK_INK)

    # SAMPLE MODE Red Header + Red Rounded Frame
    f_sm = load_font(FONT_BOLD, py(0.0128))
    draw_centered_text(d, px(0.605), py(0.534), "SAMPLE MODE", f_sm, C_BOSS_RED, tracking=0.8)
    d.line([(px(0.456), py(0.534)), (px(0.522), py(0.534))], fill=C_BOSS_RED, width=4)
    d.line([(px(0.688), py(0.534)), (px(0.870), py(0.534))], fill=C_BOSS_RED, width=4)

    draw_rounded_rect(d, px(0.333), py(0.5425), px(0.878), py(0.5815), r=px(0.010), fill=C_BOSS_RED)
    dr.rounded_rectangle([px(0.333), py(0.5425), px(0.878), py(0.5815)], radius=px(0.010), fill=95)
    dm.rounded_rectangle([px(0.333), py(0.5425), px(0.878), py(0.5815)], radius=px(0.010), fill=15)

    # 5. SAMPLING + MARK + BANK Row Graphics
    draw_centered_text(d, px(0.328), py(0.5935), "SAMPLING", f_sm, C_BOSS_RED, tracking=0.8)
    # Red thick outline around REC + black bridge to RE-SAMPLE
    draw_rounded_rect(d, px(0.221), py(0.601), px(0.325), py(0.651), r=px(0.010), fill=C_BOSS_RED)
    dr.rounded_rectangle([px(0.221), py(0.601), px(0.325), py(0.651)], radius=px(0.010), fill=95)
    dm.rounded_rectangle([px(0.221), py(0.601), px(0.325), py(0.651)], radius=px(0.010), fill=15)
    d.rectangle([px(0.324), py(0.612), px(0.342), py(0.640)], fill=C_DARK_INK)
    draw_centered_text(d, px(0.273), py(0.6585), "PATTERN REC", f_lbl_sm, C_BOSS_RED)

    # START POINT / END POINT above & below MARK
    draw_centered_text(d, px(0.494), py(0.5975), "START POINT", f_lbl_sm, C_DARK_INK)
    draw_centered_text(d, px(0.494), py(0.6570), "END POINT", f_lbl_sm, C_DARK_INK)

    # BANK Black Rounded Surround + Vertical White Divider + Labels
    draw_centered_text(d, px(0.716), py(0.5935), "BANK", f_sm, C_DARK_INK, tracking=1.0)
    draw_rounded_rect(d, px(0.555), py(0.6015), px(0.878), py(0.6505), r=px(0.011), fill=C_BANK_BOX)
    dr.rounded_rectangle([px(0.555), py(0.6015), px(0.878), py(0.6505)], radius=px(0.011), fill=135)
    dm.rounded_rectangle([px(0.555), py(0.6015), px(0.878), py(0.6505)], radius=px(0.011), fill=12)
    # White vertical separator between B and C
    d.line([(px(0.7155), py(0.608)), (px(0.7155), py(0.644))], fill=C_WHITE_INK, width=7)
    draw_centered_text(d, px(0.632), py(0.6575), "INTERNAL", f_lbl_sm, C_DARK_INK)
    draw_centered_text(d, px(0.799), py(0.6575), "CARD", f_lbl_sm, C_DARK_INK)

    # Horizontal divider line below BANK/SAMPLING row
    d.line([(px(0.112), py(0.6675)), (px(0.878), py(0.6675))], fill=(65, 67, 74, 255), width=4)

    # 6. SAMPLE / PATTERN bottom rule under Pads 5-8
    f_sp_bot = load_font(FONT_BOLD, py(0.0128))
    d.line([(px(0.112), py(0.8655)), (px(0.312), py(0.8655))], fill=C_DARK_INK, width=5)
    draw_centered_text(d, px(0.415), py(0.8655), "SAMPLE / PATTERN", f_sp_bot, C_DARK_INK, tracking=0.5)
    d.line([(px(0.518), py(0.8655)), (px(0.718), py(0.8655))], fill=C_DARK_INK, width=5)

    # Save faceplate maps
    img.convert("RGB").save(os.path.join(OUT_DIR, "faceplate_albedo.png"))
    rough.save(os.path.join(OUT_DIR, "faceplate_roughness.png"))
    metal.save(os.path.join(OUT_DIR, "faceplate_metallic.png"))
    print("Saved faceplate_albedo/roughness/metallic.png")

def generate_bezel_emboss():
    """Generates embossed text height/albedo texture for the deep pebbled charcoal-black ABS chassis."""
    # Deep matte charcoal-black ABS matching Screenshot_(394).png
    img = Image.new("RGB", (TW, TH), (36, 36, 38))
    bump = Image.new("L", (TW, TH), 128)
    d = ImageDraw.Draw(img)
    db = ImageDraw.Draw(bump)

    # Fine pebbled molded ABS plastic grain
    rng = np.random.default_rng(808)
    grain = rng.normal(0, 4.2, (TH, TW)).astype(np.float32)
    arr = np.array(img, dtype=np.float32)
    arr = np.clip(arr + grain[:, :, None], 0, 255).astype(np.uint8)
    img = Image.fromarray(arr)
    d = ImageDraw.Draw(img)

    # Subtle micro-pebble bump texture
    bump_arr = np.clip(128.0 + grain * 4.5, 0, 255).astype(np.uint8)
    bump = Image.fromarray(bump_arr, mode="L")
    db = ImageDraw.Draw(bump)

    f_emb = load_font(FONT_BOLD, py(0.0102))
    emb_col = (20, 20, 22)
    # Top bezel embossed labels
    draw_centered_text(d, px(0.178), py(0.024), "IN — LINE — OUT", f_emb, emb_col)
    draw_centered_text(d, px(0.590), py(0.024), "MIDI IN", f_emb, emb_col)
    draw_centered_text(d, px(0.735), py(0.024), "POWER ON", f_emb, emb_col)
    draw_centered_text(d, px(0.858), py(0.024), "DC IN", f_emb, emb_col)

    draw_centered_text(db, px(0.178), py(0.024), "IN — LINE — OUT", f_emb, 68)
    draw_centered_text(db, px(0.590), py(0.024), "MIDI IN", f_emb, 68)
    draw_centered_text(db, px(0.735), py(0.024), "POWER ON", f_emb, 68)
    draw_centered_text(db, px(0.858), py(0.024), "DC IN", f_emb, 68)

    # Bottom bezel embossed labels
    draw_centered_text(d, px(0.106), py(0.925), "PHONES", f_emb, emb_col)
    draw_centered_text(d, px(0.415), py(0.916), "MEMORY CARD", f_emb, emb_col)
    # Downward triangle under MEMORY CARD
    tx, ty = px(0.415), py(0.929)
    d.polygon([(tx - 12, ty - 5), (tx + 12, ty - 5), (tx, ty + 8)], fill=emb_col)
    draw_centered_text(d, px(0.728), py(0.925), "MIC LEVEL", f_emb, emb_col)
    draw_centered_text(d, px(0.858), py(0.925), "MIC", f_emb, emb_col)

    draw_centered_text(db, px(0.106), py(0.925), "PHONES", f_emb, 68)
    draw_centered_text(db, px(0.415), py(0.916), "MEMORY CARD", f_emb, 68)
    draw_centered_text(db, px(0.728), py(0.925), "MIC LEVEL", f_emb, 68)
    draw_centered_text(db, px(0.858), py(0.925), "MIC", f_emb, 68)

    img.save(os.path.join(OUT_DIR, "bezel_albedo.png"))
    bump.filter(ImageFilter.GaussianBlur(0.8)).save(os.path.join(OUT_DIR, "bezel_bump.png"))
    print("Saved bezel_albedo/bump.png")

def generate_button_textures():
    """Generates crisp printed cap textures for all 33 vintage olive-tan rubber buttons/pads matching Screenshot_(394).png."""
    cap_dir = os.path.join(OUT_DIR, "caps")
    os.makedirs(cap_dir, exist_ok=True)

    for ctrl in CONTROLS:
        # Aspect-matched high-res cap image
        cw = 512
        ch = max(160, int(round(cw * (ctrl["h"] * CANVAS_H) / (ctrl["w"] * CANVAS_W))))
        kind = ctrl["kind"]
        lines = ctrl["lines"]
        is_pad = kind in ("pad", "hold", "ext")

        # Authentic vintage aged olive-tan / warm khaki silicone rubber measured from Screenshot_(394).png
        base_col = (146, 126, 72) if is_pad else (136, 120, 74)
        img = Image.new("RGB", (cw, ch), base_col)
        # Alpha/ink mask (0 = rubber, 255 = dark silkscreen ink so LED emission doesn't wash out text!)
        ink_mask = Image.new("L", (cw, ch), 0)
        d = ImageDraw.Draw(img)
        dm = ImageDraw.Draw(ink_mask)

        ink = (22, 22, 24)

        if kind == "pad":
            # Large Eurostile-style numeral centered slightly upper-middle like real SP-303
            draw_eurostile_digit(d, cw * 0.50, ch * 0.36, lines[0], ch * 0.34, ink)
            draw_eurostile_digit(dm, cw * 0.50, ch * 0.36, lines[0], ch * 0.34, 255)
        elif kind == "hold":
            f = load_font(FONT_BOLD, ch * 0.25)
            draw_centered_text(d, cw * 0.50, ch * 0.35, "HOLD", f, ink)
            draw_centered_text(dm, cw * 0.50, ch * 0.35, "HOLD", f, 255)
        elif kind == "ext":
            # Iconic dark charcoal inner framed box with warm olive-tan translucent letters matching Screenshot_(394).png!
            pad_m = int(cw * 0.085)
            pad_my = int(ch * 0.095)
            d.rounded_rectangle([pad_m, pad_my, cw - pad_m, ch - pad_my], radius=int(cw * 0.04), fill=(34, 32, 28))
            dm.rounded_rectangle([pad_m, pad_my, cw - pad_m, ch - pad_my], radius=int(cw * 0.04), fill=240)
            f1 = load_font(FONT_BOLD, ch * 0.24)
            f2 = load_font(FONT_BOLD, ch * 0.21)
            draw_centered_text(d, cw * 0.50, ch * 0.36, "EXT", f1, (152, 134, 82))
            draw_centered_text(d, cw * 0.50, ch * 0.65, "SOURCE", f2, (152, 134, 82))
            # Letters let backlight shine through!
            draw_centered_text(dm, cw * 0.50, ch * 0.36, "EXT", f1, 0)
            draw_centered_text(dm, cw * 0.50, ch * 0.65, "SOURCE", f2, 0)
        elif kind == "bank":
            f = load_font(FONT_BOLD, ch * 0.54)
            draw_centered_text(d, cw * 0.50, ch * 0.50, lines[0], f, ink)
            draw_centered_text(dm, cw * 0.50, ch * 0.50, lines[0], f, 255)
        else:
            if len(lines) == 1:
                sz = ch * (0.44 if len(lines[0]) <= 5 else (0.37 if len(lines[0]) <= 7 else 0.32))
                f = load_font(FONT_BOLD, sz)
                draw_centered_text(d, cw * 0.50, ch * 0.50, lines[0], f, ink)
                draw_centered_text(dm, cw * 0.50, ch * 0.50, lines[0], f, 255)
            else:
                sz = ch * (0.32 if max(len(l) for l in lines) <= 7 else 0.27)
                f = load_font(FONT_BOLD, sz)
                draw_centered_text(d, cw * 0.50, ch * 0.31, lines[0], f, ink)
                draw_centered_text(d, cw * 0.50, ch * 0.68, lines[1], f, ink)
                draw_centered_text(dm, cw * 0.50, ch * 0.31, lines[0], f, 255)
                draw_centered_text(dm, cw * 0.50, ch * 0.68, lines[1], f, 255)

        img.save(os.path.join(cap_dir, f"{ctrl['id']}.png"))
        ink_mask.save(os.path.join(cap_dir, f"{ctrl['id']}_mask.png"))
    print(f"Saved {len(CONTROLS)} button/pad cap textures")

def export_cpp_layout_header():
    hdr_path = os.path.join(os.path.dirname(__file__), "..", "src", "ui", "sp303_layout.h")
    os.makedirs(os.path.dirname(hdr_path), exist_ok=True)
    lines = [
        "#pragma once",
        "// Auto-generated by blender/generate_textures.py from blender/sp303_spec.py",
        "// Normalized [0..1] coordinates matching the Blender-rendered SP-303 chassis.",
        "",
        "namespace mr303::ui {",
        "",
        f"constexpr int kBaseWidth  = {CANVAS_W};",
        f"constexpr int kBaseHeight = {CANVAS_H};",
        "constexpr int kKnobFrames = 65;",
        "constexpr int kKnobSpriteSize = 148;",
        "",
        "struct RectNorm { float x0, y0, x1, y1; };",
        "struct KnobDef  { const char* id; float cx, cy, r; bool isVolume; };",
        "struct ButtonDef { const char* id; float cx, cy, w, h; bool isPad; };",
        "",
        f"constexpr RectNorm kDisplayRect = {{ {DISPLAY_RECT['x0']:.4f}f, {DISPLAY_RECT['y0']:.4f}f, {DISPLAY_RECT['x1']:.4f}f, {DISPLAY_RECT['y1']:.4f}f }};",
        f"constexpr float kPeakCx = {PEAK_LED['cx']:.4f}f, kPeakCy = {PEAK_LED['cy']:.4f}f, kPeakR = {PEAK_LED['r']:.4f}f;",
        "",
        "enum ControlId : int {",
    ]
    for i, c in enumerate(CONTROLS):
        lines.append(f"    {c['id']} = {i},")
    lines.append(f"    kControlCount = {len(CONTROLS)}")
    lines.append("};")
    lines.append("")
    lines.append("enum KnobId : int { KNOB_VOLUME = 0, KNOB_CTRL1 = 1, KNOB_CTRL2 = 2, KNOB_CTRL3 = 3, kKnobCount = 4 };")
    lines.append("")
    lines.append("constexpr KnobDef kKnobs[kKnobCount] = {")
    for k in KNOBS:
        lines.append(f'    {{ "{k["id"]}", {k["cx"]:.4f}f, {k["cy"]:.4f}f, {k["r"]:.4f}f, {"true" if k["style"]=="volume" else "false"} }},')
    lines.append("};")
    lines.append("")
    lines.append("constexpr ButtonDef kControls[kControlCount] = {")
    for c in CONTROLS:
        is_pad = c["kind"] in ("pad", "hold", "ext")
        lines.append(f'    {{ "{c["id"]}", {c["cx"]:.4f}f, {c["cy"]:.4f}f, {c["w"]:.4f}f, {c["h"]:.4f}f, {"true" if is_pad else "false"} }},')
    lines.append("};")
    lines.append("")
    lines.append("} // namespace mr303::ui")
    with open(hdr_path, "w") as f:
        f.write("\n".join(lines) + "\n")
    print(f"Exported {hdr_path}")

if __name__ == "__main__":
    generate_faceplate_textures()
    generate_bezel_emboss()
    generate_button_textures()
    export_cpp_layout_header()
