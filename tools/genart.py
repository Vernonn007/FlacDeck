#!/usr/bin/env python3
"""Draws the XMB artwork: ICON0.PNG (320x176), PIC1.PNG (1920x1080 background)
and PIC0.PNG (1000x560 logo overlay).  Needs numpy and Pillow.

  python3 tools/genart.py "/path/to/Inter[opsz,wght].ttf" .
"""
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

TTF, OUT = sys.argv[1], sys.argv[2]
rng = np.random.default_rng(7)
VIOLET, PINK, BLUE = np.array([.52, .30, 1.0]), np.array([1.0, .30, .72]), np.array([.25, .50, 1.0])


def font(size, weight):
    f = ImageFont.truetype(TTF, size)
    f.set_variation_by_axes([32, weight])
    return f


def base(w, h, top, bottom):
    k = np.linspace(0, 1, h, dtype=np.float32)[:, None, None]
    return np.repeat(np.array(top, np.float32) * (1 - k) + np.array(bottom, np.float32) * k, w, axis=1)


def glow(img, cx, cy, rx, ry, col, amt):
    h, w = img.shape[:2]
    x = (np.arange(w, dtype=np.float32) / w - cx) / rx
    y = (np.arange(h, dtype=np.float32)[:, None] / h - cy) / ry
    img += np.exp(-(x * x + y * y))[..., None] * np.asarray(col, np.float32) * amt


def ribbon(img, centre, spread, strands, col_a, col_b, light, width=1.0, fold=2.2):
    """A sheet of fine light lines, bright where it folds over itself."""
    h, w = img.shape[:2]
    x = np.arange(w) / w
    c, s = centre(x) * h, spread(x) * h
    cols = np.arange(w)
    for i in range(strands):
        f = 2 * i / (strands - 1) - 1
        y = c + s * (f + .18 * np.sin(f * 3 + x * 5))
        rim = 1.0 + 2.4 * abs(f) ** 14
        a = light * rim * (.45 + .55 * np.sin(x * 4.2 + f * fold) ** 2) * np.clip(np.minimum(x, 1 - x) * 9, .25, 1)
        col = np.asarray(col_a) * (1 - x)[:, None] + np.asarray(col_b) * x[:, None]
        r = int(np.ceil(width)) + 1
        y0 = np.floor(y).astype(int)
        for d in range(-r, r + 2):
            yy = y0 + d
            cov = np.clip(width / 2 + .5 - np.abs(yy + .5 - y), 0, 1) * a
            ok = (yy >= 0) & (yy < h)
            img[yy[ok], cols[ok]] += (col * cov[:, None])[ok]


def sparkle(img, x, y, r, amt):
    h, w = img.shape[:2]
    R = int(r * 7)
    x0, x1, y0, y1 = max(0, int(x) - R), min(w, int(x) + R), max(0, int(y) - R), min(h, int(y) + R)
    if x0 >= x1 or y0 >= y1:
        return
    dx, dy = np.arange(x0, x1) - x, (np.arange(y0, y1) - y)[:, None]
    v = np.exp(-(dx ** 2 + dy ** 2) / (r * r)) + .5 * np.exp(-np.abs(dx) / (r * 1.6) - np.abs(dy) * 1.4 / r * 1.5) \
        + .5 * np.exp(-np.abs(dy) / (r * 1.6) - np.abs(dx) * 1.4 / r * 1.5)
    img[y0:y1, x0:x1] += v[..., None] * amt * np.array([1, .95, 1])


