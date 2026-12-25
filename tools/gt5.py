#!/usr/bin/env python3
"""Debug command line for the GT5 Prologue port. Run from work/ (the game must run with --debug or debug=1 in gt5p.ini; 'start' does that).

  python tools/gt5.py start [race|menu|boot] [--track N] [--dir racetest] [game options...]   boot hands-off to a race / the main menu / just start
  python tools/gt5.py stop | log [n] [filter] | list
  python tools/gt5.py press cross [flips]  |  press right,cross   |  steer -100..100 [gas 0/1] [flips]
  python tools/gt5.py shot [out.png] [window]          picture of the running game (PNG)
  python tools/gt5.py fn 9614c8                        decompiled function (any address inside it) and who calls it
  python tools/gt5.py grep "text"                      search the game's own strings, with the functions that use them
  python tools/gt5.py funcs [seconds] [press keys]     which game functions ran in that time, most calls first (with keys: what they add)
  python tools/gt5.py read EA N | f32 EA [n] | u32 EA [n] | poke EA u32|f32|hex VALUE | lock EA f32 VALUE
  python tools/gt5.py perf [seconds]                   frame rate, GPU load, memory
  python tools/gt5.py page | pages | goto DealerSelectRoot      current menu page / every loaded page / start one directly (from the main menu)
  python tools/gt5.py script on [fn ...] then calls      what the menu scripts call in the engine, with arguments
  anything else goes to the game as it is:  status, pause, step 5, resume, speed 50, get, set rtgi 1.5, draws, skip draw 100 200, scan new f32 80 ...  ('help')
Several games running: GT5_PID=<pid> picks one, else the newest."""
import sys, os, re, time, struct, subprocess, glob, bisect
W = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KEYS = dict(cross='C', circle='O', triangle='T', square='Q', up='U', down='D', left='L', right='R', start='S', select='E', l1='A', r1='B', l2='G', r2='H', none='N')

def pids():
    try: n = [x for x in os.listdir('\\\\.\\pipe\\') if x.startswith('gt5p-')]
    except OSError: n = []
    return sorted((int(x[5:]) for x in n), key=lambda p: -_started(p))
def _started(pid):
    import ctypes as C
    k = C.windll.kernel32; k.OpenProcess.restype = C.c_void_p; h = k.OpenProcess(0x1000, False, pid)
    if not h: return 0
    t = [C.c_ulonglong() for _ in range(4)]; k.GetProcessTimes(C.c_void_p(h), *[C.byref(x) for x in t]); k.CloseHandle(C.c_void_p(h)); return t[0].value
def cmd(line, pid=None, tries=400):
    """Send one command to the running game and return its text answer."""
    pid = pid or int(os.environ.get('GT5_PID', 0)) or (pids() or [0])[0]
    if not pid: raise RuntimeError("no game with the debug channel is running (python tools/gt5.py start, or debug=1 in gt5p.ini)")
    for i in range(tries):
        try: f = open('\\\\.\\pipe\\gt5p-%d' % pid, 'r+b', 0); break
        except OSError:
            if i == tries - 1: raise RuntimeError('game %d does not answer' % pid)
            time.sleep(0.05)
    with f:
        f.write(line.encode() + b'\n'); out = b''
        while True:
            try: b = f.read(65536)
            except OSError: break
            if not b: break
            out += b
    return out.decode('utf-8', 'replace')

def status(pid=None):
    a = cmd('status', pid); n = lambda t: int(re.search(r'flips (\d+)', t)[1])
    if 'paused 1' in a: return a
    time.sleep(0.6); b = cmd('status', pid); d = n(b) - n(a)
    return b + ('frames arriving: yes, %.0f per second right now\n' % (d / 0.6) if d else 'frames arriving: NO, none for 0.6 s (loading, or hung: look at threads)\n')
def exe_dir(pid):
    import ctypes as C
    k = C.windll.kernel32; k.OpenProcess.restype = C.c_void_p; h = k.OpenProcess(0x1000, False, pid); b = C.create_unicode_buffer(600); n = C.c_ulong(600); k.QueryFullProcessImageNameW(C.c_void_p(h), 0, b, C.byref(n)); k.CloseHandle(C.c_void_p(h)); return b.value
