"""Show any car in the 3D showroom directly.  python tools/spawn.py car <code|name part> ... | cars | tracks | race <track> [car] | scene <console line>
The game keeps running (racetest2); the first car takes a boot (~25 s), every further one a few seconds."""
import sys, os, time; sys.path.insert(0, 'tools'); import gt5, jump, script_dump
from PIL import Image
D = os.environ.get('SPAWN_DIR', 'racetest2')
def until(name, t=10, key=None, every=2.0):   # wait for a page; key: press it again until it comes
    e = time.time() + t; nx = 0
    while time.time() < e:
        if jump.page().endswith(name): return True
        if key and time.time() >= nx: gt5.press(key, 5, 0.05); nx = time.time() + every
        time.sleep(0.1)
    return False
def menu(opts=('--res=1', '--ssx=2')):   # a game on the main menu, booted if there is none
    try: q = int(open(D + '/pid.txt').read())
    except OSError: q = 0
    if q not in gt5.pids(): q = jump.boot(D, opts, os.environ.get('RACE_EXE', 'recomp/build/gt5p.exe')); os.environ['GT5_PID'] = str(q); until('ArcadeProject::TopRoot', 60) or sys.exit('no main menu'); time.sleep(1.5)
    os.environ['GT5_PID'] = str(q); return q
SHOW = {}
def showroom():   # open the car view once the normal way; its MCarParameter object is what later calls change
    f = D + '/showroom.txt'; q = menu()
    try: p, ea, pg = open(f).read().split()
    except (OSError, ValueError): p = ''
    if p == str(q): SHOW.update(ea=int(ea, 16), page=int(pg, 16)); return
    if not jump.page().endswith('DealerSelectRoot'): jump.goto('DealerSelectRoot'); time.sleep(1.5)
    until('DealerTopRoot', 20, 'cross'); gt5.cmd('script on 42ec78 cad50'); until('CarColorSelectRoot', 40, 'cross', 5) or sys.exit('no car view'); time.sleep(1)
    ea = [c[3] for c in script_dump.calls() if c[2] == '0042ec78'][-1]; pg = jump.who()[0]; gt5.cmd('script off'); SHOW.update(ea=int(ea, 16), page=pg); open(f, 'w').write('%d %s %x' % (q, ea, pg))
LAB = {}
def loaded():   # label of the car the scene was last told to load, and the parameter objects the page asked, from the recorder
    R = script_dump.calls(); l = [x[6][0][1].split()[1] for x in R if x[2] == '0002bcf8' and x[6] and x[6][0][1].startswith('setDefaultCarCode ')]
    return (l[-1] if l else ''), [x[3] for x in R if x[2] == '0043a270']
def show(code):
    """Put a car in the showroom and check with the game that it is the one."""
    showroom(); code = int(code)
    if not LAB: LAB.update(zip([int(x.text) for x in jump.call('getCarCodeList').items()], [x.text for x in jump.call('getCarLabelList').items()]))
    for t in range(4):
        gt5.cmd('script on 43a270 2bcf8'); jump.call('setCarCode:430168', code, self=jump.Obj(SHOW['ea'])); jump.cmd('script call cad50 ctx %x' % SHOW['page'])
        e = time.time() + 5; l = ''
        while time.time() < e and not l: time.sleep(0.1); l, objs = loaded()
        if l == LAB[code]: gt5.cmd('script off'); return l
        if objs: SHOW['ea'] = int(objs[-1], 16); open(D + '/showroom.txt', 'w').write('%d %x %x' % (int(open(D + '/pid.txt').read()), SHOW['ea'], SHOW['page']))   # the page made itself a new object
    raise RuntimeError('car %d: the game loaded %r, not %r' % (code, l, LAB[code]))
CACHE = 'texdump/content.json'   # names never change for a disc: ask the game once (170 calls), delete the file to ask again
def content():
    import json
    if not os.path.exists(CACHE):
        r = dict(cars={x.text: jump.call('getCarName', int(x.text)).text for x in jump.call('getCarCodeList').items()}, tracks={jump.call('getCourseLabel', o).text: int(o.text) for o in jump.call('getCourseCodeList').items()})
        if len(r['cars']) < 60 or len(r['tracks']) < 90 or not all(r['cars'].values()): raise RuntimeError('incomplete list of cars and tracks: %d %d' % (len(r['cars']), len(r['tracks'])))
        json.dump(r, open(CACHE, 'w', encoding='utf-8'), ensure_ascii=False)
    return json.load(open(CACHE, encoding='utf-8'))
