"""Estimate the size of a per-game control summary built from MAME -listxml (data only)."""
import sys, zipfile, json, gzip
import xml.etree.ElementTree as ET

z = zipfile.ZipFile(sys.argv[1])
out, parent = {}, {}
with z.open(z.namelist()[0]) as f:
    for ev, el in ET.iterparse(f, events=('end',)):
        if el.tag != 'machine':
            continue
        a = el.attrib
        inp = el.find('input')
        if (a.get('isdevice') == 'yes' or a.get('isbios') == 'yes' or a.get('runnable') == 'no'
                or a.get('ismechanical') == 'yes' or inp is None or int(inp.get('coins', '0') or 0) == 0):
            el.clear(); continue
        ctl = []
        for c in inp.findall('control'):
            d = {'t': c.get('type')}
            for k in ('player', 'buttons', 'ways', 'ways2'):
                if c.get(k):
                    d[k[0] if k != 'ways2' else 'w2'] = c.get(k)
            ctl.append(d)
        rec = {'p': inp.get('players'), 'c': ctl}
        if a.get('cloneof'):
            parent[a['name']] = a['cloneof']
        out[a['name']] = rec
        el.clear()
# drop clones identical to their parent
slim = {}
for n, r in out.items():
    p = parent.get(n)
    if p and out.get(p) == r:
        slim[n] = p
    else:
        slim[n] = r
s = json.dumps(slim, separators=(',', ':')).encode()
print('machines', len(out), 'clones_aliased', sum(1 for v in slim.values() if isinstance(v, str)),
      'json_bytes', len(s), 'gzip_bytes', len(gzip.compress(s, 9)))
