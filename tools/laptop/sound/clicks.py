#!/usr/bin/env python3
"""Per 0.25 s of a line-in recording: the level and what lies below 40 Hz,
where a click or thump at music's start or stop shows.

    tools/laptop/sound/clicks.py REC.wav"""
import numpy as np, wave, sys
w = wave.open(sys.argv[1]); r = w.getframerate()
a = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(float).reshape(-1, 2).mean(1)
N = r // 4
out = []
for i in range(len(a) // N):
    x = a[i*N:(i+1)*N]
    lvl = 20*np.log10(np.sqrt(((x - x.mean())**2).mean())/32768 + 1e-9)
    X = np.fft.rfft(x - x.mean()); f = np.fft.rfftfreq(len(x), 1.0/r)
    low = 20*np.log10(np.sqrt((np.abs(X[(f > 2) & (f < 40)])**2).sum())/len(x)*2/32768 + 1e-9)
    out.append("%5.2f:%4.0f/%4.0f" % (i/4, lvl, low))
for i in range(0, len(out), 6): print("  ".join(out[i:i+6]))
