#!/usr/bin/env python3
"""Compare two Minecraft region directories chunk by chunk. Usage: compare_regions.py <a/region> <b/region>"""
import os, sys, zlib, struct

def chunks(path):
    data = open(path, 'rb').read()
    result = {}
    for i in range(1024):
        offset = struct.unpack('>I', data[i * 4:i * 4 + 4])[0]
        if not offset:
            continue
        start = (offset >> 8) * 4096
        length = struct.unpack('>I', data[start:start + 4])[0]
        kind = data[start + 4]
        payload = data[start + 5:start + 4 + length]
        result[i] = zlib.decompress(payload) if kind == 2 else payload
    return result

a, b = sys.argv[1], sys.argv[2]
names = sorted(set(os.listdir(a)) | set(os.listdir(b)))
total = differing = 0
for name in names:
    pa, pb = os.path.join(a, name), os.path.join(b, name)
    if not (os.path.exists(pa) and os.path.exists(pb)):
        print('missing', name); differing += 1; continue
    ca, cb = chunks(pa), chunks(pb)
    for index in sorted(set(ca) | set(cb)):
        total += 1
        if ca.get(index) != cb.get(index):
            differing += 1
            if differing <= 40:
                print(name, 'chunk', index % 32, index // 32, len(ca.get(index, b'')), len(cb.get(index, b'')))
    if open(pa, 'rb').read() != open(pb, 'rb').read() and all(ca.get(i) == cb.get(i) for i in set(ca) | set(cb)):
        print(name, 'same chunks, different file bytes')
print(f'{differing} of {total} chunks differ')
sys.exit(1 if differing else 0)
