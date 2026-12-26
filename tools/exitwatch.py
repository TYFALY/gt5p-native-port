"""python tools/exitwatch.py FOLDER [seconds]: waits for the game in FOLDER to start and prints how it ended (exit code), for exits that leave no crash record."""
import ctypes, os, sys, time
k = ctypes.windll.kernel32; k.OpenProcess.restype = ctypes.c_void_p; D = sys.argv[1]; end = time.time() + float(sys.argv[2] if len(sys.argv) > 2 else 90)
t0 = time.time(); f = D + '/pid.txt'
while time.time() < end and not (os.path.exists(f) and os.path.getmtime(f) > t0 - 1): time.sleep(.1)
time.sleep(.3); pid = int(open(f).read()); h = k.OpenProcess(0x101000, 0, pid); s = time.time()
r = k.WaitForSingleObject(ctypes.c_void_p(h), int(max(0, end - time.time()) * 1000)); c = ctypes.c_uint32(); k.GetExitCodeProcess(ctypes.c_void_p(h), ctypes.byref(c))
print('game %d: %s after %.0f s' % (pid, 'still running' if r else 'ended with code %08X' % c.value, time.time() - s), flush=True)
