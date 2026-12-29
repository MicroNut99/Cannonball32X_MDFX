/* fx_host.cpp - the PC bench of OutRun CD32X's FPGA renderer (fpga/orfx): the game runs from OUTRUN.PAK with
   a scripted pad (as port/host_main.cpp); every frame the sender (orfx_send.cpp) makes the stream, the C model
   (orfx.c) draws from it, and its 13-bit pixels are compared with Cannonball's own renderer (video.cpp's
   prepare_frame, drawn into a cleared buffer). Also: the words sent and the core's clocks (orfx_cycles).

       port/orfx/build_fx_host.sh && ./fx_host OUTRUN.PAK [frames] [folder: pictures + the stream]  */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cb_core.hpp"
#include "video.hpp"
#include "globals.hpp"
#include "frontend/config.hpp"
#include "engine/outrun.hpp"
#include "engine/oroad.hpp"
#include "engine/ostats.hpp"
#include "engine/osprites.hpp"
#include "hwvideo/hwtiles.hpp"
#include "hwvideo/hwsprites.hpp"
#include "hwvideo/hwroad.hpp"
#include "orfx_send.hpp"
#include "../../fpga/orfx/model/orfx.h"

#include "link.hpp"
bool link_xfer(const uint16_t*, uint16_t*) { return false; }   /* (one console) */
bool cb_force_ai = getenv("CB_AI") != 0;                        /* CB_AI=1: the arcade's demo driver, for long drives */

static orfx_t fx;
static uint16_t ref[ORFX_W * ORFX_H], got[ORFX_W * ORFX_H];
static FILE* stream_file;
static uint32_t nwords;

static uint32_t sec(const uint8_t* pack, int s, uint32_t* len)
{
    const uint8_t* h = pack + 12 + s * 8;
    *len = (uint32_t)(h[4] << 24 | h[5] << 16 | h[6] << 8 | h[7]);
    return (uint32_t)(h[0] << 24 | h[1] << 16 | h[2] << 8 | h[3]);
}
static void swap32(uint8_t* pack, int s)
{
    uint32_t len, off = sec(pack, s, &len);
    for (uint32_t i = 0; i < len; i += 4)
    {
        uint8_t* q = pack + off + i, t;
        t = q[0]; q[0] = q[3]; q[3] = t; t = q[1]; q[1] = q[2]; q[2] = t;
    }
}

/* faults on the bus (FX_FAULT=gap=N,pair=N,dup=N): a word in N (at random) lost / two words lost (the A17 then looks right:
   only the CHECK's count can catch it) / read twice */
