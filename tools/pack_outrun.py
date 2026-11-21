#!/usr/bin/env python3
"""pack_outrun.py - OutRun Revision B arcade ROMs -> OUTRUN.PAK for the CD32X port.

    python3 tools/pack_outrun.py <folder with the ROM files> OUTRUN.PAK

Does on the PC what Cannonball does at start-up (roms.cpp + the hwvideo init code), so the
32X can read the results straight from the RAM cart:
  - program ROMs interleaved as in roms.cpp (rom0, rom1)
  - tiles converted to hwtiles' 4-bit format          (hwtiles::init)
  - road graphics decoded to hwroad's byte map         (HWRoad::decode_road)
  - sprites converted to hwsprites' 32-bit words       (hwsprites::init)
  - the sound program and the PCM samples, as loaded by roms.cpp
  - (version 2) the road rows as runs of equal pixels, for the 32X's road drawing
Multi-byte values are stored big-endian (the SH2's order).  Every ROM's CRC is checked.

File: 'OUTR', version 1, section count, then (offset, length) per section, big-endian;
sections 16-byte aligned, in port/include/cb_core.hpp's order.
Based on Cannonball, Copyright Chris White (see cannonball/docs/license.txt)."""
import os, struct, sys, zlib

def die(m): sys.exit("*** " + m)

def rom(folder, name, crc):
    p = os.path.join(folder, name)
    if not os.path.exists(p): die("missing ROM: %s" % p)
    d = open(p, 'rb').read()
    if zlib.crc32(d) & 0xffffffff != crc:
        die("%s: wrong CRC (%08x, expected %08x) - not OutRun Revision B?" % (name, zlib.crc32(d) & 0xffffffff, crc))
    return d

def load(folder, size, files, interleave):
    """RomLoader::load_rom: rom[i * interleave + offset] = file[i]"""
    out = bytearray(size)
    for name, offset, length, crc in files:
        d = rom(folder, name, crc)[:length]
        for i in range(len(d)):
            out[i * interleave + offset] = d[i]
    return out

