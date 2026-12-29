#!/bin/bash
# the PC bench of the FPGA renderer: ./fx_host OUTRUN.PAK [frames] [folder]
set -e
HERE="$(cd "$(dirname "$0")/../.." && pwd)"
SRC="$HERE/cannonball/src/main"
OUT="$HERE/build_fx_host"
mkdir -p "$OUT"
FLAGS="-include stddef.h -O1 -g -DCD32X -DCB_FX -DCB_LINK_TEST -w -I$HERE/port -I$HERE/port/include -I$SRC -I$HERE/port/orfx"
FILES="$(ls "$SRC"/engine/*.cpp) $SRC/trackloader.cpp \
       $SRC/hwvideo/hwtiles.cpp $SRC/hwvideo/hwsprites.cpp $SRC/hwvideo/hwroad.cpp \
       $HERE/port/cb_core.cpp $HERE/port/link.cpp $HERE/port/video_cd32x.cpp $HERE/port/render_cd32x.cpp \
       $HERE/port/orfx/orfx_send.cpp $HERE/port/orfx/fx_host.cpp"
for f in $FILES; do
  g++ $FLAGS -std=c++11 -fno-exceptions -fno-rtti -c "$f" -o "$OUT/$(basename "$f" .cpp).o" &
done
gcc -O2 -g -c "$HERE/fpga/orfx/model/orfx.c" -o "$OUT/orfx.o" &
wait
g++ -o "$HERE/fx_host" "$OUT"/*.o
echo "==> $HERE/fx_host"
