"""Stream MAME -listxml (zip) and summarise arcade input data (data only)."""
import sys, zipfile, collections, json
import xml.etree.ElementTree as ET

zpath, ctrlsini = sys.argv[1], sys.argv[2]
z = zipfile.ZipFile(zpath)
name = z.namelist()[0]
stats = collections.Counter()
ctypes = collections.Counter()
buttons = collections.Counter()
players = collections.Counter()
arcade_names, parents = set(), {}
with z.open(name) as f:
    for ev, el in ET.iterparse(f, events=('end',)):
        if el.tag != 'machine':
            continue
        a = el.attrib
        stats['machines'] += 1
        if a.get('isdevice') == 'yes' or a.get('isbios') == 'yes' or a.get('runnable') == 'no':
            el.clear(); continue
        # arcade heuristic: no softwarelist and not a computer/console driver -> has coin input
        inp = el.find('input')
        if inp is None:
            el.clear(); continue
        coins = int(inp.get('coins', '0') or 0)
        if coins == 0:
            stats['no_coin_runnable'] += 1
            el.clear(); continue
        stats['coin_machines'] += 1
        if a.get('ismechanical') == 'yes':
            stats['mechanical'] += 1
        n = a['name']
        arcade_names.add(n)
        if a.get('cloneof'):
            parents[n] = a['cloneof']
            stats['clones'] += 1
        players[inp.get('players')] += 1
        maxb = 0
        kinds = set()
        for c in inp.findall('control'):
            t = c.get('type')
            if t == 'joy':
                w = c.get('ways', '')
                t = 'joy' + w + ('+2nd' if c.get('ways2') else '')
            kinds.add(t)
            try:
                maxb = max(maxb, int(c.get('buttons', '0')))
            except ValueError:
                pass
        for k in kinds:
            ctypes[k] += 1
        buttons[min(maxb, 9)] += 1
        el.clear()

# controls.ini coverage against parents/clones
ini_games = set()
for line in open(ctrlsini, encoding='latin-1'):
    if line.startswith('[') and line.strip().endswith(']'):
        ini_games.add(line.strip()[1:-1])
direct = sum(1 for n in arcade_names if n in ini_games)
viaparent = sum(1 for n in arcade_names if n in ini_games or parents.get(n) in ini_games)
print(json.dumps({'stats': stats, 'players': players, 'max_buttons_hist(9=9+)': dict(sorted(buttons.items())),
                  'control_types(machines)': ctypes.most_common(), 'controls_ini_games': len(ini_games),
                  'controls_ini_hits_direct': direct, 'controls_ini_hits_with_parent': viaparent}, indent=1, default=dict))
