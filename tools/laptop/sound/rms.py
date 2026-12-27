#!/usr/bin/env python3
"""Level of a line-in recording, left/right in dB of full scale, per 0.5 s.

    tools/laptop/sound/rms.py REC.wav

For the laptop's sound recorded with tools/laptop/rig.py listen."""
import numpy as np, wave, sys
w = wave.open(sys.argv[1]); r = w.getframerate()
a = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(float).reshape(-1, 2)
N = r // 2; out = []
for i in range(len(a)//N):
    x = a[i*N:(i+1)*N]; x = x - x.mean(0)
    out.append("%4.1f:%4.0f/%4.0f" % (i*0.5, *[20*np.log10(np.sqrt((x[:,c]**2).mean())/32768+1e-9) for c in (0,1)]))
for i in range(0, len(out), 6): print("  ".join(out[i:i+6]))
