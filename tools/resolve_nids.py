"""Resolve PS3 import NIDs: NID = little-endian u32 of SHA1(name + fixed suffix)[:4]."""
import hashlib, struct, collections, sys

SUFFIX = bytes.fromhex('6759659904250490566427499489741A')

def nid(name):
    return '%08X' % struct.unpack('<I', hashlib.sha1(name.encode() + SUFFIX).digest()[:4])[0]

names_file, fnids_file, out_file = sys.argv[1:4]
table = {nid(n): n for n in open(names_file).read().split()}
per_lib = collections.defaultdict(lambda: [0, 0])
with open(out_file, 'w') as out:
    for line in open(fnids_file):
        lib, n = line.split()
        name = table.get(n)
        out.write(f'{lib} {n} {name or "?"}\n')
        per_lib[lib][1] += 1
        per_lib[lib][0] += bool(name)
ok = sum(v[0] for v in per_lib.values()); tot = sum(v[1] for v in per_lib.values())
print(f'resolved {ok}/{tot}')
for lib in sorted(per_lib):
    print(f'  {lib:22} {per_lib[lib][0]:3}/{per_lib[lib][1]:3}')
