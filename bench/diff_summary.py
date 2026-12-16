#!/usr/bin/env python3
"""Summarise block, light and other NBT differences between two region directories.
Usage: diff_summary.py <a/region> <b/region> [max_examples]"""
import os, sys, collections
exec(open(__file__.replace('diff_summary.py', 'nbt_diff.py')).read().split("a = parse")[0])
import zlib, struct

def chunks(path):
    data = open(path, 'rb').read(); result = {}
    for i in range(1024):
        off = struct.unpack('>I', data[i*4:i*4+4])[0]
        if not off: continue
        s = (off >> 8) * 4096; n = struct.unpack('>I', data[s:s+4])[0]
        result[i] = zlib.decompress(data[s+5:s+4+n])
    return result

def blocks(sec):
    bs = sec.get('block_states')
    if not bs: return None
    pal = [p['Name'] + (str(sorted(p['Properties'].items())) if 'Properties' in p else '') for p in bs['palette']]
    if len(pal) == 1: return [pal[0]] * 4096
    data = bs['data'][1]; bits = max(4, (len(pal) - 1).bit_length()); per = 64 // bits; out = []
    for i in range(4096):
        w = data[i // per] & ((1 << 64) - 1); out.append(pal[(w >> ((i % per) * bits)) & ((1 << bits) - 1)])
    return out

def nibbles(arr):
    if arr is None: return None
    b = arr[1]; return [(b[i >> 1] >> ((i & 1) * 4)) & 15 for i in range(4096)]

a_dir, b_dir = sys.argv[1], sys.argv[2]; limit = int(sys.argv[3]) if len(sys.argv) > 3 else 3
pairs = collections.Counter(); examples = collections.defaultdict(list); light = collections.Counter(); other = collections.Counter()
for name in sorted(os.listdir(a_dir)):
    if not os.path.exists(os.path.join(b_dir, name)): continue
    rx, rz = map(int, name.split('.')[1:3])
    ca, cb = chunks(os.path.join(a_dir, name)), chunks(os.path.join(b_dir, name))
    for i in sorted(set(ca) | set(cb)):
        if ca.get(i) == cb.get(i): continue
        if i not in ca or i not in cb: other['missing chunk'] += 1; continue
        A, B = parse(ca[i]), parse(cb[i])
        cx, cz = rx * 32 + (i & 31), rz * 32 + (i >> 5)
        sa = {s['Y']: s for s in A.get('sections', [])}; sb = {s['Y']: s for s in B.get('sections', [])}
        for y in sorted(set(sa) | set(sb)):
            x, z = sa.get(y, {}), sb.get(y, {})
            ba, bb = blocks(x) if x else None, blocks(z) if z else None
            if ba is None: ba = ['minecraft:air'] * 4096
            if bb is None: bb = ['minecraft:air'] * 4096
            for k in range(4096):
                if ba[k] != bb[k]:
                    key = (ba[k], bb[k]); pairs[key] += 1
                    if len(examples[key]) < limit:
                        examples[key].append((cx * 16 + (k & 15), y * 16 + (k >> 8), cz * 16 + ((k >> 4) & 15)))
            for tag in ('SkyLight', 'BlockLight'):
                la, lb = nibbles(x.get(tag)), nibbles(z.get(tag))
                if la != lb:
                    if la is None or lb is None: light[tag + ' presence'] += 1
                    else: light[tag + ' values'] += sum(1 for k in range(4096) if la[k] != lb[k])
        for key in set(A) | set(B):
            if key in ('sections',): continue
            if A.get(key) != B.get(key): other[key] += 1
        if list(A) != list(B): other['key order'] += 1
print('block differences (a -> b):')
for key, n in pairs.most_common(40): print(f'  {n:7d}  {key[0]}  ->  {key[1]}  e.g. {examples[key]}')
print('light:', dict(light)); print('other:', dict(other))
