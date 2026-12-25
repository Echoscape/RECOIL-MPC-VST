#!/usr/bin/env python3
"""build_skins.py - builds Recoil's glitch-themed MPC touch UI into ../skins/.

  F1 PERFORM  hand-made visualizer:
                * the selected SNAPBACK layer's waveform ending on the HIT line and the TRANSIENT
                  layer's waveform starting on it (drawn from the built-in samples; your own samples
                  show a generic frame)
                * a glitch burst on every detected hit, an output meter
                * layer names + where they come from (factory / Recoil Samples / project pool)
                * On / Solo switches, Bypass, Limiter, Monitor, and an XY pad for the layer balance
     TRIGGER  (sub-tab) detector settings and look-ahead
  F2 TRANSIENT   F3 SNAPBACK   F4 OUTPUT

How the moving parts work: an MPC skin has no live drawing, so each visual is a "film strip" of
radio buttons bound to a display parameter that the plugin updates (one image per value).

Usage (after a native build so build/params.json exists):
    python3 skin/build_skins.py --sdk /path/to/mpc-plugin-builder-sdk
"""
import argparse
import os
import random
import sys
import wave

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from skinlib import O, bounds, build, entry, image, label_text, label_value, tab, toggle, xypad  # noqa: E402

BLACK, CYAN, MAGENTA, LIME, WHITE = (6, 4, 10), (0, 255, 240), (255, 0, 170), (190, 255, 40), (240, 240, 255)
LAYER_PARAMS = ["On", "Solo", "Sample", "Volume", "Pitch", "Reverse", "Polarity", "Shift", "Attack", "Decay",
                "Low Cut", "High Cut", "Width", "Pan", "Pan Follow", "Dynamics"]
PAGES = [
    ("TRIGGER", ["Trigger", "Algorithm", "Threshold", "Detail", "Response", "Det Low Cut", "Det High Cut", "Monitor", "Lookahead"]),
    ("TRANSNT", ["T " + p for p in LAYER_PARAMS]),
    ("SNAPBACK", ["S " + p for p in LAYER_PARAMS]),
    ("OUTPUT", ["Dry", "Layers", "Limiter", "Ceiling", "Bypass", "Output", "T Source", "S Source"]),
]
FN = {"PERFORM": (0, 0), "TRIGGER": (0, 1), "TRANSNT": (1, 0), "SNAPBACK": (2, 0), "OUTPUT": (3, 0)}
DYNAMIC = {"T Sample", "S Sample", "T Source", "S Source"}
BIPOLAR = ("T Pitch", "S Pitch", "T Shift", "S Shift", "T Pan", "S Pan")
QLINKS = ["T Sample", "S Sample", "T Volume", "S Volume", "Threshold", "Detail", "T Pitch", "S Pitch",
          "T Decay", "S Attack", "T Shift", "S Shift", "Dry", "Layers", "T Width", "Output"]
THEME = {"kit": "violet", "accent": "ff00fff0", "background": "ff06040a", "text": "fff0f0ff", "muted": "ff9a8cc8"}

SCOPE = (24, 78, 720, 214)             # x, y, w, h  (left half: snapback, right half: transient)
HALF = SCOPE[2] // 2


def read_wav(path):
    import numpy as np
    with wave.open(path) as w:
        n, ch = w.getnframes(), w.getnchannels()
        x = np.frombuffer(w.readframes(n), dtype="<i2").astype(float) / 32768.0
    return x.reshape(-1, ch).mean(axis=1)


