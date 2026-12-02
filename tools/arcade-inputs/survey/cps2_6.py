import zipfile,sys,xml.etree.ElementTree as ET
lst=set(sys.argv[2].split(','))|set(sys.argv[3].split(','))
z=zipfile.ZipFile(sys.argv[1]); name=z.namelist()[0]
with z.open(name) as f:
    for ev,el in ET.iterparse(f):
        if el.tag!='machine': continue
        n=el.get('name')
        if n=='ffight':
            print('ffight',[c.attrib for c in el.find('input').findall('control')])
        if not el.get('cloneof') and el.get('sourcefile','').endswith(('cps2.cpp','cps1.cpp','zn.cpp')) and n not in lst:
            inp=el.find('input')
            if inp is not None:
                for c in inp.findall('control'):
                    if c.get('type')=='joy' and c.get('buttons')=='6' and c.get('player','1')=='1':
                        print(n, el.get('sourcefile'), el.findtext('description')); break
        el.clear()
