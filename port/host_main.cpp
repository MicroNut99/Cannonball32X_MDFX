/***************************************************************************
    CD32X port - PC test build (no picture, no sound).

    Runs the same engine + port layer as the 32X build, from OUTRUN.PAK, with a
    scripted pad: attract mode, then Start, then drive (accelerate, steer a bit).
    Prints the game state every second, and writes the final state for checking.

        port/build_host.sh  &&  ./cb_host OUTRUN.PAK [frames] [picture folder]
***************************************************************************/
#include <stdio.h>
#include <stdlib.h>
#include "cb_core.hpp"
#include "engine/osprites.hpp"
#include "engine/oinitengine.hpp"
#include "engine/oroad.hpp"
#include "../port/32x/pwm_sound.hpp"
#include "roms.hpp"
#include "engine/audio/osoundint.hpp"
#include "engine/outrun.hpp"
#include "engine/oinitengine.hpp"
#include "engine/oroad.hpp"
#include "engine/ostats.hpp"
#include "engine/ocrash.hpp"
#include "render_cd32x.hpp"
#include <string.h>
#include "frontend/config.hpp"
#include "video.hpp"
#include "hwvideo/hwsprites.hpp"

extern uint16_t cd32x_palette[];

#ifndef main                                        /* (port/link_test.cpp includes this file) */
#include "link.hpp"
bool link_xfer(const uint16_t*, uint16_t*) { return false; }
bool cb_force_ai = getenv("CB_AI") != 0;                /* the arcade's demo driver, for long drives */
#endif

/* the pack holds tiles and sprites as big-endian 32-bit words (the SH2's order) */
extern int cb_scan_full, cb_scan_row;
static const uint32_t* gSprData;
static void swap32(uint8_t* pack, int section)
{
    const uint8_t* h = pack + 12 + section * 8;
    uint32_t off = (h[0] << 24) | (h[1] << 16) | (h[2] << 8) | h[3];
    uint32_t len = (h[4] << 24) | (h[5] << 16) | (h[6] << 8) | h[7];
    for (uint32_t i = 0; i < len; i += 4)
    {
        uint8_t* q = pack + off + i, t;
        t = q[0]; q[0] = q[3]; q[3] = t; t = q[1]; q[1] = q[2]; q[2] = t;
    }
}

static uint8_t  band[S16_WIDTH * 16];
static uint16_t frame[S16_WIDTH * S16_HEIGHT];        // 13-bit colours, rebuilt from the slots
static Cd32xColours col[2];
static int colours_max = 0, colours_sum = 0, colours_n = 0, overflows = 0;

static uint16_t to555(uint16_t pix)          /* bit 12 = shadow: half brightness */
{
    uint16_t c = cd32x_palette[pix & 0xfff];
    return (pix & 0x1000) ? (uint16_t)((c >> 1) & 0x3def) : c;
}

/* as on the 32X: master draws bands from the top (slots 1 up), slave from the bottom
   (slots 253 down); here one after the other, alternating */
