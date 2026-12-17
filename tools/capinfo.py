# capinfo.py file.cap [dump_off hex w h pitch out.png]: draw list per (target, fp, tex0) of a captured frame
import sys, struct, collections, zlib
f = open(sys.argv[1], 'rb'); magic, flip, buf, n = struct.unpack('<4I', f.read(16))
HDR = 51900; f.seek(HDR); s = f.read(n * 8); base = HDR + n * 8
st = collections.OrderedDict(); reg = {}; seq = []
for i in range(n):
    m, a = struct.unpack('<II', s[i*8:i*8+8]); reg[m] = a
    if m == 0x1808 and a: key = (reg.get(0x210, 0) & 0x0FFFFFFF, reg.get(0x8E4, 0), reg.get(0x1A00, 0), reg.get(0x1A04, 0)); st[key] = st.get(key, 0) + 1
print('flip', flip, 'methods', n)
for (col, fp, t0, t0f), c in st.items(): print('colA %08x fp %08x tex0 %08x/%08x  begins %d' % (col, fp, t0, t0f, c))
if len(sys.argv) > 2:
    off, w, h, pitch = int(sys.argv[2], 16), int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5], 16)
    f.seek(base + off); d = f.read(pitch * h); rows = b''
    for y in range(h):
        r = d[y*pitch:y*pitch + w*4]; rows += b'\0' + bytes(c for k in range(w) for c in (r[k*4+1], r[k*4+2], r[k*4+3]))
    def chunk(t, b): return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b) & 0xffffffff)
    open(sys.argv[6], 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows, 6)) + chunk(b'IEND', b''))
