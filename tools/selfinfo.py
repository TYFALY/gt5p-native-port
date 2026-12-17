import sys,struct
for p in sys.argv[1:]:
    d=open(p,'rb').read(0x1000)
    magic,ver,keyrev,htype,metaoff,hdrlen,datalen=struct.unpack('>4sIHHIQQ',d[:0x20])
    print('==',p.split('/')[-1]); print(' SCE ver',ver,'key_rev',hex(keyrev),'type',htype,'meta_off',hex(metaoff),'hdr_len',hex(hdrlen))
    selftype,appinfo,elfoff,phdroff,shdroff,secinfo,sceverr,ctrl,ctrlsz=struct.unpack('>QQQQQQQQQ',d[0x20:0x68])
    print(' self_type',selftype,'appinfo',hex(appinfo),'elf_off',hex(elfoff))
    auth,vendor,stype,ver2=struct.unpack('>QIIQ',d[appinfo:appinfo+24])
    print(' authid',hex(auth),'vendor',hex(vendor),'program type',stype,'(4=APP,8=NPDRM)','version',hex(ver2))
    e=d[elfoff:elfoff+64]; print(' embedded ELF hdr:',e[:4], 'class',e[4],'machine',hex(struct.unpack('>H',e[18:20])[0]),'entry',hex(struct.unpack('>Q',e[24:32])[0]))
