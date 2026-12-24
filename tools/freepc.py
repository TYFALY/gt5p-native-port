# python tools/freepc.py : how many processor cores other programs use right now (2 s); exit code 1 when a speed test would be worthless
import ctypes as C, time, sys
def b():
    i, a, u = C.c_uint64(), C.c_uint64(), C.c_uint64(); C.windll.kernel32.GetSystemTimes(C.byref(i), C.byref(a), C.byref(u)); return (a.value + u.value - i.value) / 1e7
x = b(); time.sleep(2); y = (b() - x) / 2; print('%.1f cores busy' % y); sys.exit(y > 1.2)
