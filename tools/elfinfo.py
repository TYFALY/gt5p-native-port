"""Inventory a decrypted PS3 PPU ELF: segments, sections, PRX imports, embedded SPU ELFs."""
import sys,struct
d=open(sys.argv[1],'rb').read()
u16=lambda o:struct.unpack_from('>H',d,o)[0]; u32=lambda o:struct.unpack_from('>I',d,o)[0]; u64=lambda o:struct.unpack_from('>Q',d,o)[0]
entry=u64(24); phoff=u64(32); shoff=u64(40); phnum=u16(56); shnum=u16(60); shstr=u16(62)
print('entry OPD',hex(entry),'type',u16(16))
segs=[]
print('-- program headers')
for i in range(phnum):
    o=phoff+i*56; t,fl=struct.unpack_from('>II',d,o); off,va,pa,fs,ms,al=struct.unpack_from('>QQQQQQ',d,o+8)
    segs.append((t,off,va,fs,ms)); print(f'  type {t:#x} flags {fl:#x} off {off:#x} va {va:#x} filesz {fs:#x} memsz {ms:#x}')
def v2o(va):
    for t,off,sva,fs,ms in segs:
        if t==1 and sva<=va<sva+fs: return off+va-sva
if shnum:
    so=u64(shoff+shstr*64+24)
    print('-- sections')
    for i in range(shnum):
        o=shoff+i*64; nm=u32(o); n=d[so+nm:d.index(b'\0',so+nm)].decode(); a=u64(o+16); sz=u64(o+32)
        print(f'  {n:24} {a:#10x} {sz:#x}')
for t,off,va,fs,ms in segs:
    if t==0x60000002:
        size,magic,ver,_,libent_s,libent_e,libstub_s,libstub_e=struct.unpack_from('>IIIIIIII',d,off)
        print('-- prx param magic',hex(magic),'stubs',hex(libstub_s),hex(libstub_e))
        o=libstub_s; total=0; libs=[]
        while o<libstub_e:
            so=v2o(o); sz=d[so]; nfunc=u16(so+6); nvar=u16(so+8); nameva=u32(so+0x10); fnidva=u32(so+0x14)
            no=v2o(nameva); name=d[no:d.index(b'\0',no)].decode()
            fo=v2o(fnidva); fnids=[u32(fo+4*k) for k in range(nfunc)]
            libs.append((name,nfunc,nvar,fnids)); total+=nfunc; o+=sz
        print(f'-- {len(libs)} imported libraries, {total} functions')
        for name,nf,nv,f in sorted(libs): print(f'  {name:28} funcs {nf:4} vars {nv}')
        if len(sys.argv)>2:
            with open(sys.argv[2],'w') as out:
                for name,nf,nv,f in libs:
                    for x in f: out.write(f'{name} {x:08X}\n')
spu=[]; i=d.find(b'\x7fELF\x01\x02\x01')
while i!=-1:
    if u16(i+18)==0x17: spu.append(i)
    i=d.find(b'\x7fELF\x01\x02\x01',i+1)
print(f'-- {len(spu)} embedded SPU ELF images')
for o in spu:
    e=u32(o+24); ph=u32(o+28); n=u16(o+44); end=0
    for k in range(n):
        p=o+ph+32*k; end=max(end,u32(p+4)+u32(p+16))
    print(f'  file off {o:#x} entry {e:#x} phnum {n} size {end:#x}')
