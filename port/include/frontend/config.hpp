/***************************************************************************
    CD32X: replaces src/main/frontend/config.hpp.

    Same settings the engine reads, but fixed values set in port/config.cpp:
    no XML file, no Boost, no std::string / std::vector (the SH2 toolchain
    has no libstdc++).  High scores go to the RAM cart (later milestone).
***************************************************************************/
#pragma once

#include "stdint.hpp"

struct CText                            // a fixed text where the engine expects std::string
{
    const char* s;
    const char* c_str() const { return s; }
};

struct data_settings_t
{
    CText rom_path;
    CText res_path;
    CText save_path;
    int crc32;
};

struct music_t
{
    const static int IS_YM_INT = 0;     // Internal YM track (from the OutRun ROMs)
    const static int IS_YM_EXT = 1;     // External YM track
    const static int IS_WAV    = 2;     // External WAV track (CD32X: a CD audio track)

    int type;
    int cmd;                            // Z80 command (CD32X: CD track number for IS_WAV)
    CText title;
    CText filename;
};

struct music_list_t                     // what the engine uses of std::vector<music_t>
{
    static const int MAX = 8;
    music_t items[MAX];
    int count;
    int size() const { return count; }
    music_t& at(int i) { return items[i]; }
    const music_t& at(int i) const { return items[i]; }
};

struct ttrial_settings_t
{
    int laps;
    int traffic;
    uint16_t best_times[15];
};

struct menu_settings_t
{
    int enabled;
    int road_scroll_speed;
};

struct video_settings_t
{
    const static int MODE_WINDOW  = 0;
    const static int MODE_FULL    = 1;
    const static int MODE_STRETCH = 2;

    int mode;
    int scale;
    int scanlines;
    int widescreen;
    int fps;
    int fps_count;
    int hires;
    int filtering;
    int vsync;
    int shadow;
};

struct sound_settings_t
{
    int enabled;
    int rate;
    int advertise;
    int preview;
    int fix_samples;
    int music_timer;
    music_list_t music;
};

struct controls_settings_t
{
    const static int GEAR_BUTTON   = 0;
    const static int GEAR_PRESS    = 1;
    const static int GEAR_SEPARATE = 2;
    const static int GEAR_AUTO     = 3;

    int gear;
    int steer_speed;
    int pedal_speed;
    int padconfig[15];
    int keyconfig[12];
    int pad_id;
    int analog;
    int axis[4];
    int asettings[2];
    bool invert[3];
    float rumble;
    int haptic;
    int max_force;
    int min_force;
    int force_duration;
};

struct smartypi_settings_t
{
    int enabled;
    int ouputs;
    int cabinet;
};

struct engine_settings_t
{
    int dip_time;
    int dip_traffic;
    bool freeplay;
    bool freeze_timer;
    bool disable_traffic;
    int jap;
    int prototype;
    int randomgen;
    int level_objects;
    bool fix_bugs;
    bool fix_bugs_backup;
    bool fix_timer;
    bool layout_debug;
    bool hiscore_delete;
    int hiscore_timer;
    int new_attract;
    bool grippy_tyres;
    bool offroad;
    bool bumper;
    bool turbo;
    int car_pal;
};

class Config
{
public:
    data_settings_t        data;
    menu_settings_t        menu;
    video_settings_t       video;
    sound_settings_t       sound;
    controls_settings_t    controls;
    engine_settings_t      engine;
    ttrial_settings_t      ttrial;
    smartypi_settings_t    smartypi;

    const static int CABINET_MOVING  = 0;
    const static int CABINET_UPRIGHT = 1;
    const static int CABINET_MINI    = 2;

    uint16_t s16_width, s16_height;
    uint16_t s16_x_off;
    int fps;                            // video frames per second
    int tick_fps;                       // game logic ticks per second
    int cont_traffic;

    Config(void);
    void load();                        // CD32X: sets the fixed values
    bool save() { return true; }
    void load_scores(bool original_mode);
    void save_scores(bool original_mode);
    void load_tiletrial_scores() {}
    void save_tiletrial_scores() {}
    bool clear_scores() { return true; }
    void set_fps(int fps);
    bool inc_time() { return false; }
    bool inc_traffic() { return false; }
};

extern Config config;
