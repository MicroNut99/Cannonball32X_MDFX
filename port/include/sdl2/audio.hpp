/* CD32X: replaces src/main/sdl2/audio.hpp.  Music is CD audio and effects are Sega CD PCM
   (milestone M4); until then this does nothing. */
#pragma once
#include "globals.hpp"

class Audio
{
public:
    bool sound_enabled = false;
    void init() {}
    void tick() {}
    void start_audio() {}
    void stop_audio() {}
    double adjust_speed() { return 1.0; }
    void load_wav(const char*) {}
    void clear_wav() {}
};
