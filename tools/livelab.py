# Live A/B in one frozen-ish crowd scene: starts London, drives into the crowd, presses Start: the pause menu keeps drawing the full scene (no driving physics)
# and alternates settings every 1.5 s. Far less noise than comparing two races.   RACE_EXE=recomp/build_pin/gt5p.exe python tools/livelab.py [-r rounds] [-k] A B ...
# A setting is a comma list: k3=1 (knob 3), pin / pin1 / nopin (CPU sets of the main thread: whole core / shared with the watcher / none), rtgi=0 (any `set` option), - (nothing). -k keeps the game open.
import sys, os, re, time, subprocess, ctypes as C, ctypes.wintypes as W
sys.path.insert(0, 'tools'); os.environ.setdefault('RACE_DIR', 'racetest'); D = os.environ['RACE_DIR']; import gt5
# hi / lo: priority class of the game.
k = C.WinDLL('kernelbase'); k.OpenThread.restype = k.OpenProcess.restype = W.HANDLE
def threads(pid):
    k32 = C.WinDLL('kernel32'); k32.CreateToolhelp32Snapshot.restype = W.HANDLE; s = W.HANDLE(k32.CreateToolhelp32Snapshot(4, 0)); te = (W.DWORD * 7)(); te[0] = 28; ok = k32.Thread32First(s, te); r = []
    while ok:
        if te[3] == pid:
            h = W.HANDLE(k.OpenThread(0x1C40, 0, te[2])); p = C.c_wchar_p(); k.GetThreadDescription(h, C.byref(p)); r.append((te[2], p.value or '', h))
        ok = k32.Thread32Next(s, te)
    return r
def cpu(h): t = (C.c_uint64 * 4)(); k.GetThreadTimes(h, *[C.byref(t, 8 * i) for i in range(4)]); return (t[2] + t[3]) / 1e7
def cpusets():
    b = (C.c_uint8 * 16384)(); n = W.DWORD(); k.GetSystemCpuSetInformation(b, 16384, C.byref(n), W.HANDLE(-1), 0); r = {}
    for i in range(0, n.value, 32): r.setdefault(b[i + 15], []).append(C.c_uint32.from_buffer(b, i + 8).value)
    return list(r.values())
def busy():   # (processor time of the whole PC, of it idle) in seconds
    i, a, b = C.c_uint64(), C.c_uint64(), C.c_uint64(); C.WinDLL('kernel32').GetSystemTimes(C.byref(i), C.byref(a), C.byref(b)); return (a.value + b.value) / 1e7, i.value / 1e7
def ids(l): return (C.c_uint32 * max(1, len(l)))(*l), len(l)
class Lab:
    def __init__(s):
        s.pid = int(open(D + '/pid.txt').read()); os.environ['GT5_PID'] = str(s.pid); s.T = threads(s.pid); s.P = W.HANDLE(k.OpenProcess(0x1000 | 0x2000 | 0x200, 0, s.pid)); s.cores = cpusets()
    def pcpu(s): t = (C.c_uint64 * 4)(); k.GetProcessTimes(s.P, *[C.byref(t, 8 * i) for i in range(4)]); return (t[2] + t[3]) / 1e7
    def thr(s, n): return [h for _, d, h in s.T if d == n]
    def sel(s, n, l): return [k.SetThreadSelectedCpuSets(h, *ids(l)) for h in s.thr(n)]
    def pin(s, m):
        own = s.cores[-1]; rest = [x for c in s.cores[:-1] for x in c]
        k.SetProcessDefaultCpuSets(s.P, *(ids(rest) if m else (None, 0)))
        s.sel('gt-main', own if m == 1 else own[:1] if m else []); s.sel('gt-watch', own[1:] if m == 2 else [])
    def apply(s, c):
        for x in c.split(','):
            if x in ('pin', 'pin1', 'nopin'): s.pin({'pin': 1, 'pin1': 2, 'nopin': 0}[x])
            elif x in ('hi', 'lo'): k.SetPriorityClass(s.P, 0x8000 if x == 'hi' else 0x20)
            elif m := re.match(r'k(\d+)=(\d+)', x): gt5.cmd('knob %s %s' % m.groups())
            elif '=' in x: gt5.cmd('set ' + x.replace('=', ' '))
    def flips(s): return int(re.search(r'flips (\d+)', gt5.cmd('status'))[1]), time.perf_counter()
    def fps(s, sec): a, t = s.flips(); time.sleep(sec); b, u = s.flips(); return (b - a) / (u - t)