def main():
    if len(sys.argv) != 3: sys.exit(__doc__)
    src, dst = sys.argv[1:]

    rom0 = load(src, 0x40000, [("epr-10380b.133", 0x00000, 0x10000, 0x1f6cadad),
                               ("epr-10382b.118", 0x00001, 0x10000, 0xc4c3fa1a),
                               ("epr-10381b.132", 0x20000, 0x10000, 0xbe8c412b),
                               ("epr-10383b.117", 0x20001, 0x10000, 0x10a2014a)], 2)
    rom1 = load(src, 0x40000, [("epr-10327a.76", 0x00000, 0x10000, 0xe28a5baf),
                               ("epr-10329a.58", 0x00001, 0x10000, 0xda131c81),
                               ("epr-10328a.75", 0x20000, 0x10000, 0xd5ec5e5d),
                               ("epr-10330a.57", 0x20001, 0x10000, 0xba9ec82a)], 2)
    tiles = load(src, 0x30000, [("opr-10268.99",  0x00000, 0x08000, 0x95344b04),
                                ("opr-10232.102", 0x08000, 0x08000, 0x776ba1eb),
                                ("opr-10267.100", 0x10000, 0x08000, 0xa85bb823),
                                ("opr-10231.103", 0x18000, 0x08000, 0x8908bcbf),
                                ("opr-10266.101", 0x20000, 0x08000, 0x9f6f1a74),
                                ("opr-10230.104", 0x28000, 0x08000, 0x686f5e50)], 1)
    road = load(src, 0x10000, [("opr-10185.11", 0x00000, 0x08000, 0x22794426),
                               ("opr-10186.47", 0x08000, 0x08000, 0x22794426)], 1)
    sprites = load(src, 0x100000, [("mpr-10371.9",  0x000000, 0x20000, 0x7cc86208),
                                   ("mpr-10373.10", 0x000001, 0x20000, 0xb0d26ac9),
                                   ("mpr-10375.11", 0x000002, 0x20000, 0x59b60bd7),
                                   ("mpr-10377.12", 0x000003, 0x20000, 0x17a1b04a),
                                   ("mpr-10372.13", 0x080000, 0x20000, 0xb557078c),
                                   ("mpr-10374.14", 0x080001, 0x20000, 0x8051e517),
                                   ("mpr-10376.15", 0x080002, 0x20000, 0xf3b8f318),
                                   ("mpr-10378.16", 0x080003, 0x20000, 0xa1062984)], 4)
    z80 = load(src, 0x10000, [("epr-10187.88", 0x0000, 0x08000, 0xa10abaa9)], 1)
    pcm = load(src, 0x60000, [("opr-10193.66", 0x00000, 0x08000, 0xbcd10dde),
                              ("opr-10192.67", 0x10000, 0x08000, 0x770f1270),
                              ("opr-10191.68", 0x20000, 0x08000, 0x20a284ab),
                              ("opr-10190.69", 0x30000, 0x08000, 0x7cab70e2),
                              ("opr-10189.70", 0x40000, 0x08000, 0x01366b54),
                              ("opr-10188.71", 0x50000, 0x08000, 0xbad30ad9)], 1)

    # hwtiles::init - 3 bitplanes -> 8 pixels x 4 bits per 32-bit word
    tconv = bytearray(0x10000 * 4)
    for i in range(0x10000):
        p0, p1, p2 = tiles[i], tiles[i + 0x10000], tiles[i + 0x20000]
        val = 0
        for ii in range(8):
            bit = 7 - ii
            pix = ((p0 >> bit) & 1) | (((p1 >> bit) << 1) & 2) | (((p2 >> bit) << 2) & 4)
            val = (val << 4) | pix
        struct.pack_into('>I', tconv, i * 4, val)

    # HWRoad::decode_road - two 512 x 256 x 2bpp roads -> one byte per pixel, + a dummy road
    rom_size = 0x8000
    roads = bytearray(0x40200)
    for y in range(256 * 2):
        s = ((y & 0xff) * 0x40 + (y >> 8) * 0x8000) % rom_size
        dsti = y * 512
        for x in range(512):
            v = ((road[s + (x // 8)] >> (~x & 7)) & 1) | (((road[s + (x // 8 + 0x4000)] >> (~x & 7)) & 1) << 1)
            if 256 - 8 <= x < 256 and v == 3:
                v |= 4
            roads[dsti + x] = v
    for i in range(512):
        roads[256 * 2 * 512 + i] = 3

    # hwsprites::init - sprites[i] = (d0 << 24) | (d1 << 16) | (d2 << 8) | d3, d3 = first byte
    sconv = bytearray(len(sprites))
    for i in range(0, len(sprites), 4):
        d3, d2, d1, d0 = sprites[i], sprites[i + 1], sprites[i + 2], sprites[i + 3]
        sconv[i:i + 4] = bytes((d0, d1, d2, d3))        # that value, stored big-endian

    # M3b: the road rows as runs of equal pixels (at most 15 per 512-pixel row), so the 32X
    # fills runs instead of reading every pixel from the cart.  16 words per row:
    # (start x << 3) | value, sorted, unused entries 0xFFFF.
    nrows = len(roads) // 512
    runs = bytearray(nrows * 32)
    for r in range(nrows):
        row = roads[r * 512:(r + 1) * 512]
        ent = []
        for x in range(512):
            if x == 0 or row[x] != row[x - 1]:
                ent.append((x << 3) | row[x])
        if len(ent) > 16: die("road row %d has %d runs (16 max)" % (r, len(ent)))
        ent += [0xFFFF] * (16 - len(ent))
        struct.pack_into('>16H', runs, r * 32, *ent)

    sections = [rom0, rom1, tconv, roads, sconv, z80, pcm, runs]
    # (version 3, optional) the Japanese program ROMs (Cannonball's roms.cpp load_japanese_roms): the Japanese
    # course. Only when all eight are in the folder; the options window's COURSE offers JAPANESE then.
    jfiles0 = [("epr-10380.133", 0x00000, 0x10000, 0xe339e87a), ("epr-10382.118", 0x00001, 0x10000, 0x65248dd5),
               ("epr-10381.132", 0x20000, 0x10000, 0xbe8c412b), ("epr-10383.117", 0x20001, 0x10000, 0xdcc586e7)]
    jfiles1 = [("epr-10327.76", 0x00000, 0x10000, 0xda99d855), ("epr-10329.58", 0x00001, 0x10000, 0xfe0fa5e2),
               ("epr-10328.75", 0x20000, 0x10000, 0x3c0e9a7f), ("epr-10330.57", 0x20001, 0x10000, 0x59786e99)]
    # epr-10381.132 is the same chip as Revision B's epr-10381b.132 (both CRC be8c412b): either name will do
    if not os.path.exists(os.path.join(src, "epr-10381.132")) and os.path.exists(os.path.join(src, "epr-10381b.132")):
        jfiles0[2] = ("epr-10381b.132",) + jfiles0[2][1:]
    if all(os.path.exists(os.path.join(src, f[0])) for f in jfiles0 + jfiles1):
        sections += [load(src, 0x40000, jfiles0, 2), load(src, 0x40000, jfiles1, 2)]
        print("Japanese program ROMs: in the pack (the Japanese course)")
    else:
        print("Japanese program ROMs: not in the folder (no Japanese course; optional)")
    head = 12 + 8 * len(sections)
    out = bytearray(head)
    struct.pack_into('>4sII', out, 0, b'OUTR', 3 if len(sections) > 8 else 2, len(sections))
    for n, s in enumerate(sections):
        while len(out) % 16: out.append(0)
        struct.pack_into('>II', out, 12 + n * 8, len(out), len(s))
        out += s
    open(dst, 'wb').write(out)
    print("==> %s: %d bytes (%.2f MB)" % (dst, len(out), len(out) / 1048576.0))

if __name__ == '__main__':
    main()
