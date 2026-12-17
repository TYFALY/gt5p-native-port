import sys,struct
OPS={0:'NOP',1:'MOV',2:'MUL',3:'ADD',4:'MAD',5:'DP3',6:'DP4',7:'DST',8:'MIN',9:'MAX',0xA:'SLT',0xB:'SGE',0xC:'SLE',0xD:'SGT',0xE:'SNE',0xF:'SEQ',0x10:'FRC',0x11:'FLR',0x12:'KIL',0x13:'PK4',0x14:'UP4',0x15:'DDX',0x16:'DDY',0x17:'TEX',0x18:'TXP',0x19:'TXD',0x1A:'RCP',0x1B:'RSQ',0x1C:'EX2',0x1D:'LG2',0x1E:'LIT',0x1F:'LRP',0x20:'STR',0x21:'SFL',0x22:'COS',0x23:'SIN',0x24:'PK2',0x25:'UP2',0x26:'POW',0x27:'PKB',0x28:'UPB',0x29:'PK16',0x2A:'UP16',0x2B:'BEM',0x2C:'PKG',0x2D:'UPG',0x2E:'DP2A',0x2F:'TXL',0x31:'TXB',0x33:'TEXBEM',0x34:'TXPBEM',0x35:'BEMLUM',0x36:'REFL',0x37:'TIMESWTEX',0x38:'DP2',0x39:'NRM',0x3A:'DIV',0x3B:'DIVSQ',0x3C:'LIF',0x3D:'FENCT',0x3E:'FENCB',0x40:'BRK'}
sw=lambda v:((v>>16)|(v<<16))&0xFFFFFFFF
ws=[sw(int(x,16)) for x in sys.argv[1:]]
i=0
while i+4<=len(ws):
    w=ws[i:i+4]; d=w[0]; op=(d>>24)&63 | (((w[2]>>31)&1)<<6)
    dst=('H' if (d>>7)&1 else 'R')+str((d>>1)&63)
    if (d>>30)&1: dst='o' if False else 'cc'
    m=''.join(c for j,c in enumerate('xyzw') if (d>>(9+j))&1)
    srcs=[];hasc=False
    for k in (1,2,3):
        s=w[k]; t=s&3
        if t==0: n=('H' if (s>>8)&1 else 'R')+str((s>>2)&63)
        elif t==1: n='f%d'%((d>>13)&15)
        elif t==2: n='C'; hasc=True
        else: n='?'
        n+='.'+''.join('xyzw'[(s>>(9+2*j))&3] for j in range(4))
        if (s>>17)&1: n='-'+n
        if k<3 and (w[k+1]>>29)&1 if False else 0: pass
        srcs.append(n)
    abs0=(w[1]>>29)&1; 
    sat='_SAT' if (d>>31)&1 else ''
    sc=(w[2]>>28)&7
    print('%3d %s%s %s.%s, %s  tex%d%s%s'%(i//4,OPS.get(op,hex(op)),sat,dst,m,', '.join(srcs),(d>>17)&15,' END' if d&1 else '',' scale%d'%sc if sc else ''))
    i+=4
    if hasc:
        print('     C=',[struct.unpack('>f',struct.pack('>I',x))[0] for x in ws[i:i+4]]); i+=4
    if d&1: break
