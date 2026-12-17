import sys,struct
f=open(sys.argv[1],'rb')
def sec(n,c=1): f.seek(n*2048); return f.read(2048*c)
pvd=sec(16); root=pvd[156:156+34]
out=[]
def walk(lba,size,path,depth=0):
    data=sec(lba,(size+2047)//2048); i=0
    while i<len(data):
        l=data[i]
        if l==0: i=((i//2048)+1)*2048; continue
        r=data[i:i+l]; elba=struct.unpack('<I',r[2:6])[0]; esz=struct.unpack('<I',r[10:14])[0]
        fl=r[25]; nl=r[32]; name=r[33:33+nl]
        i+=l
        if name in (b'\x00',b'\x01'): continue
        n=name.decode('latin1').split(';')[0]
        p=path+'/'+n
        if fl&2: out.append(('D',elba,0,p)); walk(elba,esz,p,depth+1)
        else: out.append(('F',elba,esz,p))
walk(struct.unpack('<I',root[2:6])[0],struct.unpack('<I',root[10:14])[0],'')
for t,l,s,p in out: print(t,hex(l),s,p)
