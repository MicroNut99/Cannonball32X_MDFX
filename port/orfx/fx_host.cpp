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
#include "hwvideo/hwtiles.hpp"
#include "hwvideo/hwsprites.hpp"
#include "hwvideo/hwroad.hpp"
#include "orfx_send.hpp"
#include "../../fpga/orfx/model/orfx.h"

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
    s->status = (uint16_t)((fx.bad ? 0x200 : 0) | (fx.gap ? 0x400 : 0) | fx.shown << 4 | 4);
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
    uint32_t skipped = 0;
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
        cb_tick(pad);

        nwords = 0;
        if (sent && orfx_frame_done() < 0) { printf("frame %d: the core lost\n", i); return 3; }
        int fr0 = fx.frames;
        if (!orfx_send_frame(i & 1)) { printf("frame %d: the core could not be brought in step\n", i); return 3; }
        sent = true;
        reference();
        if (fx.frames == fr0) { skipped++; continue; }   /* not drawn (a word lost): the next frame again */
        int diffs = 0, first = -1;
        for (int p = 0; p < ORFX_W * ORFX_H; p++)
            if ((ref[p] & 0x1fff) != got[p]) { if (first < 0) first = p; diffs++; }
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
    printf("bus: %u words lost (gap=%u pair=%u dup=%u), %u read twice; units failed %u, frames not drawn %u; "
           "units %u, sent again %u\n", n_lost, f_gap, f_pair, f_dup, fx.n_dup, fx.n_bad, skipped,
           orfx_n_units, orfx_n_retry);
    if (stream_file) fclose(stream_file);
    return bad_frames ? 2 : 0;
}
