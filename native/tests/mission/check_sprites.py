#!/usr/bin/env python3
"""Every actor image sprite of a mission pack equals its frame in the indexed DATA.R16 that
OpenRA loads (d2ksupport), through the palette index map -- i.e. the read-back from OpenRA's sprite
sheets is exact.

  check_sprites.py MISSION.pack PALETTE.map SUPPORT_DATA.R16

The pack does not record frame numbers, so each image sprite must equal SOME frame of the file
with the same size (and the file is checked to contain it); exit 1 on the first that does not.
"""
import struct
import sys


def frames(path):
    d = open(path, 'rb').read()
    p, out = 0, []
    while p < len(d):
        while p < len(d) and d[p] == 0:
            p += 1
        if p >= len(d):
            break
        t = d[p]
        p += 1
        w, h = struct.unpack_from('<ii', d, p)
        p += 16
        ph = struct.unpack_from('<i', d, p + 4)[0]
        p += 8
        bpp = d[p]
        p += 4
        out.append((w, h, d[p:p + w * h * (bpp // 8)]))
        p += w * h * (bpp // 8)
        if t == 1 and ph != 0:
            p += 8 + 512
    return out


def entries(path):
    d = open(path, 'rb').read()
    n = struct.unpack_from('>I', d, 8)[0]
    p, e = 12, {}
    for _ in range(n):
        ln = struct.unpack_from('>I', d, p)[0]
        p += 4
        name = d[p:p + ln].decode()
        p += ln
        _, o, size = struct.unpack_from('>4sQQ', d, p)
        p += 20
        e[name] = d[o:o + size]
    return e


def main():
    e = entries(sys.argv[1])
    index_map = open(sys.argv[2], 'rb').read()
    by_size = {}
    for w, h, px in frames(sys.argv[3]):
        if len(px) == w * h:
            by_size.setdefault((w, h), set()).add(bytes(index_map[b] for b in px))
    checked = 0
    for name, img in e.items():
        if not name.startswith('img.'):
            continue
        facings = struct.unpack_from('>H', img, 0)[0]
        for k in range(facings):
            s = e['s%d' % struct.unpack_from('>H', img, 2 + 2 * k)[0]]
            w, h = struct.unpack_from('>HH', s, 0)
            if s[8:] not in by_size.get((w, h), ()):
                print(f'{name} facing {k}: sprite {w}x{h} matches no frame of the source file')
                return 1
            checked += 1
    print(f'check_sprites: {checked} image sprites equal their source frames')
    return 0 if checked else 1


sys.exit(main())
