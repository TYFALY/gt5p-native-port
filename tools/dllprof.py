# Where a thread of the running game spends its time, driver calls included, by line of the renderer DLL that made them.
#   python tools/dllprof.py <seconds> [recomp/build_dev/gt5p_gpu.dll]    build that DLL with SYM=1 sh recomp/devdll.sh
import ctypes as c, ctypes.wintypes as w, struct, subprocess, sys, time, collections as C, os
sys.path.insert(0, 'tools'); import gt5
sec = float(sys.argv[1]); dll = sys.argv[2] if len(sys.argv) > 2 else 'recomp/build_dev/gt5p_gpu.dll'; pid = int(os.environ.get('GT5_PID', 0)) or gt5.pids()[0]
k = c.WinDLL('kernel32', use_last_error=True); ps = c.WinDLL('psapi'); k.OpenProcess.restype = k.OpenThread.restype = k.CreateToolhelp32Snapshot.restype = w.HANDLE
for f, a in ((k.SuspendThread, [w.HANDLE]), (k.ResumeThread, [w.HANDLE]), (k.GetThreadContext, [w.HANDLE, c.c_void_p]), (k.GetThreadTimes, [w.HANDLE] + [c.c_void_p] * 4), (k.Thread32First, [w.HANDLE, c.c_void_p]), (k.Thread32Next, [w.HANDLE, c.c_void_p]),
             (k.ReadProcessMemory, [w.HANDLE, c.c_void_p, c.c_void_p, c.c_size_t, c.c_void_p]), (ps.EnumProcessModules, [w.HANDLE, c.c_void_p, w.DWORD, c.c_void_p]), (ps.GetModuleInformation, [w.HANDLE, c.c_void_p, c.c_void_p, w.DWORD]), (ps.GetModuleBaseNameA, [w.HANDLE, c.c_void_p, c.c_void_p, w.DWORD])): f.argtypes = a
