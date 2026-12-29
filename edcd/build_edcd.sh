#!/bin/bash
# edcd/build_edcd.sh - OutRun CD32X for the Mega EverDrive PRO (EDCD-1): a disc and its PACKED 14 MB launcher
#
#   cd /mnt/s/KoboPort/sega-toolchain-12.1/sega/CannonballCD32X
#   bash edcd/build_edcd.sh                       ROMs from ./outrun, the BootCamp from ../CD32X-BootCamp
#   bash edcd/build_edcd.sh /path/to/roms
#   NAME=OR_CD32X_EDCD14_V2 bash edcd/build_edcd.sh       the disc's and the launcher's name (a new one per build:
#                                                         the EverDrive keeps saves per launcher name)
#   BOOTCAMP=/path/to/CD32X-BootCamp  MB=4  ORDBG=0  ROOTDIR=/opt/toolchains/sega
#
# Makes, in disc/:
#   <NAME>.cue + .bin          the disc (the CD32X BootCamp's boot stack, unchanged, with this game on it)
#   EDCD_<NAME>.32X            the launcher, PACKED: OUTRUN.PAK inside it (tools/or_sdpack.py), 14 MB (MB=4: 4 MB)
# Copy the launcher to the EverDrive's SD card, the disc in the Sega CD, start the launcher. For the debug core
# (fpga/ordbg/): its mega-pro.rbf in the same SD folder as the launcher, or both sent over USB
# (fpga/ordbg/usb/or_usb.bat). Without the core the game says "FPGA CORE: NONE" and runs the same.
#
# Why the BootCamp's stack and not this repository's sh2/ and subcpu/ (OpenLara CD32X's): only the BootCamp's
# stack has the cartridge-boot listener the EverDrive needs (its docs/12). It is used unchanged: the build runs
# in a copy (build/edcd/), its check_boot.py checks it, and only game_files.h (the file names) is set there.
# The default build (bash build.sh, the RAM cart disc) is not touched by any of this.
set -e
HERE="$(cd "$(dirname "$0")/.." && pwd)"
ROMDIR="${1:-$HERE/outrun}"
BC="${BOOTCAMP:-$HERE/../CD32X-BootCamp}"
NAME="${NAME:-OR_CD32X_EDCD14_V1}"
MB="${MB:-14}"
ORDBG="${ORDBG:-1}"
MUSIC_SRC="${MUSIC_SRC:-$HERE/Music}"       # your recordings (tools/or_music.py makes music/TrackNN.wav from them)
ROOTDIR="${ROOTDIR:-/opt/toolchains/sega}"
case "$NAME" in *[!A-Za-z0-9_]*|"") echo "*** NAME: letters, digits and _ only"; exit 1;; esac
[ -f "$BC/build.sh" ] && [ -f "$BC/tools/check_boot.py" ] || { echo "*** no CD32X BootCamp at $BC (set BOOTCAMP=)"; exit 1; }
[ -x "$ROOTDIR/sh-elf/bin/sh-elf-gcc" ] || { echo "*** no toolchain at $ROOTDIR (set ROOTDIR=)"; exit 1; }
command -v genisoimage > /dev/null || { echo "*** genisoimage missing (sudo apt install genisoimage)"; exit 1; }

echo "==> 1. OUTRUN.PAK (your ROMs)"
if [ ! -f "$HERE/OUTRUN.PAK" ] || [ "$ROMDIR" -nt "$HERE/OUTRUN.PAK" ] || [ "$HERE/tools/pack_outrun.py" -nt "$HERE/OUTRUN.PAK" ]; then
  [ -d "$ROMDIR" ] || { echo "*** no ROM folder $ROMDIR - stopping"; exit 1; }
  python3 "$HERE/tools/pack_outrun.py" "$ROMDIR" "$HERE/OUTRUN.PAK"
else
  echo "    up to date"
fi

echo "==> 1b. the music (CD audio tracks 2-6)"
if [ ! -f "$HERE/music/Track06.wav" ] && [ -d "$MUSIC_SRC" ]; then
  command -v ffmpeg > /dev/null || { echo "*** ffmpeg missing (sudo apt install ffmpeg): it makes music/ from $MUSIC_SRC"; exit 1; }
  python3 "$HERE/tools/or_music.py" "$MUSIC_SRC" "$HERE/music"
fi
CB_MUSIC=0
if [ -f "$HERE/music/Track06.wav" ]; then CB_MUSIC=1; echo "    music/Track02-06.wav: on the disc, the game plays them"; else echo "    no music/ (no $MUSIC_SRC): a silent disc"; fi

