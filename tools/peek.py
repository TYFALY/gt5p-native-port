# Look inside a RUNNING gt5p.exe from outside (read-only; needs the build's gt5p.map next to the exe).
#   python tools/peek.py <pid> threads           every guest thread: the call it waits in, for how long, registers and guest back chain
#   python tools/peek.py <pid> workers           one-job worker threads (0x9614c8): LOST JOB = a job was posted before the worker first waited
#   python tools/peek.py <pid> dump out.bin      guest memory 0x10000..0xE0000000, committed pages only (sparse list + data, see load())
#   python tools/peek.py <pid> read EA N         hex of N bytes at guest address EA
import sys, re, struct, ctypes as C, ctypes.wintypes as W
k = C.WinDLL('kernel32', use_last_error=True); ps = C.WinDLL('psapi')
k.OpenProcess.restype = W.HANDLE; k.ReadProcessMemory.argtypes = [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
class MBI(C.Structure): _fields_ = [('b', C.c_ulonglong), ('ab', C.c_ulonglong), ('ap', W.DWORD), ('pid', W.WORD), ('size', C.c_ulonglong), ('state', W.DWORD), ('prot', W.DWORD), ('type', W.DWORD)]
k.VirtualQueryEx.argtypes = [W.HANDLE, C.c_void_p, C.POINTER(MBI), C.c_size_t]
class P:
    def __init__(s, pid):
        s.h = k.OpenProcess(0x410, False, pid); assert s.h, 'cannot open process'
        nb = C.create_unicode_buffer(600); nl = W.DWORD(600); k.QueryFullProcessImageNameW(W.HANDLE(s.h), 0, nb, C.byref(nl)); mp = nb.value[:-4] + '.map'
        ps.EnumProcessModules.argtypes = [W.HANDLE, C.c_void_p, W.DWORD, C.c_void_p]; a = (C.c_ulonglong * 4)(); n = W.DWORD(); ps.EnumProcessModules(s.h, a, 32, C.byref(n)); s.base = a[0]
        s.sym = {}
        for l in open(mp, encoding='latin1'):
            m = re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})', l)
            if m: s.sym.setdefault(m[1], int(m[2], 16) - 0x140000000)
        s.mem = s.u64(s.sym['?g_mem@@3PEAEEA'] + s.base)
    def rd(s, a, n):
        b = C.create_string_buffer(n); g = C.c_size_t(); k.ReadProcessMemory(s.h, a, b, n, C.byref(g)); return b.raw[:g.value]
    def u64(s, a): return struct.unpack('<Q', s.rd(a, 8))[0]
    def g(s, ea, n): return s.rd(s.mem + ea, n)
    def g64(s, ea): b = s.g(ea, 8); return struct.unpack('>Q', b)[0] if len(b) == 8 else 0
    def threads(s):
        n = struct.unpack('<I', s.rd(s.base + s.sym['g_rtt_n'], 4))[0]; now = k.GetTickCount64() if not setattr(k.GetTickCount64, 'restype', C.c_ulonglong) else 0; out = []
        for i in range(min(n, 128)):
            c, h, w, lr, t = struct.unpack('<QQQQQ', s.rd(s.base + s.sym['g_rtt'] + 40 * i, 40))
            x = s.rd(c, 1200); r = struct.unpack('<32Q', x[:256]); tid = struct.unpack('<I', s.rd(c + 256 + 256 + 512 + 32 + 16 + 4 + 8 + 4 + 4 + 8, 4))[0] if 0 else None
            sp = r[1] & 0xFFFFFFFF; ch = []
            for _ in range(14):
                ns = s.g64(sp) & 0xFFFFFFFF
                if ns <= sp: break
                ch.append('%08X' % (s.g64(ns + 16) & 0xFFFFFFFF)); sp = ns
            nm = s.rd(w, 40).split(b'\0')[0].decode('latin1') if w else '-'
            out.append((i, nm, lr & 0xFFFFFFFF, now - t if w else 0, [x & 0xFFFFFFFF for x in r], ch))
        return out
    def dump(s, fn):
        import io
        parts = []; a = s.mem + 0x10000; end = s.mem + 0xE0000000; m = MBI()
        while a < end and k.VirtualQueryEx(s.h, a, C.byref(m), C.sizeof(m)):
            e = min(m.b + m.size, end)
            if m.state == 0x1000: parts.append((a - s.mem, e - a))
            a = e
        with open(fn, 'wb') as f:
            f.write(struct.pack('<I', len(parts))); [f.write(struct.pack('<II', *p)) for p in parts]; tot = 0
            for ea, n in parts:
                for o in range(0, n, 1 << 20): c = min(1 << 20, n - o); f.write(s.g(ea + o, c).ljust(c, b'\0')); tot += c
        return tot
def load(fn):   # -> [(ea, bytes)]
    d = open(fn, 'rb').read(); n = struct.unpack_from('<I', d)[0]; o = 4 + 8 * n; r = []
    for i in range(n): ea, l = struct.unpack_from('<II', d, 4 + 8 * i); r.append((ea, d[o:o + l])); o += l
    return r
if __name__ == '__main__':
    p = P(int(sys.argv[1])); c = sys.argv[2]
    if c == 'threads':
        for i, nm, lr, ms, r, ch in p.threads(): print('%2d %-28s lr %08X %7d ms r3-6 %s  chain %s' % (i, nm, lr, ms, ' '.join('%08X' % x for x in r[3:7]), ' '.join(ch)))
    elif c == 'workers':
        import tempfile, os
        fn = os.path.join(tempfile.gettempdir(), 'peek_%s.bin' % sys.argv[1]); p.dump(fn); D = load(fn); os.remove(fn)
        for i, nm, lr, ms, r, ch in p.threads():
            if '0096154C' not in ch[:2]: continue
            pat = struct.pack('>I', r[3])
            for ea, b in D:
                o = b.find(pat)
                while o >= 0:
                    if o % 4 == 0 and o >= 8 and o + 0x20 < len(b):
                        w = b[o - 8:o + 0x20]; q = struct.unpack('>9I', w[:36])
                        if 0x1000 <= q[1] < 0x2000 and w[0x20] == 1: print('thread %d waiting %d ms, object %08X tid %08X job %08X arg %08X run %d done %d%s' % (i, ms, ea + o - 8, q[0], q[6], q[7], w[0x21], w[0x22], '  LOST JOB' if q[6] and not w[0x22] else ''))
                    o = b.find(pat, o + 1)
    elif c == 'dump': print(p.dump(sys.argv[3]) >> 20, 'MB')
    elif c == 'read': print(p.g(int(sys.argv[3], 16), int(sys.argv[4], 0)).hex(' ', 4))
