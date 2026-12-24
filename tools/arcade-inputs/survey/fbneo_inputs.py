"""Rough coverage survey of FBNeo BurnInputInfo names (data only, no code execution)."""
import os, re, sys, json, collections

root = sys.argv[1]
list_re = re.compile(r'static\s+struct\s+BurnInputInfo\s+(\w+)InputList\s*\[\s*\]\s*=\s*\{(.*?)\n\s*\};', re.S)
entry_re = re.compile(r'\{\s*"([^"]*)"\s*,\s*(BIT_\w+)\s*,[^}]*?,\s*"([^"]*)"\s*\}')
macro_entry_re = re.compile(r'\b[A-Z]\s*\(\s*"([^"]*)"\s*,\s*(BIT_\w+)\s*,[^)]*?,\s*"([^"]*)"\s*\)')
drv_re = re.compile(r'struct\s+BurnDriver\w*\s+BurnDrv(\w+)\s*=\s*\{(.*?)\};', re.S)
generic = re.compile(r'^(p\d\s+)?(fire|button|btn|shot|shoot|trigger|fire button|button [a-d])(\s*\d+)?$', re.I)

lists = {}
files = 0
for dp, dn, fn in os.walk(root):
    for f in fn:
        if not f.endswith('.cpp'):
            continue
        files += 1
        txt = open(os.path.join(dp, f), encoding='latin-1').read()
        for m in list_re.finditer(txt):
            body = m.group(2)
            ents = entry_re.findall(body) + macro_entry_re.findall(body)
            p1 = [(n, i) for n, t, i in ents if t == 'BIT_DIGITAL' and re.match(r'p1 fire', i, re.I)]
            lists[m.group(1)] = p1
drivers = 0
drv_lists = collections.Counter()
for dp, dn, fn in os.walk(root):
    for f in fn:
        if not f.endswith('.cpp'):
            continue
        txt = open(os.path.join(dp, f), encoding='latin-1').read()
        for m in drv_re.finditer(txt):
            drivers += 1
            mm = re.search(r'\b(\w+)InputInfo\b', m.group(2))
            drv_lists[mm.group(1) if mm else None] += 1

specific = sum(1 for k, v in lists.items() if v and any(not generic.match(n.split(' ', 1)[1] if ' ' in n else n) for n, i in v))
withfire = sum(1 for v in lists.values() if v)
cov_drv = sum(c for k, c in drv_lists.items() if k in lists and lists[k] and any(not generic.match(n.split(' ', 1)[1] if ' ' in n else n) for n, i in lists[k]))
fire_drv = sum(c for k, c in drv_lists.items() if k in lists and lists[k])
print(json.dumps({'cpp_files': files, 'input_lists_parsed': len(lists), 'lists_with_p1_fire': withfire,
                  'lists_with_specific_names': specific, 'drivers': drivers,
                  'drivers_resolved_to_parsed_list': sum(c for k, c in drv_lists.items() if k in lists),
                  'drivers_with_p1_fire': fire_drv, 'drivers_with_specific_names': cov_drv}, indent=1))
for k in ['Sf2', 'Sf2yyc', 'Ssf2', 'Kof98', 'Neogeo', 'Mslug', 'Ddonpach', 'Dino', 'Punisher', 'Gaunt', 'Cps1', 'Forgottn']:
    if k in lists:
        print(k, [n for n, i in lists[k]])
