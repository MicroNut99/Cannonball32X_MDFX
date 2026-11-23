/***************************************************************************
    CD32X: the platform layer Cannonball needs, without SDL/Boost/libstdc++.

    Shared by the 32X build (port/main_32x.cpp) and the PC test build
    (port/host_main.cpp), so the engine can be checked on the PC first.

    - Config:  fixed settings (what config.xml would hold)
    - Input:   fed from the Sega pad bits
    - Roms:    point into OUTRUN.PAK (made by tools/pack_outrun.py), which sits
               in the RAM cart on the 32X
    - OSoundInt: sound commands are queued; M4 turns them into CD audio / PCM
    - cb_init / cb_tick: Cannonball's main.cpp start-up and tick(), minus SDL

    Based on Cannonball (main.cpp, frontend/config.cpp, sdl2/input.cpp,
    romloader.cpp, roms.cpp, utils.cpp), Copyright Chris White.
    See cannonball/docs/license.txt.
***************************************************************************/
#include <string.h>
#include <stdlib.h>

#include "main.hpp"
#include "cb_core.hpp"
#include "roms.hpp"
#include "video.hpp"
#include "trackloader.hpp"
#include "utils.hpp"
#include "frontend/config.hpp"
#include "sdl2/input.hpp"
#include "engine/outrun.hpp"
#include "engine/oinputs.hpp"
#include "engine/ooutputs.hpp"
#include "engine/omusic.hpp"
#include "engine/outils.hpp"
#include "engine/audio/osoundint.hpp"

// ------------------------------------------------------------------------------- main.hpp
using namespace cannonball;

int    cannonball::state       = STATE_BOOT;
double cannonball::frame_ms    = 0;
int    cannonball::frame       = 0;
bool   cannonball::tick_frame  = true;
int    cannonball::fps_counter = 0;
Audio  cannonball::audio;

// ---------------------------------------------------------------------------------- Config
Config config;

Config::Config(void)
{
    memset(this, 0, sizeof(*this));
}

void Config::load()
{
    data.rom_path.s  = "";
    data.res_path.s  = "";
    data.save_path.s = "";

    menu.enabled = 0;                   // straight into the game (attract mode first)
    menu.road_scroll_speed = 50;

    video.mode = 0;
    video.scale = 1;
    video.fps = 0;                      // 30 fps, like the arcade
    video.fps_count = 0;
    video.widescreen = 0;
    video.hires = 0;
    video.vsync = 1;

    sound.enabled = 1;
    sound.rate = 44100;
    sound.advertise = 0;                // the attract mode silent (the options window: ATTRACT SOUND)
    sound.preview = 1;
    sound.fix_samples = 1;
    sound.music_timer = MUSIC_TIMER;

    // the three built-in tracks, as in Config::Config upstream (M4: played as CD audio)
    sound.music.count = 3;
    sound.music.items[0].type = music_t::IS_YM_INT;
    sound.music.items[0].cmd  = sound::MUSIC_MAGICAL;
    sound.music.items[0].title.s = "MAGICAL SOUND SHOWER";
    sound.music.items[1].type = music_t::IS_YM_INT;
    sound.music.items[1].cmd  = sound::MUSIC_BREEZE;
    sound.music.items[1].title.s = "PASSING BREEZE";
    sound.music.items[2].type = music_t::IS_YM_INT;
    sound.music.items[2].cmd  = sound::MUSIC_SPLASH;
    sound.music.items[2].title.s = "SPLASH WAVE";
    for (int i = 0; i < 3; i++)
        sound.music.items[i].filename.s = "";

    smartypi.enabled = 0;
    smartypi.ouputs = 0;
    smartypi.cabinet = CABINET_UPRIGHT;

    controls.gear = controls_settings_t::GEAR_AUTO;     // V23: automatic (BUTTON left the car in LOW: no checkpoint in time)
    controls.steer_speed = 3;
    controls.pedal_speed = 4;
    controls.analog = 0;                // digital pad
    controls.rumble = 0;
    controls.haptic = 0;

    engine.dip_time = 0;
    engine.dip_traffic = 1;
    engine.freeze_timer = false;
    engine.disable_traffic = false;
    engine.freeplay = true;             // no coins: Start starts a game
    engine.jap = 0;
    engine.prototype = 0;
    engine.level_objects = 1;
    engine.randomgen = 1;
    engine.fix_bugs = engine.fix_bugs_backup = true;
    engine.fix_timer = false;
    engine.layout_debug = false;
    engine.hiscore_delete = 1;
    engine.hiscore_timer = HIGHSCORE_TIMER;
    engine.new_attract = 1;
    engine.offroad = false;
    engine.grippy_tyres = false;
    engine.bumper = false;
    engine.turbo = false;
    engine.car_pal = 0;

    ttrial.laps = 5;
    ttrial.traffic = 3;
    cont_traffic = 3;

    s16_width = S16_WIDTH;
    s16_height = S16_HEIGHT;
    s16_x_off = 0;
}

