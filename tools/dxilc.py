"""Compile recomp/gpu/dxr.hlsl to DXIL and write the bytes to recomp/gpu/dxr_shaders.h (needed only after changing dxr.hlsl).
usage: python tools/dxilc.py          uses the newest dxcompiler.dll that comes with Edge or Chrome (DXCOMPILER=path overrides)"""
import ctypes as C, glob, os, re, sys, uuid
W = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); SRC = W + '/recomp/gpu/dxr.hlsl'; OUT = W + '/recomp/gpu/dxr_shaders.h'
dlls = [os.environ['DXCOMPILER']] if 'DXCOMPILER' in os.environ else sorted(glob.glob(r'C:\Program Files*\Microsoft\Edge\Application\*\dxcompiler.dll') + glob.glob(r'C:\Program Files*\Google\Chrome\Application\*\dxcompiler.dll'), key=os.path.getmtime)
if not dlls: sys.exit('no dxcompiler.dll found')
def guid(s): return (C.c_ubyte * 16)(*uuid.UUID(s).bytes_le)
class Buf(C.Structure): _fields_ = [('p', C.c_void_p), ('n', C.c_size_t), ('enc', C.c_uint)]
def call(o, i, *a, res=C.c_long): return C.WINFUNCTYPE(res, C.c_void_p, *[type(x) if not isinstance(x, C.Array) else C.c_void_p for x in a])(C.cast(C.cast(o, C.POINTER(C.c_void_p))[0], C.POINTER(C.c_void_p))[i])(o, *[C.cast(x, C.c_void_p) if isinstance(x, C.Array) else x for x in a])
dll = C.WinDLL(dlls[-1]); comp = C.c_void_p()
hr = dll.DxcCreateInstance(guid('73e22d93-e6ce-47f3-b5bf-f0664f39c1b0'), guid('228B4687-5A6A-4730-900C-9702B2203F54'), C.byref(comp))
if hr: sys.exit('DxcCreateInstance %08x' % (hr & 0xFFFFFFFF))
src = open(SRC, 'rb').read(); names = re.findall(r'//\s*ENTRY\s+(\w+)', src.decode())
def blob(b): return C.string_at(call(b, 3, res=C.c_void_p), call(b, 4, res=C.c_size_t))
out = ['// generated from dxr.hlsl by tools/dxilc.py, do not edit']
for n in names:
    args = [n + '.hlsl', '-E', n, '-T', 'cs_6_6', '-O3', '-Qstrip_debug', '-HV', '2021']; av = (C.c_wchar_p * len(args))(*args); b = Buf(C.cast(C.c_char_p(src), C.c_void_p).value, len(src), 65001); r = C.c_void_p()
    hr = call(comp, 3, C.cast(C.byref(b), C.c_void_p), C.cast(av, C.c_void_p), C.c_uint(len(args)), C.c_void_p(), guid('58346CDA-DDE7-4497-9461-6F87AF5E0659'), C.cast(C.byref(r), C.c_void_p))
    if hr: sys.exit('Compile %08x' % (hr & 0xFFFFFFFF))
    st = C.c_long(); call(r, 3, C.cast(C.byref(st), C.c_void_p)); e = C.c_void_p(); call(r, 5, C.cast(C.byref(e), C.c_void_p)); msg = blob(e).decode(errors='replace').strip('\0\n') if e else ''
    if msg: print(msg[:3000])
    if st.value: sys.exit('%s: failed' % n)
    o = C.c_void_p(); call(r, 4, C.cast(C.byref(o), C.c_void_p)); d = blob(o); print(n, len(d), 'signed' if any(d[4:20]) else 'NOT SIGNED')
    if os.environ.get('DXILDIR'): open(os.path.join(os.environ['DXILDIR'], n + '.dxil'), 'wb').write(d)   # for GT5P_RTDEV (dxr.inc): new shaders in a running game
    out.append('static const unsigned char DXIL_%s[] = {%s};' % (n, ','.join(map(str, d))))
out.append('static const struct { const char* name; const unsigned char* p; size_t n; } DXIL[] = {%s};' % ', '.join('{"%s", DXIL_%s, sizeof DXIL_%s}' % (n, n, n) for n in names))
open(OUT, 'w', newline='\n').write('\n'.join(out) + '\n')
