import os, re, sys, json, gzip
root = sys.argv[1]
dirs = sys.argv[2].split(',')
list_re = re.compile(r'static\s+struct\s+BurnInputInfo\s+(\w+)InputList\s*\[\s*\]\s*=\s*\{(.*?)\n\s*\};', re.S)
entry_re = re.compile(r'\{\s*"([^"]*)"\s*,\s*(BIT_\w+)\s*,[^}]*?,\s*"([^"]*)"\s*\}')
drv_re = re.compile(r'struct\s+BurnDriver\w*\s+BurnDrv(\w+)\s*=\s*\{\s*"(\w+)"(.*?)\};', re.S)
lists, games = {}, {}
for d in dirs:
    for dp, dn, fn in os.walk(os.path.join(root, d)):
        for f in fn:
            if f.endswith('.cpp'):
                t = open(os.path.join(dp, f), encoding='latin-1').read()
                for m in list_re.finditer(t):
                    lists[m.group(1)] = [n for n, ty, i in entry_re.findall(m.group(2)) if ty in ('BIT_DIGITAL','BIT_ANALOG_REL','BIT_ANALOG_ABS') and n.startswith('P1 ')]
                for m in drv_re.finditer(t):
                    mm = re.search(r'\b(\w+)InputInfo\b', m.group(3))
                    games[m.group(2)] = mm.group(1) if mm else None
used = {g: l for g, l in games.items() if l in lists}
ul = sorted(set(used.values()))
idx = {l: i for i, l in enumerate(ul)}
doc = {'layouts': [lists[l] for l in ul], 'games': {g: idx[l] for g, l in used.items()}}
s = json.dumps(doc, separators=(',', ':')).encode()
print('games', len(used), 'unique_lists', len(ul), 'json', len(s), 'gz', len(gzip.compress(s, 9)))