def tone(img, dither=True):
    v = 1 - np.exp(-1.25 * np.clip(img, 0, None))
    v = np.clip(v, 0, 1) ** (1 / 1.12) * 255
    if dither:  # small fixed pattern: no banding, still compresses
        b = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]) / 16
        v = v + np.tile(b, (v.shape[0] // 4 + 1, v.shape[1] // 4 + 1))[:v.shape[0], :v.shape[1], None]
    return Image.fromarray(np.clip(v, 0, 255).astype(np.uint8))


def record(d):
    """Vinyl record, d pixels across, RGBA."""
    y, x = np.mgrid[0:d, 0:d].astype(np.float32)
    x, y = (x + .5) / d * 2 - 1, (y + .5) / d * 2 - 1
    r, th = np.hypot(x, y), np.arctan2(y, x)
    groove = .5 + .5 * np.sin(r * d * .34)
    track = np.where((np.abs(r - .62) < .008) | (np.abs(r - .80) < .008), .3, 1)
    sheen = np.abs(np.cos(th - .75)) ** 26 + .55 * np.abs(np.cos(th + .95)) ** 40
    v = (.040 + .030 * groove * track)[..., None] * np.array([1.0, .95, 1.35])
    v = v + (sheen * (.16 + .16 * groove) * track)[..., None] * (VIOLET * .8 + .35)
    k = np.clip((x * .6 + y * .8) * 1.6 + .5, 0, 1)[..., None]
    label = (BLUE * .9 + .1) * (1 - k) + (PINK * .95 + .05) * k
    lab = np.clip((.36 - r) * d / 2, 0, 1)[..., None]
    v = v * (1 - lab) + label * lab
    ring = np.clip(1.5 - np.abs(r - .36) * d / 2, 0, 1)[..., None]
    v = v + ring * .25
    hole = np.clip((.045 - r) * d / 2 + .5, 0, 1)[..., None]
    v = v * (1 - hole) + np.array([.03, .02, .06]) * hole
    rim = np.clip(2 - np.abs(r - .985) * d / 2, 0, 1)[..., None]
    v = v + rim * .14
    a = np.clip((1 - r) * d / 2, 0, 1)
    return np.dstack([np.clip(v, 0, 1), a])


def over(img, rgba, x, y):
    h, w = img.shape[:2]
    H, W = rgba.shape[:2]
    x0, y0, x1, y1 = max(0, x), max(0, y), min(w, x + W), min(h, y + H)
    s = rgba[y0 - y:y1 - y, x0 - x:x1 - x]
    a = s[..., 3:]
    img[y0:y1, x0:x1] = img[y0:y1, x0:x1] * (1 - a) + s[..., :3] * a


# ------------------------------------------------------------ PIC1, background
W, H = 1920, 1080
im = base(W, H, (.055, .035, .16), (.012, .008, .035))
glow(im, .80, .30, .34, .42, VIOLET, .34)
glow(im, .98, .62, .30, .30, PINK, .30)
glow(im, .30, .80, .42, .22, BLUE, .20)
glow(im, .62, .74, .36, .12, VIOLET, .34)
c1 = lambda x: .70 - .10 * np.sin(x * 4.6 + .5) - .10 * x
s1 = lambda x: .155 * np.sin(x * 4.1 - .7) + .02 * np.sin(x * 10)
c2 = lambda x: .76 + .075 * np.sin(x * 5.2 + 2.2) - .16 * x
s2 = lambda x: .12 * np.sin(x * 3.6 + 1.5)
ribbon(im, c2, s2, 46, BLUE * .8 + .1, VIOLET * .8 + .15, .085, 1.4)
rec = record(860)
sh = Image.fromarray((np.pad(rec[..., 3], 120) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(45))
s = np.asarray(sh, np.float32) / 255
over(im, np.dstack([np.zeros(s.shape + (3,)), s * .6]), 1390 - 120, -330 - 90)
over(im, rec, 1390, -330)
ribbon(im, c1, s1, 64, BLUE * .55 + .35, PINK * .6 + .35, .12, 1.4)
for _ in range(150):
    x = rng.random()
    y = c1(x) + rng.normal(0, .11)
    big = rng.random() ** 5
    sparkle(im, x * W, y * H, .8 + 2.0 * big, .25 + .75 * big)
tone(im).save(OUT + "/PIC1.PNG")

# --------------------------------------------------------- PIC0, logo overlay
S = 2
lay = Image.new("RGBA", (1000 * S, 560 * S), (0, 0, 0, 0))
mask = Image.new("L", lay.size, 0)
d = ImageDraw.Draw(mask)
f1, f2 = font(124 * S, 600), font(34 * S, 450)
x0, y1 = 150 * S, 300 * S
d.text((x0, y1), "FlacDeck", font=f1, fill=255, anchor="ls")
d.text((x0 + 6 * S, y1 + 62 * S), "Lossless music for PlayStation 3".replace("PlayStation 3", "your PS3"), font=f2, fill=215, anchor="ls")
sh = mask.filter(ImageFilter.GaussianBlur(12 * S)).point(lambda v: min(255, int(v * 1.1)))
lay = Image.composite(Image.new("RGBA", lay.size, (6, 2, 20, 255)), lay, Image.new("L", lay.size, 0))
lay.putalpha(sh.point(lambda v: int(v * .7)))
g = np.linspace(0, 1, lay.size[1])[:, None]
grad = np.zeros((lay.size[1], lay.size[0], 4), np.uint8)
grad[..., 0], grad[..., 1], grad[..., 2], grad[..., 3] = 255, 252, 255, 255
top = Image.fromarray(grad)
top.putalpha(mask)
lay = Image.alpha_composite(lay, top).resize((1000, 560), Image.LANCZOS)
lay.save(OUT + "/PIC0.PNG")

# --------------------------------------------------------------- ICON0
S = 4
w, h = 320 * S, 176 * S
im = base(w, h, (.17, .09, .42), (.035, .015, .11))
glow(im, .22, .45, .34, .75, VIOLET, .55)
glow(im, 1.0, .95, .50, .60, PINK, .50)
glow(im, .55, 1.0, .40, .40, BLUE, .30)
D = 138 * S
rec = record(D)
sh = Image.fromarray((np.pad(rec[..., 3], 60) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(22))
s = np.asarray(sh, np.float32) / 255
over(im, np.dstack([np.zeros(s.shape + (3,)), s * .6]), 14 * S - 60, 19 * S - 40)
over(im, rec, 14 * S, 19 * S)
ribbon(im, lambda x: .765 + .07 * np.sin(x * 5.4 + 2.7), lambda x: .13 * np.sin(x * 4.4 + .9), 13,
       BLUE * .5 + .5, PINK * .45 + .5, .46, 3.6)
for x, y, r in ((.44, .16, 6), (.93, .22, 8), (.71, .87, 5)):
    sparkle(im, x * w, y * h, r, .9)
ic = tone(im, False)
mask = Image.new("L", ic.size, 0)
d = ImageDraw.Draw(mask)
f = font(37 * S, 700)
tx, ty = 163 * S, 92 * S
d.text((tx, ty), "FlacDeck", font=font(33 * S, 700), fill=255, anchor="ls")
ic.paste((8, 2, 26), (0, 2 * S), mask.filter(ImageFilter.GaussianBlur(4 * S)))
ic.paste((255, 255, 255), (0, 0), mask)
ic = ic.resize((320, 176), Image.LANCZOS).filter(ImageFilter.UnsharpMask(.7, 45, 0))
ic.save(OUT + "/ICON0.PNG")
