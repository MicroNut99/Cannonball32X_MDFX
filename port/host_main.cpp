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
#include "engine/outrun.hpp"
#include "engine/oinitengine.hpp"
#include "engine/oroad.hpp"
#include "engine/ostats.hpp"
#include "render_cd32x.hpp"
#include <string.h>

extern uint16_t cd32x_palette[];

/* the pack holds tiles and sprites as big-endian 32-bit words (the SH2's order) */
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
    if (!cb_init(pack)) { printf("cb_init failed\n"); return 1; }
    const char* dir = argc > 3 ? argv[3] : 0;      // folder for pictures (every 2 s)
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
        if (const char* e = getenv("CB_START_LEVEL"))     // the options window's LEVEL SELECT, 10 s into the race
            if (t == 30 * 20) { outrun.start_level = (uint8_t)strtol(e, 0, 0); outrun.game_state = GS_INIT_GAME; printf("start level %s\n", e); }
        cb_tick(pad);
        render_and_check(i, (dir && i % 60 == 0) ? dir : 0);

        if (outrun.game_state != last_state || i % 30 == 0)
        {
            printf("frame %5d  state %2d  speed %4u  road_pos %6u  score %08x  time %02x  sound %02x\n",
                   i, outrun.game_state, (unsigned)(oinitengine.car_increment >> 16),
                   (unsigned)(oroad.road_pos >> 16), (unsigned)ostats.score,
                   (unsigned)ostats.time_counter, cb_last_sound);
            last_state = outrun.game_state;
        }
    }
    printf("palette slots per frame (both SH2s): max %d, average %d, colours without a slot: %d (%d frames)\n",
           colours_max, colours_n ? colours_sum / colours_n : 0, overflows, colours_n);
    return 0;
}
