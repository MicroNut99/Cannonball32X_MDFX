#!/usr/bin/env python3
"""or_sdpack.py - the PACKED EverDrive launcher: EDCD_<NAME>.32X with OUTRUN.PAK inside (EDCD-1).

    python3 tools/or_sdpack.py <EDCD.32X from the BootCamp's build> OUTRUN.PAK <out.32X> [4 | 14]

The Mega EverDrive PRO loads the whole .32X from its SD card into its memory every time it is started, so what
this file holds is in the cart before the disc is read (Jumping Flash CD32X's tools/jf_sdpack.py, the same way):

    0x000000   the launcher (EDCD.32X as the BootCamp's edboot/ built it; the CD loader later copies the game's
               program, GAME.32X, over it from the disc)
    0x07FFE0   the mark the game checks (port/32x/main_32x.cpp, CB_EDCD): "ORPK", the pack's length, its
               CRC-32 and ~CRC-32 (big-endian)
    0x080000   OUTRUN.PAK (as tools/pack_outrun.py made it), where the game reads it (cart slot 4)
    0x3E0000   left zero: the debug core's window (fpga/ordbg; the game never reads data there)
    14 MB:     banks 8-27 (pages 2-6) left zero for later use; banks 28-31 are never in the file (bank 31 is the
               EverDrive OS's save bank)

The file is padded to the full size and the header's ROM end (0x1A4) and checksum (0x18E) are set for it. The
launcher's code is not touched. OUTRUN.PAK is game data made from your own ROMs: never commit the output.
"""
import struct, sys, os, zlib

PACK_AT = 0x080000
MARK_AT = 0x07FFE0
DBG_WIN = 0x3E0000

def main():
    if len(sys.argv) not in (4, 5):
        sys.exit(__doc__)
    launcher, pack, out = sys.argv[1:4]
    mb = int(sys.argv[4]) if len(sys.argv) == 5 else 14
    if mb not in (4, 14): sys.exit('size: 4 or 14 (MB)')
    rom = bytearray(open(launcher, 'rb').read())
    if rom[0x100:0x108] != b'SEGA SSF': sys.exit(f'{launcher}: not an EDCD launcher (no SEGA SSF header)')
    if len(rom) > MARK_AT: sys.exit(f'{launcher}: {len(rom)} bytes, over the {MARK_AT} before the mark')
    data = open(pack, 'rb').read()
    if data[:4] != b'OUTR': sys.exit(f'{pack}: not OUTRUN.PAK (no OUTR header)')
    if PACK_AT + len(data) > DBG_WIN: sys.exit(f'{pack}: {len(data)} bytes, would reach the debug window at 0x{DBG_WIN:06X}')
    size = mb << 20
    crc = zlib.crc32(data) & 0xFFFFFFFF
    rom += bytes(size - len(rom))
    rom[MARK_AT:MARK_AT + 16] = b'ORPK' + struct.pack('>III', len(data), crc, crc ^ 0xFFFFFFFF)
    rom[PACK_AT:PACK_AT + len(data)] = data
    rom[0x1A0:0x1A8] = struct.pack('>II', 0, size - 1)
    s = sum(struct.unpack('>%dH' % ((len(rom) - 0x200) // 2), bytes(rom[0x200:]))) & 0xFFFF
    rom[0x18E:0x190] = struct.pack('>H', s)
    open(out, 'wb').write(rom)
    print(f'    0x{MARK_AT:06X}  ORPK mark     length {len(data)}, CRC-32 {crc:08X}')
    print(f'    0x{PACK_AT:06X}  OUTRUN.PAK  {len(data):8} bytes (ends 0x{PACK_AT + len(data):06X})')
    print(f'{os.path.basename(out)}: packed, {len(rom)} bytes ({mb} MB), checksum {s:04X}')

if __name__ == '__main__':
    main()
