/* CD32X: replaces src/main/main.hpp (same names, no SDL) */
#pragma once

#include "globals.hpp"
#include "sdl2/audio.hpp"

namespace cannonball
{
    extern Audio audio;
    extern int frame;           // frame counter
    extern bool tick_frame;     // run the game logic this frame
    extern double frame_ms;     // ms per frame
    extern int fps_counter;     // frames per second (shown by the HUD when enabled)
    extern int state;           // engine master state

    enum
    {
        STATE_BOOT,
        STATE_INIT_MENU,
        STATE_MENU,
        STATE_INIT_GAME,
        STATE_GAME,
        STATE_QUIT
    };
}
