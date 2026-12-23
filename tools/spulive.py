"""State of every SPU of a running (or hung) game, read from outside: python tools/spulive.py [pid] [out folder for the local stores]
Finds the 256 KB local stores and the SPUThread that points at each. Use it on a freeze before closing the game."""
import ctypes as C, ctypes.wintypes as W, os, re, struct, sys
k = C.WinDLL('kernel32', use_last_error=True); k.OpenProcess.restype = W.HANDLE
class MBI(C.Structure): _fields_ = [('base', C.c_uint64), ('abase', C.c_uint64), ('aprot', W.DWORD), ('part', W.WORD), ('size', C.c_uint64), ('state', W.DWORD), ('prot', W.DWORD), ('type', W.DWORD)]
def regions(h):
    a = 0; m = MBI()
    while a < 0x7FFFFFFF0000 and k.VirtualQueryEx(W.HANDLE(h), C.c_void_p(a), C.byref(m), C.sizeof(m)):
        if m.state == 0x1000: yield m.base, m.size, m.prot
        a = m.base + m.size
def rd(h, a, n):
    b = C.create_string_buffer(n); g = C.c_size_t(); k.ReadProcessMemory(W.HANDLE(h), C.c_void_p(a), b, C.c_size_t(n), C.byref(g)); return b.raw[:g.value]
def spus(pid):
    h = k.OpenProcess(0x410, False, pid); R = list(regions(h)); L = {a for a, n, p in R if p == 4 and 0x40000 <= n <= 0x48000}
    for a, n, p in R:
        if p == 4 and 0x1000 <= n <= 0x8000:
            d = rd(h, a, n)
            for o in range(0, min(len(d), 0x4000) - 7, 8):
                q = struct.unpack_from('<Q', d, o)[0]
                if q in L: yield h, a, d, o, q
if __name__ == '__main__':
    pid = int(sys.argv[1] if len(sys.argv) > 1 else os.environ['GT5_PID'])
    out = sys.argv[2] if len(sys.argv) > 2 else None
    for h, a, d, o, ls in spus(pid):
        u = lambda x, f='<I': struct.unpack_from(f, d, x)[0]; g = lambda r: struct.unpack_from('<4I', d, 16 + 16 * r)[::-1]
        L = rd(h, ls, 0x40000); wid = u(2304)
        now = struct.unpack_from('<128B', d, 2112)
        print('id %03x pc %05x lr %05x insns %d poll %d | reservation %s %08x event mask %x stat %x | tag mask %x held releases %d %s | stall %x' % (wid, u(2064), g(0)[0], u(2360, '<Q'), u(2368), d[2105], u(2108), u(2244), u(2248), u(2096), u(3276), ' '.join('%08x' % u(3148 + 4 * i) for i in range(min(u(3276), 16))), u(2376)))
        if '-v' in sys.argv: print('   reservation data', bytes(now).hex(' ', 4)); print('   r2-r15', ' '.join('%08x' % g(r)[0] for r in range(2, 16))); print('   r80-r95', ' '.join('%08x' % g(r)[0] for r in range(80, 96)))
        if out and out != '-v': os.makedirs(out, exist_ok=True); open('%s/ls_%03x.bin' % (out, wid), 'wb').write(L)
