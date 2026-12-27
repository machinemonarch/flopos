#!/usr/bin/env python3
"""Per 4 s of a line-in recording: the level at each given frequency (dB of
full scale) and how far it stands over its neighbourhood (the median of the
200 Hz around it).  For quiet tones that spec.py's top three never show.

    tools/laptop/sound/tone.py REC.wav 440 11046 ..."""
import numpy as np, wave, sys
w = wave.open(sys.argv[1]); r = w.getframerate()
hz = [float(h) for h in sys.argv[2:]] or [440.0]
a = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(float).reshape(-1, 2).mean(1)
N = r * 4
for i in range(len(a) // N):
    x = a[i*N:(i+1)*N]; x = x - x.mean()
    X = np.abs(np.fft.rfft(x * np.hanning(N))) / (N/4) / 32768
    f = np.fft.rfftfreq(N, 1.0/r)
    d = 20*np.log10(X + 1e-12)
    out = []
    for h in hz:
        near = (f > h - 3) & (f < h + 3)
        k = np.argmax(np.where(near, d, -999))
        floor = np.median(d[(f > h - 100) & (f < h + 100)])
        out.append("%6.0f Hz %4.0f dB, %2.0f over" % (f[k], d[k], d[k] - floor))
    print("%2d s: %s" % (i*4, "; ".join(out)))
