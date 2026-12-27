#!/usr/bin/env python3
"""The strongest tones of a line-in recording above a given frequency: each
with its level (dB of full scale) and how far it stands over the median of
the band.  For finding a whistle whose pitch is not known beforehand.

    tools/laptop/sound/peaks.py REC.wav [FROM_HZ [HOW_MANY]]     (2000, 4)"""
import numpy as np, wave, sys
w = wave.open(sys.argv[1]); r = w.getframerate()
lo = float(sys.argv[2]) if len(sys.argv) > 2 else 2000.0
many = int(sys.argv[3]) if len(sys.argv) > 3 else 4
a = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(float).reshape(-1, 2).mean(1)
a = a[r // 2:]                                  # the first half second: the typing's click
x = a - a.mean(); N = len(x)
X = np.abs(np.fft.rfft(x * np.hanning(N))) / (N / 4) / 32768
f = np.fft.rfftfreq(N, 1.0 / r)
d = 20 * np.log10(X + 1e-12)
band = f >= lo
floor = np.median(d[band])
picks = []
for k in np.argsort(np.where(band, d, -999))[::-1]:
    if all(abs(f[k] - p) > 60 for p, _ in picks): picks.append((f[k], d[k]))
    if len(picks) == many: break
print("; ".join("%6.0f Hz %4.0f dB (%2.0f over)" % (p, l, l - floor) for p, l in picks))
