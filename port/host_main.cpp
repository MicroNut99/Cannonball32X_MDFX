/***************************************************************************
    CD32X port - PC test build (no picture, no sound).

    Runs the same engine + port layer as the 32X build, from OUTRUN.PAK, with a
    scripted pad: attract mode, then Start, then drive (accelerate, steer a bit).
    Prints the game state every second, and writes the final state for checking.

        port/build_host.sh  &&  ./cb_host OUTRUN.PAK [frames]
***************************************************************************/
#include <stdio.h>
#include <stdlib.h>
#include "cb_core.hpp"
#include "engine/outrun.hpp"
#include "engine/oinitengine.hpp"
#include "engine/oroad.hpp"
#include "engine/ostats.hpp"

int main(int argc, char** argv)
{
    if (argc < 2) { printf("usage: cb_host OUTRUN.PAK [frames]\n"); return 1; }
    FILE* f = fopen(argv[1], "rb");
    if (!f) { printf("can't open %s\n", argv[1]); return 1; }
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* pack = (uint8_t*)malloc(len);
    if (fread(pack, 1, len, f) != (size_t)len) return 1;
    fclose(f);

    if (!cb_init(pack)) { printf("cb_init failed\n"); return 1; }
    int frames = argc > 2 ? atoi(argv[2]) : 30 * 120;

    int last_state = -1;
    for (int i = 0; i < frames; i++)
    {
        uint16_t pad = 0;
        int t = i - 30 * 40;                        // 40 s of attract mode, then play
        if (t >= 0 && t < 10)       pad = 0x0080;   // Start
        if (t > 30 * 3 && t < 30 * 5 && (t & 8)) pad = 0x0080;   // Start again (music select)
        if (t > 30 * 8)             pad = 0x0010;   // B: accelerate
        if (t > 30 * 12 && ((t / 30) % 6) == 0) pad |= 0x0004;  // steer left now and then
        cb_tick(pad);

        if (outrun.game_state != last_state || i % 30 == 0)
        {
            printf("frame %5d  state %2d  speed %4u  road_pos %6u  score %08x  time %02x  sound %02x\n",
                   i, outrun.game_state, (unsigned)(oinitengine.car_increment >> 16),
                   (unsigned)(oroad.road_pos >> 16), (unsigned)ostats.score,
                   (unsigned)ostats.time_counter, cb_last_sound);
            last_state = outrun.game_state;
        }
    }
    return 0;
}