def make_images(out):
    import numpy as np
    from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

    def font(size):
        try:
            return ImageFont.load_default(size=size)
        except TypeError:
            return ImageFont.load_default()

    random.seed(13)
    W, H = 1280, 628
    bg = Image.new("RGBA", (W, H), BLACK + (255,))
    fx = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(fx)
    for _ in range(70):                                      # datamosh blocks (kept faint behind the controls)
        x, y = random.randint(0, W), random.randint(0, H)
        w, h = random.randint(20, 260), random.randint(2, 12)
        d.rectangle((x, y, x + w, y + h), fill=random.choice([CYAN, MAGENTA, LIME, (90, 50, 170)]) + (random.randint(10, 26),))
    bg.alpha_composite(fx)
    lines = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    ld = ImageDraw.Draw(lines)
    for y in range(0, H, 3):                                 # scanlines
        ld.line((0, y, W, y), fill=(0, 0, 0, 60))
    bg.alpha_composite(lines)
    # RGB-split title
    title = Image.new("RGBA", (W, 80), (0, 0, 0, 0))
    for off, col in [((-4, 0), MAGENTA), ((4, 2), CYAN), ((0, 0), WHITE)]:
        ImageDraw.Draw(title).text((24 + off[0], 6 + off[1]), "RECOIL", fill=col + (255,), font=font(54))
    for k in range(4):                                       # slice-shift glitch on the title
        y0 = random.randint(10, 60); h = random.randint(3, 8); dx = random.randint(-14, 14)
        strip = title.crop((0, y0, W, y0 + h)); title.paste((0, 0, 0, 0), (0, y0, W, y0 + h)); title.alpha_composite(strip, (dx, y0))
    bg.alpha_composite(title, (0, 0))
    d = ImageDraw.Draw(bg)
    d.text((262, 34), "TRANSIENT + SNAPBACK DRUM LAYERING  //  ECHOSCAPE", fill=(160, 150, 210, 255), font=font(15))
    x, y, w, h = SCOPE
    d.rectangle((x - 3, y - 3, x + w + 3, y + h + 3), outline=CYAN + (200,), width=2)
    d.rectangle((x, y, x + w, y + h), fill=(10, 6, 22, 235))
    for gx in range(x, x + w, 30):
        d.line((gx, y, gx, y + h), fill=(40, 30, 80, 255))
    d.line((x, y + h // 2, x + w, y + h // 2), fill=(50, 40, 100, 255))
    d.line((x + HALF, y - 10, x + HALF, y + h + 10), fill=WHITE + (255,), width=2)
    d.text((x + HALF, y - 14), "HIT", fill=WHITE + (255,), font=font(14), anchor="ms")
    d.text((x + 8, y + 6), "SNAPBACK  <<", fill=MAGENTA + (255,), font=font(14))
    d.text((x + w - 8, y + 6), ">>  TRANSIENT", fill=CYAN + (255,), font=font(14), anchor="ra")
    bg = Image.alpha_composite(Image.new("RGBA", (W, H), BLACK + (255,)), bg)     # fully opaque
    bg.save(os.path.join(out, "perform_bg.png"))

    def wave_img(samples, colour, align_end):
        """waveform frame for one half of the scope, RGB-split, ending (snapback) or starting (transient) on the hit"""
        im = Image.new("RGBA", (HALF, h), (0, 0, 0, 0))
        if samples is None:                                   # your own sample: generic glitch frame
            dd = ImageDraw.Draw(im)
            for k in range(60):
                xx = random.randint(0, HALF); hh = random.randint(4, h // 2)
                dd.line((xx, h // 2 - hh, xx, h // 2 + hh), fill=colour + (90,))
            dd.text((HALF // 2, h // 2), "YOUR SAMPLE", fill=WHITE + (230,), font=font(18), anchor="mm")
            return im
        n = len(samples)
        span = min(n, int(0.6 * 44100))                       # show up to 600 ms either side of the hit
        seg = samples[-span:] if align_end else samples[:span]
        cols = HALF if span >= 0.6 * 44100 else max(8, int(HALF * span / (0.6 * 44100)))
        peaks = np.array([np.max(np.abs(c)) if len(c) else 0 for c in np.array_split(seg, cols)])
        peaks = peaks / (peaks.max() + 1e-9)
        base = Image.new("RGBA", (HALF, h), (0, 0, 0, 0))
        dd = ImageDraw.Draw(base)
        x0 = HALF - cols if align_end else 0
        for i, pk in enumerate(peaks):
            hh = max(1, int(pk * (h // 2 - 8)))
            dd.line((x0 + i, h // 2 - hh, x0 + i, h // 2 + hh), fill=WHITE + (255,))
        r = ImageChops.multiply(base, Image.new("RGBA", base.size, colour + (255,)))
        ghost = ImageChops.multiply(base, Image.new("RGBA", base.size, (MAGENTA if colour == CYAN else CYAN) + (110,)))
        im.alpha_composite(ghost, (3, 0)); im.alpha_composite(r, (0, 0))
        return im

    names = []
    for folder in ("Transient", "Snapback"):
        dirp = os.path.join(PROJECT, "Content", "Samples", folder)
        names += [os.path.join(dirp, f) for f in sorted(os.listdir(dirp)) if f.lower().endswith(".wav")]
    clear = Image.new("RGBA", (HALF, h), (0, 0, 0, 0))
    clear.save(os.path.join(out, "clear_half.png"))
    for i in range(33):
        data = read_wav(names[i]) if i < len(names) else None
        wave_img(data, CYAN, False).save(os.path.join(out, "t_view_%02d.png" % i))
        wave_img(data, MAGENTA, True).save(os.path.join(out, "s_view_%02d.png" % i))

    # hit burst frames (7 = fresh hit ... 1 = fading), drawn around the HIT line
    BW = 200
    Image.new("RGBA", (BW, h), (0, 0, 0, 0)).save(os.path.join(out, "hit_0.png"))
    for f in range(1, 8):
        im = Image.new("RGBA", (BW, h), (0, 0, 0, 0))
        dd = ImageDraw.Draw(im)
        a = int(255 * f / 7)
        for k in range(f * 5):
            yy = random.randint(0, h); hh = random.randint(2, 10); ww = random.randint(10, BW // 2 * f // 7 + 10)
            xx = BW // 2 - ww // 2 + random.randint(-20, 20)
            dd.rectangle((xx, yy, xx + ww, yy + hh), fill=random.choice([CYAN, MAGENTA, LIME, WHITE]) + (a,))
        dd.line((BW // 2, 0, BW // 2, h), fill=WHITE + (a,), width=2 + f)
        im.save(os.path.join(out, "hit_%d.png" % f))

    # output meter frames
    MW, MH = 40, 300
    for m in range(12):
        im = Image.new("RGBA", (MW, MH), (0, 0, 0, 0))
        dd = ImageDraw.Draw(im)
        for k in range(12):
            y1 = MH - (k + 1) * (MH // 12) + 3
            col = LIME if k < 8 else (CYAN if k < 10 else MAGENTA)
            dd.rectangle((4, y1, MW - 4, y1 + MH // 12 - 6), fill=col + ((255 if k <= m and m > 0 else 28),))
        im.save(os.path.join(out, "meter_%02d.png" % m))

    def key(text, colour, on, w=150, hgt=56):
        im = Image.new("RGBA", (w, hgt), (0, 0, 0, 0))
        dd = ImageDraw.Draw(im)
        if on:
            dd.rectangle((6, 6, w - 3, hgt - 3), fill=(MAGENTA if colour == CYAN else CYAN) + (160,))
        dd.rectangle((3, 3, w - 6, hgt - 6), fill=(colour if on else (24, 16, 44)) + (255,), outline=colour + (255,), width=2)
        dd.text((w // 2 - 1, hgt // 2 - 1), text, fill=(BLACK if on else colour) + (255,), font=font(18), anchor="mm")
        return im

    for name, colour in [("T ON", CYAN), ("S ON", MAGENTA), ("T SOLO", CYAN), ("S SOLO", MAGENTA), ("BYPASS", WHITE), ("LIMITER", LIME), ("MONITOR", LIME)]:
        slug = name.lower().replace(" ", "_")
        key(name, colour, True).save(os.path.join(out, "key_%s_on.png" % slug))
        key(name, colour, False).save(os.path.join(out, "key_%s_off.png" % slug))

    XW, XH = 400, 236
    xy = Image.new("RGBA", (XW, XH), (12, 8, 26, 240))
    xd = ImageDraw.Draw(xy)
    for i in range(0, XW, 20):
        xd.line((i, 0, i, XH), fill=(40, 30, 80, 255))
    for j in range(0, XH, 20):
        xd.line((0, j, XW, j), fill=(40, 30, 80, 255))
    xd.rectangle((1, 1, XW - 2, XH - 2), outline=CYAN + (255,), width=2)
    xd.text((XW - 8, XH - 8), "SNAPBACK VOL  >", fill=MAGENTA, font=font(15), anchor="rs")
    xd.text((8, 8), "^  TRANSIENT VOL", fill=CYAN, font=font(15), anchor="lt")
    xy.save(os.path.join(out, "xy_layers.png"))
    dot = Image.new("RGBA", (40, 40), (0, 0, 0, 0))
    dd = ImageDraw.Draw(dot)
    dd.rectangle((10, 10, 32, 32), fill=MAGENTA + (200,)); dd.rectangle((6, 6, 28, 28), fill=CYAN + (255,))
    dot.save(os.path.join(out, "xy_dot.png"))


def strip(name, handle, prefix, count, x, y, w, h):
    """a film strip: `count` stacked radio buttons; only the one matching the value shows its image"""
    comps = []
    for i in range(count):
        data = O(("version", 2), ("onImage", "%s%s.png" % (prefix, ("%02d" % i) if "view" in prefix or "meter" in prefix else str(i))),
                 ("offImage", "clear_half.png" if "view" in prefix else "hit_0.png"), ("buttonId", i), ("numButtonsInGroup", count),
                 ("handleName", handle), ("gestureBehaviour", "Instant"))
        comps.append(entry("%s %d" % (name, i), "Button", data, bounds(x, y, w, h)))
    return comps


def perform(params):
    idx = {p["name"]: p["index"] for p in params}
    P = lambda n: "Parameter %d" % idx[n]
    x, y, w, h = SCOPE
    comps = [image("bg", "perform_bg.png", 0, 0, 1280, 628)]
    comps += strip("snap view", P("S View"), "s_view_", 33, x, y, HALF, h)
    comps += strip("trans view", P("T View"), "t_view_", 33, x + HALF, y, HALF, h)
    comps += strip("hit", P("Hit"), "hit_", 8, x + HALF - 100, y, 200, h)
    comps += strip("meter", P("Meter"), "meter_", 12, 770, 78, 40, 300)
    # layer names and sources
    comps.append(label_value("s name", P("S Sample"), x, y + h + 12, HALF - 10, 34, 22, "ffff00aa", "left verticallyCentred"))
    comps.append(label_value("s src", P("S Source"), x, y + h + 44, HALF - 10, 26, 15, "ff9a8cc8", "left verticallyCentred"))
    comps.append(label_value("t name", P("T Sample"), x + HALF + 10, y + h + 12, HALF - 10, 34, 22, "ff00fff0", "right verticallyCentred"))
    comps.append(label_value("t src", P("T Source"), x + HALF + 10, y + h + 44, HALF - 10, 26, 15, "ff9a8cc8", "right verticallyCentred"))
    # switches
    keys = [("S On", "s_on"), ("S Solo", "s_solo"), ("T Solo", "t_solo"), ("T On", "t_on")]
    for i, (pn, slug) in enumerate(keys):
        comps.append(toggle("key %s" % slug, P(pn), "key_%s_on.png" % slug, "key_%s_off.png" % slug, 24 + i * 180, 396, 150, 56))
    for i, (pn, slug) in enumerate([("Bypass", "bypass"), ("Limiter", "limiter"), ("Monitor", "monitor")]):
        comps.append(toggle("key %s" % slug, P(pn), "key_%s_on.png" % slug, "key_%s_off.png" % slug, 24 + i * 180, 556, 150, 56))
    for i, (pn, cap) in enumerate([("Threshold", "THRESHOLD"), ("Detail", "DETAIL"), ("Lookahead", "LOOKAHEAD"), ("Algorithm", "ALGORITHM")]):
        comps.append(label_text("c %d" % i, cap, 24 + i * 180, 466, 170, 22, 14, "ff9a8cc8"))
        comps.append(label_value("v %d" % i, P(pn), 24 + i * 180, 488, 170, 40, 24, "fff0f0ff", "left verticallyCentred"))
    comps.append(label_text("meter cap", "OUT", 770, 384, 60, 22, 14, "ff9a8cc8", "horizontallyCentred verticallyCentred"))
    comps.append(image("xy field", "xy_layers.png", 852, 78, 400, 236))
    comps.append(xypad("xy", P("S Volume"), P("T Volume"), "xy_dot.png", 852, 78, 400, 236))
    for i, (pn, cap) in enumerate([("T Volume", "T VOL"), ("S Volume", "S VOL"), ("Dry", "DRY"), ("Output", "OUTPUT")]):
        cx = 852 + (i % 2) * 210; cy = 336 + (i // 2) * 74
        comps.append(label_text("o c %d" % i, cap, cx, cy, 190, 22, 14, "ff9a8cc8"))
        comps.append(label_value("o v %d" % i, P(pn), cx, cy + 22, 190, 40, 26, "fff0f0ff", "left verticallyCentred"))
    comps.append(label_text("hint", "Q-LINKS 1-2: LAYER SAMPLES  //  3-4: LAYER VOLUMES  //  5-6: THRESHOLD, DETAIL", 852, 500, 410, 50, 13, "ff9a8cc8"))
    return tab("PERFORM", comps, "ff06040a")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sdk", required=True, help="path to the MPC plugin builder SDK")
    ap.add_argument("--basic", action="store_true", help="skip the PERFORM page (fallback if the MPC rejects it)")
    ap.add_argument("--out", default=None, help="destination folder (default: skins/)")
    a = ap.parse_args()
    build(PROJECT, a.sdk, PAGES, FN, perform, QLINKS, make_images, DYNAMIC, THEME, a.out, a.basic, bipolar=BIPOLAR)


if __name__ == "__main__":
    main()
