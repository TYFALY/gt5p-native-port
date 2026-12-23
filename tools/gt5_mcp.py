#!/usr/bin/env python3
"""MCP server (stdio, no packages needed except Pillow) for the GT5 Prologue port: start, look at, drive, inspect and tune the running game.
Registered in work/.mcp.json; same functions as tools/gt5.py. Test: python tools/gt5_mcp.py --selftest"""
import sys, os, json, base64, tempfile, subprocess, traceback
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import gt5
S = lambda d, **k: dict(type='string', description=d, **k); I = lambda d, **k: dict(type='integer', description=d, **k); N = lambda d, **k: dict(type='number', description=d, **k); B = lambda d: dict(type='boolean', description=d)
TOOLS = {}
def tool(name, desc, req=(), ro=False, /, **props):
    def w(f): TOOLS[name] = (f, dict(name=name, description=desc, inputSchema=dict(type='object', properties=props, required=list(req)), annotations=dict(readOnlyHint=ro, openWorldHint=False))); return f
    return w
def image(width=1280, window=False):
    f = os.path.join(tempfile.gettempdir(), 'gt5mcp_%d.png' % os.getpid()); gt5.shot(f, window, width); b = base64.b64encode(open(f, 'rb').read()).decode(); os.remove(f); return dict(type='image', data=b, mimeType='image/png')

@tool('game_start', 'Start the game with the debug channel on, hands-off. mode race = drives the menus into an Arcade race (~80 s), menu = main menu (~45 s), boot = just start it. Answers when it is there.',
      mode=S('where to go', enum=['race', 'menu', 'boot']), track=I('race only: 0 High Speed Ring, 1 Daytona, 2 Fuji, 3 Eiger, 4 Suzuka, 5 London', minimum=0), options=S('extra game options, e.g. "--res=2 --rtgi --texup --fxaa"'), run_dir=S('run folder; racetest2 runs a second game alongside'))
def _(mode='race', track=None, options='', run_dir='racetest'): return gt5.start(mode, track, run_dir, options.split())
@tool('game_stop', 'Close the running game.')
def _(): return gt5.cmd('quit')
@tool('game_status', 'Frame rate, flip counter, pause and speed state, draw calls, camera; plus every live setting with its range.', (), True)
def _(): return '\n'.join('%d %s' % (p, gt5.exe_dir(p)) for p in gt5.pids()) + '\n' + gt5.status() + '\n' + gt5.cmd('get')
@tool('screenshot', 'Picture of the running game.', (), True, width=I('scale down to this width (default 1280)'), window=B('as shown in the window, with debug menu and FPS counter'))
def _(width=1280, window=False): return [image(width, window)]
@tool('press', 'Press controller buttons one after another, then return a picture. Names: cross circle triangle square up down left right start select l1 r1 l2 r2; "right,right,cross" = three presses, "cross+left" = together. Cross accepts / is the gas, square brakes, circle goes back.', ['buttons'],
      buttons=S('buttons'), frames=I('how long to hold each, in frames (default 5; 60 = 1 s)'), look=B('return a picture afterwards (default true)'))
