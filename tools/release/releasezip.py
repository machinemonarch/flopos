#!/usr/bin/env python3
"""Pack a release for GitHub: the floppy image, the README and every licence text, in one zip.

    tools/release/releasezip.py X.Y.Z

Called by `make release`.  The tables FLOPOS takes from other projects are
in the finished image too, and their licences want their texts to come
along with it.  Reads releases/flopos-X.Y.Z.img, README.md (README.txt in
the zip, so that any PC opens it), LICENSE and everything in licenses/,
writes releases/flopos-X.Y.Z.zip, and reads it back to check it.
"""
import os, sys, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

if len(sys.argv) != 2:
    sys.exit(__doc__)
name = "flopos-%s" % sys.argv[1]
image = os.path.join(ROOT, "releases", name + ".img")
if os.path.getsize(image) != 1474560:
    sys.exit("%s is not a 1.44 MB floppy image" % image)

pack = [(image, name + ".img"), (os.path.join(ROOT, "README.md"), "README.txt"),
        (os.path.join(ROOT, "LICENSE"), "LICENSE")]
for f in sorted(os.listdir(os.path.join(ROOT, "licenses"))):
    pack.append((os.path.join(ROOT, "licenses", f), "licenses/" + f))

out = os.path.join(ROOT, "releases", name + ".zip")
with zipfile.ZipFile(out + ".new", "w", zipfile.ZIP_DEFLATED) as z:
    for path, inside in pack:
        z.write(path, inside)
with zipfile.ZipFile(out + ".new") as z:
    for path, inside in pack:
        if z.read(inside) != open(path, "rb").read():
            sys.exit("%s came out of the zip different" % inside)
os.replace(out + ".new", out)
print("   packed %s.zip: the image, the README and %d licence files" % (name, len(pack) - 2))
