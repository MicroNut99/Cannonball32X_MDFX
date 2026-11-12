#!/usr/bin/env python3
"""or_dump.py <or_*.bin> - what OutRun CD32X's debug core recorded, read over USB (or_usb.bat; edlink memrd
--addr 0x1830000 --len 0x1000). The layout is fpga/ordbg/rtl/ordbg_core.sv's (the same as the window at cart
0x3E0000 the game reads): registers at 0x000, the post ring at 0x400, the trail at 0x800, 16-bit words high
byte first. Prints every register, the values the game set, the posts oldest first, and the trail newest first.
"""
import struct, sys

VALUES = ['FPS', 'LOGIC 0.1ms', 'DRAW 0.1ms', 'PR', 'BG', 'TL', 'RD', 'SP', 'TX', 'CP', 'WAIT', 'BANDS',
          'FLAGS', 'COLOURS', 'PAD', 'STATE']
# with the FPGA renderer (FLAGS bit 2): PR = the stream's time, BG = the wait for the core, TL = the wait for the
# slave's copy (0.1 ms), RD = the words sent a frame
VALUES_FX = ['FPS', 'LOGIC 0.1ms', 'FRAME 0.1ms', 'SEND 0.1ms', 'WAIT FPGA 0.1ms', 'WAIT COPY 0.1ms', 'WORDS',
             'READ TWICE', 'UNITS WRONG', 'CORE 20us', 'UNITS AGAIN', 'NOT DRAWN + 256 x PICTURES READ WRONG', 'FLAGS',
             'PICTURE WORDS', 'PAD', 'STATE + 256 x READS MADE AGAIN']
CODES = {0x4B00: 'main() reached', 0x4B01: 'constructors done, the pack next', 0x4B02: 'the pack in the cart',
         0x4B03: 'engine initialised', 0x4B10: 'the game loop running', 0x4B21: 'the pack from the SD card, CRC right',
         0x4B2A: 'no ORPK mark: not a packed launcher (the pack from the CD)', 0x4B2B: 'the mark is bad',
         0x4B2C: 'no OUTR header at 0x080000', 0x4B2D: "the SD card's copy has a bad CRC (the pack from the CD)",
         0x4BE1: 'OUTRUN.PAK not on the disc', 0x4BE2: 'a bad chunk', 0x4BE3: 'the pack header is wrong',
         0x4BE4: 'the Sub-CPU did not answer', 0x4B30: 'no effects loaded (SFX01.BIN)',
         0x4BF0: 'the renderer stopped: its status, frames, state words 8-15 follow',
         0x4B60: 'the FPGA renderer draws (fpga/orfx)', 0x4B6F: 'no renderer core: the SH2s draw',
         0x4B6E: 'the renderer stopped answering: the SH2s draw', 0x4B6D: 'the slave stopped copying',
         0x4B6C: 'a unit arrived wrong 32 times (the bus loses words): the SH2s draw',
         0x4B50: 'the options window open (START held)', 0x4B51: 'the options window closed'}
SOUNDS = {0x00: 'FM_RESET (music off)', 0x80: 'RESET', 0x81: 'MUSIC Passing Breeze', 0x82: 'MUSIC Splash Wave',
          0x84: 'COIN_IN', 0x85: 'MUSIC Magical Sound Shower', 0x86: 'YM_CHECKPOINT', 0x8A: 'INIT_SLIP', 0x8B: 'STOP_SLIP',
          0x8D: 'INIT_CHEERS', 0x8E: 'STOP_CHEERS', 0x8F: 'CRASH1', 0x90: 'REBOUND', 0x92: 'CRASH2', 0x94: 'SIGNAL1',
          0x95: 'SIGNAL2', 0x96: 'INIT_WEIRD', 0x97: 'STOP_WEIRD', 0x99: 'BEEP1', 0x9B: 'BEEP2', 0x9C: 'INIT_CHEERS2',
          0x9D: 'VOICE_CHECKPOINT', 0x9E: 'VOICE_CONGRATS', 0x9F: 'VOICE_GETREADY', 0xA0: 'INIT_SAFETYZONE',
          0xA1: 'STOP_SAFETYZONE', 0xA4: 'PCM_WAVE', 0xA5: 'MUSIC Last Wave'}
for _n in range(1, 16): CODES[0x4B30 + _n] = '%d effects loaded (SFX01.BIN)' % _n
for _c, _s in SOUNDS.items(): CODES[0x5C00 + _c] = 'sound command: ' + _s