static void render_and_check(int n, const char* dir)
{
    Cd32xRender::begin_frame();
    Cd32xRender::colours_begin(&col[0], 1, 1, &col[1].next);
    Cd32xRender::colours_begin(&col[1], 253, -1, &col[0].next);
    int top = 0, bottom = S16_HEIGHT / 16 - 1;
    for (int turn = 0; top <= bottom; turn ^= 1)
    {
        int who = turn, b = who == 0 ? top++ : bottom--;
        Cd32xRender::render_band(&col[who], band, b * 16, b * 16 + 16);
        for (int i = 0; i < S16_WIDTH * 16; i++)
            frame[b * 16 * S16_WIDTH + i] = col[who].used[band[i]];
    }
    int count = (col[0].next - 1) + (253 - col[1].next);
    overflows += col[0].overflow + col[1].overflow;
    col[0].overflow = col[1].overflow = 0;
    if (count > colours_max) colours_max = count;
    colours_sum += count; colours_n++;

    if (dir && getenv("CB_SPRCHK"))             // the sprites alone as Cannonball's own hwsprites::render draws them
    {                                           // (s<frame>.ppm: a colour per sprite pixel value; black: no sprite)
        static uint16_t px[S16_WIDTH * S16_HEIGHT];
        memset(px, 0, sizeof px);
        video.pixels = px;
        for (int pr = 1; pr <= 8; pr <<= 1) video.sprite_layer->render((uint8_t)pr);
        char name[256];
        snprintf(name, sizeof(name), "%s/s%05d.ppm", dir, n);
        FILE* f = fopen(name, "wb");
        fprintf(f, "P6 %d %d 255\n", S16_WIDTH, S16_HEIGHT);
        for (int i = 0; i < S16_WIDTH * S16_HEIGHT; i++)
        {
            const uint16_t v = px[i];
            const uint8_t rgb[3] = { (uint8_t)(v ? 64 + (v * 37 & 191) : 0), (uint8_t)(v ? 64 + (v * 91 & 191) : 0), (uint8_t)(v ? 64 + ((v >> 4) * 53 & 191) : 0) };
            fwrite(rgb, 1, 3, f);
        }
        fclose(f);
    }
    if (dir)
    {
        char name[256];
        snprintf(name, sizeof(name), "%s/f%05d.ppm", dir, n);
        FILE* f = fopen(name, "wb");
        fprintf(f, "P6 %d %d 255\n", S16_WIDTH, S16_HEIGHT);
        for (int i = 0; i < S16_WIDTH * S16_HEIGHT; i++)
        {
            uint16_t c = to555(frame[i]);
            uint8_t rgb[3] = { (uint8_t)((c & 31) << 3), (uint8_t)(((c >> 5) & 31) << 3), (uint8_t)(((c >> 10) & 31) << 3) };
            fwrite(rgb, 1, 3, f);
        }
        fclose(f);
    }
}

void cb_sound_command(uint8_t cmd)          /* the game's sound command: the music's to the CD (not here), the rest to OSound */
{
    cb_last_sound = cmd;
    if (cmd != 0x81 && cmd != 0x82 && cmd != 0x83 && cmd != 0x85 && cmd != 0xA5 && cmd != 0x80)
        pwm_sound_command(cmd);
}

