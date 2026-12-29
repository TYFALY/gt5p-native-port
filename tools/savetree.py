"""The game's save data as a tree (the script engine's own Serialize format). A value is a list [type, value]; maps keep their order as [[key, value], ...]."""
import struct
HEAD = b'\x0c\x0b\x03Nil\x00\x04Byte\x01\x05Short\x02\x03Int\x04\x04Long\x08\x05Float\x04\x08ByteData\x00\x06String\x00\x05Array\x00\x03Map\x00\x06Object\x00'
HEAD3 = b'\x0d\x00'   # the v03.00 game writes no table of type names; the values are the same
NIL, BYTE, SHORT, INT, LONG, FLOAT, DATA, STR, ARR, MAP, OBJ = range(11)
NUM = {BYTE: '>b', SHORT: '>h', INT: '>i', LONG: '>q', FLOAT: '>f'}
def unpack(b):
    head = HEAD3 if b.startswith(HEAD3) else HEAD
    assert b.startswith(head), 'not a save tree'; p = len(head)
    def val():
        nonlocal p; t = b[p]; p += 1
        if t == NIL: return [t, None]
        if t in NUM: n = struct.calcsize(NUM[t]); v = struct.unpack_from(NUM[t], b, p)[0] if t != FLOAT else b[p:p + 4]; p += n; return [t, v]
        if t == STR: n = b[p]; v = b[p + 1:p + 1 + n]; p += 1 + n; return [t, v.decode('latin1')]
        if t == OBJ: return [t, val()]
        n, = struct.unpack_from('>I', b, p); p += 4
        if t == DATA: v = b[p:p + n]; p += n; return [t, v]
        if t == ARR: return [t, [val() for _ in range(n)]]
        if t == MAP: return [t, [[val(), val()] for _ in range(n)]]
        raise ValueError('type %d at %x' % (t, p))
    v = val(); assert p == len(b), 'left over %d' % (len(b) - p); return v
def pack(v, head=HEAD):
    def val(v):
        t, x = v; h = bytes([t])
        if t == NIL: return h
        if t == FLOAT: return h + (x if isinstance(x, bytes) else struct.pack('>f', x))
        if t in NUM: return h + struct.pack(NUM[t], x)
        if t == STR: s = x.encode('latin1'); return h + bytes([len(s)]) + s
        if t == OBJ: return h + val(x)
        n = struct.pack('>I', len(x))
        if t == DATA: return h + n + x
        if t == ARR: return h + n + b''.join(map(val, x))
        return h + n + b''.join(val(k) + val(w) for k, w in x)
    return head + val(v)
def get(v, *path):   # the [type, value] node at a path of keys (maps) and numbers (arrays)
    for k in path:
        while v[0] == OBJ: v = v[1]
        v = v[1][k] if v[0] == ARR else next(w for q, w in v[1] if q[1] == k)
    while v[0] == OBJ: v = v[1]
    return v
def show(v, d=0, name='', out=None, depth=9, width=150):
    out = [] if out is None else out; pre = '  ' * d + name
    while v[0] == OBJ: v = v[1]; pre += '*'
    if v[0] == MAP and d < depth:
        out.append(pre + ' {%d}' % len(v[1])); [show(w, d + 1, str(k[1]), out, depth, width) for k, w in v[1]]
    elif v[0] == ARR:
        s = [repr(show(x, 0, '', [], 0)) for x in v[1]]; runs = []
        if all(x[0] in NUM for x in v[1]): out.append(pre + ' [%d] ' % len(v[1]) + str([x[1] for x in v[1]])[:width])
        else:
            i = 0
            while i < len(v[1]):
                j = i
                while j + 1 < len(v[1]) and v[1][j + 1] == v[1][i]: j += 1
                show(v[1][i], d + 1, '[%d%s]' % (i, '-%d same' % j if j > i else ''), out, depth, width); i = j + 1
            out.insert(len(out), pre + ' ^[%d]' % len(v[1]))
    elif v[0] == DATA: z = v[1].rstrip(b'\0'); out.append(pre + ' <%d bytes> ' % len(v[1]) + (z.decode() if z and all(32 <= c < 127 for c in z) else z[:16].hex()))
    else: out.append(pre + ' = ' + str(v[1] if v[0] != FLOAT else struct.unpack('>f', v[1])[0]))
    return out