def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    d = open(sys.argv[1], 'rb').read()
    if len(d) < 0xC00:
        sys.exit('%s: %d bytes, want 4096 (memrd --len 0x1000)' % (sys.argv[1], len(d)))
    w = lambda o: struct.unpack('>H', d[o:o + 2])[0]
    r = lambda n: w(2 * n)
    r32 = lambda n: r(n) << 16 | r(n + 1)
    if r(0) != 0x4F52 or r(1) != 0x4442:
        print('*** no ORDB ID (%04X %04X): not the OutRun debug core, or the core is not loaded' % (r(0), r(1)))
        return
    st = r(3)
    print('ORDB version %d   status %04X: %s%s%s%s   key step %d' % (r(2), st, 'ON' if st & 1 else 'OFF (no key yet)',
          ' FROZEN' if st & 2 else '', ' STALLED' if st & 4 else '', ' framed' if st & 8 else '', st >> 8 & 3))
    ms = r32(4)
    print('uptime            %d.%03d s   since the key %d ms   resets: menu %d console %d' % (ms // 1000, ms % 1000, r(41), r(18) >> 8, r(18) & 0xFF))
    print('banks (windows 0-7) ' + ' '.join('%02X' % r(8 + i) for i in range(8)) + '   W %d   CTRL0 %04X   mapper writes %d' % (r(19) & 1, r(16), r(17)))
    print('console reads     %d   writes %d (last %06X = %04X)   reads of the window %d' % (r32(6), r32(20), (r(22) & 0xFF) << 16 | r(23), r(24), r(25)))
    print('reads per window  ' + '  '.join('%d:%d' % (i, r(48 + i)) for i in range(8)) + '   (16-bit, wrapping)')
    print('longest gap between accesses: %d clocks (%.1f us)   since the last access: %d ms' % (r32(39), r32(39) / 50.0, r(32)))
    fr = r32(26)
    ms20 = lambda u: u * 0.02
    print('frames marked     %d   last %.2f ms  min %.2f  max %.2f   since the last %d ms' % (fr, ms20(r(28)), ms20(r(29)) if r(29) != 0xFFFF else 0, ms20(r(30)), r(31)))
    print('stalls (no frame for 2 s) %d   the longest %d ms' % (r(33), r(34)))
    fx = [r(80 + i) for i in range(16)]
    print('the renderer core (fpga/orfx, registers 80-95): %s' % ('ON' if fx[15] & 0x8000 else 'off (%04X)' % fx[15]))
    if fx[15] & 0x8000:
        print('  status %04X  frames drawn %d  words taken %d (read twice %d, units wrong %d)  GO %d  SHOW %d  lines out %d'
              % (fx[0], fx[1], fx[2], fx[3], fx[4], fx[8], fx[9], fx[14]))
        print('  renderer state %d at line %d  flags %04X  queue %d  SRAM written %d read %d  PSRAM read %d  '
              'console picture reads %d  shown %d' % (fx[5] >> 8, fx[5] & 255, fx[6], fx[7], fx[11],
              fx[12], fx[13], fx[10], (fx[15] >> 14) & 1))
        mcu, wd, heal = fx[15] >> 8 & 15, fx[15] >> 4 & 15, fx[15] & 15
        print('  MCU (USB) accesses of the cart memory while the core ran: %d%s' % (mcu,
              '  << A FAULT: each takes the memory from the console and the core (DraculaX CD32X docs/177-178)'
              if mcu else ' (none: right)'))
        print('  PSRAM requests the sprite fetcher had to ask again: %d (15 = 15 or more)' % heal)
        print('  watchdog bites (the renderer 21 ms in one state): %d%s' % (wd,
              '  << the first: state %d at line %d ("SRAM read" above shows this instead)' % (fx[12] >> 8, fx[12] & 255)
              if wd else ''))
        print('  (counters are 16-bit and wrap; flags: e_st o_st sf_ph p_busy sc_busy sc_pend wq_full rendering d_busy o_busy go_req sel_pend)')
    names = VALUES_FX if r(64 + 12) & 4 else VALUES
    print('values: ' + '  '.join('%s=%d' % (names[i], r(64 + i)) for i in range(16)))
    n, pi = r(35), r(37)
    print('\nposts: %d in all, the last %04X%s; the ring, oldest first (code, frame, time):' % (n, r(36), ' (' + CODES[r(36)] + ')' if r(36) in CODES else ''))
    for k in range(min(n, 32)):
        slot = (pi - min(n, 32) + k) & 31
        o = 0x400 + 8 * slot
        code, frame, t = w(o), w(o + 2), w(o + 4) << 16 | w(o + 6)
        print('  %04X  frame %5d  %8.3f s  %s' % (code, frame, t / 1000.0, CODES.get(code, '')))
    ti = r(38)
    print('\ntrail: the last cart accesses outside the window, newest first (R/W, window, address in the EverDrive\'s 16 MB, clock):')
    prev = None
    for k in range(128):
        o = 0x800 + 8 * ((ti - 1 - k) & 127)
        w0, w1, t = w(o), w(o + 2), w(o + 4) << 16 | w(o + 6)
        if w0 == 0 and w1 == 0 and t == 0: break
        dt = '' if prev is None else '  -%d clk' % ((prev - t) & 0xFFFFFFFF)
        print('  %s w%d %06X  t=%08X%s' % ('W' if w0 & 0x8000 else 'R', w0 >> 8 & 7, (w0 & 0xFF) << 16 | w1, t, dt))
        prev = t

if __name__ == '__main__':
    main()
