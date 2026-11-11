#!/bin/bash
# or_usb.sh - OutRun CD32X on Linux: start the game over the Mega EverDrive PRO's USB port with the debug core, and
# read what the core recorded (krikzz's edlink.exe under mono, github.com/krikzz/MEGA-PRO; as Dracula X CD32X's
# tools/usb/dx_go.sh). The Windows version is or_usb.bat.
#
#   ./or_usb.sh              start the launcher with the core, wait 60 s, read
#   ./or_usb.sh 120          ... wait 120 s
#   ./or_usb.sh read         only read (the game running, or hung): nothing restarted - read as often as you like
#
# Needs: mono (sudo apt install mono-runtime), edlink.exe in this folder (or EDLINK=/path/edlink.exe), the right to
# open the port (if "permission denied": sudo chmod a+rw /dev/ttyACM0). The console ON and at the EverDrive's file
# list, the disc in the Sega CD. Each read writes or_<time>.bin and or_<time>.txt here: send the .txt to Claude.
cd "$(dirname "$0")"
# the launcher and the core: beside this script (the Linux package), else the repository's disc/ folder
L=EDCD_OR_CD32X_EDCD14_V2.32X
[ -f "$L" ] && D_L="$L" || D_L="../../../disc/$L"
[ -f mega-pro.rbf ] && D_C=mega-pro.rbf || D_C=../../../disc/mega-pro.rbf
LAUNCHER="${LAUNCHER:-$D_L}"
CORE="${CORE:-$D_C}"
EDLINK="${EDLINK:-edlink.exe}"
WAIT="${1:-60}"
T=$(date +%H%M%S)
command -v mono > /dev/null || { echo "mono is not installed: sudo apt install mono-runtime"; exit 1; }
[ -f "$EDLINK" ] || { echo "no $EDLINK here (krikzz's edlink.exe; or EDLINK=/path/edlink.exe ./or_usb.sh)"; exit 1; }
PORT=$(ls /dev/ttyACM* /dev/ttyUSB* 2> /dev/null | head -1)
echo "port: ${PORT:-none found}"
[ -n "$PORT" ] && [ ! -w "$PORT" ] && { echo "no right to open $PORT: run   sudo chmod a+rw $PORT   and start this again"; exit 1; }
E() { mono "$EDLINK" "$@"; }
if [ "$WAIT" != read ]; then
  [ -f "$LAUNCHER" ] || { echo "no launcher $LAUNCHER (LAUNCHER=...)"; exit 1; }
  if [ -f "$CORE" ]; then
    echo "start $(basename "$LAUNCHER") with the debug core $(basename "$CORE") ..."
    E run --file "$LAUNCHER" --fpga "$CORE"
  else
    echo "start $(basename "$LAUNCHER") (no mega-pro.rbf here: the standard mapper, the game's panel says NONE) ..."
    E run --file "$LAUNCHER"
  fi
  echo "wait $WAIT s (play, or let the attract mode run) ..."
  sleep "$WAIT"
fi
[ -f "$CORE" ] || { echo "no debug core: nothing to read (the game runs; X shows its panel)"; exit 0; }
echo "read the core (4 KB of the mapper's own bytes, 0x1830000) ..."
E memrd --addr 0x1830000 --len 0x1000 --file "or_$T.bin"
python3 or_dump.py "or_$T.bin" | tee "or_$T.txt"
echo "wrote or_$T.bin and or_$T.txt"
