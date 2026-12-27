#!/usr/bin/env python3
"""mkfir.py -- the player's filter, worked out here.

A CD has 44,100 samples a second; the Sound Blaster Pro plays stereo at
about 22,700.  Halving the rate keeps only what is under about 11 kHz;
anything higher left in folds back down as a harsh, out-of-tune whine.  So
each sample played is a weighted sum of the 24 disc samples around it
(a windowed sinc: cut-off 10.3 kHz, Kaiser window), and as the sample
played falls between the disc's, the weights move with it: 64 sets, one
for each 64th of the way between two of the disc's samples.

In 16 bits the card plays about 44,200 (the ESS 688's nearest), so nothing
needs cutting but what lies between the samples: a second set, s_fir_wide,
cut off at 19.5 kHz.

Writes src/player/gen/fir.h.
"""
import math, os

TAPS, PHASES, RATE, CUT, CUT_WIDE, BETA = 24, 64, 44100.0, 10300.0, 19500.0, 5.0

def i0(x):
    s, t, k = 1.0, 1.0, 1
    while t > 1e-12 * s:
        t *= (x / (2 * k)) ** 2
        s += t
        k += 1
    return s

def weights(frac, cut):
    """Weights for taps at offsets -11..12 from the sample before the point,
    the point being frac of the way to the next."""
    fc, out = cut / RATE, []
    for k in range(TAPS):
        x = (k - (TAPS // 2 - 1)) - frac         # distance from the point, in samples
        sinc = 2 * fc if x == 0 else math.sin(2 * math.pi * fc * x) / (math.pi * x)
        r = x / (TAPS / 2)
        win = i0(BETA * math.sqrt(1 - r * r)) / i0(BETA) if abs(r) < 1 else 0.0
        out.append(sinc * win)
    s = sum(out)
    return [w / s for w in out]                  # loudness kept the same at every point

def main():
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
    path = os.path.join(root, "src", "player", "gen", "fir.h")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write("/* Made by tools/build/mkfir.py: the player's filter, %d taps, %d points between samples. */\n" % (TAPS, PHASES))
        f.write("#define FIR_TAPS %d\n#define FIR_PHASES %d\n#define FIR_BEFORE %d\n" % (TAPS, PHASES, TAPS // 2 - 1))
        for name, cut in (("s_fir", CUT), ("s_fir_wide", CUT_WIDE)):
            f.write("static const float %s[FIR_PHASES][FIR_TAPS] = {\n" % name)
            for p in range(PHASES):
                f.write("    { " + ", ".join("%.8ef" % w for w in weights(p / PHASES, cut)) + " },\n")
            f.write("};\n")

if __name__ == "__main__":
    main()
