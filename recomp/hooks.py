# Puts this port's own calls into the generated game code: python hooks.py gen     (build.sh and builder/build.py run it; a second run changes nothing)
import glob, os, re, sys

# function -> line put at its start. First column: address, second: name that shows the hook is already there.
START = [
    # the menu event loop's per-frame update on the script thread: the one safe place to run requests from the debug channel (runtime/script.inc)
    ('0012D3F0', 'rt_script_frame', 'extern volatile uint32_t g_script_on; extern void rt_script_frame(PPUContext&, uint8_t*); if (__builtin_expect(g_script_on, 0)) rt_script_frame(c, m);'),
    # the renderer's per-frame setup: larger SPU vertex rings (runtime/gcm.cpp rt_vring)
    ('0099B240', 'rt_vring', 'extern void rt_vring(uint8_t*); rt_vring(m);'),
    # 006722A0 paces the main loop: it asks for 2 vblanks per picture in show scenes, and 009605C0 makes the next four pictures as slow as the slowest one (rt_pace)
    ('006722A0', 'rt_pace', 'extern void rt_pace(uint8_t*, uint32_t); rt_pace(m, (uint32_t)c.r[3]);'),
    ('009605C0', 'g_free_pace', 'extern volatile uint32_t g_free_pace; if (g_free_pace) return;'),
    # the main race timer (lap times), it counts when its first byte is set; its only caller 00595AC0 hands it 50 per step
    ('005A4BA8', 'rt_race_step', 'extern int64_t rt_race_step(uint32_t); c.r[4] = rt_race_step(ld8(m, (uint32_t)c.r[3]));'),
    # builds a race car: driver aids and physics mode (runtime/physics.inc, --physics)
    ('0061E498', 'rt_car_setup', 'extern void rt_car_setup(uint8_t*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t); rt_car_setup(m, (uint32_t)c.r[3], (uint32_t)c.r[4], (uint32_t)c.r[5], (uint32_t)c.r[7], (uint32_t)c.r[8]);'),
    # driving and smoke (runtime/drive.inc, --physics; runtime/smoke.inc, --smoke)
    ('0060B210', 'rt_drive_step', 'extern void rt_drive_step(PPUContext&, uint8_t*, uint32_t); rt_drive_step(c, m, (uint32_t)c.r[3]);'),
    ('00606678', 'rt_drive_ai', 'extern void rt_drive_ai(uint8_t*, uint32_t, uint32_t, uint32_t); rt_drive_ai(m, (uint32_t)c.r[3], (uint32_t)c.r[4], (uint32_t)c.r[5]);'),
    ('0062AB28', 'rt_drive_squeal', 'extern void rt_drive_squeal(uint8_t*, uint32_t, uint32_t); rt_drive_squeal(m, (uint32_t)c.r[3], (uint32_t)c.r[4]);'),
    ('004E2D70', 'rt_drive_cam', 'extern bool rt_drive_cam(PPUContext&, uint8_t*); if (rt_drive_cam(c, m)) return;'),
    ('006162E0', 'rt_drive_input', 'extern void rt_drive_input(uint8_t*, uint32_t); rt_drive_input(m, (uint32_t)c.r[3]);'),
    ('0060F530', 'rt_drive_grip', 'extern void rt_drive_grip(uint8_t*, uint32_t); rt_drive_grip(m, (uint32_t)c.r[3]);'),
    ('00630928', 'rt_smoke_draw', 'extern void rt_smoke_draw(PPUContext&, uint8_t*); rt_smoke_draw(c, m);'),
    ('0062F040', 'rt_smoke_puff', 'extern bool rt_smoke_puff(PPUContext&, uint8_t*); if (rt_smoke_puff(c, m)) return;'),
]
# function -> lines changed inside it: (address, name, declaration put before the function, [(old, new)])
INSIDE = [
    # the game's busy-wait for SPU job completion: yield inside the loop so it does not starve the SPU threads
    ('009798A8', 'ppu_spin_wait', '', [('\n  goto L_00979928;', '\n  { extern void ppu_spin_wait(); ppu_spin_wait(); } goto L_00979928;')]),
    # the race clock: 50 units of 1/3000 s per step; it follows --maxfps (runtime/gcm.cpp race_rate)
    ('0057A480', 'g_race_tick', '', [('c.r[0] = c.r[9] + 0x32;', '{ extern volatile uint32_t g_race_tick; c.r[0] = c.r[9] + g_race_tick; }')]),
    # 00590FC0 turns the steps of a race into milliseconds, 004EF088 those of shows outside it (50/3 per step)
    ('00590FC0', 'rt_race_units', 'extern int64_t rt_race_units(uint32_t, uint32_t);\n',
        [('  c.r[0] = (uint64_t)ld32(m, (uint32_t)(c.r[9] + 0x50));', '  c.r[0] = (uint64_t)rt_race_units((uint32_t)c.r[9], ld32(m, (uint32_t)(c.r[9] + 0x50)));'), (re.compile(r'\n[^\n]*\(int64_t\)c\.r\[0\] \* 50\)[^\n]*'), '')]),
    ('004EF088', 'rt_show_tick', 'extern int64_t rt_show_tick();\n', [('(int64_t)c.r[29] * 50)', '(int64_t)c.r[29] * rt_show_tick())')]),
]

