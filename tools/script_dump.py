# python tools/script_dump.py <pid> [all] : calls recorded by the debug command 'script on', with method names
import sys, re; sys.path.insert(0, 'tools'); import gt5
def names():
    n = {}
    for l in open('ghidra_export/strrefs.txt', encoding='latin1'):
        p = l.split('"', 1)
        if len(p) == 2:
            m = re.match(r'(?:void|bool|int)? ?m_(\w+)\(HObject&, const HObject&, int', p[1])
            if m: n.setdefault(p[0].split()[0], m[1])
    return n
def calls(pid=None):   # [(flip, thread, function, self object, method, self as text, [(object, text)...])]
    N = names(); R = []
    for l in gt5.cmd('script dump', pid).splitlines():
        p = l.split('\t'); f = p[0].split(' ', 5) + [''] * 2; R.append((int(f[0], 16), f[1][-2:], f[2], f[3], f[4] if f[4] not in ('', '-') else N.get(f[2], f[2]), f[5], [tuple(x.split('=', 1)) for x in p[1:]]))
    return R
if __name__ == '__main__':
    last = None
    for f, t, fn, self, name, cls, a in calls(int(sys.argv[1]) if len(sys.argv) > 1 else None):
        k = (fn, a)
        if k != last: print(f, t, fn, self, '%s.%s(%s)' % (cls.strip('()')[:30], name, ', '.join(x[1] for x in a)))
        last = k