int main(int argc, char** argv)
{
    if (argc < 2) { printf("usage: cb_host OUTRUN.PAK [frames]\n"); return 1; }
    FILE* f = fopen(argv[1], "rb");
    if (!f) { printf("can't open %s\n", argv[1]); return 1; }
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* pack = (uint8_t*)malloc(len);
    if (fread(pack, 1, len, f) != (size_t)len) return 1;
    fclose(f);

    swap32(pack, PACK_TILES);
    swap32(pack, PACK_SPRITES);
    {   /* road runs: big-endian 16-bit words */
        const uint8_t* h = pack + 12 + PACK_ROADRUNS * 8;
        uint32_t off = (h[0] << 24) | (h[1] << 16) | (h[2] << 8) | h[3];
        uint32_t len = (h[4] << 24) | (h[5] << 16) | (h[6] << 8) | h[7];
        for (uint32_t i = 0; i < len; i += 2) { uint8_t t = pack[off + i]; pack[off + i] = pack[off + i + 1]; pack[off + i + 1] = t; }
    }
    { const uint8_t* h = pack + 12 + PACK_SPRITES * 8; gSprData = (const uint32_t*)(pack + ((h[0] << 24) | (h[1] << 16) | (h[2] << 8) | h[3])); }
    if (!cb_init(pack)) { printf("cb_init failed\n"); return 1; }
    if (const char* c = getenv("CB_CFG"))           // the options window's settings: jap proto arcadeobj keepbugs timerfix time0-3 cont
    {
        engine_settings_t& e = config.engine;
        if (strstr(c, "jap"))      e.jap = roms.j_rom0.loaded ? 1 : 0;
        if (strstr(c, "proto"))    e.prototype = 1;
        if (strstr(c, "arcadeobj")) e.level_objects = 0;
        if (strstr(c, "keepbugs")) e.fix_bugs = e.fix_bugs_backup = false;
        if (strstr(c, "timerfix")) e.fix_timer = true;
        if (const char* t = strstr(c, "time")) if (t[4] >= '0' && t[4] <= '3') e.dip_time = t[4] - '0';
        outrun.select_course(e.jap != 0, e.prototype != 0);
        printf("cfg %s: jap %d proto %d objects %d bugs %d timer %d time %d\n", c, e.jap, e.prototype, e.level_objects,
               e.fix_bugs, e.fix_timer, e.dip_time);
    }
    const char* dir = argc > 3 ? argv[3] : 0;      // folder for pictures (every 2 s)
    int frames = argc > 2 ? atoi(argv[2]) : 30 * 120;

    /* CB_SOUND_WAV=out.wav: the 32X's PWM sound (port/32x/pwm_sound.cpp: OSound + the SegaPCM mixer), 16 kHz mono */
    FILE* wav = getenv("CB_SOUND_WAV") ? fopen(getenv("CB_SOUND_WAV"), "wb") : 0;
    uint32_t wav_n = 0; double ticks = 0; int peak_s = 0;
    if (wav) { uint8_t h[44] = {0}; fwrite(h, 1, 44, wav); pwm_sound_setup(roms.pcm.rom, roms.pcm.length); }
    int last_state = -1;
    for (int i = 0; i < frames; i++)
    {
        uint16_t pad = 0;
        int t = i - 30 * 40;                        // 40 s of attract mode, then play
        if (t >= 0 && t < 10)       pad = 0x0080;   // Start
        if (t > 30 * 3 && t < 30 * 5 && (t & 8)) pad = 0x0080;   // Start again (music select)
        if (t > 30 * 8)             pad = 0x0010;   // B: accelerate
        if (t > 30 * 12 && ((t / 30) % 6) == 0) pad |= 0x0004;  // steer left now and then
        if (const char* e = getenv("CB_START_LEVEL"))     // the options window's LEVEL SELECT, 10 s into the race
            if (t == 30 * 20) { outrun.start_level = (uint8_t)strtol(e, 0, 0); outrun.game_state = GS_INIT_GAME; printf("start level %s\n", e); }
        if (getenv("CB_STRAIGHT") && t > 30 * 8) pad = 0x0010;       /* gas only: into the first tree */
        cb_tick(pad);
        const bool crash = (osprites.jump_table[OSprites::SPRITE_CRASH].control & OSprites::ENABLE) != 0;
        if (getenv("CB_CRASHLOG") && crash)
        {
            const oentry& c = osprites.jump_table[OSprites::SPRITE_CRASH]; const oentry& f = osprites.jump_table[OSprites::SPRITE_FERRARI];
            printf("rp %d roady %d,%d | ", c.road_priority, oroad.road_y[oroad.road_p0 + 0x280], oroad.road_y[oroad.road_p0 + 0x281]); printf("tick %d gs %d crash: ctl %02x x %d y %d zoom %d pr %d addr %x cnt %d | ferrari ctl %02x x %d y %d | state %d speed %d carx %d\n", i, outrun.game_state, c.control, c.x, c.y, c.zoom, c.priority, c.addr, c.counter, f.control, f.x, f.y, ocrash.crash_state, (int)(oinitengine.car_increment >> 16), oinitengine.car_x_pos);
        }
        if (getenv("CB_CRASHPICS")) { render_and_check(i, dir && crash && i % 3 == 0 ? dir : 0); continue; }
        if (getenv("CB_SCAN"))              /* every sprite of every tick: left out, or its picture empty? */
        {
            static int empty = 0, drawn = 0, crashes = 0, most = 0;
            static bool was = false;
            if (crash && !was) crashes++;
            was = crash;
            if (osprites.sprite_count > most) most = osprites.sprite_count;
            for (int k = 0; k < osprites.sprite_count; k++)
            {
                const uint16_t* d = osprites.sprite_entries[k].data;
                if (d[0] & 0x4000) continue;                        /* (hidden) */
                const int h = (d[5] >> 8) + 1, bank = (d[0] >> 9) & 7;
                const uint32_t* s = gSprData + 0x10000 * (bank & 3);
                int pitch = (int16_t)((d[2] >> 1) | ((d[4] & 0x1000) << 3)) >> 8;
                bool some = bank < 4;
                if (some)
                {
                    some = false;
                    uint16_t a = d[1]; const int dir = (d[4] & 0x4000) ? 1 : -1;
                    for (int y = 0; y < h && !some; y++, a += pitch)
                        for (int x = 0; x < 64; x++)
                        {
                            const uint32_t w = s[(uint16_t)(a + dir * x)];
                            for (int q = 0; q < 8; q++) { const int v = (w >> (q * 4)) & 15; if (v && v != 15) some = true; }
                            if (some || ((dir > 0 ? w : w >> 24) & (dir > 0 ? 0xf0 : 0x0f)) == (dir > 0 ? 0xf0u : 0x0fu)) break;
                        }
                }
                drawn++;
                if (!some && empty++ < 12) printf("  tick %d stage %d: sprite entry %d (jump %d) bank %d offset %04x, %d lines from y %d: nothing in it\n", i, ostats.cur_stage, k, osprites.sprite_entries[k].scratch, bank, d[1], h, (d[0] & 0x1ff) - 256);
            }
            if (i == frames - 1) printf("scan: %d sprites drawn, %d crashes, at most %d in a tick, %d empty, %d over the total, %d over a depth's 14\n",
                                        drawn, crashes, most, empty, cb_scan_full, cb_scan_row);
            continue;
        }
        render_and_check(i, (dir && i % 60 == 0) ? dir : 0);
        if (wav)
        {
            pwm_sound_engine(osoundint.engine_data);
            for (ticks += 125.0 / 30; ticks >= 1; ticks--)
            {
                int16_t b[128]; int p = pwm_host_block(b);
                if (p > peak_s) peak_s = p;
                fwrite(b, 2, 128, wav); wav_n += 128;
            }
            if (i % 30 == 0) { printf("  sound: peak %d (the PWM's clip 357)\n", peak_s); peak_s = 0; }
        }

        if (getenv("CB_CHECKPOINT"))                  // the checkpoint sign (function 6) and the marker
        {
            static int lastMark = 0, lastSign = -1;
            int sign = -1;
            for (int k = 0; k < osprites.no_sprites; k++)
                if (osprites.jump_table[k].function_holder == 6 && (osprites.jump_table[k].control & OSprites::ENABLE))
                    sign = (int)(osprites.jump_table[k].z >> 16);
            if ((sign >= 0) != (lastSign >= 0) || oinitengine.checkpoint_marker != lastMark || (sign >= 0 && i % 10 == 0))
                printf("  cp: frame %d sign z %d marker %d time %02x stage %d road_pos %u\n", i, sign,
                       oinitengine.checkpoint_marker, ostats.time_counter, ostats.cur_stage, (unsigned)(oroad.road_pos >> 16));
            lastMark = oinitengine.checkpoint_marker; lastSign = sign;
        }
        if (outrun.game_state != last_state || i % 30 == 0)
        {
            printf("frame %5d  state %2d  speed %4u  road_pos %6u  score %08x  time %02x  stage %d  sound %02x\n",
                   i, outrun.game_state, (unsigned)(oinitengine.car_increment >> 16),
                   (unsigned)(oroad.road_pos >> 16), (unsigned)ostats.score,
                   (unsigned)ostats.time_counter, ostats.cur_stage, cb_last_sound);
            last_state = outrun.game_state;
        }
    }
    if (wav)
    {
        uint32_t d = wav_n * 2; uint8_t h[44] = {'R','I','F','F'};
        uint32_t v[] = { 36 + d }; memcpy(h + 4, v, 4); memcpy(h + 8, "WAVEfmt ", 8);
        uint32_t f[] = { 16 }; memcpy(h + 16, f, 4); uint16_t t[] = { 1, 1 }; memcpy(h + 20, t, 4);
        uint32_t r[] = { 16000, 32000 }; memcpy(h + 24, r, 8); uint16_t b[] = { 2, 16 }; memcpy(h + 32, b, 4);
        memcpy(h + 36, "data", 4); memcpy(h + 40, &d, 4);
        fseek(wav, 0, SEEK_SET); fwrite(h, 1, 44, wav); fclose(wav);
    }
    printf("palette slots per frame (both SH2s): max %d, average %d, colours without a slot: %d (%d frames)\n",
           colours_max, colours_n ? colours_sum / colours_n : 0, overflows, colours_n);
    return 0;
}
