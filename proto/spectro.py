"""Draws a small spectrogram PNG next to each MP3 (decoded with ffmpeg)."""
import sys, glob, subprocess, numpy as np, matplotlib
matplotlib.use("Agg"); import matplotlib.pyplot as plt
for mp3 in sorted(glob.glob(sys.argv[1] + "/audio/*.mp3")):
    raw = subprocess.run(["ffmpeg", "-loglevel", "error", "-i", mp3, "-f", "f32le", "-ac", "1", "-ar", "24000", "-"], capture_output=True).stdout
    x = np.frombuffer(raw, np.float32) + 1e-7  # avoid log(0) holes in silent tails
    fig = plt.figure(figsize=(6, 1.5), dpi=100); ax = fig.add_axes([0, 0, 1, 1]); ax.axis("off")
    ax.specgram(x, NFFT=1024, Fs=24000, noverlap=768, cmap="magma", vmin=-110, vmax=-20, scale="dB")
    ax.set_yscale("symlog", linthresh=500); ax.set_ylim(40, 12000)
    fig.savefig(mp3[:-4] + ".png"); plt.close(fig)