echo "==> 1c. the effects (SFX01.BIN for the Sega CD's PCM chip, from your ROMs)"
CB_SFX=0
if command -v g++ > /dev/null && command -v ffmpeg > /dev/null; then
  bash "$HERE/tools/sfx_render/build.sh" > /dev/null
  rm -rf "$HERE/build/sfx"; mkdir -p "$HERE/build/sfx"
  "$HERE/tools/sfx_render/build/sfx_render" "$HERE/OUTRUN.PAK" "$HERE/build/sfx" > "$HERE/build/sfx/render.log"
  python3 "$HERE/tools/or_sfx.py" "$HERE/build/sfx" "$HERE/build/sfx/SFX01.BIN" | tail -1
  CB_SFX=1
else
  echo "    no g++ or ffmpeg: no effects"
fi

echo "==> 2. the program (CB_EDCD=1 CB_ORDBG=$ORDBG CB_MUSIC=$CB_MUSIC CB_SFX=$CB_SFX CB_MENU=${CB_MENU:-1} CB_FX=${CB_FX:-1})"
make -C "$HERE/port/32x" clean > /dev/null
make -C "$HERE/port/32x" ROOTDIR="$ROOTDIR" CB_EDCD=1 CB_ORDBG="$ORDBG" CB_MUSIC="$CB_MUSIC" CB_SFX="$CB_SFX" CB_MENU="${CB_MENU:-1}" CB_FX="${CB_FX:-1}" CB_PWM="${CB_PWM:-1}" CB_SDSAVE="${SDSAVE:-1}" > "$HERE/port/32x/edcd_build.log" 2>&1 \
  || { tail -20 "$HERE/port/32x/edcd_build.log"; echo "*** the program did not build"; exit 1; }
grep -a -q "CHECKING OUTRUN.PAK FROM THE SD CARD" "$HERE/port/32x/Cannonball.32x" || { echo "*** the program has no EDCD part - stopping"; exit 1; }

echo "==> 3. the BootCamp's stack, in a copy (build/edcd/bootcamp)"
python3 "$BC/tools/check_boot.py"
T="$HERE/build/edcd/bootcamp"
rm -rf "$T"; mkdir -p "$T"
( cd "$BC" && tar --exclude=./.git --exclude=./disc --exclude=./manuals -cf - . ) | ( cd "$T" && tar -xf - )
BC_REV="$(git -C "$BC" log -1 --format=%h 2>/dev/null || echo '?')"
python3 - "$T/stack/subcpu/game_files.h" <<'EOF'
import re, sys
p = sys.argv[1]; s = open(p).read()
s = re.sub(r'#define GAME_BRAM_NAME\s+"[^"]*"', '#define GAME_BRAM_NAME      "CANNONBALL_"', s)
# OUTRUN.PAK (2.5 MB) in the resident slot at 0x080000 runs past 0x200000, where the level slot would start: OutRun
# loads no level files, so the level slot goes to slot 30 (0x3C0000) and the resident one may run up to it
s = re.sub(r'#define GAME_DATA_SLOT\s+\d+[^\n]*', '#define GAME_DATA_SLOT      30          /* OutRun CD32X: unused (0x3C0000) - OUTRUN.PAK runs past 0x200000 */', s)
s = re.sub(r'static const char \*const game_data_files\[\] = \{.*?\};',
           'static const char *const game_data_files[] = {\n    "OUTRUN.PAK",                       /* OutRun CD32X: file 200 -> cart 0x080000 */\n};', s, flags=re.S)
open(p, 'w').write(s)
EOF
grep -q '"OUTRUN.PAK"' "$T/stack/subcpu/game_files.h" && grep -q 'GAME_DATA_SLOT      30' "$T/stack/subcpu/game_files.h" \
  || { echo "*** game_files.h was not set"; exit 1; }
