"""Synthesises the test material used for the comparison renders (48 kHz stereo float32)."""
import sys, numpy as np
SR = 48000
rng = np.random.default_rng(7)
out = sys.argv[1]

def env(n, a, d):
    t = np.arange(n) / SR
    return np.minimum(t / max(a, 1e-4), 1) * np.exp(-t / d)

def saw(freq, n, harm_cut=16000):
    t = np.arange(n) / SR
    y = np.zeros(n)
    k = 1
    while k * freq < harm_cut:
        y += np.sin(2 * np.pi * k * freq * t) / k
        k += 1
    return y * 0.6

def place(buf, x, start, pan=0.0):
    n = min(len(x), buf.shape[0] - start)
    buf[start:start + n, 0] += x[:n] * np.sqrt(0.5 * (1 - pan))
    buf[start:start + n, 1] += x[:n] * np.sqrt(0.5 * (1 + pan))

def beat(sec=8, tail=3, bpm=110):
    n = int((sec + tail) * SR); buf = np.zeros((n, 2)); step = 60 / bpm / 4
    for i in range(int(sec / step)):
        s = int(i * step * SR)
        if i % 8 in (0, 3) or i % 16 == 10:  # kick
            m = int(0.35 * SR); t = np.arange(m) / SR
            ph = 2 * np.pi * np.cumsum(45 + 110 * np.exp(-t / 0.03)) / SR
            place(buf, np.sin(ph) * env(m, 0.001, 0.12), s)
        if i % 8 == 4:  # snare
            m = int(0.25 * SR)
            x = rng.standard_normal(m) * env(m, 0.001, 0.06) * 0.5 + np.sin(2 * np.pi * 190 * np.arange(m) / SR) * env(m, 0.001, 0.04) * 0.5
            place(buf, x, s, 0.1)
        if i % 2 == 1 or i % 16 == 14:  # hat
            m = int(0.06 * SR); x = np.diff(rng.standard_normal(m + 1)) * env(m, 0.0005, 0.012) * 0.25
            place(buf, x, s, -0.4 if i % 4 == 1 else 0.4)
    return buf

def arp(sec=8, tail=3, bpm=110):
    n = int((sec + tail) * SR); buf = np.zeros((n, 2)); step = 60 / bpm / 4
    seq = [45, 52, 57, 60, 64, 60, 57, 52, 43, 50, 55, 59, 62, 59, 55, 50]  # Am - G
    for i in range(int(sec / step)):
        note = seq[i % 16] + (12 if (i // 16) % 2 else 0) * 0
        f = 440 * 2 ** ((note - 69) / 12); m = int(step * 1.6 * SR)
        place(buf, saw(f, m) * env(m, 0.002, 0.18) * 0.7, int(i * step * SR), 0.5 if i % 2 else -0.5)
    return buf

def pad(sec=8, tail=3):
    n = int((sec + tail) * SR); buf = np.zeros((n, 2)); m = int(sec * SR)
    shape = np.minimum(np.arange(m) / (0.3 * SR), 1) * np.minimum((m - np.arange(m)) / (0.5 * SR), 1)
    for note, pan in ((45, -0.6), (52, 0.6), (57, -0.2), (60, 0.2), (64, 0.0)):
        for det in (-0.08, 0.08):
            f = 440 * 2 ** ((note + det - 69) / 12)
            place(buf, saw(f, m, 12000) * shape * 0.22, 0, pan + det * 3)
    return buf

def norm(b, peak=0.7):
    return (b / np.max(np.abs(b)) * peak).astype(np.float32)

b, a, p = beat(), arp(), pad()
for name, x in (("beat", b), ("arp", a), ("pad", p), ("loop", b * 0.8 + a * 0.6)):
    norm(x).tofile(f"{out}/{name}.f32")
