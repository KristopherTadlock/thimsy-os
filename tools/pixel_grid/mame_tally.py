import sys, zipfile, collections
import xml.etree.ElementTree as ET
z = zipfile.ZipFile(sys.argv[1])
name = [n for n in z.namelist() if n.endswith('.xml')][0]
print('xml', name, file=sys.stderr)
games = 0
res = collections.Counter()     # (w,h,rotate-normalised?) per game; keyed by 'WxH' as the screen is output
res_games = collections.defaultdict(set)
refresh = collections.Counter()
types = collections.Counter()
nodisp = 0
with z.open(name) as f:
    for ev, el in ET.iterparse(f, events=('end',)):
        if el.tag not in ('machine', 'game'):
            continue
        if el.get('isbios') == 'yes' or el.get('isdevice') == 'yes' or el.get('runnable') == 'no':
            el.clear(); continue
        games += 1
        seen = set()
        n = 0
        for d in el.findall('display'):
            t = d.get('type')
            if t not in ('raster', 'lcd', 'svg', 'vector'):
                continue
            n += 1
            types[t] += 1
            if t == 'vector':
                continue
            w, h = d.get('width'), d.get('height')
            if not w or not h:
                continue
            rot = int(d.get('rotate') or 0)
            w, h = int(w), int(h)
            key = (w, h, rot in (90, 270))   # MAME reports the unrotated frame; rotated games show h x w
            seen.add(key)
            refresh[d.get('refresh')] += 1
        if n == 0: nodisp += 1
        for k in seen:
            res_games[k].add(el.get('name'))
        el.clear()
out = sorted(res_games.items(), key=lambda kv: -len(kv[1]))
print('games', games, 'no display', nodisp, 'types', dict(types), file=sys.stderr)
print('w,h,rotated,games')
for (w, h, r), g in out:
    print('%d,%d,%d,%d' % (w, h, 1 if r else 0, len(g)))