def _(buttons, frames=5, look=True): gt5.press(buttons, frames, 0.9); return [image(960)] if look else 'ok'
@tool('drive', 'Hold gas/brake and steering for a time (in a race).', steer=I('-100 left .. 100 right'), pedal=S('', enum=['gas', 'brake', 'none']), seconds=N('duration'))
def _(steer=0, pedal='gas', seconds=1.0): return gt5.cmd('pad %s %d %d 128' % ({'gas': 'C', 'brake': 'Q', 'none': 'N'}[pedal], int(seconds * 60), max(0, min(255, 128 + steer * 127 // 100))))
@tool('menu_page', 'Name of the menu page the game is on, straight from the game (e.g. ArcadeProject::TopRoot = main menu, DealerSelectRoot = dealership). all = every loaded page.', (), True, all=B('list every loaded page'))
def _(all=False): import jump; return '\n'.join(sorted(jump.pages().values())) if all else jump.page()
@tool('goto_page', 'Start a menu page directly, without walking the menus (from the main menu). Works: DealerSelectRoot, TopRoot. CourseSelectRoot started this way crashes: it needs values the Arcade button sets.', ['name'], name=S('page name, e.g. DealerSelectRoot'))
def _(name): import jump, time; r = jump.goto(name); time.sleep(2.5); return [dict(type='text', text=r + ' now on ' + jump.page()), image(960)]
@tool('spawn_car', 'Show any car of the game in the 3D showroom, by code or part of its name, optionally turned. Starts the game when none runs (~25 s), afterwards ~4 s per car.', ['car'], car=S('code or part of the name, e.g. "F2007" (list_content lists them)'), angle=I('degrees the car is turned: 0 front, 90 side, 180 rear'))
def _(car, angle=0): import time; r = gt5.main(['car', *car.split()]); time.sleep(2.5); import spawn; angle and spawn.scene('setModelRotation 0 %d 0' % angle); time.sleep(0.4); return [dict(type='text', text=r), image(960)]
@tool('start_race', 'Race any car on any track, from wherever the menus are (or from nothing: starts the game). Ends when the car is driving.', ['track'], track=S('name or part of it, e.g. london, r_eiger_short, suzuka_east'), car=S('code or part of the name; default = the garage car'))
def _(track, car=''): return [dict(type='text', text=gt5.main(['race', track, *car.split()])), image(960)]
@tool('list_content', 'All cars (code, name) or all track names the game knows. Not every track has its data on the disc.', ['what'], True, what=S('', enum=['cars', 'tracks']))
def _(what): return gt5.main([what])
@tool('scene_console', "One line of the game's own developer console for the 3D scene on screen, e.g. 'setModelRotation 0 180 0', 'setSunColor 1 0.5 0.2', 'setGlobalMotionSpeed 0'. Commands: engine_functions with filter '^set|^load'.", ['line'], line=S('command and arguments'))
def _(line): gt5.main(['scene', *line.split()]); return [image(960)]
@tool('engine_functions', 'Names and addresses of the 1869 engine functions the menu scripts can call.', ['filter'], True, filter=S('regular expression'))
def _(filter): return gt5.main(['natives', filter])
@tool('call_engine', 'Call one engine function by name with numbers or text and return its result.', ['name'], name=S('function, or function:registered_by when the name is not unique'), args=dict(type='array', items=dict(type='string'), description='numbers or text'), on=S('object the method belongs to', enum=['ctx', 'scene']))
def _(name, args=(), on=None): return gt5.main(['call', name, *([on] if on else []), *args])
@tool('script_calls', 'What the menu scripts call in the engine, with arguments. on = start recording (optionally only some functions, hex), then do something in the game, then dump.', ['action'], action=S('', enum=['on', 'off', 'dump']), functions=S('on: only these, e.g. "cad50 cb5e0"'))
def _(action, functions=''):
    if action != 'dump': return gt5.cmd('script %s %s' % (action, functions))
    import script_dump; return '\n'.join('%d %s.%s(%s)' % (f, c.strip('()')[:30], n, ', '.join(x[1] for x in a)) for f, t, fn, s, n, c, a in script_dump.calls())
@tool('time_control', 'Pause, resume, advance single frames, or change the game speed.', ['action'], action=S('', enum=['pause', 'resume', 'step', 'speed']), value=I('step: number of frames; speed: percent 10-400'))
def _(action, value=None): return gt5.cmd(action + (' %d' % value if value is not None else ''))
@tool('set_option', 'Change a graphics or debug setting while the game runs (names and ranges: game_status).', ['name', 'value'], name=S('e.g. res, texup, rtgi, rtview, fxaa, shadows, framegen, drawlimit'), value=N('new value'))
def _(name, value): return gt5.cmd('set %s %g' % (name, value))
@tool('memory_read', 'Guest memory as hex, text and floats (big-endian).', ['address'], True, address=S('hex, e.g. 40656C60'), size=I('bytes (default 64)'))
def _(address, size=64): return gt5.hexdump(int(address, 16), gt5.read(int(address, 16), min(size, 65536)))
@tool('memory_write', 'Write a value to guest memory; lock = keep it there (rewritten every frame until unlocked).', ['address', 'type', 'value'], address=S('hex'), type=S('', enum=['f32', 'u32', 'u16', 'u8', 'hex']), value=S('number, or hex bytes'), lock=B('keep it fixed'))
def _(address, type, value, lock=False): return gt5.cmd('%s %s %s' % ('lock' if lock else 'write', address, gt5.enc(type, value)))
@tool('memory_scan', 'Find where the game keeps a value. First "new <u8|u16|u32|f32> <value> [max]", then change it in the game and narrow down with "next <value>", "next +" (grew), "next -" (shrank), "next =" or "next !". Shows up to 60 candidates.', ['query'], query=S('new f32 80 100 | next 95 | next + ...'))
def _(query): return gt5.cmd('scan ' + query)
@tool('threads', 'What every guest thread is waiting for and its call chain (works when the game hangs). Look the addresses up with function_info.', (), True)
def _(): return gt5.cmd('threads')
@tool('functions_run', 'Which game functions ran during some seconds, most calls first. With buttons: only the functions that ran because of the press - the quickest way to find the code behind a feature.', (), True, seconds=N('how long (default 2)'), buttons=S('press these first'), limit=I('rows'))
def _(seconds=2.0, buttons=None, limit=40): return gt5.funcs(seconds, buttons, limit)
@tool('function_info', 'Decompiled C of a game function (any address inside it), who calls it and the strings it uses.', ['address'], True, address=S('hex, e.g. 9614c8'))
def _(address): return gt5.fn(int(address, 16))[:20000]
@tool('strings_search', "Search the game's own strings (regular expression) with the functions that use them.", ['pattern'], True, pattern=S('e.g. exposure'))
def _(pattern): return gt5.grep(pattern)
@tool('draws', 'Draw calls of the next frame: target, size, shader key, triangles, textures.', (), True, first=I('from'), count=I('rows'))
def _(first=0, count=100): return gt5.cmd('draws %d %d' % (first, count))
@tool('skip_draws', 'Leave draw calls out, to see what they paint: "draw 100 200", "fp D8B0CDA2" (a shader key from draws) or "clear". Returns a picture.', ['what'], what=S(''))
def _(what): import time; r = gt5.cmd('skip ' + what); time.sleep(0.3); return [dict(type='text', text=r), image(960)]
@tool('game_log', 'Last lines of the game log.', (), True, lines=I('how many'), pattern=S('only lines matching this regular expression'))
def _(lines=40, pattern=None): return gt5.log(lines, pattern)
@tool('performance', 'Frame rate over some seconds, GPU load and video memory.', (), True, seconds=N('default 10'))
def _(seconds=10.0): return gt5.perf(seconds)
@tool('renderer_check', 'Regression test: replays all saved frame captures with recomp/build and compares the pictures (~10-70 s). Run after changing the renderer.', (), True)
def _(): r = subprocess.run([sys.executable, 'tools/check.py'], capture_output=True, text=True); return r.stdout + r.stderr
@tool('command', 'Send a raw command to the game; "help" lists all of them.', ['line'], line=S(''))
def _(line): return gt5.cmd(line)

def call(name, args):
    if name not in TOOLS: return dict(content=[dict(type='text', text='unknown tool ' + name)], isError=True)
    try: r = TOOLS[name][0](**(args or {})); return dict(content=r if isinstance(r, list) else [dict(type='text', text=(str(r).rstrip() or 'ok')[:60000])], isError=isinstance(r, str) and r.startswith('error'))
    except (RuntimeError, OSError, ValueError, TypeError, KeyError) as e: return dict(content=[dict(type='text', text='error: %s' % (e if isinstance(e, RuntimeError) else traceback.format_exc(limit=-2)))], isError=True)
def handle(m):
    k = m.get('method'); p = m.get('params') or {}
    if k == 'initialize': return dict(protocolVersion=p.get('protocolVersion', '2025-06-18'), capabilities=dict(tools={}), serverInfo=dict(name='gt5p', version='1.0'),
        instructions='Debug tools for the native GT5 Prologue port. game_start first; then screenshot / press / set_option / memory_* / functions_run. Game addresses are PS3 (guest) addresses.')
    if k == 'tools/list': return dict(tools=[t[1] for t in TOOLS.values()])
    if k == 'tools/call': return call(p.get('name'), p.get('arguments'))
    if k == 'ping': return {}
    return None
def main():
    out = sys.stdout.buffer; sys.stdout = sys.stderr      # nothing but protocol on stdout
    for l in sys.stdin.buffer:
        try: m = json.loads(l)
        except ValueError: continue
        if 'id' not in m: continue
        r = handle(m); a = dict(jsonrpc='2.0', id=m['id']); a.update(dict(result=r) if r is not None else dict(error=dict(code=-32601, message='unknown method')))
        out.write(json.dumps(a).encode() + b'\n'); out.flush()
if __name__ == '__main__':
    if '--selftest' in sys.argv:
        p = subprocess.Popen([sys.executable, os.path.abspath(__file__)], stdin=subprocess.PIPE, stdout=subprocess.PIPE); n = [0]
        def rq(meth, **pr): n[0] += 1; p.stdin.write(json.dumps(dict(jsonrpc='2.0', id=n[0], method=meth, params=pr)).encode() + b'\n'); p.stdin.flush(); return json.loads(p.stdout.readline())['result']
        print(rq('initialize', protocolVersion='2025-06-18')['serverInfo'], len(rq('tools/list')['tools']), 'tools')
        for t, a in (('game_status', {}), ('screenshot', {'width': 640}), ('memory_read', {'address': '10000', 'size': 16}), ('threads', {}), ('function_info', {'address': '9614c8'}), ('strings_search', {'pattern': 'exposure'}), ('draws', {'count': 3}), ('functions_run', {'seconds': 0.5, 'limit': 3}), ('set_option', {'name': 'fxaa', 'value': 1}), ('time_control', {'action': 'pause'}), ('time_control', {'action': 'step', 'value': 2}), ('time_control', {'action': 'resume'}), ('game_log', {'lines': 2}), ('command', {'line': 'nonsense'})):
            r = rq('tools/call', name=t, arguments=a); c = r['content'][0]; print('%-16s %s  %s' % (t, 'ERROR' if r['isError'] else 'ok', (c.get('text') or '<%s %d KB>' % (c['mimeType'], len(c['data']) // 1366)).replace('\n', ' | ')[:120]))
        p.stdin.close()
    else: main()
