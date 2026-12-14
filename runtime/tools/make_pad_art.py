"""Draws the controller picture on the controls screen (source/ctlpanel.c) -> data/padart.bin

A generic Xbox-style pad, 164x116 pixels, as raw RGB565 rows. Needs Pillow; only run it to change the picture.
Positions of the buttons are repeated in pad_spots in ctlpanel.c.   usage: python make_pad_art.py [preview.png]
"""
import os, struct, sys
from PIL import Image, ImageDraw, ImageFont

W, H, S = 164, 116, 8
BG = (24, 27, 34)
img = Image.new("RGB", (W * S, H * S), BG)
d = ImageDraw.Draw(img)
s = lambda *v: [x * S for x in v]

def ellipse(x, y, rx, ry, fill, outline=None, w=0):
    d.ellipse(s(x - rx, y - ry, x + rx, y + ry), fill=fill, outline=outline, width=int(w * S))

def rrect(x0, y0, x1, y1, r, fill, outline=None, w=0):
    d.rounded_rectangle(s(x0, y0, x1, y1), r * S, fill=fill, outline=outline, width=int(w * S))

BODY, EDGE, PART, DARK = (62, 68, 80), (92, 100, 116), (44, 48, 58), (30, 33, 41)

def smooth(p, steps=10):
    """Closed Catmull-Rom curve through the points."""
    out, n = [], len(p)
    for i in range(n):
        a, b, c, e = p[i - 1], p[i], p[(i + 1) % n], p[(i + 2) % n]
        for k in range(steps):
            t = k / steps
            out.append(tuple(.5 * (2 * b[j] + (c[j] - a[j]) * t + (2 * a[j] - 5 * b[j] + 4 * c[j] - e[j]) * t * t
                                   + (3 * b[j] - a[j] - 3 * c[j] + e[j]) * t ** 3) for j in (0, 1)))
    return out

def body(grow, fill):
    """Union of simple shapes: centre block, shoulders and the two grips."""
    g = grow
    d.rounded_rectangle(s(26 - g, 22 - g, 138 + g, 76 + g), (24 + g) * S, fill=fill)
    for side in (0, 1):
        pts = smooth([(18, 42), (36, 30), (60, 52), (52, 76), (37, 98), (21, 106), (10, 94), (11, 66)])
        if side: pts = [(W - x, y) for x, y in pts]
        d.polygon([c * S for p in pts for c in p], fill=fill)
        d.line([c * S for p in pts + pts[:2] for c in p], fill=fill, width=int((12 + 2 * g) * S), joint="curve")
        for x, y in pts:
            d.ellipse(s(x - 6 - g, y - 6 - g, x + 6 + g, y + 6 + g), fill=fill)

font = lambda px: ImageFont.truetype(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "data", "vlgothic.bin"), px * S)
def text(x, y, t, px, fill):
    d.text((x * S, y * S), t, font=font(px), fill=fill, anchor="mm", stroke_width=S // 4, stroke_fill=fill)

# Triggers and bumpers behind the body
for x in (36, W - 36):
    rrect(x - 13, 2, x + 13, 22, 6, PART, EDGE, 1)
    rrect(x - 21, 14, x + 21, 30, 6, (52, 57, 68), EDGE, 1)
text(36, 8, "LT", 8, (200, 205, 215)); text(W - 36, 8, "RT", 8, (200, 205, 215))
body(1.2, EDGE)
body(0, BODY)
for x, t in ((36, "LB"), (W - 36, "RB")):
    rrect(x - 19, 15, x + 19, 25, 5, (52, 57, 68), EDGE, 1)
    text(x, 20, t, 8, (215, 220, 228))

def stick(x, y):
    ellipse(x, y, 13, 13, DARK, EDGE, 1)
    ellipse(x, y, 9, 9, (74, 81, 95), (110, 119, 136), 1)
    ellipse(x, y, 5.5, 5.5, (64, 70, 83))

stick(38, 47)      # left stick
stick(102, 69)     # right stick
# D-pad
ellipse(62, 69, 14, 14, DARK, EDGE, 1)
rrect(58.5, 58.5, 65.5, 79.5, 1.5, (84, 92, 107))
rrect(51.5, 65.5, 72.5, 72.5, 1.5, (84, 92, 107))
# Face buttons
for x, y, t, c in ((126, 58, "A", (96, 190, 84)), (137, 47, "B", (222, 76, 70)), (115, 47, "X", (72, 134, 226)), (126, 36, "Y", (236, 186, 50))):
    ellipse(x, y, 6.6, 6.6, (34, 37, 45), c, 1.2)
    text(x, y - .2, t, 9, c)
# Back, Start, centre light
for x in (71, 93):
    ellipse(x, 47, 4.2, 4.2, DARK, EDGE, .8)
for i in (-1.4, 0, 1.4): d.line(s(91.2, 47 + i, 94.8, 47 + i), fill=(200, 205, 215), width=S // 2)
d.rectangle(s(69.2, 45.4, 71.6, 47.6), outline=(200, 205, 215), width=S // 2)
d.rectangle(s(70.4, 46.6, 72.8, 48.8), outline=(200, 205, 215), width=S // 2)
ellipse(82, 34, 6, 6, (84, 92, 107), (120, 130, 148), 1)

img = img.resize((W, H), Image.LANCZOS)
here = os.path.dirname(os.path.abspath(__file__))
with open(os.path.join(here, "..", "data", "padart.bin"), "wb") as f:
    for r, g, b in img.get_flattened_data():
        f.write(struct.pack("<H", (r >> 3) << 11 | (g >> 2) << 5 | b >> 3))
if len(sys.argv) > 1: img.resize((W * 4, H * 4), Image.NEAREST).save(sys.argv[1])
