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
    0x380000   left zero to 0x3FFFFF: the FPGA cores' windows (fpga/orfx: commands 0x380000, the picture
               0x3C0000; fpga/ordbg: 0x3E0000) - the game never reads data there
    14 MB:     banks 16+ (the second PSRAM, which the game never maps): the FPGA renderer's own copy of the graphics
               (fpga/orfx/model/orfx.h): sprites 0x800000 (1 MB), tiles 0x900000 (256 KB), the road 0x940000 (64 KB,
               2 bits a pixel), and from kit 15 the FM effects 0x950000 (SFX_DIR=<tools/sfx_render's folder>); the rest of banks 8-27 zero; banks 28-31 are never in the file (bank 31 is the
               EverDrive OS's save bank)

The file is padded to the full size and the header's ROM end (0x1A4) and checksum (0x18E) are set for it. The
launcher's code is not touched. OUTRUN.PAK is game data made from your own ROMs: never commit the output.
"""
import struct, sys, os, zlib

PACK_AT = 0x080000
MARK_AT = 0x07FFE0
DBG_WIN = 0x380000                      # the cores' windows start here (fpga/orfx: commands 0x380000)
GFX_SPRITES, GFX_TILES, GFX_ROAD = 0x800000, 0x900000, 0x940000
SND_BANK = 0x950000                     # kit 15: the FM effects (fpga/orfx/model/orfx_snd.h), effects 1-6 in this order
SND_CMDS = [(0x94, 'SIGNAL1'), (0x95, 'SIGNAL2'), (0x86, 'YM_CHECKPOINT'), (0x99, 'BEEP1'), (0x9B, 'BEEP2'), (0x84, 'COIN_IN')]

def sound_bank(folder):
    """the arcade's effects as tools/sfx_render made them (cmd_XX.wav, 44,100 Hz, 16-bit stereo), nothing changed but the
    silence before and after them cut and the words turned big-endian"""
    import wave, array
    bank, at = bytearray(64), 64
    for n, (cmd, name) in enumerate(SND_CMDS, 1):
        w = wave.open(os.path.join(folder, 'cmd_%02X.wav' % cmd))
        if (w.getnchannels(), w.getsampwidth(), w.getframerate()) != (2, 2, 44100): sys.exit(f'cmd_{cmd:02X}.wav: not 44,100 Hz 16-bit stereo')
        a = array.array('h', w.readframes(w.getnframes()))
        if sys.byteorder == 'big': a.byteswap()
        loud = [i // 2 for i, v in enumerate(a) if abs(v) > 16]
        if not loud: sys.exit(f'cmd_{cmd:02X}.wav: silent')
        a = a[loud[0] * 2:(loud[-1] + 1) * 2]
        frames = len(a) // 2
        struct.pack_into('>II', bank, 8 * n, SND_BANK - 0x800000 + at, frames)
        if sys.byteorder == 'little': a.byteswap()
        bank += a.tobytes(); at = len(bank)
        print(f'    effect {n} {name:14} {frames / 44100:5.2f} s')
    return bytes(bank)

def main():
    if len(sys.argv) not in (4, 5, 7, 8):
        sys.exit(__doc__)
    launcher, pack, out = sys.argv[1:4]
    mb = int(sys.argv[4]) if len(sys.argv) >= 5 else 14
    # V29 (the BootCamp's PACKED-1, ledger section 35): the game's program in the file too - the prepped GAME.32X
    # at bank <bank> (window 0 after the launcher's hand-over; EDCD_W0=<bank>), "EDPK" at 0x1E0 and at the bank's end
    game, bank = (sys.argv[5], int(sys.argv[6], 0)) if len(sys.argv) >= 7 else (None, 0)
    if mb not in (4, 14): sys.exit('size: 4 or 14 (MB)')
    rom = bytearray(open(launcher, 'rb').read())
    if rom[0x100:0x108] != b'SEGA SSF': sys.exit(f'{launcher}: not an EDCD launcher (no SEGA SSF header)')
    if len(rom) > MARK_AT: sys.exit(f'{launcher}: {len(rom)} bytes, over the {MARK_AT} before the mark')
    data = open(pack, 'rb').read()
    if data[:4] != b'OUTR': sys.exit(f'{pack}: not OUTRUN.PAK (no OUTR header)')
    if PACK_AT + len(data) > DBG_WIN: sys.exit(f'{pack}: {len(data)} bytes, would reach the FPGA windows at 0x{DBG_WIN:06X}')
    size = mb << 20
    crc = zlib.crc32(data) & 0xFFFFFFFF
    rom += bytes(size - len(rom))
    rom[MARK_AT:MARK_AT + 16] = b'ORPK' + struct.pack('>III', len(data), crc, crc ^ 0xFFFFFFFF)
    if game:
        g = open(game, 'rb').read()
        if g[0x100:0x104] != b'SEGA' or g[0x3BC:0x3C0] != b'CDB2': sys.exit(f'{game}: not a prepped ROM (prep_rom.py --mode1)')
        if not 8 <= bank <= 15: sys.exit('bank: 8-15 (free of the pack, the windows and the FPGA\'s graphics)')
        if len(g) > MARK_AT: sys.exit(f'{game}: {len(g)} bytes, over one bank')
        if rom[0x1E0:0x1E4] not in (b'    ', bytes(4), b'EDPK'): sys.exit('the launcher\'s 0x1E0 is in use')
        rom[0x1E0:0x1E4] = b'EDPK'
        o = bank * 0x80000
        rom[o:o + len(g)] = g
        rom[o + MARK_AT:o + MARK_AT + 16] = rom[MARK_AT:MARK_AT + 16]      # the pack's mark: where window 0 shows it
        rom[o + 0x7FFF0:o + 0x7FFF8] = b'EDPK' + struct.pack('>I', len(g))
        if len(sys.argv) == 8:              # V35: the boot picture (IMAGE.RAW) in the program's bank, for the game
            img = open(sys.argv[7], 'rb').read()
            if len(img) != 320 * 224 + 512: sys.exit(f'{sys.argv[7]}: not an IMAGE.RAW ({len(img)} bytes)')
            if len(g) > 0x5FFF0: sys.exit('the program reaches the picture\'s place')
            rom[o + 0x5FFF0:o + 0x5FFF8] = b'ORSP' + struct.pack('>I', len(img))
            rom[o + 0x60000:o + 0x60000 + len(img)] = img
            print(f'    0x{o + 0x60000:06X}  the boot picture  {len(img)} bytes')
        print(f'    0x{o:06X}  the game\'s program  {len(g)} bytes (bank {bank}: window 0 after the hand-over)')
    rom[PACK_AT:PACK_AT + len(data)] = data
    if mb == 14:                        # the FPGA renderer's copy (fpga/orfx): sections 4, 2 and 3 of the pack
        def sec(n):
            off, ln = struct.unpack_from('>II', data, 12 + 8 * n)
            return data[off:off + ln]
        spr, til, road = sec(4), sec(2), sec(3)
        if len(spr) != 0x100000 or len(til) != 0x40000 or len(road) < 512 * 512: sys.exit(f'{pack}: unexpected sections')
        packed = bytearray(0x10000)     # orfx_road_pack: 8 pixels a big-endian word, pixel 0 in bits 15-14
        for r in range(512):
            row = road[r * 512:(r + 1) * 512]
            for w in range(64):
                v = 0
                for i in range(8): v = (v << 2) | (row[w * 8 + i] & 3)
                packed[(r * 64 + w) * 2:(r * 64 + w) * 2 + 2] = struct.pack('>H', v)
        rom[GFX_SPRITES:GFX_SPRITES + len(spr)] = spr
        rom[GFX_TILES:GFX_TILES + len(til)] = til
        rom[GFX_ROAD:GFX_ROAD + len(packed)] = packed
        snd = os.environ.get('SFX_DIR')
        if snd:                         # kit 15's effects
            bank = sound_bank(snd)
            if SND_BANK + len(bank) > len(rom): sys.exit('the effects do not fit')
            rom[SND_BANK:SND_BANK + len(bank)] = bank
            print(f'    0x{SND_BANK:06X}  the FM effects for the FPGA  {len(bank)} bytes')
    rom[0x1A0:0x1A8] = struct.pack('>II', 0, size - 1)
    s = sum(struct.unpack('>%dH' % ((len(rom) - 0x200) // 2), bytes(rom[0x200:]))) & 0xFFFF
    rom[0x18E:0x190] = struct.pack('>H', s)
    open(out, 'wb').write(rom)
    print(f'    0x{MARK_AT:06X}  ORPK mark     length {len(data)}, CRC-32 {crc:08X}')
    print(f'    0x{PACK_AT:06X}  OUTRUN.PAK  {len(data):8} bytes (ends 0x{PACK_AT + len(data):06X})')
    if mb == 14: print(f'    0x{GFX_SPRITES:06X}  the FPGA renderer\'s graphics: sprites, tiles 0x{GFX_TILES:06X}, road 0x{GFX_ROAD:06X}')
    print(f'{os.path.basename(out)}: packed, {len(rom)} bytes ({mb} MB), checksum {s:04X}')

if __name__ == '__main__':
    main()
