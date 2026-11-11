#!/bin/bash
# tools/sfx_render/build.sh - the PC tool that renders OutRun's effects with Cannonball's own sound code
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"; R="$(cd "$HERE/../.." && pwd)"; S="$R/cannonball/src/main"
mkdir -p "$HERE/build"
g++ -O2 -w -std=c++11 -include stddef.h -I"$R/port/include" -I"$S" -o "$HERE/build/sfx_render" "$HERE/sfx_render.cpp" \
    "$S/engine/audio/osound.cpp" "$S/hwaudio/segapcm.cpp" "$S/hwaudio/ym2151.cpp" "$S/hwaudio/soundchip.cpp"
echo "==> $HERE/build/sfx_render"
