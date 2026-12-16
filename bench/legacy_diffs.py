#!/usr/bin/env python3
"""Summarise block differences between two Minecraft 1.12 (Anvil) region directories.
Usage: legacy_diffs.py <a/region> <b/region> [examples]"""
import os, sys, collections
exec(open(__file__.replace('legacy_diffs.py', 'diff_summary.py')).read().split("a_dir, b_dir")[0].replace(
    "__file__.replace('diff_summary.py', 'nbt_diff.py')", "__file__.replace('legacy_diffs.py', 'nbt_diff.py')"))

def legacy_blocks(sec):
    ids = sec['Blocks'][1]; data = sec['Data'][1]
    return [(ids[i], (data[i >> 1] >> ((i & 1) * 4)) & 15) for i in range(4096)]

a_dir, b_dir = sys.argv[1], sys.argv[2]; limit = int(sys.argv[3]) if len(sys.argv) > 3 else 3
pairs = collections.Counter(); examples = collections.defaultdict(list); other = collections.Counter()
for name in sorted(os.listdir(a_dir)):
    rx, rz = map(int, name.split('.')[1:3])
    ca, cb = chunks(os.path.join(a_dir, name)), chunks(os.path.join(b_dir, name))
    for i in sorted(set(ca) | set(cb)):
        if ca.get(i) == cb.get(i): continue
        if i not in ca or i not in cb: other['missing chunk'] += 1; continue
        A, B = parse(ca[i])['Level'], parse(cb[i])['Level']
        cx, cz = rx * 32 + (i & 31), rz * 32 + (i >> 5)
        sa = {s['Y']: s for s in A['Sections']}; sb = {s['Y']: s for s in B['Sections']}
        for y in sorted(set(sa) | set(sb)):
            ba = legacy_blocks(sa[y]) if y in sa else [(0, 0)] * 4096
            bb = legacy_blocks(sb[y]) if y in sb else [(0, 0)] * 4096
            for k in range(4096):
                if ba[k] != bb[k]:
                    key = (ba[k], bb[k]); pairs[key] += 1
                    if len(examples[key]) < limit: examples[key].append((cx * 16 + (k & 15), y * 16 + (k >> 8), cz * 16 + ((k >> 4) & 15)))
            for tag in ('SkyLight', 'BlockLight'):
                if sa.get(y, {}).get(tag) != sb.get(y, {}).get(tag): other[tag] += 1
        for key in set(A) | set(B):
            if key != 'Sections' and A.get(key) != B.get(key): other[key] += 1
for key, n in pairs.most_common(30): print(f'  {n:7d}  {key[0]} -> {key[1]}  e.g. {examples[key]}')
print('other:', dict(other))
