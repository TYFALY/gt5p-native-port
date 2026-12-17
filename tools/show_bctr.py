import sys,struct
d=open(sys.argv[1],'rb').read()
OFF=0x230-0x10230
def w(a): return struct.unpack_from('>I',d,a+OFF)[0]
sites=[]
for a in range(0x10230,0xbbb998,4):
    x=w(a)
    if x==0x4e800420: sites.append(a)
print('bctr (no link) sites',len(sites))
import random; random.seed(1)
for a in random.sample(sites,6):
    print('--',hex(a))
    for b in range(a-40,a+16,4): print(f'  {b:08x} {w(b):08x}')
