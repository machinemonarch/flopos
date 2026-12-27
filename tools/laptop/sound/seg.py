#!/usr/bin/env python3
"""Per second of a line-in recording: the whole level and the level at 1, 2,
3, 5, 7 and 11 kHz (dB of full scale).  Made for the shell command
hushtest (test builds): a 1 kHz tone at -24, -42 and -60 dB, where 3, 5, 7
and 11 kHz show the ESS's step at zero (odd harmonics of a square).

    tools/laptop/sound/seg.py REC.wav"""
import numpy as np, wave, sys
w = wave.open(sys.argv[1]); r = w.getframerate()
a = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(float).reshape(-1, 2).mean(1)
N = r
def lv(X, f, hz, wd=15):
    m = (f > hz - wd) & (f < hz + wd); return 10*np.log10((X[m]**2).sum() + 1e-30)
for i in range(len(a)//N):
    x = a[i*N:(i+1)*N]; x = x - x.mean()
    X = np.abs(np.fft.rfft(x*np.hanning(N)))/(N/2)/32768*np.sqrt(2/1.5)
    f = np.fft.rfftfreq(N, 1.0/r)
    tot = 10*np.log10((x**2).mean()/32768**2 + 1e-30)
    print("%2d s: all %5.1f  1k %6.1f  2k %6.1f  3k %6.1f  5k %6.1f  7k %6.1f  11k %6.1f" % (
        i, tot, lv(X,f,1000), lv(X,f,2000), lv(X,f,3000), lv(X,f,5000), lv(X,f,7000), lv(X,f,11000)))