def shot(out=None, window=False, width=None):
    from PIL import Image
    out = os.path.abspath(out or os.path.join(W, 'screenshots', 'gt5.png')); t = out + '.%d.bmp' % os.getpid(); r = cmd('shot "%s"%s' % (t, ' window' if window else ''))
    if not os.path.exists(t): raise RuntimeError(r.strip())
    im = Image.open(t).convert('RGB'); im.load(); os.remove(t)
    if width and im.width > width: im = im.resize((width, im.height * width // im.width), Image.LANCZOS)
    im.save(out); return out
def press(keys, flips=5, gap=0.5):
    for k in re.split(r'[,\s]+', keys.strip()):
        for p in [k]:
            s = ''.join(KEYS.get(x.lower(), x if len(x) == 1 else '') for x in p.split('+'))
            if not s: raise RuntimeError('unknown button ' + p + '; use ' + ' '.join(KEYS))
            r = cmd('pad %s %d' % (s, flips))
        time.sleep(max(gap, flips / 60))
    return r
def start(mode='race', track=None, d=None, args=(), exe=None, car=None):
    d = d or os.environ.get('RACE_DIR', 'racetest'); env = dict(os.environ, RACE_DIR=d, GT5P_ARGS=' '.join(['--debug', *args])); exe and env.update(RACE_EXE=exe)
    a = [sys.executable, 'tools/race.py'] + {'race': [], 'menu': ['--menu'], 'boot': ['--boot']}[mode] + (['--track', str(track)] if track is not None and mode == 'race' else []) + (['--car', str(car)] if car and mode == 'race' else [])
    r = subprocess.run(a, cwd=W, env=env, capture_output=True, text=True); return (r.stdout + r.stderr).strip()
def run_dir(pid):   # which run folder a game was started in (race.py leaves pid.txt)
    for f in glob.glob(W + '/*/pid.txt'):
        if open(f).read().strip() == str(pid): return os.path.dirname(f)
def log(n=40, flt=None, pid=None):
    d = run_dir(pid or (pids() or [0])[0]) or W + '/racetest'
    L = [l.rstrip() for l in open(d + '/game.log', errors='replace')]; L = [l for l in L if re.search(flt, l)] if flt else L; return '\n'.join(l[:300] for l in L[-n:])

_fn = None
def fn_starts():
    global _fn
    if _fn is None: _fn = sorted({int(x[2], 16) for x in re.finditer(r'// == (\S+) @ ([0-9a-f]{8})', ''.join(open(f, encoding='latin1').read() for f in glob.glob(W + '/ghidra_export/decomp/*.c')))})
    return _fn
def fn(a):
    S = fn_starts(); b = S[max(0, bisect.bisect_right(S, a) - 1)]; t = open(W + '/ghidra_export/decomp/decomp_%04x.c' % (b >> 16), encoding='latin1').read()
    m = re.search(r'// == \S+ @ %08x' % b, t); j = t.find('// ==', m.end()); body = re.sub(r'\n\s*\n+', '\n', t[m.end():j if j > 0 else None]).strip()
    callers = sorted({l.split()[0] for l in open(W + '/ghidra_export/calls.txt') if l.rstrip().endswith('%08x' % b)}); s = sorted({l.split('"', 1)[1].rstrip().rstrip('"') for l in open(W + '/ghidra_export/strrefs.txt', encoding='latin1') if l.startswith('%08x' % b) and '"' in l})
    return 'function %08x\ncalled by: %s\nstrings: %s\n%s' % (b, ' '.join(callers[:40]) or '(no direct calls: virtual or callback)', ' | '.join(s[:20]) or '-', body)
def grep(q): return '\n'.join([l.rstrip()[:240] for l in open(W + '/ghidra_export/strrefs.txt', encoding='latin1') if re.search(q, l, re.I)][:60]) or 'nothing'
def funcs(sec=2.0, keys=None, top=40):
    import array, tempfile
    def snap(k=None):
        cmd('hits clear'); k and press(k, 5, 0.1); time.sleep(sec); f = os.path.join(tempfile.gettempdir(), 'gt5hits_%d.bin' % os.getpid()); cmd('hits dump "%s"' % f); a = array.array('I'); a.frombytes(open(f, 'rb').read()); os.remove(f); return a
    cmd('hits on'); base = snap() if keys else None; h = snap(keys); cmd('hits off'); names = {}
    for l in open(W + '/ghidra_export/strrefs.txt', encoding='latin1'):
        p = l.split('"', 1)
        if len(p) == 2: names.setdefault(p[0].split()[0], p[1].strip().strip('"')[:70])
    r = [(n, i) for i, n in enumerate(h) if n and not (base and base[i])] if keys else [(n, i) for i, n in enumerate(h) if n]
    r.sort(reverse=True); return '%d functions %s\n' % (len(r), 'ran only after pressing ' + keys if keys else 'ran in %.1f s' % sec) + '\n'.join('%9d  %08x  %s' % (n, 0x10000 + 4 * i, names.get('%08x' % (0x10000 + 4 * i), '')) for n, i in r[:top])
def read(ea, n):
    r = cmd('read %x %d' % (ea, n)).strip()
    if r.startswith('error'): raise RuntimeError(r)
    return bytes.fromhex(r)
def enc(ty, v): return {'f32': lambda: struct.pack('>f', float(v)), 'u32': lambda: struct.pack('>I', int(v, 0) & 0xFFFFFFFF), 'u16': lambda: struct.pack('>H', int(v, 0)), 'u8': lambda: struct.pack('>B', int(v, 0)), 'hex': lambda: bytes.fromhex(v)}[ty]().hex()
def hexdump(ea, b):
    o = []
    for i in range(0, len(b), 16):
        r = b[i:i + 16]; f = ' '.join('%11.5g' % struct.unpack('>f', r[j:j + 4])[0] for j in range(0, len(r) - 3, 4)); o.append('%08X  %-35s  %s  %s' % (ea + i, r.hex(' ', 4), ''.join(chr(c) if 32 <= c < 127 else '.' for c in r), f))
    return '\n'.join(o)
def perf(sec=10.0):
    fp, gpu = [], []; e = time.time() + sec
    while time.time() < e:
        fp.append(float(re.search(r'fps ([0-9.]+)', cmd('status'))[1]))
        try: gpu.append([int(x) for x in subprocess.run(['nvidia-smi', '--query-gpu=utilization.gpu,memory.used', '--format=csv,noheader,nounits'], capture_output=True, text=True).stdout.split(',')])
        except (OSError, ValueError): pass
        time.sleep(0.5)
    fp.sort(); return 'fps min %.0f median %.0f max %.0f over %.0f s' % (fp[0], fp[len(fp) // 2], fp[-1], sec) + (', gpu %d%%, %d MB video memory (whole PC)' % (sum(g[0] for g in gpu) / len(gpu), gpu[-1][1]) if gpu else '')

def main(a):
    if not a or a[0] in ('-h', '--help'): return __doc__ + '\n\nGame commands:\n' + (cmd('help') if pids() else '(start a game to list them)')
    c, r = a[0], a[1:]
    if c == 'start':
        mode = r.pop(0) if r and r[0] in ('race', 'menu', 'boot') else 'race'; kw = {}
        for o, k in (('--track', 'track'), ('--car', 'car'), ('--dir', 'd'), ('--exe', 'exe')):
            if o in r: i = r.index(o); kw[k] = r[i + 1]; del r[i:i + 2]
        o = start(mode, args=r, **kw); return sys.exit(o) if 'FAIL' in o else o   # exit code 1 for scripts
    if c in ('car', 'cars', 'tracks', 'race', 'scene', 'call', 'natives'):   # spawn cars and races, the scene console, any engine function: tools/spawn.py, tools/natives.py
        import jump, natives, spawn
        if c == 'natives': return '\n'.join('%08x %s  (:%x)' % (b, a, k) for a, b, k in natives.table() if re.search(r[0] if r else '', a, re.I))
        P = pids(); os.environ['SPAWN_DIR'] = spawn.D = (P and run_dir(P[0])) or spawn.D
        if c == 'cars': spawn.menu(); return '\n'.join('%5d %s' % x for x in sorted(spawn.cars().items(), key=lambda x: x[1]))
        if c == 'tracks': spawn.menu(); return '\n'.join(sorted(spawn.tracks()))
        if c == 'car': spawn.showroom(); N = spawn.cars(); k = int(r[0]) if r[0].isdigit() else next(k for k, v in N.items() if ' '.join(r).lower() in v.lower()); return N[k] + ': ' + spawn.show(k)
        if c == 'race': return spawn.race(r[0] if r else 'highspeedring', ' '.join(r[1:]) or None) + ', driving'
        if c == 'scene': return repr(spawn.scene(' '.join(r)))
        se = r.pop(1) if len(r) > 1 and r[1] in ('ctx', 'scene') else None   # call NAME [ctx|scene] args...: numbers and text
        return repr(jump.call(r[0], *[int(x) if re.fullmatch(r'-?\d+', str(x)) else x for x in r[1:]], self=se))
    if c in ('page', 'pages', 'goto', 'calls'):   # the game's own menu pages, see tools/jump.py
        import jump
        if c == 'page': return jump.page()
        if c == 'pages': return '\n'.join('%x %s' % x for x in jump.pages().items())
        if c == 'goto': return jump.goto(r[0])
        import script_dump; return '\n'.join('%d %s.%s(%s)' % (f, c.strip('()')[:30], n, ', '.join(x[1] for x in a)) for f, t, fn, s, n, c, a in script_dump.calls())
    if c == 'status': return status()
    if c == 'stop': return cmd('quit') if pids() else 'no game running'
    if c == 'list': return '\n'.join('%d  %s  %s' % (p, exe_dir(p), run_dir(p) or '') for p in pids()) or 'no game running'
    if c == 'log': return log(int(r[0]) if r else 40, r[1] if len(r) > 1 else None)
    if c == 'press': return press(r[0], int(r[1]) if len(r) > 1 else 5)
    if c == 'steer': return cmd('pad %s %d %d 128' % ('C' if len(r) < 2 or r[1] != '0' else 'N', int(r[2]) if len(r) > 2 else 60, max(0, min(255, 128 + int(r[0]) * 127 // 100))))
    if c == 'shot': return shot(next((x for x in r if x != 'window'), None), 'window' in r)
    if c == 'fn': return fn(int(r[0], 16))
    if c == 'grep': return grep(r[0])
    if c == 'funcs': return funcs(float(r[0]) if r else 2.0, r[1] if len(r) > 1 else None)
    if c == 'read': return hexdump(int(r[0], 16), read(int(r[0], 16), int(r[1], 0) if len(r) > 1 else 64))
    if c in ('f32', 'u32'): n = int(r[1]) if len(r) > 1 else 1; return ' '.join('%g' % x if c == 'f32' else str(x) for x in struct.unpack('>%d%s' % (n, 'f' if c == 'f32' else 'I'), read(int(r[0], 16), 4 * n)))
    if c == 'poke' or (c == 'lock' and len(r) == 3): return cmd('%s %s %s' % ('write' if c == 'poke' else 'lock', r[0], enc(r[1], r[2])))
    if c in ('target', 'tex') and len(r) == 2:                        # save a render target / texture: any picture format, path relative to here
        from PIL import Image
        t = os.path.abspath(r[1]) + '.tmp.bmp'; o = cmd('%s %s "%s"' % (c, r[0], t))
        if not os.path.exists(t): return o
        Image.open(t).convert('RGB').save(r[1]); os.remove(t); return 'saved ' + r[1]
    if c == 'perf': return perf(float(r[0]) if r else 10)
    return cmd(' '.join('"%s"' % x if ' ' in x else x for x in a))
if __name__ == '__main__':
    try: print(main(sys.argv[1:]).rstrip())
    except RuntimeError as e: sys.exit('error: %s' % e)
