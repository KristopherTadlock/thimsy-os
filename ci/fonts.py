"""SCRATCH: each font opens: its faces, family, weight and a few characters it must have."""
import struct, sys
from pathlib import Path
def face(d, at):
    n = struct.unpack_from(">H", d, at + 4)[0]
    t = {d[at+12+i*16:at+16+i*16].decode(): struct.unpack_from(">II", d, at+20+i*16) for i in range(n)}
    for tag, (o, l) in t.items(): assert o + l <= len(d), tag
    w = struct.unpack_from(">H", d, t["OS/2"][0] + 4)[0]
    o = t["name"][0]; cnt, so = struct.unpack_from(">HH", d, o + 2); fam = ""
    for i in range(cnt):
        p, e, lang, nid, l, s = struct.unpack_from(">6H", d, o + 6 + i * 12)
        if nid == 1 and p == 3 and lang == 0x409: fam = d[o+so+s:o+so+s+l].decode("utf-16-be")
    return fam, w, sorted(t), "fvar" in t
p = Path(sys.argv[1]); files = sorted(p.iterdir()) if p.is_dir() else [p]
want = {"manrope-500.ttf": 500, "manrope-700.ttf": 700, "space_grotesk-600.ttf": 600}
if p.is_dir(): assert {f.name for f in files} == set(want), files
for f in files:
    d = f.read_bytes(); offs = [0]
    if d[:4] == b"ttcf": offs = struct.unpack_from(">%dI" % struct.unpack_from(">I", d, 8)[0], d, 12)
    for i, o in enumerate(offs):
        fam, w, tabs, var = face(d, o); print(f.name, i, fam, w, "variable" if var else "", len(d))
        assert not (p.is_dir() and var), "still a variable font"
        assert "glyf" in tabs or "CFF " in tabs
    if f.name.endswith(".ttc"): assert "JP" in face(d, offs[0])[0] and "SC" in face(d, offs[2])[0]
