"""Frame generation, motion blur and scaling shaders of recomp/gpu/present.inc into the RUNNING game (2 s, no build): python tools/presload.py"""
import sys, os, re; sys.path.insert(0, 'tools'); import gt5
def text(p='recomp/gpu/present.inc'):   # the C string literal PRES_SRC as plain HLSL
    s = open(p, encoding='utf-8').read(); s = s[s.index('static const char* PRES_SRC ='):]; out = []
    for l in s.splitlines()[1:]:
        t = l.strip()
        if not t.startswith('"'): continue
        m = re.match(r'"((?:[^"\\]|\\.)*)"', t); out.append(m[1].replace('\\n', '\n').replace('\\"', '"'))
        if re.match(r'\s*;', t[m.end():]): break
    return ''.join(out)
if __name__ == '__main__':
    f = os.path.abspath(os.path.join(os.environ.get('TEMP', '.'), 'pres.hlsl')); open(f, 'w', encoding='utf-8', newline='\n').write(text()); print(gt5.cmd('presload ' + f))
