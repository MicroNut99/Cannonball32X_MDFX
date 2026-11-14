#!/usr/bin/env python3
"""or_poll.py - one line from the debug core's first 0x60 bytes in the file named on the command line (edlink memrd
--addr 0x1830000 --len 0x60 --file F; edlink cannot write to stdout): the status, uptime, frames, the last picture's time, the time since the last picture, stalls, posts and
the last code, console reads. "STALL" in the line when the core saw no picture for 2 s (or_usb.sh stops on it)."""
import struct, sys
try:
    d = open(sys.argv[1], 'rb').read()
except (IndexError, OSError):
    d = b''
if len(d) < 0xC0:
    print('no data (%d bytes): edlink did not read the core (see the .edlink log)' % len(d)); sys.exit(0)
r = lambda n: struct.unpack('>H', d[2 * n:2 * n + 2])[0]
r32 = lambda n: r(n) << 16 | r(n + 1)
if r(0) != 0x4F52 or r(1) != 0x4442:
    print('NOT THE ORDBG CORE (id %04X %04X): all zero = another core is running' % (r(0), r(1))); sys.exit(0)
st = r(3)
print('st %04X %s up %7.1fs  frames %6d last %6.1fms since %5dms  stalls %d  posts %d last %04X  rd %08X wr %08X%s' % (
    st, 'ON ' if st & 1 else 'off', r32(4) / 1000.0, r32(26), r(28) * 0.02, r(31), r(33), r(35), r(36), r32(6), r32(20),
    '  STALL' if st & 4 else ''))
v = [r(64 + i) for i in range(16)]
if v[12] & 4:                         # the game's own figures of the last second (the FPGA draws): 0.1 ms units
    # (V9: not drawn = value 11's low byte, pictures read wrong its high byte; state = value 15's low byte, reads
    #  made again its high byte; the pipe bits 4-6 of the flags, the display's mode bit 7 - it was bit 6 until V8)
    print('    game: FPS %d  logic %.1f ms  send %.1f ms  wait FPGA %.1f  wait copy %.1f  words %d  core %.1f ms  '
          'units again %d  not drawn %d  pipe %d  picture %s %d words  state %d%s' % (v[0], v[1] / 10.0, v[3] / 10.0, v[4] / 10.0, v[5] / 10.0,
          v[6], v[9] * 0.02, v[10], v[11] & 0xFF, v[12] >> 4 & 7, 'run-length' if v[12] & 0x80 else 'plain', v[13], v[15] & 0xFF,
          '  !! PICTURES READ WRONG %d  READS MADE AGAIN %d' % (v[11] >> 8, v[15] >> 8) if (v[11] >> 8) or (v[15] >> 8) else ''))
    print('    this second: copies read again (wrong sum) %d  frame buffer read back wrong %d' % (v[2] >> 8, v[2] & 0xFF))
fx = [r(80 + i) for i in range(16)]
if fx[15] & 0x8000:                   # the renderer is on: its own counters (registers 80-95)
    print('    FPGA: frames %d  words %d (twice %d, units wrong %d)  GO %d SHOW %d  lines %d  state %d line %d  queue %d  '
          'SRAM wr %d rd %d  PSRAM rd %d  console pic reads %d  flags %04X%s' % (
          fx[1], fx[2], fx[3], fx[4], fx[8], fx[9], fx[14], fx[5] >> 8, fx[5] & 255, fx[7], fx[11], fx[12], fx[13],
          fx[10], fx[6],
          ('' if not fx[15] >> 8 & 15 else '  !! MCU MEMORY ACCESSES %d: USB took the cart memory while the core ran (a fault)' % (fx[15] >> 8 & 15)) +
          ('' if not fx[15] & 15 else '  !! PSRAM requests asked again %d' % (fx[15] & 15)) +
          ('' if not fx[15] >> 4 & 15 else '  !! WATCHDOG %d: the renderer was stuck in state %d at line %d (SRAM rd shows this now)' % (fx[15] >> 4 & 15, fx[12] >> 8, fx[12] & 255))))
else:
    print('    FPGA: renderer off (%04X)' % fx[15])
