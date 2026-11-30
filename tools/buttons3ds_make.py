"""Draws the 3DS button sheet, 3DS Files/data/buttons3ds.bin, in UG1's own icon style.

UG1 ships no 3DS art, so the sheet is drawn here, after the button icons UG1 itself has:
GlobalB's GAMECUBE_DPAD_UP_DOWN, FrontB's PS2_LEFTANALOG* / PS2_RIGHTANALOG* (a thin white ring
with a bold italic letter, small solid arrows) and the PC's 32 x 32 key icons (PC_BACK, PC_HELP,
PC_X ...: a thin white rounded square round a bold italic letter). Like those, every icon is plain
white line art on transparent: FEngFont::HandleJoyEventTexture (Speed.elf 0x801019f8) draws the
button texture in the string's colour, and main.c's draw_line does the same.

The sheet is 256 x 64 RGBA8 (raw, row-major, as texpack_upload_rgba takes it): two rows of
32-pixel-tall cells of the widths in CELLS, in main.c's PAD_* order. Each cell keeps a 2-pixel
transparent border so the mip levels never pull in a neighbour. Every shape is drawn at 8x and
box-filtered down.

Usage: python tools/buttons3ds_make.py [--preview out.png]
"""
import argparse
import os
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "3DS Files", "data", "buttons3ds.bin")
SHEET_W, SHEET_H, CELL_H = 256, 64, 32
SS = 8                      # supersampling
STROKE = 2.25               # the outline, in sheet pixels (UG1's PS2 rings are about 2 of 32)
WHITE = (255, 255, 255, 255)

# main.c's PAD_* order: name, x, y, width (keep in step with k_padCell there).
CELLS = [
    ("A", 0, 0, 32), ("B", 32, 0, 32), ("X", 64, 0, 32), ("Y", 96, 0, 32),
    ("L", 128, 0, 32), ("R", 160, 0, 32), ("ZL", 0, 32, 40), ("ZR", 40, 32, 40),
    ("CPAD", 192, 0, 32), ("CSTICK", 224, 0, 32), ("DPAD", 80, 32, 32),
    ("SELECT", 112, 32, 64), ("START", 176, 32, 64),
]

FONT_CANDIDATES = [
    r"C:\Windows\Fonts\arialbi.ttf",            # Arial Bold Italic: closest to UG1's key letters
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-BoldOblique.ttf",
    "/Library/Fonts/Arial Bold Italic.ttf",
]


def font(px):
    for p in FONT_CANDIDATES:
        if os.path.exists(p):
            return ImageFont.truetype(p, int(px * SS))
    sys.exit("buttons3ds_make: no bold italic font found (tried %s)" % ", ".join(FONT_CANDIDATES))


def s(v):
    return v * SS


def text_mid(d, cx, cy, txt, px, squeeze=1.0):
    """Bold italic text centred on (cx, cy) in cell pixels; squeeze < 1 narrows it."""
    f = font(px)
    l, t, r, b = d.textbbox((0, 0), txt, font=f)
    w, h = r - l, b - t
    if squeeze == 1.0:
        d.text((s(cx) - w / 2 - l, s(cy) - h / 2 - t), txt, font=f, fill=WHITE)
        return
    tmp = Image.new("RGBA", (w + 4, h + 4), (0, 0, 0, 0))
    ImageDraw.Draw(tmp).text((2 - l, 2 - t), txt, font=f, fill=WHITE)
    tmp = tmp.resize((max(1, int(tmp.width * squeeze)), tmp.height), Image.LANCZOS)
    d._image.alpha_composite(tmp, (int(s(cx) - tmp.width / 2), int(s(cy) - tmp.height / 2)))


def ring(d, cx, cy, r, width=STROKE):
    d.ellipse([s(cx - r), s(cy - r), s(cx + r), s(cy + r)], outline=WHITE, width=int(s(width)))


def rrect(d, x0, y0, x1, y1, rad, width=STROKE):
    d.rounded_rectangle([s(x0), s(y0), s(x1), s(y1)], radius=s(rad), outline=WHITE, width=int(s(width)))


def tri(d, cx, cy, size, direction):
    h = size
    pts = {
        "up": [(cx, cy - h), (cx - h, cy + h * 0.6), (cx + h, cy + h * 0.6)],
        "down": [(cx, cy + h), (cx - h, cy - h * 0.6), (cx + h, cy - h * 0.6)],
        "left": [(cx - h, cy), (cx + h * 0.6, cy - h), (cx + h * 0.6, cy + h)],
        "right": [(cx + h, cy), (cx - h * 0.6, cy - h), (cx - h * 0.6, cy + h)],
    }[direction]
    d.polygon([(s(x), s(y)) for x, y in pts], fill=WHITE)


