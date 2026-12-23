# Waits until no other program is using the graphics card (3D/compute above 8% in 3 checks in a row), so that speed figures mean something.
#   python tools/gpufree.py [max minutes]     exit 0 = free, 1 = gave up. Prints who was in the way. Sets PERF_LOCK while the card is free (the caller removes it).
import subprocess, sys, time, os
PS = r'''$c=(Get-Counter '\GPU Engine(*)\Utilization Percentage' -SampleInterval 2).CounterSamples; "ok,ok,$($c.Count)"; $c | ? { $_.CookedValue -gt 1 -and $_.InstanceName -match 'engtype_(3d|compute|cuda)' } | % { if ($_.InstanceName -match 'pid_(\d+)') { $p=$matches[1]; "$p,$((Get-Process -Id $p -ErrorAction SilentlyContinue).Name),$($_.CookedValue)" } }'''
import base64
SKIP = {'dwm', 'System', 'gt5p', 'csrss', 'explorer', ''}
def others():
    u = {}; ok = False
    for l in subprocess.run(['powershell', '-NoProfile', '-EncodedCommand', base64.b64encode(PS.encode('utf-16le')).decode()], capture_output=True, text=True).stdout.splitlines():
        q = l.strip().split(','); ok |= q[0] == 'ok'
        if q[0] == 'ok': continue
        if len(q) == 3 and q[1] not in SKIP: u[q[0] + ' ' + q[1]] = u.get(q[0] + ' ' + q[1], 0) + float(q[2])
    if not ok: return {'unknown (counter failed)': 100}
    return {k: round(v) for k, v in u.items() if v > 8}
if __name__ == '__main__':
    end = time.time() + 60 * float(sys.argv[1] if len(sys.argv) > 1 else 1); said = None; ok = 0
    while time.time() < end:
        o = others(); ok = 0 if o else ok + 1
        if o and set(o) != said: said = set(o); print(time.strftime('%H:%M'), 'graphics card in use by', o, flush=True)
        if ok >= 3:
            open('PERF_LOCK', 'w').write('speed test')
            while 'gt5p.exe' in subprocess.run('tasklist /fi "imagename eq gt5p.exe" /nh', capture_output=True, text=True).stdout and time.time() < end: time.sleep(5)
            print(time.strftime('%H:%M'), 'graphics card is free'); sys.exit(0)
        time.sleep(1 if not o else 20)
    os.path.exists('PERF_LOCK') and os.remove('PERF_LOCK'); print('still in use, gave up'); sys.exit(1)
