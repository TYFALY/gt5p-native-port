"""Direct control of the game's own menu pages (needs a build with the 'script' command). Run from work/.
  python tools/jump.py boot [dir] [options]      start the game and return as soon as the main menu page exists
  python tools/jump.py page                      name of the page the game is on
  python tools/jump.py pages                     every page that is loaded, with its object
  python tools/jump.py goto <name>               start that page directly (startPage), e.g. goto DealerSelectRoot"""
import sys, os, time, struct, subprocess; sys.path.insert(0, 'tools'); import gt5
def cmd(s, p=None): return gt5.cmd(s, p).strip()
def text(a, p=None): return cmd('script text %x' % a, p)[9:]
def short(t): return t.rstrip(')').split('__projects__::')[-1]
def who(p=None): w = cmd('script who', p).split(); return int(w[5], 16), int(w[7], 16)   # page object, vtable
def page(p=None): w = cmd('script who', p).split(' ', 8); return short(w[8]) if len(w) > 8 and w[8] != '-' else ''   # name stored by the game's script thread when the page opened
def rd(a, p=None, n=3): return struct.unpack('>%dI' % n, bytes.fromhex(cmd('read %x %d' % (a, 4 * n), p)))
def pages(p=None):
    vt = who(p)[1]; r = {}
    for l in cmd('scan new u32 %d' % vt, p).splitlines()[1:]:
        a = int(l.split()[0], 16)
        if a >= 0x40000000 and a % 16 == 0 and all(0 < x < 5000 for x in rd(a, p)[1:]): r[a] = short(text(a, p))
    return r
def call(name, *args, self=None, p=None):
    """Call an engine function by name (tools/natives.py lists 1869). args: int, str, or Obj. Returns Obj (falsy when nothing came back)."""
    import natives
    T = natives.table('v3' if cmd('script v', p) == 'v3' else 'v1'); c = [x for x in T if x[0] == name.split(':')[0] and (':' not in name or '%08x' % x[2] == name.split(':')[1].zfill(8))]
    if not c: raise RuntimeError('no function ' + name)
    if len({x[1] for x in c}) > 1: raise RuntimeError(name + ' exists more than once, say which: ' + ' '.join('%s:%x' % (x[0], x[2]) for x in c))
    e = lambda x: 'i%d' % x if isinstance(x, int) else 'o' if x is None else '%x' % x.ea if isinstance(x, Obj) else 's' + ''.join(ch if ch.isalnum() or ch in '/_-.' else '%%%02x' % ord(ch) for ch in x)
    r = cmd('script call %x %s %s' % (c[0][1], '-' if self is None else '%x' % self.ea if isinstance(self, Obj) else self, ' '.join(map(e, args))), p)
    if r.startswith('error'): raise RuntimeError(r)
    return Obj(int(r[:8], 16), r[9:], p)
class Obj:
    def __init__(s, ea, text='', p=None): s.ea, s.text, s.p = ea, text, p
    def __bool__(s): return s.ea != 0
    def __repr__(s): return '<%08X %s>' % (s.ea, s.text)
    def items(s):   # elements of a script array: data at +0x18, end at +0x1C
        a, e = rd(s.ea + 0x18, s.p, 2); n = (e - a) // 4
        return [Obj(x, text(x, s.p), s.p) for x in rd(a, s.p, n)] if 0 < n < 5000 else []
def goto(name, p=None):
    a = next((a for a, n in pages(p).items() if n.endswith('::' + name)), None)
    if not a: raise RuntimeError('no page ' + name)
    return cmd('script call cad50 ctx %x' % a, p)
def wait(name, t=60, p=None):
    e = time.time() + t
    while time.time() < e:
        try:
            if page(p).endswith(name): return True
        except RuntimeError: pass
        time.sleep(0.1)
    return False
def boot(d='racetest2', opts=(), exe=None):
    os.environ.pop('GT5_PID', None); exe = exe or os.environ.get('RACE_EXE', 'release/gt5p.exe'); f = d + '/autopress.txt'
    if os.path.exists(f): os.remove(f)
    for n in ('remote.txt',): os.path.exists(d + '/' + n) and os.remove(d + '/' + n)
    try:   # one game per folder: they share save data and log
        old = int(open(d + '/pid.txt').read())
        if old in gt5.pids():
            cmd('quit', old); e = time.time() + 5
            while old in gt5.pids() and time.time() < e: time.sleep(0.2)
            time.sleep(0.5)
    except (OSError, ValueError, RuntimeError): pass
    if os.path.exists(d + '/game.log'):   # keep the last five logs: a rare abort must not be lost to the next start
        os.makedirs(d + '/logs', exist_ok=True); L = sorted(os.listdir(d + '/logs')); [os.remove(d + '/logs/' + x) for x in L[:-4]]
        try: os.replace(d + '/game.log', d + '/logs/' + time.strftime('%m%d_%H%M%S', time.localtime(os.path.getmtime(d + '/game.log'))) + '.log')
        except OSError: pass
    q = subprocess.Popen([os.path.abspath(exe), '--time=3600', '--mute', '--debug', *([] if os.environ.get('GT5P_SHOW') else ['--bg=1']), *opts], cwd=d, stdout=open(d + '/game.log', 'wb'), stderr=subprocess.STDOUT); open(d + '/pid.txt', 'w').write(str(q.pid)); return q.pid
if __name__ == '__main__':
    a = sys.argv[1:] or ['help']; p = int(os.environ.get('GT5_PID', 0)) or None
    if a[0] == 'boot':
        t = time.time(); d = a[1] if len(a) > 1 else 'racetest2'; p = boot(d, a[2:]); ok = wait('ArcadeProject::TopRoot', 90, p); print('pid', p, 'main menu' if ok else 'NOT on the main menu', '%.1f s' % (time.time() - t))
    elif a[0] == 'page': print(page(p))
    elif a[0] == 'pages': print('\n'.join('%x %s' % x for x in pages(p).items()))
    elif a[0] == 'goto': print(goto(a[1], p))
    else: print(__doc__)