G="$T/outrun"
mkdir -p "$G/cd"
cp "$HERE/port/32x/Cannonball.32x" "$G/outrun.rom"
cp "$HERE/OUTRUN.PAK" "$G/cd/OUTRUN.PAK"
if [ "$CB_MUSIC" = 1 ]; then mkdir -p "$G/music"; cp "$HERE"/music/Track0[2-6].wav "$G/music/"; fi
if [ "$CB_SFX" = 1 ]; then cp "$HERE/build/sfx/SFX01.BIN" "$G/cd/SFX01.BIN"; fi
# the boot picture: the owner's splash3.jpg when it is there (not in git: it is Sega's art), else splash.jpg
SPLASH="${SPLASH:-$( [ -f "$HERE/splash3.jpg" ] && echo "$HERE/splash3.jpg" || echo "$HERE/splash.jpg" )}"
echo "    boot picture: $SPLASH"
python3 -c "from PIL import Image; Image.open('$SPLASH').convert('RGB').save('$G/splash.png')"
# V15: saves on the EverDrive's SD card - the BootCamp's sdcard/ kit: its two commands (74, 75) merged into this
# copy of the stack (the BootCamp itself is not touched), built with SDSAVE=1; the launcher with EDCD_SAVE=1
if [ "${SDSAVE:-1}" = 1 ]; then python3 "$BC/sdcard/subcpu/merge_sdsave.py" "$T" "$BC" > "$HERE/build/edcd/merge_sdsave.log" || { cat "$HERE/build/edcd/merge_sdsave.log"; echo "*** merge_sdsave.py stopped"; exit 1; }; fi
# V33: MD+ - one command (103) and one listener route in this copy of the stack (tools/merge_mdp.py)
python3 "$HERE/tools/merge_mdp.py" "$T" || exit 1
export MDP=1 M1MDP=1
# V34: no Sega CD - the launcher answers the game's commands itself (tools/merge_nocd.py)
python3 "$HERE/tools/merge_nocd.py" "$T" || exit 1
printf '# the program is built by edcd/build_edcd.sh (port/32x, CB_EDCD=1): this only hands it to the BootCamp build\nall:\n\tcp outrun.rom outrun.32x\nclean:\n\trm -f outrun.32x\n' > "$G/Makefile"

echo "==> 4. the disc and the launcher (the BootCamp's build.sh, EDCD=1)"
# V29: the program comes with the launcher too (the BootCamp's PACKED-1, ledger section 35): PROGBANK=<8-15>, 0 = from
# the disc as before
PROGBANK="${PROGBANK:-8}"
( cd "$T" && if [ "${SDSAVE:-1}" = 1 ]; then export SDSAVE=1 EDCD_SAVE=1; fi; if [ "$PROGBANK" != 0 ]; then export PACKED=1 EDCD_PACKED=1 EDCD_W0=$PROGBANK; fi; export M1WORDS=1; GAME=outrun DISC_NAME="$NAME" EDCD=1 ROOTDIR="$ROOTDIR" bash build.sh > "$HERE/build/edcd/bootcamp_build.log" 2>&1 ) \
  || { tail -30 "$HERE/build/edcd/bootcamp_build.log"; echo "*** the BootCamp build stopped"; exit 1; }
mkdir -p "$HERE/disc"
cp "$T/disc/$NAME.cue" "$T/disc/$NAME.bin" "$HERE/disc/"

echo "==> 5. EDCD_$NAME.32X: packed with OUTRUN.PAK ($MB MB)"
if [ "$CB_SFX" = 1 ]; then export SFX_DIR="$HERE/build/sfx"; fi   # (kit 15: the FM effects for the FPGA)
if [ "$PROGBANK" != 0 ] && [ "$MB" = 14 ]; then
  python3 "$HERE/tools/or_sdpack.py" "$T/edboot/EDCD.32X" "$HERE/OUTRUN.PAK" "$HERE/disc/EDCD_$NAME.32X" "$MB" "$T/stack/subcpu/cd/GAME.32X" "$PROGBANK" "$T/stack/subcpu/cd/IMAGE.RAW"
else
  python3 "$HERE/tools/or_sdpack.py" "$T/edboot/EDCD.32X" "$HERE/OUTRUN.PAK" "$HERE/disc/EDCD_$NAME.32X" "$MB"
fi
# the save's folder on the SD card is the launcher's file name: one name for every version, or each has its own save
cp "$HERE/disc/EDCD_$NAME.32X" "$HERE/disc/EDCD_OUTRUN.32X"   # (one name on the SD card for every version)
python3 "$BC/tools/check_boot.py" > /dev/null || { echo "*** the BootCamp's stack changed during the build"; exit 1; }
( cd "$HERE/disc" && md5sum "$NAME.cue" "$NAME.bin" "EDCD_$NAME.32X" ) | tee "$HERE/disc/$NAME.md5"
echo "    (BootCamp $BC_REV; the program $(md5sum < "$HERE/port/32x/Cannonball.32x" | cut -c1-8))"
echo "==> done: disc/$NAME.cue (burn it) and disc/EDCD_$NAME.32X (to the SD card)."
echo "    Debug core: fpga/ordbg/quartus/build_ordbg.bat -> disc/mega-pro.rbf, beside the launcher (or USB: fpga/ordbg/usb/or_usb.bat)."
