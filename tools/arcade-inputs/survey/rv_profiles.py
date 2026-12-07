import re,sys
src=open(sys.argv[1],encoding='utf-8',errors='replace').read().split('\n')
start=None
blocks=[];cur=None
for i,l in enumerate(src,1):
    if 'void Input_Binding' in l: start=i
    if start is None: continue
    if re.search(r'^\s*(if|else if)\s*\(',l):
        cur={'line':i,'names':set(),'map':[], 'src':[]}
        blocks.append(cur)
    if cur is None: continue
    for m in re.finditer(r'core_stricmp\(machine\.system\(\)\.(name|parent),\s*"([^"]+)"\)',l):
        cur['names'].add(m.group(2))
    m=re.search(r'button_mapping\[(\d)\]\s*=\s*RETROPAD_(\w+)',l)
    if m: cur['map'].append((i,m.group(2)))
    m=re.search(r'== "(\w+)"',l)
    if m: cur['src'].append(m.group(1))
    if l.startswith('}') and i>start+5: break
for b in blocks:
    print(b['line'], b['map'][0][0] if b['map'] else '', ','.join(x for _,x in b['map']), b['src'], len(b['names']), sorted(b['names']))
