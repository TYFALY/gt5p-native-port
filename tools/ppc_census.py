"""Opcode census of PPU code: which instruction forms a static recompiler must implement."""
import sys,struct,collections
d=open(sys.argv[1],'rb').read()
TEXT_OFF,TEXT_VA,TEXT_SZ=0x230,0x10230,0xbbb768
P={2:'tdi',3:'twi',7:'mulli',8:'subfic',10:'cmpli',11:'cmpi',12:'addic',13:'addic.',14:'addi',15:'addis',16:'bc',17:'sc',18:'b',
20:'rlwimi',21:'rlwinm',23:'rlwnm',24:'ori',25:'oris',26:'xori',27:'xoris',28:'andi.',29:'andis.',32:'lwz',33:'lwzu',34:'lbz',35:'lbzu',
36:'stw',37:'stwu',38:'stb',39:'stbu',40:'lhz',41:'lhzu',42:'lha',43:'lhau',44:'sth',45:'sthu',46:'lmw',47:'stmw',48:'lfs',49:'lfsu',
50:'lfd',51:'lfdu',52:'stfs',53:'stfsu',54:'stfd',55:'stfdu'}
X31={0:'cmp',4:'tw',8:'subfc',9:'mulhdu',10:'addc',11:'mulhwu',19:'mfcr/mfocrf',20:'lwarx',21:'ldx',23:'lwzx',24:'slw',26:'cntlzw',27:'sld',28:'and',
32:'cmpl',40:'subf',53:'ldux',54:'dcbst',55:'lwzux',58:'cntlzd',60:'andc',68:'td',73:'mulhd',75:'mulhw',83:'mfmsr',84:'ldarx',86:'dcbf',87:'lbzx',
103:'lvx',104:'neg',119:'lbzux',124:'nor',136:'subfe',138:'adde',144:'mtcrf/mtocrf',149:'stdx',150:'stwcx.',151:'stwx',181:'stdux',183:'stwux',
200:'subfze',202:'addze',214:'stdcx.',215:'stbx',231:'stvx',232:'subfme',233:'mulld',234:'addme',235:'mullw',246:'dcbtst',247:'stbux',266:'add',
278:'dcbt',279:'lhzx',284:'eqv',311:'lhzux',316:'xor',339:'mfspr',341:'lwax',343:'lhax',359:'lvxl',371:'mftb',373:'lwaux',375:'lhaux',
407:'sthx',412:'orc',439:'sthux',444:'or',457:'divdu',459:'divwu',467:'mtspr',476:'nand',487:'stvxl',489:'divd',491:'divw',
519:'lvlx',533:'lswx',534:'lwbrx',535:'lfsx',536:'srw',539:'srd',551:'lvrx',567:'lfsux',597:'lswi',598:'sync',599:'lfdx',631:'lfdux',
647:'stvlx',661:'stswx',662:'stwbrx',663:'stfsx',679:'stvrx',695:'stfsux',725:'stswi',727:'stfdx',759:'stfdux',790:'lhbrx',792:'sraw',794:'srad',
824:'srawi',826:'sradi',827:'sradi',854:'eieio',918:'sthbrx',922:'extsh',954:'extsb',982:'icbi',983:'stfiwx',986:'extsw',1014:'dcbz',
6:'lvsl',38:'lvsr',7:'lvebx',39:'lvehx',71:'lvewx',135:'stvebx',167:'stvehx',199:'stvewx'}
cnt=collections.Counter()
for i in range(0,TEXT_SZ,4):
    w=struct.unpack_from('>I',d,TEXT_OFF+i)[0]; op=w>>26
    if op==31:
        xo=(w>>1)&0x3ff; xo9=(w>>1)&0x1ff
        n=X31.get(xo) or X31.get(xo9) or f'op31/{xo}'
        if n in('or',) and ((w>>21)&31)==((w>>11)&31): n='mr'
        if xo==339 or xo==467:
            spr=((w>>16)&31)|(((w>>11)&31)<<5); n+=f'[{ {1:"xer",8:"lr",9:"ctr",256:"vrsave",268:"tb"}.get(spr,spr)}]'
    elif op==19: xo=(w>>1)&0x3ff; n={0:'mcrf',16:'bclr',33:'crnor',129:'crandc',150:'isync',193:'crxor',225:'crnand',257:'crand',289:'creqv',417:'crorc',449:'cror',528:'bcctr'}.get(xo,f'op19/{xo}')
    elif op==30: n={0:'rldicl',1:'rldicr',2:'rldic',3:'rldimi',4:'rldcl/rldcr'}.get((w>>2)&7 if (w>>2)&7<4 else 4)
    elif op==58: n=['ld','ldu','lwa','?'][w&3]
    elif op==62: n=['std','stdu','?','?'][w&3]
    elif op in(59,63):
        xo5=(w>>1)&31; xo10=(w>>1)&0x3ff
        m5={18:'fdiv',20:'fsub',21:'fadd',22:'fsqrt',23:'fsel',24:'fres',25:'fmul',26:'frsqrte',28:'fmsub',29:'fmadd',30:'fnmsub',31:'fnmadd'}
        m10={0:'fcmpu',12:'frsp',14:'fctiw',15:'fctiwz',32:'fcmpo',38:'mtfsb1',40:'fneg',70:'mtfsb0',72:'fmr',134:'mtfsfi',136:'fnabs',264:'fabs',583:'mffs',711:'mtfsf',814:'fctid',815:'fctidz',846:'fcfid'}
        n=(m5.get(xo5) or m10.get(xo10) or f'op{op}/{xo10}')+('s' if op==59 else '')
    elif op==4:
        xo11=w&0x7ff; xo6=w&0x3f
        n=f'vmx/{xo6}' if 32<=xo6<48 else f'vmx/{xo11}'
    elif w==0: n='(zero word)'
    else: n=P.get(op,f'op{op}')
    cnt[n]+=1
tot=sum(cnt.values())
print('instructions',tot,'distinct forms',len(cnt))
for n,c in cnt.most_common(): print(f'{c:9} {100*c/tot:6.2f}% {n}')
