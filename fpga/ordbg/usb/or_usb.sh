#!/bin/bash
# or_usb.sh - OutRun CD32X, the Mega EverDrive PRO over USB on Linux (the debug kit; Dracula X CD32X's way):
#   starts the launcher that is ALREADY ON THE SD CARD (nothing is copied to the card), with the core, polls the
#   core's status twice a second, stops on a stall or after a time, dumps the core's 4 KB, and zips it for Claude.
#
#   ./or_usb.sh [seconds] [run name]      default 120 s, name run1  ->  or_<name>_out.zip
#   ./or_usb.sh read [run name] [seconds] no start, no reload: poll (20 s) and dump - the game already running, or hung
#   ROM=sd:/OutRun/EDCD_OUTRUN.32X ./or_usb.sh ...   the launcher's place on the card (that is the default)
#
# Needs: mono (sudo apt install mono-runtime), python3, zip; edlink.exe beside this script (mega-pro.rbf beside it
# too: sent to the FPGA with the start, not to the card). The console ON and at the EverDrive's file list, the disc
# in the Sega CD, the USB cable in.
# Power-cycle the console between runs; give each run its own name.
cd "$(dirname "$0")"
SECS="${1:-120}"; RUN="${2:-run1}"
ROM="${ROM:-sd:/OutRun/EDCD_OUTRUN.32X}"; CORE=mega-pro.rbf
LOG="or_${RUN}_log.txt"; POLL="or_${RUN}_poll.txt"
: > "$LOG"
say() { echo "$@" | tee -a "$LOG"; }
E() { echo "\$ edlink $*" >> "$LOG"; mono edlink.exe "$@" 2>&1 | tee -a "$LOG"; }
command -v mono > /dev/null || { echo "mono is not installed: sudo apt install mono-runtime"; exit 1; }
for f in edlink.exe or_dump.py or_poll.py; do [ -f "$f" ] || { echo "missing $f in $(pwd)"; exit 1; }; done
PORT=$(ls /dev/ttyACM* /dev/ttyUSB* 2> /dev/null | head -1)
say "==== $RUN $(date) port: ${PORT:-none found}"
[ -n "$PORT" ] || { say "no EverDrive on USB (/dev/ttyACM*): is the cable in and the console on?"; exit 1; }
[ -w "$PORT" ] || { say "no right to open $PORT: run   sudo chmod a+rw $PORT   and start this again"; exit 1; }
HAVECORE=0; [ -f "$CORE" ] && HAVECORE=1
[ $HAVECORE = 1 ] || say "(no $CORE here: the game runs on the standard mapper, nothing to poll)"
say "launcher on the card: $ROM"
md5sum edlink.exe $([ $HAVECORE = 1 ] && echo "$CORE") | tee -a "$LOG"
if [ -f kit.md5 ] && ! md5sum -c --quiet kit.md5 >> "$LOG" 2>&1; then say "*** a kit file differs from kit.md5: stop"; exit 1; fi
E devinf > /dev/null   # (devinf times out while the menu runs: harmless)

if [ "$SECS" != read ]; then
  say "start $ROM from the card (nothing copied to it) ..."
  if [ $HAVECORE = 1 ]; then OUT=$(E run --file "$ROM" --fpga "$CORE"); else OUT=$(E run --file "$ROM"); fi
  echo "$OUT"
  echo "$OUT" | grep -qi 'ok' || { say "*** edlink did not say ok after run: nothing started (see $LOG)"; zip -q -j "or_${RUN}_out.zip" "$LOG"; exit 1; }
else
  SECS="${3:-20}"
fi

[ $HAVECORE = 1 ] || { say "started without the core. Done."; zip -q -j "or_${RUN}_out.zip" "$LOG"; exit 0; }
say "poll the core twice a second for $SECS s (stops early on a stall) ..."
: > "$POLL"; : > "$LOG.edlink"
END=$(( $(date +%s) + SECS ))
while [ "$(date +%s)" -lt "$END" ]; do
  rm -f .or_poll.bin
  mono edlink.exe memrd --addr 0x1830000 --len 0xC0 --file .or_poll.bin >> "$LOG.edlink" 2>&1
  LINE=$(python3 or_poll.py .or_poll.bin)
  echo "$(date +%T.%N | cut -c1-12) $LINE" | tee -a "$POLL"
  case "$LINE" in *STALL*) say "stall seen: stop polling"; break;; esac
  sleep 0.2
done

rm -f .or_poll.bin -   # (edlink's memrd --file - made a file named "-" in V1 of this script)
say "dump the core's status page (4 KB at 0x1830000) ..."
# (never the cart's memory, 0x0000000-0x17FFFFF: a USB read of it takes the memory from the console and the core -
#  DraculaX CD32X docs/177-178. The status page is not memory.)
E memrd --addr 0x1830000 --len 0x1000 --file "or_${RUN}_core.bin" > /dev/null
python3 or_dump.py "or_${RUN}_core.bin" | tee "or_${RUN}_report.txt"
zip -q -j "or_${RUN}_out.zip" "$LOG" "$LOG.edlink" "$POLL" "or_${RUN}_report.txt" "or_${RUN}_core.bin" \
  && say "Done. Send Claude or_${RUN}_out.zip" || say "Done. Zip the or_${RUN}_* files and send them to Claude"
