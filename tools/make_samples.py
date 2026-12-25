#!/usr/bin/env python3
"""Synthesises Recoil's factory layers (original ECHOSCAPE sounds, made from scratch here).
   Content/Samples/Transient/*.wav   short hits layered ON each detected hit
   Content/Samples/Snapback/*.wav    swells that END on the hit (played before it)
"""
import os
import wave
import numpy as np

SR = 44100
ROOT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "Content", "Samples")
rng = np.random.default_rng(7)


def t(sec):
    return np.arange(int(sec * SR)) / SR


def noise(sec):
    return rng.standard_normal(int(sec * SR))


def onepole_lp(x, hz):
    a = 1 - np.exp(-2 * np.pi * hz / SR)
    y = np.empty_like(x); z = 0.0
    for i, v in enumerate(x):
        z += a * (v - z); y[i] = z
    return y


def hp(x, hz):
    return x - onepole_lp(x, hz)


def bp(x, lo, hi):
    return onepole_lp(hp(x, lo), hi)


def env(n, attack, decay):
    tt = np.arange(n) / SR
    e = np.exp(-tt / max(decay, 1e-4))
    if attack > 0:
        e *= np.minimum(1, tt / attack)
    return e


def tail(x, sec=0.4, wet=0.3):
    """small stereo 'room' made of decaying noise (two decorrelated impulse responses)"""
    n = int(sec * SR)
    irs = [onepole_lp(rng.standard_normal(n), 6000) * np.exp(-np.arange(n) / SR / (sec / 5)) for _ in range(2)]
    out = []
    for ir in irs:
        ir /= np.sqrt(np.sum(ir ** 2)) + 1e-9
        dry = np.concatenate([x, np.zeros(n)])
        y = np.convolve(x, ir)[: len(dry)]
        y = np.concatenate([y, np.zeros(len(dry) - len(y))])
        out.append(dry + wet * y)
    return np.stack(out)


def stereo(x, width=0.0, delay_ms=0.0):
    d = int(delay_ms * SR / 1000)
    r = np.concatenate([np.zeros(d), x])[: len(x)] if d else x.copy()
    l = x
    if width:
        m, s = (l + r) / 2, (l - r) / 2
        l, r = m + s * (1 + width), m - s * (1 + width)
    return np.stack([l, r])


def crush(x, bits, hold):
    y = np.repeat(x[::hold], hold)[: len(x)]
    q = 2 ** (bits - 1)
    return np.round(y * q) / q