void Config::set_fps(int fps)
{
    video.fps = fps;
    this->fps = video.fps == 0 ? 30 : 60;
    tick_fps  = video.fps < 2 ? 30 : 60;
    cannonball::frame_ms = 1000.0 / this->fps;
    osoundint.init();
}

/* The scores (and the options window's settings): the platform keeps them - the 32X build in the Sega CD's backup RAM
   (port/32x/main_32x.cpp, CB_SAVE). The PC builds keep nothing. */
void __attribute__((weak)) cb_load_scores() {}
void __attribute__((weak)) cb_save_scores() {}
void __attribute__((weak)) cb_menu_return() {}
void Config::load_scores(bool original_mode) { cb_load_scores(); }
void Config::save_scores(bool original_mode) { cb_save_scores(); }

// ----------------------------------------------------------------------------------- Input
Input input;

Input::Input(void)
{
    memset(this, 0, sizeof(*this));
}

/* Sega pad bits (32x.h SEGA_CTRL_*), repeated here so this file needs no 32X header */
enum
{
    PAD_UP = 0x0001, PAD_DOWN = 0x0002, PAD_LEFT = 0x0004, PAD_RIGHT = 0x0008,
    PAD_B = 0x0010, PAD_C = 0x0020, PAD_A = 0x0040, PAD_START = 0x0080,
    PAD_Z = 0x0100, PAD_Y = 0x0200, PAD_X = 0x0400, PAD_MODE = 0x0800
};

int __attribute__((weak)) cb_pad_layout = 0;
void Input::set_pad(uint16_t pad)
{
    keys[LEFT]      = (pad & PAD_LEFT) != 0;
    keys[RIGHT]     = (pad & PAD_RIGHT) != 0;
    keys[UP]        = (pad & PAD_UP) != 0;
    keys[DOWN]      = (pad & PAD_DOWN) != 0;
    // the options window's BUTTONS (cb_pad_layout): 0 B gas, A brake, C gear; 1 A gas, B brake, C gear;
    // 2 C gas, B brake, A gear. GEAR SEPARATE (X low, Y high) and HOLD (the gear button held = low) as Cannonball's
    const uint16_t gas  = cb_pad_layout == 1 ? PAD_A : cb_pad_layout == 2 ? PAD_C : PAD_B;
    const uint16_t brk  = cb_pad_layout == 0 ? PAD_A : PAD_B;
    const uint16_t gear = cb_pad_layout == 2 ? PAD_A : PAD_C;
    // V28: the initials (Best OutRunners after a race): A, B or C picks the letter, whatever BUTTONS says
    const bool initials = outrun.game_state == GS_INIT_BEST2 || outrun.game_state == GS_BEST2;
    keys[ACCEL]     = (pad & (initials ? (PAD_A | PAD_B | PAD_C) : gas)) != 0;
    keys[BRAKE]     = !initials && (pad & brk) != 0;
    keys[GEAR1]     = (pad & (config.controls.gear == config.controls.GEAR_SEPARATE ? (PAD_X | gear) : gear)) != 0;
    keys[GEAR2]     = (pad & PAD_Y) != 0;
    keys[START]     = (pad & PAD_START) != 0;
    // CREDITS < COINS >: Z is the coin slot; C too outside a race (a 3-button pad)
    keys[COIN]      = !config.engine.freeplay && ((pad & PAD_Z) ||
                      ((pad & PAD_C) && !initials && (outrun.game_state < GS_START1 || outrun.game_state > GS_BONUS)));
    keys[VIEWPOINT] = (pad & PAD_MODE) != 0;
    keys[PAUSE]     = false;
    keys[STEP]      = false;
    keys[TIMER]     = false;
    keys[MENU]      = false;
}

