# Makes gt5p.exe from the player's own EMAIN.elf. The launcher runs this with the Python and the compiler that lie next to it; nothing has to be installed.
#   python\python.exe -I build.py EMAIN.elf <folder for gt5p.exe>
# Lines for the launcher: "P <0..1000> <text>" progress, "E <text>" failed, "OK". Stopped half way, the next run goes on with what is already compiled.
import concurrent.futures as cf, ctypes, glob, hashlib, os, shutil, struct, subprocess, sys, time

here = os.path.dirname(os.path.abspath(__file__)); rc = os.path.join(here, 'recomp')
FLAGS = '-std=c++20 -ffreestanding -w -fno-math-errno -fno-exceptions -fno-rtti -mno-stack-arg-probe -Iruntime'.split()
V4 = ['-D' + n + '=' + n.replace('g_spu_', 'g_spu4_') for n in ('g_spu_block_tables', 'g_spu_block_counts', 'g_spu_table_count')] + ['-Dspu_blocks_%d=spu4_blocks_%d' % (i, i) for i in range(48)]
KINDS = {  # folder with C++ -> (folder for objects, flags, time per byte)
    'genl': [('obj/genl', ['-O2', '-DPPU_FAST', '-march=x86-64-v3'], 1.0)],
    'gen_spu': [('obj/gen_spu', ['-O2', '-march=x86-64-v3'], 2.0), ('obj/gen_spu4', ['-O2', '-march=x86-64-v4', '-mavx512vbmi', '-mprefer-vector-width=128'] + V4, 2.0)]}

def say(*a): print(*a, flush=True)
def fail(t): say('E', ' '.join(str(t).split())[:600]); sys.exit(1)
def tail(b): return ' '.join(b.decode('utf-8', 'replace').split())[-400:]
def run(args, what, **k):
    r = subprocess.run(args, cwd=rc, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **k)
    if r.returncode: raise RuntimeError('%s did not work: %s' % (what, tail(r.stdout)))
def py(*a): run([sys.executable, '-I'] + list(a), os.path.basename(a[0]))

class Mem(ctypes.Structure):
    _fields_ = [('n', ctypes.c_uint32), ('load', ctypes.c_uint32)] + [(x, ctypes.c_uint64) for x in ('total', 'free', 'a', 'b', 'c', 'd', 'e')]
def jobs():
    m = Mem(); m.n = ctypes.sizeof(m); ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
    return max(1, min(os.cpu_count() or 2, int(m.free / 600e6)))   # a compiler takes up to 500 MB

def stamp(elf):
    h = hashlib.sha256(open(elf, 'rb').read())
    for p in sorted(glob.glob(rc + '/*.py') + glob.glob(here + '/tools/*.py') + glob.glob(rc + '/runtime/*') + glob.glob(rc + '/spu_*.txt') + [os.path.abspath(__file__)]): h.update(open(p, 'rb').read())
    return h.hexdigest()

def main():
    elf, out = (os.path.abspath(x) for x in sys.argv[1:3]); t0 = time.time()
    if not os.path.isfile(elf): fail('EMAIN.elf was not found: ' + elf)
    if shutil.disk_usage(here).free < 900e6: fail('Not enough room on this drive: 900 MB must be free while the game is built.')
    st, mark = stamp(elf), os.path.join(rc, 'made.txt'); made = lambda: open(mark).read() if os.path.exists(mark) else ''
    P = lambda *a: os.path.join(rc, *a)
    if made() != st:
        for d in ('gen', 'genl', 'gen_spu', 'obj', 'data'): shutil.rmtree(P(d), ignore_errors=True)
        os.makedirs(P('gen_spu'), exist_ok=True)
        say('P 5 Reading the game program')
        def ppu(): py('ppurecomp.py', elf, '-', 'gen', '--units', '256'); say('P 50 Translating the game'); py('hooks.py', 'gen'); say('P 75 Translating the game'); py('ppulocal.py', 'gen', 'genl')
        def spu(): py('../tools/spustatic.py', 'spustatic.bin', elf); py('../tools/spugen.py', 'spustatic.bin')
        with cf.ThreadPoolExecutor(2) as ex:
            for f in [ex.submit(ppu), ex.submit(spu)]: f.result()
        open(mark, 'w').write(st)
    todo = []
    for d, ways in KINDS.items():
        files = glob.glob(P(d, '*.cpp'))
        for o, fl, cost in ways:
            os.makedirs(P(o), exist_ok=True)
            todo += [(os.path.getsize(f) * cost + 2e4, d + '/' + os.path.basename(f), o + '/' + os.path.basename(f) + '.obj', fl) for f in files]
    if len(todo) not in (256 + 2 * 49, 257 + 2 * 49): fail('The translated game is not complete (%d parts).' % len(todo))
    todo.sort(key=lambda x: -x[0]); whole = sum(x[0] for x in todo); done = 0
    clang = os.path.join(here, 'clang', 'bin', 'clang++.exe')
    def one(x):
        _, src, obj, fl = x
        if not os.path.exists(P(obj)):
            run([clang] + FLAGS + fl + ['-c', src, '-o', obj + '.part'], 'Compiling ' + src); os.replace(P(obj + '.part'), P(obj))
        return x[0]
    n = jobs(); say('P 100 Building the game')
    with cf.ThreadPoolExecutor(n) as ex:
        fs = [ex.submit(one, x) for x in todo]
        try:
            for f in cf.as_completed(fs): done += f.result(); say('P %d Building the game' % (100 + 880 * done / whole))
        except BaseException: ex.shutdown(cancel_futures=True); raise
    say('P 985 Putting it together')
    other = 'lib_%08X' % struct.unpack('>Q', open(elf, 'rb').read(32)[24:])[0]   # parts of the port made for that program (v03.00)
    lib = lambda n: (other if os.path.exists(P(other, n)) else 'lib') + '/' + n
    with open(P('link.rsp'), 'w') as f:
        f.write('\n'.join(['-nologo', '-subsystem:console', '-entry:mainCRTStartup', '-nodefaultlib', '-stack:16777216,2097152', '-out:gt5p.exe'] +
                          [lib(os.path.basename(p)) for p in sorted(glob.glob(P('lib', '*')))] + [x[2] for x in sorted(todo, key=lambda x: x[2])]))
    run([os.path.join(here, 'clang', 'bin', 'lld-link.exe'), '@link.rsp'], 'Linking')
    exe = os.path.join(out, 'gt5p.exe')
    try: shutil.copyfile(P('gt5p.exe'), exe + '.new'); os.replace(exe + '.new', exe)
    except OSError as e: fail('gt5p.exe could not be written. Close the game and try again. (%s)' % e.strerror)
    shutil.copyfile(os.path.join(here, 'version.txt'), os.path.join(here, 'built.txt'))
    os.remove(mark)
    for d in ('gen', 'genl', 'gen_spu', 'obj', 'data'): shutil.rmtree(P(d), ignore_errors=True)
    for f in ('gt5p.exe', 'link.rsp', 'spustatic.bin'): os.remove(P(f))
    say('P 1000 Finished in %d seconds with %d jobs' % (time.time() - t0, n)); say('OK')

if __name__ == '__main__':
    try: main()
    except Exception as e: fail(e)
