"""Map the PAL recompiler seeds (seeds_main.txt) to another release through region_map's JSON.

usage: region_seeds.py <map.json> <pal function map> <pal seeds> <out seeds> [<pal exe> <other exe>]
"""
import bisect
import json
import sys

# PS-X EXEs: 2048-byte header, loaded at 0x80010000
pal_exe = open(sys.argv[5], 'rb').read() if len(sys.argv) > 6 else None
other_exe = open(sys.argv[6], 'rb').read() if len(sys.argv) > 6 else None


def word(d, addr):
    o = 2048 + addr - 0x80010000
    return int.from_bytes(d[o:o + 4], 'little') if 0 <= o <= len(d) - 4 else None


def shape(w):   # j/jal: the opcode only; anything else: opcode and register fields, not the immediate
    if w is None:
        return None
    return w >> 26 if (w >> 26) in (2, 3) else w >> 16


m = json.load(open(sys.argv[1]))
fmap = {int(k, 16): int(v, 16) for k, v in m['functions'].items()}
sizes = sorted((int(l.split()[0], 16), int(l.split()[1]) * 4) for l in open(sys.argv[2]) if l.strip())
starts = [a for a, n in sizes]
mapped = sorted(fmap)
out, miss, near = [], [], []
for line in open(sys.argv[3]):
    t = line.split('#')[0].strip()
    if not t:
        continue
    a = int(t, 16)
    i = bisect.bisect_right(starts, a) - 1
    f, n = sizes[i]
    if f in fmap and a < f + n:
        out.append('%08x' % (fmap[f] + a - f))
        continue
    # A seed can be its own small function that region_map didn't match (a second entry the overlays call).
    # Place it at the same distance from the mapped function before it, if the instructions there have the
    # same shape in both executables (opcode and registers; call targets and immediates differ by region).
    j = bisect.bisect_right(mapped, a) - 1
    if j >= 0 and pal_exe and other_exe:
        lo = mapped[j]
        b = fmap[lo] + a - lo
        if all(shape(word(pal_exe, a + 4 * k)) == shape(word(other_exe, b + 4 * k)) for k in range(min(n // 4, 8) or 8)):
            out.append('%08x' % b)
            near.append('%s -> %08x' % (t, b))
            continue
    miss.append(t)
open(sys.argv[4], 'w').write(chr(10).join(out) + chr(10))
print('seeds mapped %d, of them through a neighbour: %s; not mapped: %s'
      % (len(out), ' '.join(near) or 'none', ' '.join(miss) or 'none'))