bool Input::has_pressed(presses p)      { return keys[p] && !keys_old[p]; }
bool Input::is_pressed(presses p)       { return keys[p]; }
bool Input::is_pressed_clear(presses p) { bool b = keys[p]; keys[p] = false; return b; }
void Input::frame_done()                { memcpy(keys_old, keys, sizeof(keys)); }

// ----------------------------------------------------------------------------------- Utils
static CStr cstr_num(int v, int base)
{
    CStr r;
    char tmp[16];
    int n = 0;
    bool neg = v < 0 && base == 10;
    unsigned u = neg ? (unsigned)(-v) : (unsigned)v;
    do { int d = u % base; tmp[n++] = (char)(d < 10 ? '0' + d : 'A' + d - 10); u /= base; } while (u && n < 12);
    int k = 0;
    if (neg) r.s[k++] = '-';
    while (n) r.s[k++] = tmp[--n];
    r.s[k] = 0;
    return r;
}
CStr Utils::to_string(int i)      { return cstr_num(i, 10); }
CStr Utils::to_string(char c)     { CStr r; r.s[0] = c; r.s[1] = 0; return r; }
CStr Utils::to_hex_string(int i)  { return cstr_num(i, 16); }

// ------------------------------------------------------------------- RomLoader, Roms (pack)
RomLoader::RomLoader()  { rom = 0; length = 0; loaded = false; load = &RomLoader::load_rom; }
RomLoader::~RomLoader() {}
void RomLoader::init(uint32_t len) { length = len; }
int  RomLoader::load_rom(const char*, const int, const int, const int, const uint8_t, const bool) { return 1; }
int  RomLoader::load_crc32(const char*, const int, const int, const int, const uint8_t, const bool) { return 1; }
int  RomLoader::load_binary(const char*) { return 1; }   // no files on the 32X
void RomLoader::unload(void) {}

Roms roms;
Roms::Roms()  { rom0p = &rom0; rom1p = &rom1; jap_rom_status = -1; }
Roms::~Roms() {}
bool Roms::load_revb_roms(bool) { return true; }        // cb_init() sets the pointers
bool Roms::load_japanese_roms() { return roms.j_rom0.loaded && roms.j_rom1.loaded; }
int  Roms::load_pcm_rom(bool)   { return 0; }
bool Roms::load_ym_data(const char*) { return false; }

static uint32_t be32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static bool pack_section(const uint8_t* pack, int index, RomLoader* r)
{
    /* OUTRUN.PAK: 'OUTR', version, count, then count x (offset, length), big-endian */
    uint32_t off = be32(pack + 12 + index * 8);
    uint32_t len = be32(pack + 16 + index * 8);
    if (!off || !len)
        return false;
    r->rom = (uint8_t*)pack + off;
    r->length = len;
    r->loaded = true;
    return true;
}

// ------------------------------------------------------------------------------- OSoundInt
/* CD32X: no Z80/YM2151/SegaPCM emulation.  The queue is kept so the game's sound
   calls work; M4 sends the commands to the Sega CD (CD audio music, PCM effects). */
OSoundInt osoundint;

