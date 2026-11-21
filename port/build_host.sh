#!/bin/bash
# CD32X port - PC test build of the engine + port layer (no picture, no sound): ./cb_host
set -e
HERE="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$HERE/cannonball/src/main"
OUT="${1:-$HERE/build_host}"
mkdir -p "$OUT"
FLAGS="-include stddef.h -std=c++11 -O1 -g -DCD32X -fno-exceptions -fno-rtti -w -I$HERE/port/include -I$SRC"
FILES="$(ls "$SRC"/engine/*.cpp) $SRC/trackloader.cpp \
       $SRC/hwvideo/hwtiles.cpp $SRC/hwvideo/hwsprites.cpp $SRC/hwvideo/hwroad.cpp \
       $HERE/port/cb_core.cpp $HERE/port/video_cd32x.cpp $HERE/port/render_cd32x.cpp $HERE/port/host_main.cpp \
       $HERE/port/32x/pwm_sound.cpp $SRC/engine/audio/osound.cpp"
for f in $FILES; do
  g++ $FLAGS -c "$f" -o "$OUT/$(basename "$f" .cpp).o" &
done
wait
g++ -o "$HERE/cb_host" "$OUT"/*.o
echo "==> $HERE/cb_host"
