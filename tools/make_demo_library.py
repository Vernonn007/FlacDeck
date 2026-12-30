#!/usr/bin/env python3
"""Creates a small library of invented songs with generated covers, for the
screenshots. Nothing in it is a real recording, artist or artwork.
Needs numpy, Pillow and ffmpeg.   python3 tools/make_demo_library.py Inter.ttf OUTDIR"""
import os, subprocess, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont
TTF, OUT = sys.argv[1:3]
SR = 44100
ALBUMS = [  # folder, artist, album, year, genre, style, bits, rate, songs
    ("Electronic", "Neon Harbour", "Harbour Nights", 2024, "Synthwave", 0, 24, 96000, ["Departure Lights", "Harbour Glow", "Midnight Crossing", "Radio Static", "First Tram Home"]),
    ("Electronic", "Kite Protocol", "Signal Garden", 2025, "Electronica", 1, 24, 44100, ["Hello, Operator", "Paper Circuits", "Sleep Mode"]),
    ("Acoustic", "Mira Vale", "Slow River", 2021, "Folk", 2, 16, 44100, ["Lantern Song", "Slow Rivers", "Letters from the Coast", "Winter Orchard"]),
    ("Indie", "The Low Tides", "Sunday Weather", 2022, "Indie", 3, 16, 44100, ["Porch Swing", "Sunday Weather", "Yellow Bicycle"]),
    ("Jazz", "Okra Street Quartet", "Under the Awning", 2019, "Jazz", 4, 24, 48000, ["Blue Awning", "Rain on Seventh", "Last Table"]),
    ("Electronic", "Neon Harbour", "Afterglow", 2025, "Synthwave", 5, 24, 48000, ["Coastal Drive", "Night Swimming Pool"]),
    ("Electronic", "Polar Relay", "Cold Start", 2023, "Ambient", 6, 24, 96000, ["Ice Shelf", "Long Range"]),
    ("Acoustic", "Mira Vale", "Paper Boats", 2018, "Folk", 7, 16, 44100, ["Folded Twice", "Upstream"]),
    ("Indie", "Glass Orchard", "Tall Grass", 2020, "Indie", 8, 16, 44100, ["Fence Posts", "Late August"]),
    ("Jazz", "June Castellane", "Quarter Past Blue", 2017, "Jazz", 9, 24, 44100, ["Two Sugars", "Quarter Past Blue"]),
    ("Electronic", "Velvet Static", "Checkerboard", 2024, "House", 10, 16, 44100, ["Black Square", "White Square"]),
    ("Indie", "The Low Tides", "Lighthouse Hours", 2016, "Indie", 11, 16, 44100, ["Keeper", "Foghorn"]),
]
rng = np.random.default_rng(3)