# v03.00: the functions above that have been found in it (NOTES bx); the other hooks stay off there
V3 = {'0012D3F0': '00075D88', '0099B240': '00BA4EF8', '006722A0': '007AF6E0', '009605C0': '00B24E88', '005A4BA8': '006B0B70', '0061E498': '0072FF88',
      '0060B210': '007445A0', '00606678': '0074B9E0', '0062AB28': '007296A0', '004E2D70': '005DBEB8', '006162E0': '00738970', '0060F530': '007409B8',
      '00630928': '0075E968', '0062F040': '0075D228', '0057A480': '006816F8', '00590FC0': '006A5EB8'}

def main(gen):
    global START, INSIDE
    t = os.path.join(gen, 'toc.txt')
    if os.path.exists(t) and int(open(t).read(), 16) != 0x1027418:
        START = [(V3[a], n, l) for a, n, l in START if a in V3]; INSIDE = [(V3[a], n, d, c) for a, n, d, c in INSIDE if a in V3]
        INSIDE.append(('00BA9B90', 'ppu_spin_wait', '', [(re.compile(r'(?m)^(L_00BA9C10:\r?\n)'), r'\1  { extern void ppu_spin_wait(); ppu_spin_wait(); }\n')]))
        INSIDE.append(('009135C0', 'ppu_poll_sleep', '', [(re.compile(r'(?m)^(L_00913650:\r?\n)'), r'\1  { extern void ppu_poll_sleep(); ppu_poll_sleep(); }\n')]))
    text = {p: open(p, encoding='utf-8', newline='').read() for p in glob.glob(os.path.join(gen, 'ppu_[0-9]*.cpp'))}; old = dict(text)
    where = {a: p for p, t in text.items() for a in re.findall(r'^PPU_FUNC\(([0-9A-F]{8})\)', t, re.M)}
    def body(a):
        if a not in where: sys.exit('hooks: function %s is missing in %s' % (a, gen))
        t = text[where[a]]; i = t.index('PPU_FUNC(%s)' % a); j = t.index('\n}', i) + 2; return t, i, j
    for a, name, line in START:
        t, i, j = body(a); k = t.index('\n', i)
        if name not in t[i:j]: text[where[a]] = t[:k] + '\n  { ' + line + ' }' + t[k:]
    for a, name, decl, changes in INSIDE:
        t, i, j = body(a); j = t.index('\nL_00979984:', i) if a == '009798A8' else j; b = t[i:j]   # there only the first of its two loops
        if name in b: continue
        for x, y in changes:
            n = b.count(x) if isinstance(x, str) else len(x.findall(b))
            if not n: sys.exit('hooks: %s: nothing to change for %s' % (a, name))
            b = b.replace(x, y) if isinstance(x, str) else x.sub(y, b)
        text[where[a]] = t[:i] + decl + b + t[j:]
    for p, t in text.items():
        if t != old[p]: open(p, 'w', encoding='utf-8', newline='').write(t)

if __name__ == '__main__': main(sys.argv[1])
