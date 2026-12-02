import zipfile,sys,xml.etree.ElementTree as ET
want=set(sys.argv[2].split(','))
z=zipfile.ZipFile(sys.argv[1]); name=z.namelist()[0]
with z.open(name) as f:
    for ev,el in ET.iterparse(f):
        if el.tag!='machine': continue
        n=el.get('name')
        if n in want:
            inp=el.find('input')
            ctl=[] if inp is None else [dict(c.attrib) for c in inp.findall('control')]
            print(n,'src=',el.get('sourcefile'),'cloneof=',el.get('cloneof'),'players=',inp.get('players') if inp is not None else None,'coins=',inp.get('coins') if inp is not None else None)
            for c in ctl: print('   ',c)
        el.clear()