def write(folder, name, data):
    if data.ndim == 1:
        data = np.stack([data, data])
    data = data / (np.max(np.abs(data)) + 1e-9) * 0.89
    fade = min(256, data.shape[1] // 4)
    data[:, -fade:] *= np.linspace(1, 0, fade)
    os.makedirs(os.path.join(ROOT, folder), exist_ok=True)
    pcm = (np.clip(data.T, -1, 1) * 32767).astype("<i2")
    with wave.open(os.path.join(ROOT, folder, name + ".wav"), "wb") as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(SR); w.writeframes(pcm.tobytes())


def rev(x):
    return x[..., ::-1].copy()


# ---------------------------------------------------------------- transient layers
T = {}
n = t(0.06); T["01 Analog Click"] = stereo(hp(np.sin(2 * np.pi * (2500 - 18000 * n) * n) * env(len(n), 0, 0.004) + 0.3 * noise(0.06) * env(len(n), 0, 0.002), 300))
n = t(0.12); T["02 Tape Knock"] = stereo(onepole_lp(np.sin(2 * np.pi * 180 * n) * env(len(n), 0, 0.02) + 0.5 * noise(0.12) * env(len(n), 0, 0.006), 3500))
n = t(0.08); x = noise(0.08) * env(len(n), 0, 0.004); x[::997] += 1.5; T["03 Vinyl Pop"] = stereo(bp(x, 400, 5000), 0.2)
n = t(0.1); T["04 Rim Tap"] = stereo(bp(np.sin(2 * np.pi * 820 * n) * env(len(n), 0, 0.015) + np.sin(2 * np.pi * 1630 * n) * env(len(n), 0, 0.008) * 0.6 + noise(0.1) * env(len(n), 0, 0.002), 300, 9000))
n = t(0.12); T["05 Finger Snap"] = tail(bp(noise(0.12) * env(len(n), 0.0005, 0.012), 1200, 6000), 0.25, 0.25)
n = t(0.18); T["06 Stereo Sizzle"] = np.stack([hp(noise(0.18), 6000) * env(len(n), 0.001, 0.04), hp(noise(0.18), 6000) * env(len(n), 0.001, 0.04)])
n = t(0.2); T["07 Air Puff"] = stereo(bp(noise(0.2), 800, 4000) * env(len(n), 0.008, 0.05), 0.4)
n = t(0.07); T["08 Digi Blip"] = stereo(np.sign(np.sin(2 * np.pi * 1760 * n)) * env(len(n), 0, 0.012) * 0.6)
n = t(0.5); T["09 Metal Ping"] = stereo(sum(np.sin(2 * np.pi * f * n) * env(len(n), 0, d) for f, d in [(2350, .12), (3720, .08), (5110, .05), (6930, .03)]), 0, 0.4)
n = t(0.1); T["10 Bit Zap"] = stereo(crush(np.sin(2 * np.pi * (3000 * np.exp(-n * 40)) * n) * env(len(n), 0, 0.03), 4, 6))
x = np.zeros(int(0.06 * SR))
for k, o in enumerate([0, 0.011, 0.023]):
    i = int(o * SR); m = int(0.012 * SR); x[i:i + m] += noise(0.012)[:m] * np.exp(-np.arange(m) / SR / 0.003) * (0.8 + 0.2 * k)
T["11 Clap Tail"] = tail(bp(np.concatenate([x, noise(0.15) * env(int(0.15 * SR), 0, 0.03) * 0.5]), 900, 5000), 0.6, 0.45)
n = t(0.15); T["12 Wood Block"] = stereo(np.sin(2 * np.pi * 1180 * n) * env(len(n), 0, 0.03) + 0.4 * np.sin(2 * np.pi * 2460 * n) * env(len(n), 0, 0.015))
n = t(0.35); T["13 Sub Thump"] = stereo(np.sin(2 * np.pi * (48 + 90 * np.exp(-n * 35)) * n) * env(len(n), 0.001, 0.09))
n = t(0.12); T["14 Glitch Crunch"] = stereo(crush(bp(noise(0.12), 200, 8000) * env(len(n), 0, 0.03), 3, 9), 0.6)
n = t(0.09); T["15 Shaker Tick"] = stereo(hp(noise(0.09), 4000) * env(len(n), 0.006, 0.02), 0.3)
n = t(0.12); T["16 Laser Tick"] = stereo(np.sin(2 * np.pi * (6000 * np.exp(-n * 60) + 300) * n) * env(len(n), 0, 0.025), 0.5, 0.3)

# ---------------------------------------------------------------- snapback layers (end on the hit)
S = {}
n = t(0.6); S["01 Reverse Cymbal"] = rev(np.stack([hp(noise(0.6), 5000) * env(len(n), 0, 0.2) for _ in range(2)]))
n = t(0.35); S["02 Reverse Snare"] = rev(tail(bp(noise(0.35), 300, 7000) * env(len(n), 0, 0.06) + np.sin(2 * np.pi * 190 * n) * env(len(n), 0, 0.03), 0.3, 0.4))
n = t(0.3); S["03 Noise Suck"] = stereo(bp(noise(0.3), 500, 9000) * (n / n[-1]) ** 3, 0.5)
n = t(0.4); ph = np.cumsum(2 * np.pi * (80 + 1400 * (n / n[-1]) ** 2) / SR); S["04 Tape Spin-Up"] = stereo(onepole_lp(np.sign(np.sin(ph)) * 0.4 + np.sin(ph * 2), 5000) * (n / n[-1]) ** 1.5)
n = t(0.45); ph = np.cumsum(2 * np.pi * (300 + 2500 * np.abs(np.sin(n * 28))) / SR); S["05 Vinyl Rewind"] = stereo(bp(np.sin(ph) + 0.3 * noise(0.45), 200, 6000) * (n / n[-1]), 0.3)
S["06 Reverse Clap"] = rev(T["11 Clap Tail"])
x = T["14 Glitch Crunch"][0]; m = int(0.025 * SR); stut = np.concatenate([x[:m] * g for g in np.linspace(0.2, 1, 12)])
S["07 Glitch Stutter-In"] = stereo(stut, 0.4)
n = t(0.05); S["08 Reverse Reverb"] = rev(tail(bp(noise(0.05) * env(len(n), 0, 0.01), 400, 8000), 0.7, 1.2))
n = t(0.5); S["09 Riser Short"] = stereo(bp(noise(0.5), 300 + 0 * n[0], 3000 + 0) * (n / n[-1]) ** 2 + 0.3 * np.sin(np.cumsum(2 * np.pi * (200 + 1200 * n / n[-1]) / SR)) * (n / n[-1]), 0.4)
n = t(0.5); S["10 Reverse 808"] = rev(stereo(np.tanh(2 * np.sin(2 * np.pi * (45 + 60 * np.exp(-n * 30)) * n)) * env(len(n), 0.001, 0.18)))
n = t(0.3); S["11 Laser Rise"] = stereo(np.sin(np.cumsum(2 * np.pi * (200 * np.exp(n / n[-1] * 3.5)) / SR)) * (n / n[-1]) ** 1.2, 0.3, 0.5)
n = t(0.25); S["12 Reverse Hat"] = rev(np.stack([hp(noise(0.25), 7000) * env(len(n), 0, 0.06) for _ in range(2)]))
n = t(0.4); S["13 Air Inhale"] = stereo(bp(noise(0.4), 600, 3000) * np.sin(np.pi * n / n[-1] / 2) ** 2, 0.5)
n = t(0.4); x = bp(noise(0.4), 300, 9000) * (n / n[-1]) ** 2; S["14 Bitcrush Build"] = stereo(np.concatenate([crush(x[i:i + 2205], max(2, int(2 + 8 * i / len(x))), max(1, 12 - int(11 * i / len(x)))) for i in range(0, len(x), 2205)])[: len(x)], 0.3)
n = t(0.35); chord = sum(np.sin(2 * np.pi * f * n) for f in (440, 523.25, 659.25, 783.99)); S["15 Reverse Chord Blip"] = rev(tail(chord * env(len(n), 0, 0.07) * 0.5, 0.3, 0.4))
grains = np.zeros(int(0.45 * SR)); src = bp(noise(0.05), 800, 8000)
for k in range(40):
    pos = int((k / 40) ** 0.6 * (len(grains) - 2205)); g = src[:1100] * np.hanning(1100) * (k / 40)
    grains[pos:pos + 1100] += g
S["16 Granular Rush"] = stereo(grains, 0.6)

for name, x in T.items():
    write("Transient", name, x)
for name, x in S.items():
    write("Snapback", name, x)
print(len(T), "transient +", len(S), "snapback layers written to", ROOT)