def shoulder(d, w, left, label):
    """L / R / ZL / ZR: the PC key box with the outer top corner swept round like a shoulder."""
    x0, y0, x1, y1 = 2.5, 5.5, w - 2.5, 29.5
    big, small = 13.0, 3.5
    # One outline: a rounded rectangle whose outer top corner has the big radius. Drawn as the
    # union of two filled shapes minus the inner copy, so the stroke stays even.
    def shape(img, inset, fill):
        dd = ImageDraw.Draw(img)
        a0, b0, a1, b1 = x0 + inset, y0 + inset, x1 - inset, y1 - inset
        rb, rs = max(big - inset, 0.5), max(small - inset, 0.5)
        dd.rounded_rectangle([s(a0), s(b0), s(a1), s(b1)], radius=s(rs), fill=fill)
        # the swept corner: clear the square corner, then put the big quarter round back
        if left:
            dd.rectangle([s(a0), s(b0), s(a0 + rb), s(b0 + rb)], fill=0)
            dd.pieslice([s(a0), s(b0), s(a0 + 2 * rb), s(b0 + 2 * rb)], 180, 270, fill=fill)
        else:
            dd.rectangle([s(a1 - rb), s(b0), s(a1), s(b0 + rb)], fill=0)
            dd.pieslice([s(a1 - 2 * rb), s(b0), s(a1), s(b0 + 2 * rb)], 270, 360, fill=fill)
    outer = Image.new("L", d._image.size, 0)
    inner = Image.new("L", d._image.size, 0)
    shape(outer, 0, 255)
    shape(inner, STROKE, 255)
    mask = Image.composite(Image.new("L", outer.size, 0), outer, inner)
    d._image.paste(Image.new("RGBA", outer.size, WHITE), (0, 0), mask)
    text_mid(d, w / 2 + 0.3, 18.0, label, 17 if len(label) == 1 else 15,
             1.0 if len(label) == 1 else 0.86)


def draw_cell(name, w):
    img = Image.new("RGBA", (s(w), s(CELL_H)), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    cx, cy = w / 2, CELL_H / 2
    if name in ("A", "B", "X", "Y"):
        ring(d, cx, cy, 13.5)
        text_mid(d, cx + 0.4, cy + 0.3, name, 18.5)
    elif name in ("L", "R", "ZL", "ZR"):
        shoulder(d, w, name.endswith("L"), name)
    elif name == "CPAD":
        # The circle pad: the PS2 stick ring, the pad's disc inside, the four arrows outside.
        ring(d, cx, cy, 9.0)
        d.ellipse([s(cx - 4.8), s(cy - 4.8), s(cx + 4.8), s(cy + 4.8)], fill=WHITE)
        for dx, dy, way in ((0, -12.0, "up"), (0, 12.0, "down"), (-12.0, 0, "left"), (12.0, 0, "right")):
            tri(d, cx + dx, cy + dy, 1.9, way)
    elif name == "CSTICK":
        # The C-stick: PS2_RIGHTANALOG's ring with its letter, a thin inner ring marking it a
        # stick rather than a face button.
        ring(d, cx, cy, 13.5)
        ring(d, cx, cy, 9.6, 1.2)
        text_mid(d, cx + 0.3, cy + 0.3, "C", 12.5)
    elif name == "DPAD":
        # GAMECUBE_DPAD_UP_DOWN's cross outline with an arrow in every arm.
        a, t = 12.6, 4.4         # arm reach, half the arm's width
        pts = [(-t, -a), (t, -a), (t, -t), (a, -t), (a, t), (t, t), (t, a), (-t, a), (-t, t),
               (-a, t), (-a, -t), (-t, -t)]
        poly = [(s(cx + x), s(cy + y)) for x, y in pts]
        d.line(poly + [poly[0], poly[1]], fill=WHITE, width=int(s(STROKE)), joint="curve")
        for dx, dy, way in ((0, -7.7, "up"), (0, 7.7, "down"), (-7.7, 0, "left"), (7.7, 0, "right")):
            tri(d, cx + dx, cy + dy, 2.1, way)
    elif name in ("SELECT", "START"):
        rrect(d, 2.5, 7.0, w - 2.5, 25.0, 9.0)
        text_mid(d, cx + 0.3, cy + 0.2, name, 10.5, 0.92 if name == "SELECT" else 1.0)
    else:
        raise ValueError(name)
    return img.resize((w, CELL_H), Image.BOX)


def build():
    sheet = Image.new("RGBA", (SHEET_W, SHEET_H), (0, 0, 0, 0))
    for name, x, y, w in CELLS:
        sheet.alpha_composite(draw_cell(name, w), (x, y))
    # Line art only: every texel white, the shape in the alpha (the string's colour tints it).
    px = sheet.load()
    for yy in range(SHEET_H):
        for xx in range(SHEET_W):
            px[xx, yy] = (255, 255, 255, px[xx, yy][3])
    return sheet


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--preview", help="also write a 4x PNG on a dark backing")
    ap.add_argument("--out", default=OUT)
    a = ap.parse_args()
    sheet = build()
    data = sheet.tobytes()
    old = open(a.out, "rb").read() if os.path.exists(a.out) else b""
    if old != data:
        with open(a.out, "wb") as f:
            f.write(data)
        print("buttons3ds_make: wrote %s (%d bytes)" % (a.out, len(data)))
    else:
        print("buttons3ds_make: %s unchanged" % a.out)
    if a.preview:
        bg = Image.new("RGBA", sheet.size, (40, 44, 52, 255))
        bg.alpha_composite(sheet)
        bg.resize((SHEET_W * 4, SHEET_H * 4), Image.NEAREST).save(a.preview)


if __name__ == "__main__":
    main()
