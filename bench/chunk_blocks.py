#!/usr/bin/env python3
"""Print a block column from a region file. Usage: chunk_blocks.py <r.mca> <blockX> <blockZ> <y1> <y2>"""
import sys
exec(open(__file__.replace('chunk_blocks.py', 'nbt_diff.py')).read().split("a = parse")[0])
def blocks(sec):
    pal=[p['Name']+(str(p['Properties']) if 'Properties' in p else '') for p in sec['block_states']['palette']]
    data=sec['block_states'].get('data',('L',()))[1]
    if len(pal)==1: return [pal[0]]*4096
    bits=max(4,(len(pal)-1).bit_length()); per=64//bits; out=[]
    for i in range(4096):
        w=data[i//per]&((1<<64)-1); out.append(pal[(w>>((i%per)*bits))&((1<<bits)-1)])
    return out
path, bx, bz, y1, y2 = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
d = parse(chunk(path, bx >> 4, bz >> 4)); secs = {s['Y']: blocks(s) for s in d['sections']}
for y in range(y2, y1 - 1, -1):
    s = secs.get(y >> 4); print(y, s[((y & 15) << 8) | ((bz & 15) << 4) | (bx & 15)] if s else 'air(no section)')
