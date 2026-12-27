#!/usr/bin/env python3
"""Per 4 s of a line-in recording: level, the three strongest tones, and the
strongest between 10 and 12 kHz against its surroundings.

    tools/laptop/sound/spec.py REC.wav"""
import numpy as np, wave, sys
w = wave.open(sys.argv[1]); r = w.getframerate()
a = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(float).reshape(-1, 2).mean(1)
N = r * 4
for i in range(len(a) // N):
    x = a[i*N:(i+1)*N]; x = x - x.mean()
    lvl = 20*np.log10(np.sqrt((x**2).mean())/32768 + 1e-9)
    X = np.abs(np.fft.rfft(x * np.hanning(N))) / (N/4) / 32768
    f = np.fft.rfftfreq(N, 1.0/r)
    d = 20*np.log10(X + 1e-12)
    top = np.argsort(d)[::-1]
    picks = []
    for k in top:
        if all(abs(f[k] - p) > 50 for p, _ in picks): picks.append((f[k], d[k]))
        if len(picks) == 3: break
    band = (f > 10000) & (f < 12000)
    kb = np.argmax(np.where(band, d, -999)); floor = np.median(d[band])
    print("%2d s: %4.0f dB; tones %s; 10-12 kHz: %5.0f Hz %4.0f dB, %2.0f dB over its floor" % (
        i*4, lvl, ", ".join("%5.0f Hz %4.0f" % p for p in picks), f[kb], d[kb], d[kb] - floor))