H = k.OpenProcess(0x1F0FFF, 0, pid); mods = (c.c_void_p * 512)(); need = w.DWORD(); ps.EnumProcessModules(H, mods, c.sizeof(mods), c.byref(need)); M = []
for m in mods[:need.value // 8]:
    i = (c.c_uint64 * 3)(); ps.GetModuleInformation(H, m, i, 24); n = c.create_string_buffer(64); ps.GetModuleBaseNameA(H, m, n, 64); M.append((i[0], i[0] + (i[1] & 0xFFFFFFFF), n.value.decode()))
B, E, _ = next(m for m in M if m[2] == 'gt5p_gpu.dll')
def cpu(h): t = (c.c_uint64 * 4)(); k.GetThreadTimes(h, *[c.byref(t, 8 * i) for i in range(4)]); return t[2] + t[3]
T = {}; s = k.CreateToolhelp32Snapshot(4, 0); te = (w.DWORD * 7)(); te[0] = 28; ok = k.Thread32First(s, te)
while ok:
    if te[3] == pid: h = k.OpenThread(0x1FFFFF, 0, te[2]); T[te[2]] = [h, cpu(h)]
    ok = k.Thread32Next(s, te)
buf = c.create_string_buffer(1232 + 16); ctx = (c.addressof(buf) + 15) & ~15; st = c.create_string_buffer(4096)
def sample(h):
    if k.SuspendThread(h) == 0xFFFFFFFF: return None
    c.c_uint32.from_address(ctx + 0x30).value = 0x100003; ok = k.GetThreadContext(h, ctx); rip = c.c_uint64.from_address(ctx + 0xF8).value; rsp = c.c_uint64.from_address(ctx + 0x98).value
    n = c.c_size_t(); L = 4096
    if ok and not k.ReadProcessMemory(H, rsp, st, L, c.byref(n)): L = 4096 - (rsp & 4095); k.ReadProcessMemory(H, rsp, st, L, c.byref(n))
    k.ResumeThread(h); return rip, struct.unpack('<%dQ' % (n.value // 8), st.raw[:n.value // 8 * 8])
X, XE, _ = M[0]   # the exe
time.sleep(1); top = sorted(T, key=lambda t: T[t][1] - cpu(T[t][0]))[:int(os.environ.get('NTH', 5))]
S = {t: C.Counter() for t in top}; mod = {t: C.Counter() for t in top}; c0 = {t: cpu(T[t][0]) for t in top}; t0 = time.time()
while time.time() - t0 < sec:
    for t in top:
        x = sample(T[t][0])
        if not x: continue
        rip, stk = x; name = next((m[2] for m in M if m[0] <= rip < m[1]), '?'); mod[t][name] += 1
        S[t][(rip if B <= rip < E or X <= rip < XE else next((v - 1 for v in stk if B <= v < E or X + 0x1000 <= v < XE), 0), name)] += 1
    time.sleep(0.0005)
el = time.time() - t0
hd = subprocess.run([r'C:\msys64\mingw64\bin\objdump.exe', '-p', dll], capture_output=True, text=True).stdout; base = int(next(l for l in hd.splitlines() if 'ImageBase' in l).split()[1], 16)
A = sorted({a for t in top for a, _ in S[t] if B <= a < E}); o = subprocess.run([r'C:\msys64\mingw64\bin\addr2line.exe', '-f', '-C', '-e', dll], input='\n'.join(hex(a - B + base) for a in A), capture_output=True, text=True).stdout.splitlines()
N = {a: (o[2 * i].split('(')[0], os.path.basename(o[2 * i + 1]).split(' ')[0]) for i, a in enumerate(A)}
nm = subprocess.run([r'C:\msys64\mingw64\bin\nm.exe', '-n', dll], capture_output=True, text=True).stdout.splitlines(); nm = [(int(l.split()[0], 16), l.split()[2]) for l in nm if len(l.split()) == 3]; na = [a for a, _ in nm]
import bisect, re
for a, v in N.items():
    if v[0] == '??' or 'crt' in v[1]: j = bisect.bisect_right(na, a - B + base) - 1; N[a] = (nm[j][1] if j >= 0 else '??', '')   # import thunks and library code
G = []
for l in open(os.path.join('recomp/build', 'gt5p.map')):
    g = re.match(r'^\s*0001:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})', l); g and G.append((int(g[2], 16), g[1] + ('@' + l.split()[-1] if re.match(r'\?b\d', g[1]) else '')))
G.sort(); ga = [x[0] for x in G]
def who(a): return N[a] if a in N else (G[bisect.bisect_right(ga, a - X + 0x140000000) - 1][1][:60], '') if a else ('?', '')
if os.environ.get('AGG'):   # all SPU workers (not the sound chain) together, only time spent inside the exe
    K = C.Counter(); ut = 0
    for t in top:
        f = C.Counter()
        for (a, m), v in S[t].items(): f[(who(a)[0], m)] += v
        if not any('spu_run' in a for a, m in f) or any('run_job' in a for a, m in f): continue
        ut += 1; K.update({a: v for (a, m), v in f.items() if m == 'gt5p.exe'})
    n = sum(K.values()); print('%d workers, %d samples in the exe' % (ut, n)); acc = 0
    for a, v in K.most_common(60): acc += v; print('  %5.1f%% %5.1f%%  %s' % (100 * v / n, 100 * acc / n, a))
    sys.exit()
for t in top:
    n = sum(S[t].values()); u = 100 * (cpu(T[t][0]) - c0[t]) / 1e7 / el
    print('\nthread %d: %.0f%% of a core | %s' % (t, u, ', '.join('%s %.0f%%' % (a, 100 * b / n) for a, b in mod[t].most_common(5)))); F = C.Counter()
    for (a, m), v in S[t].items(): f, l = who(a); F[(f + ' ' + l).strip() + ('' if m in ('gt5p_gpu.dll', 'gt5p.exe') else '  > ' + m)] += v
    print('\n'.join('  %5.1f%%  %s' % (100 * v / n, x) for x, v in F.most_common(int(os.environ.get('TOPN', 14)))))