OSoundInt::OSoundInt()  { pcm = 0; ym = 0; pcm_ram = 0; has_booted = true; reset(); }
OSoundInt::~OSoundInt() {}
void OSoundInt::init()  { reset(); }
void OSoundInt::reset() { sound_head = sound_tail = sounds_queued = 0; sound_counter = 0; queue_clear(); }
void OSoundInt::queue_clear() { sound_head = sound_tail = sounds_queued = 0; }
void OSoundInt::tick() { while (sounds_queued) play_queued_sound(); }   // all of this frame's commands
void OSoundInt::play_queued_sound()
{
    if (sounds_queued)
    {
        cb_sound_command(queue[sound_tail]);
        sound_tail = (sound_tail + 1) & QUEUE_LENGTH;
        sounds_queued--;
    }
}
void OSoundInt::queue_sound_service(uint8_t snd) { queue_sound(snd); }
void OSoundInt::queue_sound(uint8_t snd) { add_to_queue(snd); }
void OSoundInt::add_to_queue(uint8_t snd)
{
    if (sounds_queued < QUEUE_LENGTH)
    {
        queue[sound_head] = snd;
        sound_head = (sound_head + 1) & QUEUE_LENGTH;
        sounds_queued++;
    }
}

uint8_t cb_last_sound = 0;
const uint16_t* cb_road_runs = 0;
void __attribute__((weak)) cb_sound_command(uint8_t cmd) { cb_last_sound = cmd; }

// ------------------------------------------------------------------- start-up and tick
bool cb_init(const uint8_t* pack)
{
    if (be32(pack) != 0x4F555452)               // 'OUTR'
        return false;
    bool ok = pack_section(pack, PACK_ROM0, &roms.rom0)
           && pack_section(pack, PACK_ROM1, &roms.rom1)
           && pack_section(pack, PACK_TILES, &roms.tiles)
           && pack_section(pack, PACK_ROADS, &roms.road)
           && pack_section(pack, PACK_SPRITES, &roms.sprites);
    {
        static RomLoader runs;                  // M3b: road runs for render_cd32x.cpp
        if (be32(pack + 8) <= PACK_ROADRUNS || !pack_section(pack, PACK_ROADRUNS, &runs))
            return false;                       // an old OUTRUN.PAK: build.sh makes a new one
        cb_road_runs = (const uint16_t*)runs.rom;
    }
    pack_section(pack, PACK_Z80, &roms.z80);
    pack_section(pack, PACK_PCM, &roms.pcm);
    if (be32(pack + 8) > PACK_JROM1                       // the Japanese course, when the pack has its ROMs
        && pack_section(pack, PACK_JROM0, &roms.j_rom0))
        pack_section(pack, PACK_JROM1, &roms.j_rom1);       // (RomLoader::loaded says they are there)
    if (!ok)
        return false;

    config.load();
    omusic.load_widescreen_map("");             // CD32X: empty tile maps (no widescreen)
    config.set_fps(config.video.fps);
    if (!video.init(&roms, &config.video))
        return false;
    state = config.menu.enabled ? STATE_INIT_MENU : STATE_INIT_GAME;
    return true;
}

/* Cannonball's tick() (main.cpp) without SDL events and the menu */
uint32_t cb_prof[8], cb_prof2[8];
uint32_t (*cb_prof_now)() = 0;

void cb_tick(uint16_t pad)
{
    frame++;

    if (config.fps == 60)
        tick_frame = frame & 1;

    input.set_pad(pad);

    if (tick_frame)
    {
        oinputs.tick();
        oinputs.do_gear();
    }

    switch (state)
    {
        case STATE_GAME:
            outrun.tick(tick_frame);
            if (tick_frame) input.frame_done();
            osoundint.tick();
            break;

        case STATE_INIT_GAME:
            tick_frame = true;
            outrun.init();
            state = STATE_GAME;
            break;

        default:                                // Cannonball's menu: the 32X's is the options window
            if (state == STATE_INIT_MENU) cb_menu_return();     // (a time trial ended: its best lap, the arcade's mode)
            state = STATE_INIT_GAME;
            break;
    }
}

// ---------------------------------------------------------------- force feedback (none)
namespace forcefeedback
{
    int set(int xdirection, int force) { return 0; }
}