def cars(): return {int(k): v for k, v in content()['cars'].items()}
def tracks(): return content()['tracks']
def scene(line):   # one line of the game's own scene console, for the 3D scene on screen (python tools/natives.py lists the commands registered by 01066...)
    return jump.call('execCommand', line, self='scene')
def pick(table, w): w = {'hsr': 'highspeedring'}.get(w.lower(), w.replace(' ', '')) if 'highspeedring' in table else w; return next((k for k in table if k == w), None) or next((k for k in table if w.lower() in k.lower()), None)
ARCADE = 4   # tile number of Arcade in the main menu
T0 = time.time()
def step(*a): os.environ.get('SPAWN_TIME') and print('  %5.1fs' % (time.time() - T0), *a, flush=True)
def race(track='highspeedring', car=None, start=True):
    """race1() with two more tries: a slow PC can lose a press, and a page left alone for a while gives way to the demo film."""
    for i in range(3):
        try: return race1(track, car, start)
        except SystemExit as e:
            if i == 2 or 'no track' in str(e) or 'no car' in str(e): raise
            print('  %s: trying again (pages seen: %s)' % (e, ' > '.join(SEEN[-8:])), flush=True)
            if jump.page().endswith('OnboardMeterRoot'): leave()
            for k in range(12):
                q = jump.page()
                if q.endswith('ArcadeProject::TopRoot'): break
                gt5.press('start' if 'Demo' in q else 'circle', 5, 1.5)
SEEN = []
def race1(track='highspeedring', car=None, start=True):
    """Main menu -> any track with any car. The Track Select tile keeps its picture, the track behind it is swapped."""
    menu(); step('menu'); jump.page().startswith('RaceProject') and leave(); T = tracks(); step('names'); t = pick(T, track) or sys.exit('no track ' + track)
    for i in range(10):
        p = jump.page()
        if p.endswith('::TopRoot') or p.endswith('CourseSelectRoot'): break
        gt5.press('start' if 'Demo' in p else 'circle', 5, 1.0)
    if car:   # the garage car: the MCarParameter the menu asks for its code
        N = {v: k for k, v in cars().items()}; c = int(car) if str(car).isdigit() else N[pick(N, car) or sys.exit('no car ' + car)]
    if jump.page().endswith('::TopRoot'):
        for go in range(4):   # on a slow PC the highlight can still move after the reading: another page opens, so back out and look again
            idx = None; time.sleep(0.5 + go)
            for i in range(16):
                gt5.cmd('script on 219c28'); gt5.press(('left' if i & 1 else 'right') if idx is None else 'left' if idx > ARCADE else 'right', 2, 0.45 + 0.4 * go)
                R = [x for x in script_dump.calls() if x[6]]; v = [int(x[6][0][1]) for x in R if x[3] == R[0][3]]; idx = v[-2] if len(v) > 1 else idx   # (new, old)
                if idx == ARCADE: break
            step('arcade tile'); gt5.cmd('script on 43a270 43b600'); gt5.press('cross', 5, 0.05); e = time.time() + 12
            while time.time() < e and not jump.page().endswith('CourseSelectRoot') and (jump.page().endswith('::TopRoot') and 'Arcade' in jump.page() or time.time() < e - 9): time.sleep(0.1)
            if jump.page().endswith('CourseSelectRoot'): break
            print('  opened %s instead of Track Select, going back' % jump.page(), flush=True)
            for i in range(8):
                if jump.page().endswith('ArcadeProject::TopRoot'): break
                gt5.press('circle', 5, 1.2)
        else: sys.exit('no Track Select, page ' + jump.page())
        step('track select'); time.sleep(1.2)
        ea = [x[3] for x in script_dump.calls() if x[2] in ('0043a270', '0043b600')]
        if ea: open(D + '/garage.txt', 'w').write(ea[-1])
    if car: jump.call('setCarCode:430168', c, self=jump.Obj(int(open(D + '/garage.txt').read(), 16)))
    gt5.cmd('script ktrack %d' % T[t]); gt5.press('left', 2, 0.5); gt5.press('right', 2, 0.7); [gt5.press('cross', 5, 0.05) and until('PitSceneRoot', 5) for i in range(4) if jump.page().endswith('CourseSelectRoot')]; until('PitSceneRoot', 15) or jump.page().startswith('SettingProject') or sys.exit('no race page, page ' + jump.page())
    step('race page')
    if start:   # race page > Cross > driving options (OK is selected once the page has settled; an earlier Cross lands in the list) > Cross > grid list > Cross > race
        time.sleep(1); e = time.time() + 120
        while not jump.page().endswith('OnboardMeterRoot'):
            q = jump.page(); SEEN and SEEN[-1] == q or SEEN.append(q)
            if 'Demo' in q: sys.exit('the demo film started')
            if time.time() > e: sys.exit('race did not start, page ' + jump.page())
            if jump.page().startswith('SettingProject'):
                time.sleep(1.5); gt5.press('cross', 5, 0.05); f = time.time() + 12
                while time.time() < f and jump.page().startswith('SettingProject'): time.sleep(0.2)
                if jump.page().startswith('SettingProject'): gt5.press('circle', 5, 1.5)   # not on OK: close the page and open it again
            elif jump.page().endswith('PitSceneRoot'): gt5.press('cross', 5, 0.05); until('DrivingOptionRoot', 6)
            elif jump.page().endswith('QuickArcadeRoot'): time.sleep(1.5); gt5.press('cross', 5, 0.05); until('OnboardMeterRoot', 4)   # the grid list, Start is selected; left alone for some seconds the page hides its menu and the next press only brings it back
            else: time.sleep(0.3)
    return t
