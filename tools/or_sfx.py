#!/usr/bin/env python3
"""or_sfx.py <dir of cmd_XX.wav> <out SFX01.BIN> - OutRun's effects as the Sega CD's PCM pack (M4b).

    tools/sfx_render/build/sfx_render OUTRUN.PAK build/sfx && python3 tools/or_sfx.py build/sfx SFX01.BIN

The WAVs are the arcade's own effects, rendered by Cannonball's sound code from your ROMs (tools/sfx_render). This
cuts their silence, resamples them and writes the stack's KSFX pack (the CD32X BootCamp's docs/03, "The PCM pack";
loaded by CMD 53, played by the pad request CMD 48 with the effect in COMM0's high byte). The PCM chip's wave RAM
is 64 KB, so each effect gets a rate (voices 9 kHz, the rest lower until it all fits) and a maximum length.
The effect numbers are the order of EFFECTS below; port/32x/main_32x.cpp (CB_SFX) has the same table.
Only one-shot effects: the stack cannot stop a looped one (tyre slip, crowd, safety zone, waves) or bend a pitch
(the engine), so those are not in the pack.
"""
import struct, subprocess, sys, os

RAM, PAGE, TAIL, VOLUME = 65536, 256, 16, 255   # (255: the loudest; 170 was quiet beside the CD music in ares)
# effect number (1..): the game's command, its name, the rate wanted, the longest it may be (s)
EFFECTS = [
    (0x9F, 'VOICE_GETREADY',   9000, 1.0),   # 1: its own channel (the stack gives effect 1 channel 8)
    (0x9D, 'VOICE_CHECKPOINT', 9000, 1.0),
    (0x9E, 'VOICE_CONGRATS',   9000, 1.4),
    (0x94, 'SIGNAL1',          8000, 0.8),   # the start lights' beeps
    (0x95, 'SIGNAL2',          8000, 1.2),
    (0x86, 'YM_CHECKPOINT',    8000, 1.0),   # the checkpoint ding
    (0x8F, 'CRASH1',           6000, 1.2),
    (0x92, 'CRASH2',           6000, 1.2),
    (0x90, 'REBOUND',          6000, 0.7),
    (0x99, 'BEEP1',            8000, 0.6),
    (0x9B, 'BEEP2',            8000, 0.5),
    (0x84, 'COIN_IN',          8000, 0.9),
]

def sm8(v):
    m = min(126, int(round(abs(v) * 127)))
    return (0x80 | m) if v >= 0 else m

def load(path, rate):
    raw = subprocess.run(['ffmpeg', '-v', 'error', '-i', path, '-ac', '1', '-ar', str(rate), '-f', 's16le', '-'],
                         capture_output=True, check=True).stdout
    s = [int.from_bytes(raw[i:i + 2], 'little', signed=True) / 32768.0 for i in range(0, len(raw) - 1, 2)]
    lo = next((i for i, v in enumerate(s) if abs(v) > 0.01), 0)                 # the silence before it
    hi = len(s) - next((i for i, v in enumerate(reversed(s)) if abs(v) > 0.01), 0)
    return s[lo:hi]

def build(src, scale):
    image, table = bytearray(), []
    for cmd, name, rate, secs in EFFECTS:
        r = int(rate * scale)
        a = load(os.path.join(src, 'cmd_%02X.wav' % cmd), r)[:int(secs * r)]
        if not a: a = [0.0] * 64
        n = len(a); fade = min(n // 4, r // 50)                                  # 20 ms fade at a cut end
        a = [v * (min(1.0, (n - i) / fade) if fade else 1.0) for i, v in enumerate(a)]
        peak = max(1e-6, max(abs(v) for v in a))
        pcm = bytes(sm8(v * 0.9 / peak) for v in a)
        start = (len(image) + PAGE - 1) // PAGE * PAGE
        image += bytes([0x80]) * (start - len(image)) + pcm
        loop = len(image); image += bytes([0x80]) * TAIL + b'\xff'
        table.append((start // PAGE, VOLUME, int(round(r * 2048 / 32552)), loop, len(pcm), name, r))
    return image, table

def main():
    if len(sys.argv) != 3: sys.exit(__doc__)
    src, out = sys.argv[1:]
    scale = 1.0
    while True:
        image, table = build(src, scale)
        if len(image) <= RAM: break
        scale *= 0.95
    hdr = bytearray(b'KSFX') + struct.pack('>HH', len(table), len(image) & 0xFFFF)
    for t in table: hdr += struct.pack('>BBHHH', *t[:5])
    hdr += bytes(256 - len(hdr))
    open(out, 'wb').write(bytes(hdr) + bytes(image))
    for i, t in enumerate(table, 1):
        print('    %2d %-17s %5d Hz %5.2f s' % (i, t[5], t[6], t[4] / t[6]))
    print('%s: %d effects, %d of %d bytes of wave RAM (rates x %.2f)' % (out, len(table), len(image), RAM, scale))

if __name__ == '__main__':
    main()
