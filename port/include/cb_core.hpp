/* CD32X: the port's entry points (port/cb_core.cpp) */
#pragma once
#include "stdint.hpp"

/* OUTRUN.PAK sections (tools/pack_outrun.py writes them in this order) */
enum
{
    PACK_ROM0,          // main 68000 program ROM (data tables), 256 KB
    PACK_ROM1,          // sub 68000 program ROM (road data), 256 KB
    PACK_TILES,         // tiles, converted (hwtiles format), 256 KB
    PACK_ROADS,         // road graphics, decoded (hwroad format), 257 KB
    PACK_SPRITES,       // sprites, converted (hwsprites format), 1 MB
    PACK_Z80,           // sound program (music/effect data), 64 KB
    PACK_PCM,           // sound samples, 384 KB
    PACK_ROADRUNS,      // (version 2) road rows as runs: 16 words per row (render_cd32x.cpp)
    PACK_JROM0,         // (version 3, optional) the Japanese main program ROM, 256 KB (the Japanese course)
    PACK_JROM1,         // (version 3, optional) the Japanese sub program ROM, 256 KB
    PACK_COUNT
};

bool cb_init(const uint8_t* pack);      // pack = OUTRUN.PAK in memory (the RAM cart)
void cb_tick(uint16_t pad);             // one 30 fps frame of game logic; pad = SEGA_CTRL_* bits
void cb_menu_return();                  // the game went back to Cannonball's menu (weak default: nothing)
void cb_sound_command(uint8_t cmd);     // the game asked for a sound (weak default: remember it)
void cb_load_scores();                  // the game's start: the kept scores over the default table (weak: nothing)
void cb_save_scores();                  // a new score was entered (weak: nothing)
extern uint8_t cb_last_sound;
extern const uint16_t* cb_road_runs;    // PACK_ROADRUNS in the pack

// V26: where a tick's time goes (the status rows, Z twice): 0 the sprites' set-up, 1 the level's objects, 2 traffic,
// 3 the Ferrari, crash, smoke, 4 the sprite copy, 5 the road, 6 the two vertical interrupts, 7 the rest of cb_tick
extern uint32_t cb_prof[8];
extern uint32_t (*cb_prof_now)();
#define CB_PROF(i, code) do { const uint32_t t_ = cb_prof_now ? cb_prof_now() : 0; code; if (cb_prof_now) cb_prof[i] += cb_prof_now() - t_; } while (0)
// the road's parts: 0 x (curves, offsets), 1 y set-up, 2 y, 3 horizon, 4 road data, 5 blit, 6 h-scroll out, 7 colours
extern uint32_t cb_prof2[8];
#define CB_PROF2(i, code) do { const uint32_t t_ = cb_prof_now ? cb_prof_now() : 0; code; if (cb_prof_now) cb_prof2[i] += cb_prof_now() - t_; } while (0)
