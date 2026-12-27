# hlslc.py file.hlsl [target] [entry]: compile a shader source as the game does and print the errors (background compiles fail silently)
import ctypes, sys
d = ctypes.WinDLL('d3dcompiler_47'); s = open(sys.argv[1], 'rb').read(); c = ctypes.c_void_p(); e = ctypes.c_void_p()
r = d.D3DCompile(s, ctypes.c_size_t(len(s)), None, None, None, (sys.argv[3] if len(sys.argv) > 3 else 'main').encode(), (sys.argv[2] if len(sys.argv) > 2 else 'ps_5_0').encode(), 1 << 14, 0, ctypes.byref(c), ctypes.byref(e))
def text(b):
    v = ctypes.cast(ctypes.cast(b, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p)); return ctypes.string_at(ctypes.WINFUNCTYPE(ctypes.c_void_p, ctypes.c_void_p)(v[3])(b)).decode()
print('ok' if r == 0 else 'FAILED %08x' % (r & 0xFFFFFFFF)); print(text(e)[:3000] if e else '')
