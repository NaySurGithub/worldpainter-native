#!/usr/bin/env python3
"""List differing blocks sorted by height, row, column. Usage: block_diffs.py <a/region> <b/region> [filter] [count]"""
import sys, os
src = open(__file__.replace('block_diffs.py', 'diff_summary.py')).read().split('a_dir, b_dir')[0].replace("__file__.replace('diff_summary.py', 'nbt_diff.py')", "__file__.replace('block_diffs.py', 'nbt_diff.py')")
exec(src)
a_dir, b_dir = sys.argv[1], sys.argv[2]
filt = sys.argv[3] if len(sys.argv) > 3 else ''
res = []
for name in sorted(os.listdir(a_dir)):
    rx, rz = map(int, name.split('.')[1:3])
    ca, cb = chunks(os.path.join(a_dir, name)), chunks(os.path.join(b_dir, name))
    for i in sorted(set(ca) & set(cb)):
        if ca[i] == cb[i]: continue
        A, B = parse(ca[i]), parse(cb[i]); cx, cz = rx*32 + (i & 31), rz*32 + (i >> 5)
        sa = {s['Y']: s for s in A['sections']}; sb = {s['Y']: s for s in B['sections']}
        for y in sorted(set(sa) | set(sb)):
            ba = blocks(sa[y]) if y in sa and 'block_states' in sa[y] else ['minecraft:air']*4096
            bb = blocks(sb[y]) if y in sb and 'block_states' in sb[y] else ['minecraft:air']*4096
            for k in range(4096):
                if ba[k] != bb[k] and (filt in ba[k] or filt in bb[k]):
                    res.append((y*16 + (k >> 8), cz*16 + ((k >> 4) & 15), cx*16 + (k & 15), ba[k][10:40], bb[k][10:40]))
res.sort()
for r in res[:int(sys.argv[4]) if len(sys.argv) > 4 else 15]: print(r)
print(len(res))
