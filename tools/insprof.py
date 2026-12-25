# What kind of machine instructions a game thread spends its time on: ADDR=a.pkl python tools/livelab.py -p gt-main k3=0 ; python tools/insprof.py a.pkl exe [thread]
import sys, re, pickle, bisect, subprocess, collections, os; from concurrent.futures import ThreadPoolExecutor
d = pickle.load(open(sys.argv[1], 'rb')); exe = sys.argv[2]; th = sys.argv[3] if len(sys.argv) > 3 else 'gt-main'; S = d[th]; tot = d['total'][th]; B = 0x140000000
fs = sorted({int(m[1], 16) - B for l in open(os.path.splitext(exe)[0] + '.map', errors='replace') if (m := re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+\S+\s+([0-9a-f]{16})\s', l))})
R = collections.defaultdict(list)
for a in S: i = bisect.bisect_right(fs, a) - 1; R[(fs[i], fs[i + 1] if i + 1 < len(fs) else fs[i] + 4096)].append(a)
R = sorted(R.items(), key=lambda x: -sum(S[a] for a in x[1]))[:700]
def dis(r):
    o = subprocess.run([r'C:\Program Files\LLVM\bin\llvm-objdump.exe', '-d', '--no-show-raw-insn', '--no-print-imm-hex', '--start-address=%d' % (r[0] + B), '--stop-address=%d' % (r[1] + B), exe], capture_output=True, text=True).stdout
    return [(int(m[1], 16) - B, m[2].strip()) for l in o.splitlines() if (m := re.match(r'\s*([0-9a-f]+):\s+(.*)', l))]
K = collections.Counter(); T = collections.Counter(); seen = 0; W = collections.Counter()
with ThreadPoolExecutor(10) as ex:
    for (r, A), I in zip(R, ex.map(dis, [r for r, _ in R])):
        ad = [i[0] for i in I]
        for a in A:
            i = bisect.bisect_right(ad, a) - 1
            if i < 0: continue
            c = S[a]; seen += c; t = I[i][1]; p = I[i - 1][1] if i else ''; q = p + ' ' + t   # a stopped thread stands behind the slow instruction
            k = 'locked / fence' if re.search(r'\block\b|xchg|mfence|cmpxchg', q) else 'div / sqrt' if re.search(r'div|sqrt', q) else 'pause' if 'pause' in q else None
            if not k:
                mem = re.search(r'\((%r\w+)', t); mv = t.split()[0]; ctxr = mem and re.search(r'\(%(rcx|rsi|rdi|rbx|r14|r15|rbp|r12|r13)\)', t) and re.search(r'(^|[ ,])\d*\(%\w+\)', t)
                store = mem and t.rstrip().endswith(')') and not mv.startswith(('cmp', 'test', 'call', 'jmp', 'lea'))
                k = 'call / ret' if mv.startswith(('call', 'ret')) else 'jump' if mv.startswith('j') else ('registers in memory: ' if ctxr else 'guest or other memory: ') + ('store' if store else 'load') if mem and not mv.startswith('lea') else 'work'
            K[k] += c; W[mv] += c
print('%d samples, %d in the exe looked at' % (tot, seen)); [print('  %5.1f%% %s' % (100 * c / seen, k)) for k, c in K.most_common()]; print('  '.join('%s %.1f%%' % (m, 100 * c / seen) for m, c in W.most_common(16)))
