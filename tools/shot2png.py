import sys
from PIL import Image
d=open(sys.argv[1],'rb').read(); W,H,P=1280,720,0x2000
for W2,H2,P2 in ((1920,1080,0x1E00),(1920,1080,0x2000),(1280,1080,0x1400)):
    if len(d)==P2*H2: W,H,P=W2,H2,P2
print(len(d),W,H,hex(P))
im=Image.new('RGB',(W,H)); px=im.load()
for y in range(H):
    r=d[y*P:y*P+W*4]
    for x in range(W): px[x,y]=(r[x*4+1],r[x*4+2],r[x*4+3])
im.save(sys.argv[2])
