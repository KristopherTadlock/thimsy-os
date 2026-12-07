import sys, zipfile, collections, json
import xml.etree.ElementTree as ET

zpath = sys.argv[1]
samples = set(sys.argv[2].split(','))
z = zipfile.ZipFile(zpath)
f = z.open(z.namelist()[0])

stats = collections.Counter()
ctl_types = collections.Counter()
btn_hist = collections.Counter()
cls = collections.Counter()
src_neo = 0
out_samples = {}
players_hist = collections.Counter()

def classify(m, inp, ctrls, src):
    types = [c.get('type') for c in ctrls if c.get('player') in (None, '1')]
    tset = set(types)
    btns = max([int(c.get('buttons', '0')) for c in ctrls] + [0])
    ways = [c.get('ways') for c in ctrls if c.get('type') == 'joy']
    if tset & {'mahjong', 'hanafuda'}: return 'mahjong'
    if tset & {'gambling'}: return 'gambling'
    if tset & {'keyboard', 'keypad'} and not tset & {'joy'}: return 'keypad'
    if 'lightgun' in tset: return 'lightgun'
    if tset & {'trackball'}: return 'trackball'
    if tset & {'dial', 'paddle'}: return 'dial'
    if tset & {'pedal'} or ('paddle' in tset): return 'driving'
    if 'positional' in tset: return 'positional'
    if 'doublejoy' in tset or types.count('joy') >= 2: return 'twinstick'
    if 'stick' in tset: return 'analogstick'
    if src in ('neogeo.cpp', 'neopcb.cpp'): return 'neogeo4'
    if 'joy' in tset:
        if '4' in ways: return 'joy4way_b%d' % btns
        if '2' in ways or '2' == ways: return 'joy2way_b%d' % btns
        return 'joy8_b%d' % min(btns, 9)
    if not types: return 'buttons_only' if btns else 'none'
    return 'other:' + ','.join(sorted(tset))

for ev, el in ET.iterparse(f, events=('end',)):
    if el.tag != 'machine':
        continue
    if el.get('isdevice') == 'yes' or el.get('isbios') == 'yes' or el.get('runnable') == 'no':
        el.clear(); continue
    inp = el.find('input')
    if inp is None or inp.get('coins') is None:
        stats['no_coin'] += 1
        el.clear(); continue
    if el.get('ismechanical') == 'yes':
        stats['mechanical'] += 1
    src = (el.get('sourcefile') or '').split('/')[-1]
    ctrls = inp.findall('control')
    stats['arcade'] += 1
    if el.get('cloneof') is None: stats['parents'] += 1
    for c in ctrls:
        ctl_types[c.get('type')] += 1
    c = classify(el, inp, ctrls, src)
    if el.get('cloneof') is None:
        cls[c.split('_b')[0] if c.startswith(('joy4', 'joy2')) else c] += 1
        players_hist[inp.get('players')] += 1
    name = el.get('name')
    if name in samples:
        out_samples[name] = {'desc': el.findtext('description'), 'src': src,
                             'input': dict(inp.attrib), 'controls': [dict(x.attrib) for x in ctrls], 'class': c}
    el.clear()

print(json.dumps({'stats': stats, 'parent_classes': cls.most_common(), 'players_parents': players_hist,
                  'control_types_all': ctl_types}, indent=0))
for k in sorted(out_samples):
    print(k, json.dumps(out_samples[k]))
