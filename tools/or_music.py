#!/usr/bin/env python3
"""or_music.py <folder with your recordings> [music/] - OutRun's music as the disc's CD audio tracks (M4a).

    python3 tools/or_music.py Music music

Takes the five numbered recordings (the names start "01." to "05.": Magical Sound Shower, Passing Breeze,
Splash Wave, Last Wave, Vivacious) and writes music/Track02.wav ... Track06.wav: 44,100 Hz, 16-bit stereo, as
the BootCamp's build.sh puts them on the disc (track N = TrackNN.wav). Needs ffmpeg. The game plays track 2-5
for its music commands (port/32x/main_32x.cpp, CB_MUSIC). The recordings and the WAVs are yours: never commit
them (music/ is ignored by git). A file whose name says "Sound Effects" is skipped (it is not music).
"""
import glob, os, re, subprocess, sys

def main():
    if len(sys.argv) not in (2, 3): sys.exit(__doc__)
    src, out = sys.argv[1], (sys.argv[2] if len(sys.argv) == 3 else 'music')
    os.makedirs(out, exist_ok=True)
    found = {}
    for f in sorted(glob.glob(os.path.join(src, '*'))):
        name = os.path.basename(f)
        m = re.match(r'(\d+)\.', name)
        if not m or 'sound effect' in name.lower() or os.path.splitext(name)[1].lower() not in ('.mp3', '.wav', '.flac', '.ogg'):
            continue
        n = int(m.group(1))
        if 1 <= n <= 5: found[n] = f
    if sorted(found) != [1, 2, 3, 4, 5]:
        sys.exit('*** want five recordings numbered 01. to 05. in %s, found %s' % (src, sorted(found)))
    for n, f in sorted(found.items()):
        dst = os.path.join(out, 'Track%02d.wav' % (n + 1))
        subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', f, '-ar', '44100', '-ac', '2', '-sample_fmt', 's16', dst], check=True)
        print('    %s -> %s (%.1f MB)' % (os.path.basename(f), dst, os.path.getsize(dst) / 1e6))

if __name__ == '__main__':
    main()