def cover(style, artist, album, path):
    n = 1000
    y, x = np.mgrid[0:n, 0:n] / n
    if style == 0:
        im = np.stack([.10 + .85 * y ** 1.4, .05 + .20 * y, .32 + .25 * y], -1)
        r = np.hypot(x - .5, y - .5); sun = (r < .25) & ~((y > .5) & (np.floor(y * 42) % 2 == 0))
        im[sun] = np.stack([np.ones_like(x), .85 - .9 * (y - .25), .35 + .4 * (y - .25)], -1)[sun]
        sea = y > .72; im[sea] = (np.stack([.10 + .7 * np.exp(-((x - .5) / .13) ** 2) * (np.sin(y * 260) > .1), .05 + 0 * x, .25 + .2 * x], -1))[sea]
    elif style == 1:
        im = np.ones((n, n, 3)) * [.06, .16, .20]
        for i in range(9):
            r = np.hypot(x - .5, y - .46); a = np.abs(r - .05 - i * .043) < .009
            sweep = np.mod(np.arctan2(y - .46, x - .5) + i * .8, 2 * np.pi) < 4.4
            im[a & sweep] = [.25 + .08 * i, .95 - .05 * i, .80]
    elif style == 2:
        im = np.stack([.96 - .15 * y, .88 - .18 * y, .74 - .1 * y], -1)
        for i, c in enumerate([(.62, .72, .66), (.38, .56, .56), (.20, .38, .43), (.10, .22, .28)]):
            im[y > .42 + .13 * i + .05 * np.sin(x * (5 + 2 * i) + i * 1.7)] = c
        im[np.hypot(x - .72, y - .24) < .085] = (.93, .52, .36)
    elif style == 3:
        im = np.ones((n, n, 3)) * [.98, .80, .32]
        a = np.arctan2(y - 1.02, x - .5); im[np.floor(a * 14) % 2 == 0] = [.99, .70, .24]
        im[np.hypot(x - .5, y - 1.02) < .40] = [.93, .36, .26]
        im[np.hypot(x - .5, y - 1.02) < .27] = [.99, .93, .80]
    elif style == 5:
        im = np.stack([.98 - .55 * y, .45 - .30 * y, .40 + .25 * y], -1)
        for i in range(5): im[np.abs(y - .55 - .08 * i - .03 * np.sin(x * 9 + i)) < .012] = [1, .85, .6]
    elif style == 6:
        im = np.stack([.70 - .5 * y, .86 - .45 * y, .95 - .3 * y], -1)
        for i in range(4):
            px = .15 + .24 * i; im[(np.abs(x - px) < (y - .42 - .05 * (i % 2)) * .55) & (y < .92)] = [.90 - .1 * i, .96 - .07 * i, 1 - .03 * i]
    elif style == 7:
        im = np.ones((n, n, 3)) * [.78, .90, .88]
        im[y > .68 + .02 * np.sin(x * 20)] = [.24, .52, .60]
        im[(y > .56) & (y < .70) & (np.abs(x - .5) < .32 - (y - .56) * .9)] = [.97, .95, .90]
        im[(y > .30) & (y < .56) & (x > .5) & (x - .5 < (y - .30) * .8)] = [.93, .42, .32]
    elif style == 8:
        im = np.stack([.95 - .1 * y, .74 - .2 * y, .55 - .25 * y], -1)
        for i in range(46):
            px, lean = rng.random(), rng.uniform(-.12, .12); top = rng.uniform(.32, .6)
            im[(y > top) & (np.abs(x - px - lean * (1 - y)) < .004 + .006 * (y - top))] = [.18 + .2 * rng.random(), .34 + .2 * rng.random(), .20]
    elif style == 9:
        im = np.ones((n, n, 3)) * [.12, .20, .42]
        r = np.hypot(x - .5, y - .58); im[r < .30] = [.93, .90, .82]; im[r < .27] = [.16, .26, .52]
        im[(np.abs(x - .5) < .012) & (y > .36) & (y < .58)] = [.98, .76, .36]; im[(np.abs(y - .58) < .012) & (x > .5) & (x < .66)] = [.98, .76, .36]
    elif style == 10:
        q = (np.floor(x * 8 + 1.2 * np.sin(y * 6)) + np.floor(y * 8)) % 2
        im = np.where(q[..., None] > 0, [.95, .30, .55], [.16, .05, .20]); im[y < .24] = [.16, .05, .20]
    elif style == 11:
        im = np.stack([.10 + .2 * y, .16 + .25 * y, .30 + .2 * y], -1)
        im[(np.abs(y - .42) < (x - .5) * .28) & (x > .5)] = [.98, .88, .55]
        im[(np.abs(x - .5) < .05 + .06 * (y - .4)) & (y > .36)] = [.92, .90, .86]; im[(np.abs(x - .5) < .06) & (y > .52) & (y < .64)] = [.85, .25, .22]
        im[y > .88] = [.06, .10, .18]
    else:
        im = np.ones((n, n, 3)) * [.05, .10, .24]
        for i in range(10):
            u = (x > .1 + .08 * i) & (x < .18 + .08 * i) & (y > .32) & (y < .60 + .035 * np.sin((x - .1 - .08 * i) / .08 * np.pi))
            im[u] = [.22, .45, .86] if i % 2 else [.93, .92, .86]
        im[(y > .29) & (y < .32) & (x > .08) & (x < .92)] = [.85, .62, .30]
    im = Image.fromarray((np.clip(im, 0, 1) * 255).astype(np.uint8)); d = ImageDraw.Draw(im)
    f, g = ImageFont.truetype(TTF, 74), ImageFont.truetype(TTF, 36)
    f.set_variation_by_axes([32, 750]); g.set_variation_by_axes([32, 500])
    col = (30, 40, 50) if style in (2, 3, 6, 7, 8) else (255, 255, 255)
    d.text((60, 52), album, font=f, fill=col); d.text((63, 146), artist, font=g, fill=col)
    im.save(path, quality=93)


