#!/usr/bin/env python3
"""or_poll.py - one line from the debug core's first 0x60 bytes in the file named on the command line (edlink memrd
--addr 0x1830000 --len 0x60 --file F; edlink cannot write to stdout): the status, uptime, frames, the last picture's time, the time since the last picture, stalls, posts and
the last code, console reads. "STALL" in the line when the core saw no picture for 2 s (or_usb.sh stops on it)."""
import struct, sys
try:
    d = open(sys.argv[1], 'rb').read()
except (IndexError, OSError):
    d = b''
if len(d) < 0x60:
    print('no data (%d bytes): edlink did not read the core (see the .edlink log)' % len(d)); sys.exit(0)
r = lambda n: struct.unpack('>H', d[2 * n:2 * n + 2])[0]
r32 = lambda n: r(n) << 16 | r(n + 1)
if r(0) != 0x4F52 or r(1) != 0x4442:
    print('NOT THE ORDBG CORE (id %04X %04X): all zero = another core is running' % (r(0), r(1))); sys.exit(0)
st = r(3)
print('st %04X %s up %7.1fs  frames %6d last %6.1fms since %5dms  stalls %d  posts %d last %04X  rd %08X wr %08X%s' % (
    st, 'ON ' if st & 1 else 'off', r32(4) / 1000.0, r32(26), r(28) * 0.02, r(31), r(33), r(35), r(36), r32(6), r32(20),
    '  STALL' if st & 4 else ''))