def boot(opt=()):
    q = D + '/quiet.txt'; os.path.exists(q) and os.remove(q); os.environ['RACE_HUD_TIMEOUT'] = '60'
    subprocess.run([sys.executable, 'tools/gt5.py', 'start', 'race', '--track', os.environ.get('TRACK', 'london'), '--res=2', '--ssx=2', '--ssy=2', '--texup', '--rtgi', '--fxaa', '--framegen=1', '--speedguard=0', *opt], timeout=90, stdout=subprocess.DEVNULL)
    open(q, 'w').close(); L = Lab(); gt5.cmd('pad C 60000 128 128'); time.sleep(float(os.environ.get('AT', 7.5)))
    if os.environ.get('MOVING'): return L   # MOVING=1: no pause, for profiles of a driving game (AT = seconds after the start)
    gt5.cmd('pad S 4 128 128'); time.sleep(1.2); gt5.cmd('knob 6 4000'); time.sleep(.3); return L   # knob 6: no 60 fps cap, or gains above it stay hidden
def prof(L, names, sec, exe):   # -p gt-main,gt-rsx : exe source lines (build with DBG="-g -gcodeview"), renderer calls by line of the DLL (SYM=1)
    import collections, bisect
    k32 = C.WinDLL('kernel32'); ps = C.WinDLL('psapi'); mods = (C.c_void_p * 512)(); n = W.DWORD(); H = W.HANDLE(k.OpenProcess(0x410, 0, L.pid)); ps.EnumProcessModules(H, mods, C.sizeof(mods), C.byref(n)); M = []
    for m in mods[:n.value // 8]:
        i = (C.c_uint64 * 3)(); ps.GetModuleInformation(H, C.c_void_p(m), i, 24); nm = C.create_string_buffer(64); ps.GetModuleBaseNameA(H, C.c_void_p(m), nm, 64); M.append((i[0], i[0] + (i[1] & 0xFFFFFFFF), nm.value.decode()))
    M.sort(); base = next(m for m in M if m[2] == 'gt5p.exe')[0]; B = [m[0] for m in M]
    def mod(a): i = bisect.bisect_right(B, a) - 1; return M[i] if i >= 0 and a < M[i][1] else None
    T = [(d, W.HANDLE(k.OpenThread(0x1FFFFF, 0, t))) for t, d, _ in L.T if d in names]; S = {d: collections.Counter() for d, _ in T}; buf = C.create_string_buffer(1248 + 8192); ctx = (C.addressof(buf) + 15) & ~15; st = (C.c_uint64 * 256)(); e = time.time() + sec
    while time.time() < e:
        for d, h in T:
            if k32.SuspendThread(h) == 0xFFFFFFFF: continue
            C.c_uint32.from_address(ctx + 0x30).value = 0x100003; ok = k32.GetThreadContext(h, C.c_void_p(ctx)); rip = C.c_uint64.from_address(ctx + 0xF8).value; rsp = C.c_uint64.from_address(ctx + 0x98).value; r = C.c_size_t()
            k32.ReadProcessMemory(H, C.c_void_p(rsp), st, min(2048, 4096 - (rsp & 4095)), C.byref(r)); k32.ResumeThread(h); m = mod(rip); via = ''
            if m and m[2] not in ('gt5p.exe',):   # library: also remember who called
                via = m[2]; c = next((v for v in st[:r.value // 8] if (q := mod(v)) and q[2] in ('gt5p.exe', 'gt5p_gpu.dll') and v > q[0] + 0x1000), 0); rip = c or rip; m = mod(rip) if c else m
            S[d][(rip - m[0] if m else rip, m[2] if m else '?', via if m and via != m[2] else '')] += 1
        time.sleep(.0007)
    if os.environ.get('ADDR'): import pickle; pickle.dump({d: {a: c for (a, m, v_), c in v.items() if m == 'gt5p.exe' and not v_} for d, v in S.items()} | {'total': {d: sum(v.values()) for d, v in S.items()}}, open(os.environ['ADDR'], 'wb'))   # ADDR=file: raw addresses for tools/insprof.py
    A = sorted({a for v in S.values() for a, m, _ in v if m == 'gt5p.exe'}); o = subprocess.run([r'C:\Program Files\LLVM\bin\llvm-symbolizer.exe', '--obj=' + exe, '--output-style=JSON', '--no-demangle', '--no-inlines', '--relative-address'], input='\n'.join(hex(a) for a in A), capture_output=True, text=True).stdout.splitlines()
    import json; N = {}
    for l in o:
        j = json.loads(l); q = (j.get('Symbol') or [{}])[0]; N[(int(j['Address'], 16), 'gt5p.exe')] = (q.get('FunctionName') or '?', os.path.basename(q.get('FileName', '').replace('\\', '/')) + ':%d' % q.get('Line', 0))
    dll = os.path.join(os.path.dirname(exe), 'gt5p_gpu.dll'); hd = subprocess.run([r'C:\msys64\mingw64\bin\objdump.exe', '-p', dll], capture_output=True, text=True).stdout; ib = int(next(l for l in hd.splitlines() if 'ImageBase' in l).split()[1], 16)
    A = sorted({a for v in S.values() for a, m, _ in v if m == 'gt5p_gpu.dll'}); o = subprocess.run([r'C:\msys64\mingw64\bin\addr2line.exe', '-f', '-C', '-e', dll], input='\n'.join(hex(a + ib) for a in A), capture_output=True, text=True).stdout.split('\n')
    N.update({(a, 'gt5p_gpu.dll'): (o[2 * i].split('(')[0], os.path.basename(o[2 * i + 1]).split(' ')[0]) for i, a in enumerate(A)})
    for d, v in S.items():
        t = sum(v.values()); F = collections.Counter(); G = collections.Counter()
        for (a, m, via), c in v.items(): f, l = N.get((a, m), (m, '')); F[f + (' > ' + via if via else '')] += c; G[(f, l, via)] += c
        print('==', d, t, 'samples'); [print('  %5.1f%% %s' % (100 * c / t, f[:110])) for f, c in F.most_common(int(os.environ.get('NF', 22)))]; print('   lines:'); [print('  %5.1f%% %s %s %s' % (100 * c / t, f[:60], l, via)) for (f, l, via), c in G.most_common(int(os.environ.get('NL', 18)))]
if __name__ == '__main__':
    P = None
    if '-p' in sys.argv: i = sys.argv.index('-p'); P = sys.argv[i + 1].split(','); del sys.argv[i:i + 2]
    a = sys.argv[1:]; n = 5; keep = '-k' in a; a = [x for x in a if x != '-k']
    if '-r' in a: i = a.index('-r'); n = int(a[i + 1]); del a[i:i + 2]
    L = Lab() if os.environ.get('REUSE') else boot([x for x in a if x.startswith('--')]); a = [x for x in a if not x.startswith('--')] or ['-']; R = {x: [] for x in a}; O = {x: [] for x in a}
    if os.environ.get('MOVING'): prof(L, P, 6, os.environ['RACE_EXE']); gt5.cmd('quit'); os.path.exists(D + '/quiet.txt') and os.remove(D + '/quiet.txt'); sys.exit()
    for r in range(n):
        for x in (a if r % 2 == 0 else a[::-1]): L.apply(x); time.sleep(.35); b0 = busy(); g0 = L.pcpu(); R[x].append(L.fps(1.3)); b1 = busy(); O[x].append(max(0, b1[0] - b0[0] - (b1[1] - b0[1]) - (L.pcpu() - g0)) / 1.3)
    for x in a: v = sorted(R[x]); print('%-24s %5.1f fps  %5.2f ms   (%s)  other programs used %.1f cores%s' % (x, v[len(v) // 2], 1000 / v[len(v) // 2], ' '.join('%.1f' % y for y in R[x]), sum(O[x]) / len(O[x]), '  <- NOT A FREE PC' if max(O[x]) > 1.5 else ''))
    c0 = [(d, h, cpu(h)) for _, d, h in L.T]; t0 = time.time(); time.sleep(2); el = time.time() - t0; u = sorted(((cpu(h) - c) / el, d or '?') for d, h, c in c0)[::-1]
    print('cores used %.1f:' % sum(x for x, _ in u), ' '.join('%s %.0f%%' % (d, x * 100) for x, d in u if x > .04)); print(gt5.cmd('status').split('window')[0].replace('\n', ' ')); gt5.shot('screenshots/livelab.png')
    if os.environ.get('SHOTS'):   # SHOTS=1: one picture per setting and how much they differ from the first
        from PIL import Image, ImageChops; import numpy as np; I = []
        for i, x in enumerate(a): L.apply(x); time.sleep(.6); gt5.shot('screenshots/lab%d.png' % i); I.append(np.asarray(Image.open('screenshots/lab%d.png' % i).convert('RGB')).astype(int))
        for x, j in zip(a, I): d = abs(j - I[0]).max(2); print('picture %-12s pixels that differ by more than 8: %.3f %%, largest %d' % (x, 100 * (d > 8).mean(), d.max()))
    if P: L.apply(a[-1]); time.sleep(.5); prof(L, P, 9, os.environ['RACE_EXE'])
    if not keep: gt5.cmd('quit')
    os.path.exists(D + '/quiet.txt') and os.remove(D + '/quiet.txt')
