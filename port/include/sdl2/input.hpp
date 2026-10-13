/* CD32X: replaces src/main/sdl2/input.hpp - same interface for the engine, fed from the
   Sega pad (the Sub-CPU's pad reply, COMM8) instead of SDL. */
#pragma once
#include "stdint.hpp"

class Input
{
public:
    enum presses
    {
        LEFT  = 0,
        RIGHT = 1,
        UP    = 2,
        DOWN  = 3,
        ACCEL = 4,
        BRAKE = 5,
        GEAR1 = 6,
        GEAR2 = 7,
        START = 8,
        COIN  = 9,
        VIEWPOINT = 10,
        PAUSE = 11,
        STEP  = 12,
        TIMER = 13,
        MENU = 14,
    };

    bool keys[15];
    bool keys_old[15];

    enum limits
    {
        SW_LEFT   = 0,
        SW_CENTRE = 1,
        SW_RIGHT  = 2,
    };

    bool motor_limits[3];
    bool gamepad;
    int rumble_supported;
    int analog;
    int key_press;
    int16_t joy_button;
    int wheel, a_wheel;
    int a_accel;
    int a_brake;
    int a_motor;

    Input(void);
    void set_pad(uint16_t pad);     // CD32X: the Sega pad bits (SEGA_CTRL_*), once per frame
    void frame_done();
    bool is_pressed(presses p);
    bool is_pressed_clear(presses p);
    bool has_pressed(presses p);
    void set_rumble(bool, float strength = 1.0f) {}
};

extern Input input;
