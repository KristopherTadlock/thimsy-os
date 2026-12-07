import zipfile,sys,xml.etree.ElementTree as ET
z=zipfile.ZipFile(sys.argv[1]); name=z.namelist()[0]
n6=0;n56=0
with z.open(name) as f:
    for ev,el in ET.iterparse(f):
        if el.tag!='machine': continue
        if el.get('cloneof') or el.get('isdevice')=='yes' or el.get('runnable')=='no': el.clear(); continue
        inp=el.find('input')
        if inp is not None and inp.get('coins'):
            for c in inp.findall('control'):
                if c.get('type')=='joy' and c.get('player','1')=='1' and c.get('ways')=='8':
                    b=int(c.get('buttons','0'))
                    if b==6: n6+=1
                    if b in (5,6): n56+=1
                    break
        el.clear()
print('8way 6btn parents',n6,'5-6',n56)
