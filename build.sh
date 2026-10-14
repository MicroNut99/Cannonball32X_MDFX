#!/bin/bash
# Cannonball CD32X - full HARDWARE build (milestone M1):
#   OUTRUN.PAK (your ROMs) -> SH2 program -> ROM prep -> SH2 loader -> Sub-CPU/68K -> disc image
#
#   bash build.sh                  ROMs from ./outrun (OutRun Revision B, MAME set "outrun")
#   bash build.sh /path/to/roms
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
ROMDIR="${1:-$HERE/outrun}"
MARKER="SH2-OPENLARA-CD-OL1-LOADER"         # the loader is OpenLara CD32X's (68000 stays in the listener)
# The disc is OpenLara CD32X's boot disc, unchanged (boot block, Sub-CPU program, CD loader).
# Only the files differ: OPENLARA.32X = Cannonball, TITLE.PKD = OUTRUN.PAK (file 200 -> cart 0x080000).
PROG_MAX=$((0x080000))                      # the program (cart 0) must end before the pack (cart 0x080000)
PACK_MAX=$((0x3F0000 - 0x080000))           # the pack must end before the saves (cart 0x3F0000)

grep -q '^#define CDL_TARGET_OPENLARA 1' "$HERE/sh2/cdloader_sh2.c" \
  || { echo "*** sh2/cdloader_sh2.c is not in OpenLara (listener) mode - stopping"; exit 1; }

echo "==> OUTRUN.PAK"
if [ ! -f "$HERE/OUTRUN.PAK" ] || [ "$ROMDIR" -nt "$HERE/OUTRUN.PAK" ] || [ "$HERE/tools/pack_outrun.py" -nt "$HERE/OUTRUN.PAK" ]; then
  [ -d "$ROMDIR" ] || { echo "*** no ROM folder $ROMDIR (unzip outrun.zip there, or give the folder) - stopping"; exit 1; }
  python3 "$HERE/tools/pack_outrun.py" "$ROMDIR" "$HERE/OUTRUN.PAK"
else
  echo "    up to date"
fi
rm -f "$HERE"/subcpu/ROMS/*.PKD "$HERE"/subcpu/ROMS/OUTRUN.PAK
cp "$HERE/OUTRUN.PAK" "$HERE/subcpu/ROMS/TITLE.PKD"

echo "==> splash"
python3 "$HERE/tools/make_splash.py" "$HERE/splash.jpg" "$HERE/port/32x/SPLASH.BIN"
python3 "$HERE/tools/make_boot_image.py" "$HERE/port/32x/SPLASH.BIN" "$HERE/subcpu/ROMS/IMAGE.RAW"

echo "==> SH2 program (engine)"
cd "$HERE/port/32x" && make clean && make
echo "==> ROM prep"     # the loader opens file 20 = OPENLARA.32X: the name stays
python3 "$HERE/tools/prep_32x_cd.py" "$HERE/port/32x/Cannonball.32x" "$HERE/subcpu/ROMS/OPENLARA.32X"

echo "==> SH2 loader";  cd "$HERE/sh2"    && make -f Makefile.cdloader clean && make -f Makefile.cdloader
echo "==> Sub-CPU";     cd "$HERE/subcpu" && make clean && make cd

ISO="$HERE/subcpu/CDROMPlayer.iso"
[ -f "$ISO" ] || { echo "*** $ISO was not made - stopping"; exit 1; }
grep -a -q "$MARKER" "$ISO" || { echo "*** the disc does NOT contain the CD32X loader - stopping"; exit 1; }
for f in OPENLARA.32X TITLE.PKD IMAGE.RAW; do
  [ -f "$HERE/subcpu/cd/$f" ] || { echo "*** $f is not on the disc - stopping"; exit 1; }
done
# CB-M1c: the start-up (crt0.s, header) is OpenLara's unchanged, so the header says OpenLara
NAME="$(dd if="$HERE/subcpu/cd/OPENLARA.32X" bs=1 skip=$((0x3C0)) count=8 2>/dev/null)"
[ "$NAME" = "OpenLara" ] || { echo "*** subcpu/cd/OPENLARA.32X has an unexpected header ($NAME) - stopping"; exit 1; }
grep -a -q "CANNONBALL CD32X" "$HERE/subcpu/cd/OPENLARA.32X" || { echo "*** subcpu/cd/OPENLARA.32X is not the Cannonball program - stopping"; exit 1; }
SZ=$(stat -c %s "$HERE/subcpu/cd/OPENLARA.32X"); [ "$SZ" -lt $PROG_MAX ] || { echo "*** the program is $SZ bytes - it would overwrite OUTRUN.PAK in the cart - stopping"; exit 1; }
SZ=$(stat -c %s "$HERE/subcpu/cd/TITLE.PKD");   [ "$SZ" -le $PACK_MAX ] || { echo "*** OUTRUN.PAK is $SZ bytes - it would reach the saves in the cart - stopping"; exit 1; }
OL="$HERE/../OpenLaraCD32X/subcpu/cd"
if [ -f "$OL/CDLOADER.BIN" ]; then
  cmp -s "$OL/CDLOADER.BIN" "$HERE/subcpu/cd/CDLOADER.BIN" && echo "==> CD loader identical to OpenLara's" || echo "*** NOTE: CDLOADER.BIN differs from ../OpenLaraCD32X"
  cmp -s "$OL/APP.BIN" "$HERE/subcpu/cd/APP.BIN" && echo "==> Sub-CPU program identical to OpenLara's" || echo "*** NOTE: APP.BIN differs from ../OpenLaraCD32X"
fi
echo "==> disc checked: OpenLara boot disc + Cannonball + OUTRUN.PAK (as TITLE.PKD)"
echo "==> FIRST: run $HERE/subcpu/CDROMPlayer.cue in Fusion - it must reach the boot splash"
echo "==> THEN BURN: $HERE/subcpu/CDROMPlayer.cue  (data only - no music yet)"
printf 'FILE "CDROMPlayer.iso" BINARY\r\n  TRACK 01 MODE1/2048\r\n    INDEX 01 00:00:00\r\n' > "$HERE/subcpu/CDROMPlayer.cue"
echo "==> cue: $HERE/subcpu/CDROMPlayer.cue"
