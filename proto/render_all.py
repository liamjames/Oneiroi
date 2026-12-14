"""Renders every comparison clip, level-matches each group and writes MP3s + manifest.json.
usage: python3 render_all.py <render-binary> <input-dir> <out-dir>"""
import sys, json, subprocess, os, numpy as np
R, IN, OUT = sys.argv[1:4]
os.makedirs(OUT + "/audio", exist_ok=True)
SR = 48000

FILTERS = [
    ("svf-lp", "Current SVF, LP", dict(filter="svf", fmode=0.1), True),
    ("svf-bp", "Current SVF, BP", dict(filter="svf", fmode=0.35), True),
    ("svf-comb", "Current comb", dict(filter="svf", fmode=0.9), True),
    ("ladder-lp24", "Ladder LP24", dict(filter="ladder", fmode=0.1), False),
    ("ladder-bp", "Ladder BP", dict(filter="ladder", fmode=0.6), False),
    ("formant", "Formant (vowel)", dict(filter="formant", fmode=0.35), False),
    ("svf-notch", "SVF notch (new mode)", dict(filter="notch"), False),
    ("svf-peak", "SVF peak (new mode)", dict(filter="peak"), False),
]
FILTER_SETTINGS = [
    ("f1", "Drum + bass loop, cutoff sweep up and back, low resonance", "loop", dict(cut="0.3:0.95:0.3", res="0.25")),
    ("f2", "Same loop, cutoff sweep, high resonance", "loop", dict(cut="0.3:0.95:0.3", res="0.8")),
    ("f3", "Pad chord, slow sweep, resonance at the edge of self-oscillation", "pad", dict(cut="0.25:0.8", res="0.93")),
]
RESOS = [
    ("ks", "Current comb resonator", dict(reso="ks"), True),
    ("modal", "Modal (12 modes)", dict(reso="modal"), False),
    ("strings", "Sympathetic strings", dict(reso="strings"), False),
]
RESO_SETTINGS = [
    ("r1", "Drums, short ring, Dissonance at 0", "beat", dict(tune="0.5", fb="0.4", diss="0")),
    ("r2", "Drums, long ring, Dissonance at 0.6", "beat", dict(tune="0.35", fb="0.85", diss="0.6")),
    ("r3", "Arpeggio, low tune, near-infinite feedback, Dissonance at 0.3", "arp", dict(tune="0.3", fb="0.97", diss="0.3")),
    ("r4", "Pad, Tune swept upward, full Dissonance", "pad", dict(tune="0.2:0.8", fb="0.8", diss="1")),
]
CHAIN_COMMON = dict(cut="0.4:0.75:0.45", res="0.55", tune="0.5", fb="0.75", diss="0.2", rvol="0.6", fvol="1", echo="1", amb="1")
CHAINS = [
    ("c-current", "Current: SVF LP into comb resonator", dict(filter="svf", fmode=0.1, reso="ks"), True),
    ("c-svf-modal", "SVF LP into modal", dict(filter="svf", fmode=0.1, reso="modal"), False),
    ("c-ladder-modal", "Ladder LP24 into modal", dict(filter="ladder", fmode=0.1, reso="modal"), False),
    ("c-formant-strings", "Formant into sympathetic strings", dict(filter="formant", fmode=0.35, reso="strings"), False),
]
CHAIN_SETTINGS = [("c1", "Drum + bass loop through the whole chain (filter in position 1, echo and ambience on)", "loop", {})]

def run(name, inp, params):
    raw = f"/tmp/{name}.f32"
    args = [R, f"in={IN}/{inp}.f32", f"out={raw}"] + [f"{k}={v}" for k, v in params.items()]
    perf = json.loads(subprocess.check_output(args).decode())
    x = np.fromfile(raw, np.float32).reshape(-1, 2)
    os.remove(raw)
    assert np.isfinite(x).all(), name
    return x, perf

def rms(x):
    # RMS over the loud part only, so tails and silence don't skew matching.
    e = np.sqrt((x ** 2).mean(axis=1))
    loud = e[e > e.max() * 0.01] if e.max() > 0 else e
    return float(np.sqrt((loud ** 2).mean()) + 1e-12)

def write(name, x, gain):
    y = np.clip(x * gain, -1, 1).astype(np.float32)
    p = subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "f32le", "-ar", str(SR), "-ac", "2", "-i", "-",
                        "-codec:a", "libmp3lame", "-b:a", "192k", f"{OUT}/audio/{name}.mp3"], input=y.tobytes())
    assert p.returncode == 0

TARGET = 10 ** (-20 / 20)
def group(gid, label, inp, base, variants):
    clips, perfs = [], []
    for vid, vlabel, params, current in variants:
        x, perf = run(f"{gid}-{vid}", inp, {**base, **params})
        clips.append((vid, vlabel, current, x)); perfs.append(perf)
    entries = []
    for (vid, vlabel, current, x), perf in zip(clips, perfs):
        r = rms(x); g = min(TARGET / r, 0.98 / max(float(np.abs(x).max()), 1e-9))
        write(f"{gid}-{vid}", x, g)
        entries.append(dict(id=vid, label=vlabel, current=current, file=f"audio/{gid}-{vid}.mp3",
                            raw_level_db=round(20 * np.log10(r), 1), applied_gain_db=round(20 * np.log10(g), 1), **perf))
    return dict(id=gid, label=label, input=inp, params=base, variants=entries)

manifest = dict(inputs=[], filters=[], resonators=[], chains=[])
for inp in ("loop", "beat", "arp", "pad"):
    x = np.fromfile(f"{IN}/{inp}.f32", np.float32).reshape(-1, 2) * 0.2 * 6  # same gain path, no processing
    write(f"dry-{inp}", x, min(TARGET / rms(x), 0.98 / float(np.abs(x).max())))
    manifest["inputs"].append(dict(id=inp, file=f"audio/dry-{inp}.mp3"))
for gid, label, inp, base in FILTER_SETTINGS:
    manifest["filters"].append(group(gid, label, inp, base, FILTERS)); print(gid, flush=True)
for gid, label, inp, base in RESO_SETTINGS:
    manifest["resonators"].append(group(gid, label, inp, {**base, "rvol": "0.8"}, RESOS)); print(gid, flush=True)
for gid, label, inp, base in CHAIN_SETTINGS:
    manifest["chains"].append(group(gid, label, inp, {**CHAIN_COMMON, **base}, CHAINS)); print(gid, flush=True)
json.dump(manifest, open(f"{OUT}/manifest.json", "w"), indent=1)