def forget():   # a race throws the menu pages away: using the remembered car view page afterwards jumps into freed memory and ends the game
    SHOW.clear(); os.path.exists(D + '/showroom.txt') and os.remove(D + '/showroom.txt')
def leave():
    """From a running race back to Track Select: pause menu > X, then the race page > X (Cross on the page's first button would start the race again)."""
    forget()
    for i in range(5):   # Start does nothing during the countdown: try again
        if not jump.page().endswith('OnboardMeterRoot'): break
        gt5.press('start', 5, 1.2); gt5.press('right', 5, 0.5); gt5.press('right', 5, 0.5); gt5.press('cross', 5, 0.1); until('QuickArcadeRoot', 7)
    if jump.page().endswith('OnboardMeterRoot'): sys.exit('race not left')
    time.sleep(1.5)
    for i in range(4):
        if not jump.page().endswith('QuickArcadeRoot'): break
        gt5.press('right', 5, 0.5); gt5.press('right', 5, 0.5); gt5.press('cross', 5, 2.5)
    return until('CourseSelectRoot', 15) or until('::TopRoot', 5)
if __name__ == '__main__':
    a = sys.argv[1:] or ['help']; t = time.time()
    if a[0] == 'cars': menu(); print('\n'.join('%5d %s' % x for x in sorted(cars().items(), key=lambda x: x[1])))
    elif a[0] == 'tracks': menu(); print('\n'.join('%d %s' % (v, k) for k, v in sorted(tracks().items())))
    elif a[0] == 'car':
        showroom(); print('showroom ready %.1f s' % (time.time() - t))
        N = cars()
        for w in a[1:]:
            c = int(w) if w.isdigit() else next((k for k, v in N.items() if w.lower() in v.lower()), None)
            if not c: print('no car', w); continue
            t = time.time(); show(c); time.sleep(3); f = gt5.shot('screenshots/cars/_spawn_%d.png' % c); print(c, N.get(c), '%.1f s' % (time.time() - t), f)
    elif a[0] == 'race': print(race(a[1] if len(a) > 1 else 'highspeedring', a[2] if len(a) > 2 else None), jump.page(), '%.1f s' % (time.time() - t))
    elif a[0] == 'scene': menu(); print(scene(' '.join(a[1:])))
    else: print(__doc__)