def song(style, k, dur):
    """An eight-bar loop with drums, bass, chords and a tune."""
    style %= 5
    bpm = [112, 96, 84, 120, 104][style]; beat = 60 / bpm; L = int(32 * beat * SR); t = np.arange(L) / SR
    out = np.zeros((L, 2)); root = 40 + (k * 5) % 7; prog = [0, 5, 3, 4] if style != 4 else [0, 5, 7, 2]
    sc = [0, 2, 3, 5, 7, 8, 10] if style in (0, 1, 4) else [0, 2, 4, 5, 7, 9, 11]
    hz = lambda m: 440 * 2 ** ((m - 69) / 12)
    deg = lambda q: 12 * (q // 7) + sc[q % 7]
    def add(at, s, pan=.5, vol=1.):
        i = int(at * SR); s = s[:max(0, L - i)]
        out[i:i + len(s), 0] += s * vol * (1 - pan) * 2; out[i:i + len(s), 1] += s * vol * pan * 2
    e = lambda n, d: np.exp(-np.arange(n) / SR / d)
    drums = style != 2
    for b in range(32):
        T = b * beat; ch = prog[(b // 8) % 4]
        if drums and (b % 2 == 0 or style in (0, 1)):
            n = int(.32 * SR); u = np.arange(n) / SR; add(T, np.sin(2 * np.pi * (52 * u + 5.5 * (1 - np.exp(-u * 32)))) * e(n, .11), vol=.62)
        if drums and b % 2 == 1:
            n = int(.2 * SR); add(T, (rng.normal(size=n) * .5 + np.sin(2 * np.pi * 190 * np.arange(n) / SR)) * e(n, .055), vol=.26)
        for h in range(2):
            if drums:
                n = int(.07 * SR); z = rng.normal(size=n); add(T + h * beat / 2, np.diff(z, prepend=0) * e(n, .018), .62, .085)
            f = hz(root + deg(ch)); n = int(beat * .46 * SR); u = np.arange(n) / SR
            add(T + h * beat / 2, np.tanh(1.8 * np.sin(2 * np.pi * f * u) + .5 * np.sin(4 * np.pi * f * u)) * e(n, .24), vol=.24)
        if b % 4 == 0:
            n = int(4 * beat * SR); u = np.arange(n) / SR; env = np.minimum(1, u * 5) * e(n, 1.6)
            for j, q in enumerate((0, 2, 4, 6)):
                f = hz(root + 24 + deg(ch + q)); s = sum(np.sin(2 * np.pi * f * (1 + dd) * u * m) / m ** 1.5 for m in (1, 2, 3, 4) for dd in (-.002, .002)); add(T, s * env, .2 + .2 * j, .024)
        for h in range(2):
            if rng.random() < .62:
                f = hz(root + 36 + deg(ch + int(rng.choice([0, 2, 4, 5, 7, 9])))); n = int(.7 * SR); u = np.arange(n) / SR
                s = sum(np.sin(2 * np.pi * f * m * u) * np.exp(-u * (3 + 3 * m)) / m for m in range(1, 7)); add(T + h * beat / 2, s, rng.uniform(.3, .7), .11)
    out = np.tanh(out * 1.15) * .8
    return np.tile(out, (int(dur * SR / L) + 1, 1))[:int(dur * SR)]


for folder, artist, album, year, genre, style, bits, rate, songs in ALBUMS:
    d = os.path.join(OUT, folder, album); os.makedirs(d, exist_ok=True); art = os.path.join(OUT, "cover.jpg"); cover(style, artist, album, art)
    for k, title in enumerate(songs):
        pcm = (song(style, k, 170 + (k * 37 + style * 23) % 95) * 32000).astype("<i2").tobytes()
        f = os.path.join(d, "%02d %s.flac" % (k + 1, title))
        subprocess.run(["ffmpeg", "-y", "-v", "error", "-f", "s16le", "-ar", str(SR), "-ac", "2", "-i", "-", "-i", art, "-map", "0", "-map", "1", "-c:v", "copy", "-disposition:v", "attached_pic",
                        "-c:a", "flac", "-ar", str(rate), "-sample_fmt", "s32" if bits == 24 else "s16"] + (["-bits_per_raw_sample", "24"] if bits == 24 else []) +
                       sum((["-metadata", "%s=%s" % kv] for kv in dict(title=title, artist=artist, album=album, date=year, genre=genre, track=k + 1).items()), []) + [f], input=pcm, check=True)
    os.remove(art)

# Invented lyrics for one of the invented songs.
import glob
for f in glob.glob(os.path.join(sys.argv[2], "**", "*Midnight Crossing*.flac"), recursive=True):
    lines = ["Street lamps humming on the harbour wall", "Tail lights painting rivers down the hall", "I kept your ticket in my winter coat",
             "", "Midnight crossing, carry me over", "Engines low and the water still", "Midnight crossing, a little bit closer",
             "To the light on your window sill", "", "Radio whispers from another town", "Static and silver as the sun goes down",
             "I counted every buoy, I counted every star, and none of them could tell me where you are", "",
             "Midnight crossing, carry me over"]
    with open(f[:-5] + ".lrc", "w") as o:
        for i, l in enumerate(lines): o.write("[00:%02d.00]%s\n" % (2 + i * 4, l) if 2 + i * 4 < 60 else "[01:%02d.00]%s\n" % (i * 4 - 58, l))
