"""Generate MouseMeter's numeric squircle artwork.

Produces the 1024px master -> multi-size `assets/app.ico` and `app-icon.png`
(white 68, adequate charge), plus `reading-65.png`, a crisp large rendering
used only in the poster for the real 65% reading. Runtime and tray never load
these images; the live badge is drawn by Win32/GDI+.
"""
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parents[1]
S = 1024
FONT = r"C:\Windows\Fonts\ARLRDBD.TTF"


def rounded_mask(box, radius):
    m = Image.new("L", (S, S), 0)
    ImageDraw.Draw(m).rounded_rectangle(box, radius, fill=255)
    return m


def render_badge(text):
    """Graphite squircle, pearl rim, white rounded digits; returns RGBA 1024px."""
    # Soft contact shadow under the icon.
    shadow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(shadow).rounded_rectangle((52, 74, 971, 997), 300, fill=(0, 0, 0, 95))
    img = shadow.filter(ImageFilter.GaussianBlur(26))

    # Pearl-white rim; gradient toward cool silver at the bottom.
    y = np.linspace(0, 1, S, dtype=np.float32)[:, None, None]
    rim_rgb = np.array([255, 255, 255], np.float32) * (1 - y) + np.array([208, 210, 220], np.float32) * y
    rim_rgb = np.repeat(rim_rgb, S, axis=1).astype("uint8")
    rim = Image.fromarray(rim_rgb, "RGB").convert("RGBA")
    rim.putalpha(rounded_mask((36, 36, 987, 987), 270))
    img = Image.alpha_composite(img, rim)

    # Graphite glass interior.
    top = np.array([45, 45, 52], np.float32)
    bottom = np.array([8, 8, 11], np.float32)
    yy = np.linspace(0, 1, S, dtype=np.float32)[:, None, None]
    glass_rgb = np.repeat(top * (1 - yy) + bottom * yy, S, axis=1)
    glass = Image.fromarray(np.clip(glass_rgb + 0.5, 0, 255).astype("uint8"), "RGB").convert("RGBA")
    gy, gx = np.mgrid[0:S, 0:S].astype(np.float32)
    glow = np.exp(-(((gx - S * 0.5) / (S * 0.54)) ** 2 + ((gy - S * 0.06) / (S * 0.42)) ** 2))
    glass_arr = np.asarray(glass).astype(np.float32)
    glass_arr[..., :3] += glow[..., None] * 24
    glass = Image.fromarray(np.clip(glass_arr, 0, 255).astype("uint8"), "RGBA")
    glass.putalpha(rounded_mask((62, 62, 961, 961), 246))
    img = Image.alpha_composite(img, glass)

    # Rounded white numerals with a soft keyline shadow for depth.
    font = ImageFont.truetype(FONT, 640)
    tmp = ImageDraw.Draw(Image.new("L", (S, S), 0))
    b = tmp.textbbox((0, 0), text, font=font)
    tx = (S - (b[2] - b[0])) / 2 - b[0]
    ty = (S - (b[3] - b[1])) / 2 - b[1] - 6
    sh = Image.new("L", (S, S), 0)
    ImageDraw.Draw(sh).text((tx, ty + 22), text, font=font, fill=150)
    sh = sh.filter(ImageFilter.GaussianBlur(12))
    ink = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ink.putalpha(sh)
    img = Image.alpha_composite(img, ink)
    glyph = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(glyph).text((tx, ty), text, font=font, fill=(255, 255, 255, 255))
    return Image.alpha_composite(img, glyph)


if __name__ == "__main__":
    img = render_badge("68")
    out = ROOT / "assets" / "app.ico"
    small = img.resize((256, 256), Image.Resampling.LANCZOS)
    # Keep the embedded icon compact: the tray is an overlay (not a 256px taskbar
    # icon), while the 256px PNG is kept separately for the poster/branding.
    small.save(out, format="ICO", sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128)])
    small.save(ROOT / "assets" / "app-icon.png")
    hero = render_badge("65").resize((512, 512), Image.Resampling.LANCZOS)
    hero.save(ROOT / "assets" / "reading-65.png")
    print(out)