static uint32_t f_gap, f_pair, f_dup, n_cmd, n_lost;
static int tog;
static uint16_t key;
static void put(uint32_t w)              /* the stream file: 32-bit big-endian entries (0x10000: SYNC) */
{
    nwords++;
    if (stream_file) { uint8_t b[4] = { (uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w }; fwrite(b, 1, 4, stream_file); }
    if (w & ORFX_SYNC_WORD) { tog = 0; key = 0; orfx_sync(&fx); return; }
    tog ^= 1;
    key = (uint16_t)(key + ORFX_KEY_STEP);
    w = (w ^ key) & 0xffff;
    n_cmd++;
    static int skip = 0;
    if (skip) { skip--; n_lost++; return; }
    static uint32_t rnd = 12345;            /* (random, 1 in N on average) */
    auto one_in = [](uint32_t n) { rnd = rnd * 1103515245u + 12345u; return n && (rnd >> 8) % n == 0; };
    if (one_in(f_gap)) { n_lost++; return; }
    if (one_in(f_pair)) { skip = 1; n_lost++; return; }
    orfx_cmd(&fx, tog, (uint16_t)w);
    if (one_in(f_dup)) orfx_cmd(&fx, tog, (uint16_t)w);
}
static bool state(OrfxState* s)          /* the core's status words 2, 3, 7 (the model is idle at once) */
{
    s->status = (uint16_t)((fx.bad ? 0x200 : 0) | (fx.gap ? 0x400 : 0) | 0x40 | 0x20 | fx.shown << 4 | 4);
    s->frames = (uint16_t)fx.frames;
    s->checks = fx.n_chk;
    return true;
}

static void reference()
{
    memset(ref, 0, sizeof(ref));
    video.pixels = ref;
    if (!video.enabled) return;
    video.tile_layer->update_tile_values();
    (hwroad.*hwroad.render_background)(ref);
    video.tile_layer->render_tile_layer(ref, 1, 0);
    video.tile_layer->render_tile_layer(ref, 0, 0);
    if (!config.engine.fix_bugs || oroad.horizon_base != ORoad::HORIZON_OFF)
        (hwroad.*hwroad.render_foreground)(ref);
    video.sprite_layer->render(8);
    video.tile_layer->render_text_layer(ref, 1);
}

static void ppm(const char* dir, int n, const uint8_t* pic, const uint16_t* pal)
{
    char name[256];
    snprintf(name, sizeof(name), "%s/fx%05d.ppm", dir, n);
    FILE* f = fopen(name, "wb");
    fprintf(f, "P6 %d %d 255\n", ORFX_W, ORFX_H);
    for (int i = 0; i < ORFX_W * ORFX_H; i++)
    {
        uint16_t c = pal[pic[i]];
        uint8_t rgb[3] = { (uint8_t)((c & 31) << 3), (uint8_t)(((c >> 5) & 31) << 3), (uint8_t)(((c >> 10) & 31) << 3) };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

int main(int argc, char** argv)
{
    if (argc < 2) { printf("usage: fx_host OUTRUN.PAK [frames] [folder]\n"); return 1; }
    FILE* f = fopen(argv[1], "rb");
    if (!f) { printf("can't open %s\n", argv[1]); return 1; }
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* pack = (uint8_t*)malloc(len);
    if (fread(pack, 1, len, f) != (size_t)len) return 1;
    fclose(f);
    int frames = argc > 2 ? atoi(argv[2]) : 30 * 120;
    const char* dir = argc > 3 ? argv[3] : 0;

    /* the core's graphics: big-endian, as the packer puts them in banks 16+ */
    uint32_t sl, tl, rl;
    uint32_t so = sec(pack, PACK_SPRITES, &sl), to = sec(pack, PACK_TILES, &tl), ro = sec(pack, PACK_ROADS, &rl);
    uint8_t* gs = (uint8_t*)malloc(sl); memcpy(gs, pack + so, sl);
    uint8_t* gt = (uint8_t*)malloc(tl); memcpy(gt, pack + to, tl);
    uint8_t* gr = (uint8_t*)malloc(0x10000); orfx_road_pack(pack + ro, gr);
    orfx_init(&fx, gs, gt, gr);
    if (dir)
    {
        char name[256]; snprintf(name, sizeof(name), "%s/stream.bin", dir);
        stream_file = fopen(name, "wb");
        snprintf(name, sizeof(name), "%s/gfx_sprites.bin", dir); FILE* g = fopen(name, "wb"); fwrite(gs, 1, sl, g); fclose(g);
        snprintf(name, sizeof(name), "%s/gfx_tiles.bin", dir);   g = fopen(name, "wb"); fwrite(gt, 1, tl, g); fclose(g);
        snprintf(name, sizeof(name), "%s/gfx_road.bin", dir);    g = fopen(name, "wb"); fwrite(gr, 1, 0x10000, g); fclose(g);
    }

    swap32(pack, PACK_TILES);
    swap32(pack, PACK_SPRITES);
    {
        uint32_t l, o = sec(pack, PACK_ROADRUNS, &l);
        for (uint32_t i = 0; i < l; i += 2) { uint8_t t = pack[o + i]; pack[o + i] = pack[o + i + 1]; pack[o + i + 1] = t; }
    }
    if (!cb_init(pack)) { printf("cb_init failed\n"); return 1; }
    if (const char* e = getenv("FX_FAULT"))
        for (const char* p = e; p && *p; p = strchr(p, ','), p = p ? p + 1 : 0)
        {
            uint32_t v = (uint32_t)atoi(strchr(p, '=') ? strchr(p, '=') + 1 : "0");
            if (!strncmp(p, "gap", 3)) f_gap = v; else if (!strncmp(p, "pair", 4)) f_pair = v; else if (!strncmp(p, "dup", 3)) f_dup = v;
        }
    fx.line13 = got;
    orfx_bind(put, 0, state);
    orfx_mark_all();
    /* SUM (kit 13). The graphics: what the game works out from the pack against the model's own sum of its copy */
    const uint32_t gfx_want = orfx_gfx_sum(gs, gt, pack + ro), gfx_core = orfx_sum(&fx, ORFX_SUM_GFX);
    printf("the graphics' sum: the game's %08x, the core's %08x%s\n", gfx_want, gfx_core, gfx_want == gfx_core ? "" : "  DIFFER");
    int sum_k = -1;                         /* a page of tile RAM to ask the core for, and what it must answer */
    uint32_t sum_want = 0, sums = 0, sum_bad = 0, sum_lost = 0, page_bad = 0;
    uint32_t skipped = 0, rle_frames = 0, rle_worst = 0, rle_ovf = 0;
    uint64_t rle_words = 0;
    bool sent = false;

    uint32_t worst_cyc = 0, sum_cyc = 0, worst_words = 0, sum_words = 0, bad_frames = 0, worst_slots = 0, ovf = 0;
    int worst_cyc_frame = 0, worst_words_frame = 0;
    for (int i = 0; i < frames; i++)
    {
        uint16_t pad = 0;
        int t = i - 30 * 40;
        if (t >= 0 && t < 10)       pad = 0x0080;
        if (t > 30 * 3 && t < 30 * 5 && (t & 8)) pad = 0x0080;
        if (t > 30 * 8)             pad = 0x0010;
        if (t > 30 * 12 && ((t / 30) % 6) == 0) pad |= 0x0004;
        if (const char* e = getenv("CB_START_LEVEL"))      /* a race from that stage, at frame 1200 */
            if (t == 0) { outrun.start_level = (uint8_t)strtol(e, 0, 0); ostats.credits = 1; outrun.game_state = GS_INIT_GAME; }
        cb_tick(pad);

        nwords = 0;
        if (sent && orfx_frame_done() < 0) { printf("frame %d: the core lost\n", i); return 3; }
        if (sum_k >= 0)                     /* as the game: the core idle after the frame, before the next stream */
        {
            bool made = false;
            for (int tries = 0; tries < 3 && !made; tries++)
            {
                const uint16_t n0 = fx.n_sum;
                orfx_sum_ask(sum_k);
                made = orfx_sum_done() == 1 && fx.sum_k == sum_k && fx.n_sum == ((n0 + 1) & 0x7ff);
            }
            sums++;
            if (!made) sum_lost++;
            else if (fx.sum_q != sum_want) { if (sum_bad++ < 5) printf("frame %d: SUM %d: the core %08x, the game %08x\n", i, sum_k, fx.sum_q, sum_want); }
            sum_k = -1;
        }
        int fr0 = fx.frames;
        /* run-length pictures (FX_RLE=0: none), every 16th frame a plain one so the benches see both */
        static const bool rle_on = !(getenv("FX_RLE") && atoi(getenv("FX_RLE")) == 0);
        const int rle = rle_on && (i & 15) != 15;
        if (!orfx_send_frame((i & 1) | rle << 1)) { printf("frame %d: the core could not be brought in step\n", i); return 3; }
        sent = true;
        for (int k = 0; k < 16; k++)        /* nothing waits to be sent: every page's sum is the core's (the marks) */
            if (orfx_tile_sum(k) != orfx_sum(&fx, k)) { if (page_bad++ < 5) printf("frame %d: tile RAM page %d is not the core's\n", i, k); }
        if ((i & 7) == 7) { sum_k = (i >> 3) & 15; sum_want = orfx_tile_sum(sum_k); }
        reference();
        if (fx.frames == fr0) { skipped++; continue; }   /* not drawn (a word lost): the next frame again */
        int diffs = 0, first = -1;
        for (int p = 0; p < ORFX_W * ORFX_H; p++)
            if ((ref[p] & 0x1fff) != got[p]) { if (first < 0) first = p; diffs++; }
        if (fx.lt[i & 1][225] & 1)              /* a run-length picture: as the 32X shows it, against the slots */
        {
            static uint32_t rle_bad = 0;
            const uint8_t* pc = fx.pic[i & 1];
            rle_frames++; rle_words += fx.lt[i & 1][224];
            if (fx.lt[i & 1][224] > rle_worst) rle_worst = fx.lt[i & 1][224];
            for (int y = 0; y < ORFX_H && !(fx.lt[i & 1][225] & 2); y++)
            {
                uint32_t a = fx.lt[i & 1][y];
                for (int x = 0; x < ORFX_W; )
                {
                    uint32_t w = (uint32_t)(pc[2 * a] << 8 | pc[2 * a + 1]); a++;
                    for (uint32_t k = 0; k <= (w >> 8) && x < ORFX_W; k++, x++)
                        if ((w & 0xff) != fx.rawpic[y * ORFX_W + x]) { diffs++; if (rle_bad++ < 5) printf("frame %d: run-length picture wrong at x %d y %d\n", i, x, y); }
                }
                if (a != (y == ORFX_H - 1 ? fx.lt[i & 1][224] : fx.lt[i & 1][y + 1]) && rle_bad++ < 5)
                    { diffs++; printf("frame %d: line %d of the run-length picture does not end where the next starts\n", i, y); }
            }
            if (fx.lt[i & 1][225] & 2) rle_ovf++;
        }
        {   /* the picture's sum (kit 12): added up as the slave SH2 does it (32-bit numbers from the cart, big-endian),
               against the model's (line table words 226-227, flags bit 2) */
            static uint32_t sum_bad = 0;
            const uint8_t* pc = fx.pic[i & 1];
            const uint32_t n = fx.lt[i & 1][ORFX_LT_WORDS];
            uint32_t sum = 0, k = 0;
            for (; k + 1 < n; k += 2) sum += (uint32_t)pc[2 * k] << 24 | (uint32_t)pc[2 * k + 1] << 16 | (uint32_t)pc[2 * k + 2] << 8 | pc[2 * k + 3];
            if (n & 1) sum += ((uint32_t)pc[2 * k] << 8 | pc[2 * k + 1]) << 16;
            const uint32_t want = (uint32_t)fx.lt[i & 1][ORFX_LT_SUM] << 16 | fx.lt[i & 1][ORFX_LT_SUM + 1];
            if (!(fx.lt[i & 1][ORFX_LT_FLAGS] & ORFX_LTF_SUM) || sum != want)
                { diffs++; if (sum_bad++ < 5) printf("frame %d: the picture's sum %08x, the line table says %08x\n", i, sum, want); }
        }
        if (diffs)
        {
            bad_frames++;
            if (bad_frames <= 10)
                printf("frame %5d: %d pixels differ, first at x %d y %d: Cannonball %04x, the model %04x\n",
                       i, diffs, first % ORFX_W, first / ORFX_W, ref[first], got[first]);
        }
        uint32_t cyc = orfx_cycles(&fx);
        {   /* the workload, for sizing the RTL: worst of each count */
            static uint32_t mx[10]; static const char* nm[10] = {"road_words","tile_words","map_words","spr_scan",
                "spr_lines","spr_words","spr_nibbles","spr_pixels","new_colours","hash_probes"};
            uint32_t* v = (uint32_t*)&fx.n;
            for (int k = 0; k < 10; k++) if (v[k] > mx[k]) mx[k] = v[k];
            if (i == frames - 1) for (int k = 0; k < 10; k++) printf("  worst %-12s %u\n", nm[k], mx[k]);
            static uint64_t sm[10]; for (int k = 0; k < 10; k++) sm[k] += v[k];
            if (i == frames - 1) for (int k = 0; k < 10; k++) printf("  avg   %-12s %llu\n", nm[k], (unsigned long long)(sm[k] / frames));
        }
        sum_cyc += cyc; if (cyc > worst_cyc) { worst_cyc = cyc; worst_cyc_frame = i; }
        sum_words += nwords; if (nwords > worst_words && i > 0) { worst_words = nwords; worst_words_frame = i; }
        int b = i & 1;
        if ((uint32_t)fx.slots[b] > worst_slots) worst_slots = (uint32_t)fx.slots[b];
        ovf += (uint32_t)fx.overflow[b];
        if (dir && i % 60 == 0) ppm(dir, i, fx.pic[b], fx.slotpal[b]);
        if (i % 150 == 0)
            printf("frame %5d state %2d  words %5u (tile %u text %u pal %u spr %u road %u)  core %.1f ms  slots %d\n",
                   i, outrun.game_state, nwords, orfx_stats.tile, orfx_stats.text, orfx_stats.pal, orfx_stats.spr,
                   orfx_stats.road, cyc / 50000.0, fx.slots[b]);
    }
    printf("\n%d frames: %u differ from Cannonball\n", frames, bad_frames);
    printf("the core's time (estimate, 50 MHz): average %.1f ms, worst %.1f ms (frame %d)\n",
           sum_cyc / 50000.0 / frames, worst_cyc / 50000.0, worst_cyc_frame);
    printf("words sent a frame: average %u, worst %u (frame %d, not the first)\n", sum_words / frames, worst_words, worst_words_frame);
    printf("palette slots: worst %u of 253, colours without a slot %u\n", worst_slots, ovf);
    printf("run-length pictures: %u frames, %llu words a frame on average, %u the most (a plain one: 35840), %u did not fit\n",
           rle_frames, (unsigned long long)(rle_frames ? rle_words / rle_frames : 0), rle_worst, rle_ovf);
    printf("bus: %u words lost (gap=%u pair=%u dup=%u), %u read twice; units failed %u, frames not drawn %u; "
           "units %u, sent again %u\n", n_lost, f_gap, f_pair, f_dup, fx.n_dup, fx.n_bad, skipped,
           orfx_n_units, orfx_n_retry);
    printf("SUM: %u pages asked, %u wrong, %u not made (the unit wrong 3 times); tile RAM pages not the core's after a "
           "frame: %u; the graphics %s\n", sums, sum_bad, sum_lost, page_bad, gfx_want == gfx_core ? "right" : "WRONG");
    if (stream_file) fclose(stream_file);
    return (bad_frames || sum_bad || page_bad || gfx_want != gfx_core) ? 2 : 0;
}
