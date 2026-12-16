#!/usr/bin/env python3
"""Show NBT differences of one chunk. Usage: nbt_diff.py <a.mca> <b.mca> <x> <z>"""
import sys, zlib, struct

def chunk(path, x, z):
    data = open(path, 'rb').read(); i = (x & 31) + (z & 31) * 32
    off = struct.unpack('>I', data[i*4:i*4+4])[0]; s = (off >> 8) * 4096
    n = struct.unpack('>I', data[s:s+4])[0]; return zlib.decompress(data[s+5:s+4+n])

def parse(b):
    p = [0]
    def r(fmt):
        v = struct.unpack_from('>' + fmt, b, p[0]); p[0] += struct.calcsize('>' + fmt); return v[0]
    def s():
        n = r('H'); v = b[p[0]:p[0]+n].decode('utf8', 'replace'); p[0] += n; return v
    def val(t):
        if t == 1: return r('b')
        if t == 2: return r('h')
        if t == 3: return r('i')
        if t == 4: return r('q')
        if t == 5: return r('f')
        if t == 6: return r('d')
        if t == 7: n = r('i'); v = b[p[0]:p[0]+n]; p[0] += n; return ('B', v)
        if t == 8: return s()
        if t == 9:
            et = r('b'); n = r('i'); return [val(et) for _ in range(n)]
        if t == 10:
            d = {}
            while True:
                tt = r('b')
                if tt == 0: return d
                k = s(); d[k] = val(tt)
        if t == 11: n = r('i'); v = struct.unpack_from('>%di' % n, b, p[0]); p[0] += 4*n; return ('I', v)
        if t == 12: n = r('i'); v = struct.unpack_from('>%dq' % n, b, p[0]); p[0] += 8*n; return ('L', v)
        raise ValueError(t)
    t = r('b'); s(); return val(t)

def diff(a, b, path, out):
    if type(a) != type(b): out.append(f'{path}: {str(a)[:120]} != {str(b)[:120]}'); return
    if isinstance(a, dict):
        if list(a) != list(b) and set(a) == set(b): out.append(f'{path}: key order {list(a)} vs {list(b)}')
        for k in sorted(set(a) | set(b)):
            if k not in a or k not in b: out.append(f'{path}/{k}: only in {"a" if k in a else "b"}')
            else: diff(a[k], b[k], f'{path}/{k}', out)
    elif isinstance(a, list):
        if len(a) != len(b): out.append(f'{path}: len {len(a)} != {len(b)}')
        for i, (x, y) in enumerate(zip(a, b)): diff(x, y, f'{path}[{i}]', out)
    elif a != b: out.append(f'{path}: {str(a)[:200]} != {str(b)[:200]}')

a = parse(chunk(sys.argv[1], int(sys.argv[3]), int(sys.argv[4])))
b = parse(chunk(sys.argv[2], int(sys.argv[3]), int(sys.argv[4])))
out = []; diff(a, b, '', out)
print('\n'.join(out[:60]) if out else 'NBT equal (byte order/encoding differs)')
