#!/usr/bin/env python3
"""zonetest.py -- the clock's time zone sums (src/kernel/rtc.c), built for the PC.

The functions that turn world time into the zone's time and back are taken
from rtc.c as they are, compiled here, and compared with the PC's own zone
tables for every hour of 2024 to 2035: places on Europe's summer time, and
places with none, east and west, on whole, half and quarter hours.

"back to UTC" may be wrong in the one hour a year that comes twice (the
autumn change): no clock can tell those two apart.

    test/zonetest.py          prints ok or FAILED
"""
import datetime, os, re, subprocess, sys, zoneinfo

os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
src = open("src/kernel/rtc.c").read()


def fn(name):
    m = re.search(r"^static [^\n]*\b%s\(.*?^}\n" % name, src, re.S | re.M)
    if not m: sys.exit("FAILED: no %s in rtc.c" % name)
    return m.group(0)


one = re.search(r"^static u32 utc_of\(u32 local\).*\n", src, re.M)
if not one: sys.exit("FAILED: no utc_of in rtc.c")
c = ("#include <stdio.h>\n#include <stdlib.h>\n"
     "typedef unsigned int u32; typedef signed char s8; typedef unsigned char u8;\n"
     "static u32 g_zone; static u32 nts_zone(void) { return g_zone; }\n" +
     fn("days_of") + fn("date_from") + fn("zone_at") + one.group(0) +
     "int main(int n, char **v) { u32 a = strtoul(v[2], 0, 10), b = strtoul(v[3], 0, 10), t;\n"
     "  g_zone = strtoul(v[1], 0, 10);\n"
     "  for (t = a; t < b; t += 3600) printf(\"%u %d %u\\n\", t, (int)zone_at(t), utc_of(t + zone_at(t)));\n"
     "  return 0; }\n")
d = "build/zonetest"
os.makedirs(d, exist_ok=True)
open(d + "/zone.c", "w").write(c)
subprocess.check_call(["gcc", "-O1", "-o", d + "/zone", d + "/zone.c"])

E = datetime.datetime(2000, 1, 1, tzinfo=datetime.timezone.utc)
a = int((datetime.datetime(2024, 1, 1, tzinfo=datetime.timezone.utc) - E).total_seconds())
b = int((datetime.datetime(2036, 1, 1, tzinfo=datetime.timezone.utc) - E).total_seconds())
bad = 0
for name, quarters, summer in [("Europe/Stockholm", 4, 1), ("Europe/London", 0, 1), ("Europe/Helsinki", 8, 1),
                               ("Europe/Lisbon", 0, 1), ("Asia/Kathmandu", 23, 0), ("Pacific/Honolulu", -40, 0),
                               ("Asia/Tokyo", 36, 0), ("Pacific/Kiritimati", 56, 0), ("Etc/GMT+12", -48, 0),
                               ("Asia/Kolkata", 22, 0), ("America/Argentina/Buenos_Aires", -12, 0)]:
    z = ((quarters - 4) & 255) | (0 if summer else 256)       # as nts_zone keeps it
    out = subprocess.check_output([d + "/zone", str(z), str(a), str(b)]).decode().split("\n")
    tz = zoneinfo.ZoneInfo(name)
    wrong = back = n = 0
    for line in out:
        if not line: continue
        t, off, utc = line.split(); t = int(t); n += 1
        want = int((E + datetime.timedelta(seconds=t)).astimezone(tz).utcoffset().total_seconds())
        if int(off) != want:
            wrong += 1
            if wrong < 3: print("  %s at %s: %s, the PC says %s" % (name, E + datetime.timedelta(seconds=t), off, want))
        if int(utc) != t: back += 1
    print("%-32s %6d hours, offset wrong in %d, back to UTC wrong in %d" % (name, n, wrong, back))
    if wrong or back > (12 if summer else 0): bad += 1
print("ok" if not bad else "FAILED")
sys.exit(1 if bad else 0)
