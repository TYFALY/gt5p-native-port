import sys,os
iso,out,listing=sys.argv[1:4]
f=open(iso,'rb')
for line in open(listing):
    t,lba,size,path=line.split(' ',3); path=path.strip()
    if t!='F' or int(size)>64*1024*1024: continue
    dst=os.path.join(out,path.lstrip('/')); os.makedirs(os.path.dirname(dst),exist_ok=True)
    f.seek(int(lba,16)*2048); open(dst,'wb').write(f.read(int(size))); print('wrote',path,size)
