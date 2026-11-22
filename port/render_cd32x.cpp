/***************************************************************************
    CD32X: Cannonball's frame drawn in horizontal bands, straight into 32X
    palette slots.

    Upstream (video.cpp prepare_frame) draws the whole 320x224 frame into a
    16-bit buffer of 143 KB - more than half of the 32X's 256 KB of RAM.  Here
    the same layers are drawn, in the same order and with the same pixel
    rules, into one band of lines at a time.  Pixels are 8-bit 32X palette
    slots (Cd32xColours): a System 16 colour gets a slot the first time it is
    drawn, so a finished band is copied to the frame buffer as it is.

    Per frame (begin_frame): the tile layers' visible tiles are collected once.
    Per band (render_band): road background, background tiles, foreground
    tiles, road foreground, sprites, text - clipped to the band.

    Road, tile and sprite drawing follows upstream (hwroad.cpp, hwtiles.cpp,
    hwsprites.cpp, lores paths) with a y range added; sprites jump straight to
    their first line in the band.  M3b: the road is drawn as runs of equal
    pixels (tables built on the PC, tools/pack_outrun.py) instead of reading
    every pixel from the cart; upstream's pixel results are the same.

    Based on Cannonball, Copyright Chris White.  See license.txt for details.
***************************************************************************/
#include <string.h>
#include "render_cd32x.hpp"
#include "cb_core.hpp"
#include "video.hpp"
#include "globals.hpp"
#include "frontend/config.hpp"
#include "engine/oroad.hpp"
#include "hwvideo/hwtiles.hpp"
#include "hwvideo/hwsprites.hpp"
#include "hwvideo/hwroad.hpp"

#define W S16_WIDTH
#define H S16_HEIGHT

/* The drawing loops run from SDRAM (crt0 copies .data there), not from the cart.
   No signed or variable shifts in them: the SH2 shifts only by 1, 2, 8 or 16 in one
   instruction, GCC turns the others into library calls. */
#if defined(__32X__) && CB_FX
#define FAST __attribute__((noinline))   /* V26: the FPGA draws - the SH2s' own renderer (the fallback) runs from the
                                            cart, and its 9.8 KB of SDRAM is the engine's road code's now */
#elif defined(__32X__)
#define FAST __attribute__((section(".data.fast"), noinline))
#else
#define FAST
#endif

extern uint16_t cd32x_palette[];         // port/video_cd32x.cpp: the game's palette, BGR555

uint32_t cd32x_stage_time[6];            // profiler (main_32x.cpp)
uint32_t (*cd32x_clock)() = 0;

struct TileDraw { int16_t x; uint16_t code, pal; };
struct TileRow  { int16_t y; uint16_t first, count; };    // one map row: same y for all its tiles

enum { L_BG, L_FG, L_TEXT, L_COUNT, MAX_TILES = 1280, MAX_ROWS = 64 };
static TileDraw gTiles[L_COUNT][MAX_TILES];
static TileRow  gRows[L_COUNT][MAX_ROWS];                 // M3c: a band looks only at its rows
static int gRowCount[L_COUNT];
static bool gRoadFg;
static uint8_t road1_wins[2][64];        // road foreground: does road 1 win? (begin_frame)

// ----------------------------------------------------------------------- colours
FAST static uint16_t to32x(uint32_t pix)
{
    uint16_t c = cd32x_palette[pix & 0xfff];
    if (pix & 0x1000) c = (uint16_t)((c >> 1) & 0x3def);    // shadow: half brightness
    return c ? c : 0x0400;                                   // 0x0000 is see-through: black = 0x0400
}

FAST uint32_t Cd32xRender::slot_slow(Cd32xColours* c, uint32_t pix)
{
    int32_t s = c->next;
    int32_t other = *c->other;                               // the other SH2's next free slot
    bool full = (c->step > 0) ? (s >= other || s > 253) : (s <= other || s < 1);
    if (full)
    {
        c->overflow++;
        s = (s == c->first) ? c->first : s - c->step;      // the last slot it got
        return (uint32_t)s;
    }
    /* OutRun's palette has many entries with the same colour: they share a slot */
    uint32_t col = to32x(pix);
    uint32_t h = ((col * 40503u) >> 16) & 511;             // fixed shifts only
    while (c->hash[h])
    {
        uint32_t t = c->hash[h];
        if (c->pal[t] == col) { c->map[pix] = (uint8_t)t; return t; }
        h = (h + 1) & 511;
    }
    c->hash[h] = (uint8_t)s;
    c->map[pix] = (uint8_t)s;
    c->used[s] = (uint16_t)pix;
    c->pal[s] = (uint16_t)col;
    c->next = s + c->step;
    return (uint32_t)s;
}

static inline uint32_t SLOT(Cd32xColours* c, uint32_t pix)
{
    uint32_t s = c->map[pix];
    return s ? s : Cd32xRender::slot_slow(c, pix);
}

void Cd32xRender::colours_begin(Cd32xColours* c, int32_t first, int32_t step, volatile int32_t* other)
{
    /* forget last picture's slots: every map entry may point at one (shared colours) */
    for (int32_t i = 0; i < 0x2000; i += 4) *(uint32_t*)&c->map[i] = 0;
    for (int32_t i = 0; i < 512; i += 4) *(uint32_t*)&c->hash[i] = 0;
    c->first = first;
    c->next = first;
    c->step = step;
    c->other = other;
}

static inline void fill8(uint8_t* d, uint32_t n, uint32_t v)
{
    while (n && ((uintptr_t)d & 3)) { *d++ = (uint8_t)v; n--; }
    uint32_t w = v * 0x01010101u;
    uint32_t* d4 = (uint32_t*)d;
    while (n >= 4) { *d4++ = w; n -= 4; }
    d = (uint8_t*)d4;
    while (n) { *d++ = (uint8_t)v; n--; }
}

// ------------------------------------------------------------------------- tiles
/* hwtiles::render_tile_layer's tile selection, kept as a list.  M3b: the screen position
   is worked out first, so the 2/3 of the map that is off screen costs almost nothing. */
void Cd32xRender::collect_tile_layer(hwtiles* t, int list, uint8_t page_index, uint8_t priority_draw)
{
    int n = 0;
    uint32_t EffPage = t->page[page_index];
    uint32_t xScroll = t->scroll_x[page_index];
    uint32_t yScroll = t->scroll_y[page_index];

    if ((xScroll & 0x8000) != 0)
        xScroll = ((uint32_t)t->text_ram[0xf80 + (0x40 * page_index) + 0] << 8) | t->text_ram[0xf80 + (0x40 * page_index) + 1];
    if ((yScroll & 0x8000) != 0)
        yScroll = ((uint32_t)t->text_ram[0xf16 + (0x40 * page_index) + 0] << 8) | t->text_ram[0xf16 + (0x40 * page_index) + 1];

    int xoff = (int)(((uint32_t)(t->x_clamp - (int)xScroll)) & 0x3ff);
    int xmin = -t->x_clamp;
    /* M3c: only the ~42 map columns that can be on screen: x = 8 * mx - xoff (+ 1024 below
       xmin) must be in (-8, 320); the first such mx is ((xoff - 7) / 8) rounded up, mod 128 */
    int m0 = ((xoff - 7 + 1024 + 7) >> 3) & 127;
    int rows = 0;

    for (int my = 0; my < 64; my++)
    {
        int y = 8 * my - (int)(yScroll & 0x1ff);
        if (y < -288) y += 512;
        if (y <= -8 || y >= H) continue;                     // row not on screen

        uint32_t pagesL = (my < 32) ? (EffPage & 0x0f) : ((EffPage >> 8) & 0x0f);
        uint32_t pagesR = (my < 32) ? ((EffPage >> 4) & 0x0f) : ((EffPage >> 12) & 0x0f);
        uint32_t rowOff = (2 * 64 * (uint32_t)my) & 0xfff;
        int first = n;

        for (int k = 0; k < 43; k++)
        {
            int mx = (m0 + k) & 127;
            int x = 8 * mx - xoff;
            if (x < xmin) x += 1024;
            if (x <= -8 || x >= W) continue;                 // not on screen

            uint32_t ActPage = (mx < 64) ? pagesL : pagesR;
            uint32_t TileIndex = 64 * 32 * 2 * ActPage + rowOff + ((2 * (uint32_t)mx) & 0x7f);
            uint32_t Data = ((uint32_t)t->tile_ram[TileIndex + 0] << 8) | t->tile_ram[TileIndex + 1];
            if ((Data >> 15) != priority_draw) continue;

            uint32_t Code = Data & 0x1fff;
            Code = (uint32_t)t->tile_banks[Code >> 12] * 0x1000 + (Code & 0xfff);
            Code &= (hwtiles::NUM_TILES - 1);
            if (Code == 0) continue;

            if (n < MAX_TILES)
            {
                TileDraw& d = gTiles[list][n++];
                d.x = (int16_t)x; d.code = (uint16_t)Code;
                d.pal = (uint16_t)(((Data >> 6) & 0x7f) << 3);   // (Colour << nColourDepth) | mask 0
            }
        }
        if (n > first && rows < MAX_ROWS)
        {
            TileRow& r = gRows[list][rows++];
            r.y = (int16_t)y; r.first = (uint16_t)first; r.count = (uint16_t)(n - first);
        }
    }
    gRowCount[list] = rows;
}

/* hwtiles::render_text_layer's tile selection: x = 8 * mx - 192 > -8, so only mx 24..63 show */
void Cd32xRender::collect_text_layer(hwtiles* t, int list, uint8_t priority_draw)
{
    int n = 0, rows = 0;
    for (int my = 0; my < 28; my++)                          // y = 8 * my < 224
    {
        int first = n;
        for (int mx = 24; mx < 64; mx++)                     // x = 8 * mx - 192 in (-8, 320)
        {
            int TileIndex = (my * 64 + mx) * 2;
            uint32_t Code = ((uint32_t)t->text_ram[TileIndex + 0] << 8) | t->text_ram[TileIndex + 1];
            if ((Code >> 15) != priority_draw) continue;
            uint32_t Colour = (Code >> 9) & 0x07;
            Code &= 0x1ff;
            Code += t->tile_banks[0] * 0x1000;
            Code &= (hwtiles::NUM_TILES - 1);
            if (Code == 0) continue;
            if (n < MAX_TILES)
            {
                TileDraw& d = gTiles[list][n++];
                d.x = (int16_t)(8 * mx - 192); d.code = (uint16_t)Code; d.pal = (uint16_t)(Colour << 3);
            }
        }
        if (n > first)
        {
            TileRow& r = gRows[list][rows++];
            r.y = (int16_t)(8 * my); r.first = (uint16_t)first; r.count = (uint16_t)(n - first);
        }
    }
    gRowCount[list] = rows;
}

/* render8x8_tile_mask(_clip)_lores, clipped to the band */
FAST void Cd32xRender::draw_tiles(Cd32xColours* cl, const uint32_t* tiles, int list, uint8_t* buf, int y0, int y1)
{
    const TileRow* row = gRows[list];
    for (int ri = gRowCount[list]; ri > 0; ri--, row++)
    {
        int ty0 = row->y, ty1 = row->y + 8;
        if (ty1 <= y0 || ty0 >= y1) continue;                // M3c: whole map rows skipped
        int r0 = ty0 < y0 ? y0 - ty0 : 0;
        int r1 = ty1 > y1 ? 8 - (ty1 - y1) : 8;
        uint8_t* line0 = buf + (ty0 + r0 - y0) * W;
        const TileDraw* d = gTiles[list] + row->first;

        for (int i = row->count; i > 0; i--, d++)
        {
            const uint32_t* pTileData = tiles + ((uint32_t)d->code << 3) + r0;
            uint8_t* line = line0 + d->x;
            uint32_t nPalette = d->pal;
            uint8_t ts[16];                                   // this tile's slots, made when needed
            *(uint32_t*)&ts[0] = 0; *(uint32_t*)&ts[4] = 0; *(uint32_t*)&ts[8] = 0; *(uint32_t*)&ts[12] = 0;

            if (d->x >= 0 && d->x <= W - 8)
            {
                for (int r = r0; r < r1; r++, line += W)
                {
                    uint32_t p0 = *pTileData++;
                    if (p0 == 0) continue;
                    for (int k = 0; k < 8; k++, p0 <<= 4)    // fixed shifts only
                    {
                        uint32_t c = p0 >> 28;
                        if (!c) continue;
                        uint32_t sl = ts[c];
                        if (!sl) sl = ts[c] = (uint8_t)SLOT(cl, nPalette + c);
                        line[k] = (uint8_t)sl;
                    }
                }
            }
            else
            {
                for (int r = r0; r < r1; r++, line += W)
                {
                    uint32_t p0 = *pTileData++;
                    if (p0 == 0) continue;
                    for (int k = 0; k < 8; k++, p0 <<= 4)
                    {
                        uint32_t c = p0 >> 28;
                        int sx = d->x + k;
                        if (!c || sx < 0 || sx >= W) continue;
                        uint32_t sl = ts[c];
                        if (!sl) sl = ts[c] = (uint8_t)SLOT(cl, nPalette + c);
                        line[k] = (uint8_t)sl;
                    }
                }
            }
        }
    }
}

// -------------------------------------------------------------------------- road
/* HWRoad::render_background_lores for lines y0..y1-1 */
FAST void Cd32xRender::road_background(Cd32xColours* cl, HWRoad& r, uint8_t* buf, int y0, int y1)
{
    /* M3c: also the band clear (colour 0 where the road background doesn't draw): one fill per line */
    uint16_t* roadram = r.ramBuff;
    uint32_t clear = SLOT(cl, 0);
    for (int y = y0; y < y1; y++)
    {
        uint32_t data0 = roadram[0x000 + y];
        uint32_t data1 = roadram[0x100 + y];
        int color = -1;
        switch (r.road_control & 3)
        {
            case 0: if (data0 & 0x800) color = data0 & 0x7f; break;
            case 1: if (data0 & 0x800) color = data0 & 0x7f; else if (data1 & 0x800) color = data1 & 0x7f; break;
            case 2: if (data1 & 0x800) color = data1 & 0x7f; else if (data0 & 0x800) color = data0 & 0x7f; break;
            case 3: if (data1 & 0x800) color = data1 & 0x7f; break;
        }
        fill8(buf + (y - y0) * W, W, color != -1 ? SLOT(cl, (uint32_t)(color | r.color_offset3)) : clear);
    }
}

/* One road's pixels along a screen line as runs: pixel x is src[(hpos + x) & 0xfff] when
   that is below 0x200, else 3 (upstream).  runs: 16 words (start << 3 | value) for the
   road row (tools/pack_outrun.py).  Returns the number of runs, lengths add up to W. */
FAST static int road_runs(const uint16_t* runs, uint32_t p, uint16_t* len, uint8_t* val)
{
    int n = 0;
    uint32_t x = 0;
    while (x < W)
    {
        uint32_t l, v;
        if (p < 0x200)
        {
            int i = 0;
            while (i < 15)
            {
                uint32_t e = runs[i + 1];
                if (e == 0xFFFF || (e >> 3) > p) break;
                i++;
            }
            uint32_t e1 = (i < 15) ? (uint32_t)runs[i + 1] : 0xFFFF;
            uint32_t end = (e1 == 0xFFFF) ? 0x200 : (e1 >> 3);
            l = end - p;
            v = (uint32_t)runs[i] & 7;
        }
        else
        {
            l = 0x1000 - p;
            v = 3;
        }
        if (l > W - x) l = W - x;
        len[n] = (uint16_t)l; val[n] = (uint8_t)v; n++;
        x += l;
        p = (p + l) & 0xfff;
    }
    return n;
}

/* HWRoad::render_foreground_lores for lines y0..y1-1, drawn as runs */
FAST void Cd32xRender::road_foreground(Cd32xColours* cl, HWRoad& r, uint8_t* buf, int y0, int y1)
{
    uint16_t* roadram = r.ramBuff;
    const uint16_t* runs = cb_road_runs;
    uint16_t len0[24], len1[24];
    uint8_t val0[24], val1[24];

    for (int y = y0; y < y1; y++)
    {
        uint16_t color_table[32] = { 0 };
        const uint32_t data0 = roadram[0x000 + y];
        const uint32_t data1 = roadram[0x100 + y];
        if (((data0 & 0x800) != 0) && ((data1 & 0x800) != 0))
            continue;

        uint8_t* pPixel = buf + (y - y0) * W;
        uint32_t control = r.road_control & 3;
        uint32_t hpos0, hpos1, color0, color1, bgcolor;

        uint32_t row0 = ((data0 & 0x800) != 0) ? 256 * 2 : (0x000 + ((data0 >> 1) & 0xff));
        hpos0  = roadram[0x200 + (((r.road_control & 4) != 0) ? (uint32_t)y : (data0 & 0x1ff))] & 0xfff;
        color0 = roadram[0x600 + (((r.road_control & 4) != 0) ? (uint32_t)y : (data0 & 0x1ff))];
        uint32_t row1 = ((data1 & 0x800) != 0) ? 256 * 2 : (0x100 + ((data1 >> 1) & 0xff));
        hpos1  = roadram[0x400 + (((r.road_control & 4) != 0) ? (0x100 + (uint32_t)y) : (data1 & 0x1ff))] & 0xfff;
        color1 = roadram[0x600 + (((r.road_control & 4) != 0) ? (0x100 + (uint32_t)y) : (data1 & 0x1ff))];

        color_table[0x00] = r.color_offset1 ^ 0x00 ^ ((color0 >> 0) & 1);
        color_table[0x01] = r.color_offset1 ^ 0x02 ^ ((color0 >> 1) & 1);
        color_table[0x02] = r.color_offset1 ^ 0x04 ^ ((color0 >> 2) & 1);
        bgcolor = (color0 >> 8) & 0xf;
        color_table[0x03] = ((data0 & 0x200) != 0) ? color_table[0x00] : (r.color_offset2 ^ 0x00 ^ bgcolor);
        color_table[0x07] = r.color_offset1 ^ 0x06 ^ ((color0 >> 3) & 1);

        color_table[0x10] = r.color_offset1 ^ 0x08 ^ ((color1 >> 4) & 1);
        color_table[0x11] = r.color_offset1 ^ 0x0a ^ ((color1 >> 5) & 1);
        color_table[0x12] = r.color_offset1 ^ 0x0c ^ ((color1 >> 6) & 1);
        bgcolor = (color1 >> 8) & 0xf;
        color_table[0x13] = ((data1 & 0x200) != 0) ? color_table[0x10] : (r.color_offset2 ^ 0x10 ^ bgcolor);
        color_table[0x17] = r.color_offset1 ^ 0x0e ^ ((color1 >> 7) & 1);

        uint32_t s16_x = 0x5f8 + config.s16_x_off;
        int n0, n1, i;
        uint32_t x;
        switch (control)
        {
            case 0:
                if (data0 & 0x800) continue;
                n0 = road_runs(runs + row0 * 16, (hpos0 - (s16_x + r.x_offset)) & 0xfff, len0, val0);
                for (i = 0, x = 0; i < n0; x += len0[i], i++)
                    fill8(pPixel + x, len0[i], SLOT(cl, color_table[0x00 + val0[i]]));
                break;

            case 3:
                if (data1 & 0x800) continue;
                n1 = road_runs(runs + row1 * 16, (hpos1 - (s16_x + r.x_offset)) & 0xfff, len1, val1);
                for (i = 0, x = 0; i < n1; x += len1[i], i++)
                    fill8(pPixel + x, len1[i], SLOT(cl, color_table[0x10 + val1[i]]));
                break;

            default:                                          // 1, 2: both roads, priority test
            {
                const uint8_t* wins = road1_wins[control - 1];
                n0 = road_runs(runs + row0 * 16, (hpos0 - (s16_x + r.x_offset)) & 0xfff, len0, val0);
                n1 = road_runs(runs + row1 * 16, (hpos1 - (s16_x + r.x_offset)) & 0xfff, len1, val1);
                int a = 0, b = 0;
                uint32_t ra = len0[0], rb = len1[0];
                x = 0;
                while (x < W)
                {
                    uint32_t l = ra < rb ? ra : rb;
                    uint32_t v0 = val0[a], v1 = val1[b];
                    uint32_t col = wins[(v0 << 3) | v1] ? color_table[0x10 + v1] : color_table[v0];
                    fill8(pPixel + x, l, SLOT(cl, col));
                    x += l; ra -= l; rb -= l;
                    if (!ra && ++a < n0) ra = len0[a];
                    if (!rb && ++b < n1) rb = len1[b];
                }
                break;
            }
        }
    }
}

// ----------------------------------------------------------------------- sprites
/* M3c: upstream's draw_pixel loop, as runs.  One nibble covers n screen pixels (n = the
   steps of xacc below 0x200); transparent nibbles (0, 15) only move x, others fill the run
   clipped to the screen.  Shadow (0xa) stays per pixel. */
#define RUN(SH)                                                                 \
{                                                                               \
    uint32_t pix = (pixels >> SH) & 0xf, n = 0;                                 \
    while (xacc < 0x200) { n++; xacc += hzoom; }                                \
    xacc -= 0x200;                                                              \
    if (n)                                                                      \
    {                                                                           \
        int32_t xa, xb;                                                         \
        if (xdelta > 0) { xa = x; x += (int32_t)n; xb = x; }                    \
        else            { xb = x + 1; x -= (int32_t)n; xa = x + 1; }            \
        if (pix != 0 && pix != 15)                                              \
        {                                                                       \
            if (xa < 0) xa = 0;                                                 \
            if (xb > W) xb = W;                                                 \
            if (xa < xb)                                                        \
            {                                                                   \
                uint8_t* p_ = pPixel + xa;                                      \
                uint8_t* e_ = pPixel + xb;                                      \
                if (shadow && pix == 0xa)                                       \
                    for (; p_ < e_; p_++)                                       \
                        *p_ = (uint8_t)SLOT(cl, (cl->used[*p_] & 0xfff) | 0x1000); \
                else                                                            \
                {                                                               \
                    uint32_t s_ = sl[pix];                                      \
                    if (!s_) s_ = sl[pix] = (uint8_t)SLOT(cl, (uint32_t)(pix | color)); \
                    for (; p_ < e_; p_++) *p_ = (uint8_t)s_;                    \
                }                                                               \
            }                                                                   \
        }                                                                       \
    }                                                                           \
}

/* hwsprites::render(priority) for lines y0..y1-1 */
FAST void Cd32xRender::draw_sprites(Cd32xColours* cl, hwsprites* s, uint8_t* buf, int y0, int y1, uint8_t priority)
{
    const uint32_t numbanks = hwsprites::SPRITES_LENGTH / 0x10000;
    uint16_t* ramBuff = s->ramBuff;

    for (uint16_t data = 0; data < hwsprites::SPRITE_RAM_SIZE; data += 8)
    {
        if ((ramBuff[data+0] & 0x8000) != 0) break;

        uint32_t w0 = ramBuff[data+0], w2 = ramBuff[data+2], w3 = ramBuff[data+3];
        uint32_t w4 = ramBuff[data+4], w5 = ramBuff[data+5];
        static const uint8_t bit[4] = { 1, 2, 4, 8 };
        uint32_t sprpri = bit[(w3 >> 12) & 3];
        if (sprpri != priority) continue;

        int32_t hide   = (int32_t)(w0 & 0x5000);
        int32_t height = (int32_t)(w5 >> 8) + 1;
        if (hide != 0 || height == 0) continue;

        int32_t top    = (int32_t)(w0 & 0x1ff) - 0x100;
        int32_t ydelta = ((w4 & 0x8000) != 0) ? 1 : -1;

        /* lines k = 0..height-1 are at y = top + k * ydelta; only those in the band */
        int32_t k0, k1;
        if (ydelta > 0) { k0 = y0 - top;     k1 = y1 - top; }
        else            { k0 = top - y1 + 1; k1 = top - y0 + 1; }
        if (k0 < 0) k0 = 0;
        if (k1 > height) k1 = height;
        if (k0 >= k1) continue;                              // not in this band

        int32_t bank   = (int32_t)((w0 >> 9) & 7);
        uint32_t addr  = ramBuff[data+1];
        int32_t pitch  = (int32_t)(((w2 >> 1) | ((w4 & 0x1000) << 3)) >> 8);   // as upstream: 0..255
        int32_t xpos   = ramBuff[data+6];
        uint32_t shadow = (w3 >> 14) & 1;
        int32_t vzoom  = (int32_t)(w3 & 0x7ff);
        int32_t flip   = (int32_t)(((~w4) >> 14) & 1);
        int32_t xdelta = ((w4 & 0x2000) != 0) ? 1 : -1;
        uint32_t hzoom = w4 & 0x7ff;
        int32_t color  = hwsprites::COLOR_BASE + (int32_t)((w5 & 0x7f) << 4);
        int32_t x;
        uint8_t sl[16] = { 0 };

        if (xpos < 0x80 && xdelta < 0) xpos += 0x200;
        xpos -= 0xbe;
        /* upstream keeps the line's read position in ramBuff[data+7]; here it is a local
           (uint16_t, wraps the same way): both SH2s draw sprites at the same time */
        if (numbanks) bank %= numbanks;
        const uint32_t* spritedata = s->sprites + 0x10000 * bank;
        if (vzoom < 0x40) vzoom = 0x40;
        if (hzoom < 0x40) hzoom = 0x40;
        xpos += config.s16_x_off;

        for (int32_t k = k0; k < k1; k++)
        {
            int32_t y = top + k * ydelta;
            /* after k lines upstream has added pitch * ((k * vzoom) >> 9) to addr */
            uint32_t laddr = addr + pitch * (int32_t)(((uint32_t)k * (uint32_t)vzoom) >> 9);
            uint8_t* pPixel = buf + (y - y0) * W;
            uint32_t xacc = 0;

            if (flip == 0)
            {
                uint16_t cur = (uint16_t)(laddr - 1);
                for (x = xpos; (xdelta > 0 && x < W) || (xdelta < 0 && x >= 0); )
                {
                    uint32_t pixels = spritedata[++cur];
                    RUN(28)
                    RUN(24)
                    RUN(20)
                    RUN(16)
                    RUN(12)
                    RUN(8)
                    RUN(4)
                    RUN(0)
                    if ((pixels & 0x000000f0) == 0x000000f0) break;
                }
            }
            else
            {
                uint16_t cur = (uint16_t)(laddr + 1);
                for (x = xpos; (xdelta > 0 && x < W) || (xdelta < 0 && x >= 0); )
                {
                    uint32_t pixels = spritedata[--cur];
                    RUN(0)
                    RUN(4)
                    RUN(8)
                    RUN(12)
                    RUN(16)
                    RUN(20)
                    RUN(24)
                    RUN(28)
                    if ((pixels & 0x0f000000) == 0x0f000000) break;
                }
            }
        }
    }
}

// --------------------------------------------------------------------- the frame
void Cd32xRender::begin_frame()
{
    static const uint8_t priority_map[2][8] =
    {
        { 0x80,0x81,0x81,0x87,0,0,0,0x00 },
        { 0x81,0x81,0x81,0x8f,0,0,0,0x80 }
    };
    static bool made = false;
    if (!made)
    {
        for (int n = 0; n < 2; n++)
            for (int a = 0; a < 8; a++)
                for (int b = 0; b < 8; b++)
                    road1_wins[n][a * 8 + b] = (uint8_t)((priority_map[n][a] >> b) & 1);
        made = true;
    }
    hwtiles* t = video.tile_layer;
    t->update_tile_values();
    collect_tile_layer(t, L_BG, 1, 0);          // background layer
    collect_tile_layer(t, L_FG, 0, 0);          // foreground layer
    collect_text_layer(t, L_TEXT, 1);
    gRoadFg = !config.engine.fix_bugs || oroad.horizon_base != ORoad::HORIZON_OFF;
}

#define STAGE(n) if (clock) { uint32_t t_ = clock(); cd32x_stage_time[n] += t_ - t_last; t_last = t_; }

FAST void Cd32xRender::render_band(Cd32xColours* cl, uint8_t* buf, int y0, int y1, bool profile)
{
    uint32_t (*clock)() = profile ? cd32x_clock : 0;
    uint32_t t_last = clock ? clock() : 0;

    /* upstream keeps the last frame where nothing draws; here: colour 0 */
    if (!video.enabled)
    {
        fill8(buf, (uint32_t)((y1 - y0) * W), SLOT(cl, 0));
        return;
    }

    hwtiles* t = video.tile_layer;
    road_background(cl, hwroad, buf, y0, y1);
    STAGE(0)
    draw_tiles(cl, t->tiles, L_BG, buf, y0, y1);
    draw_tiles(cl, t->tiles, L_FG, buf, y0, y1);
    STAGE(1)
    if (gRoadFg)
        road_foreground(cl, hwroad, buf, y0, y1);
    STAGE(2)
    draw_sprites(cl, video.sprite_layer, buf, y0, y1, 8);
    STAGE(3)
    draw_tiles(cl, t->tiles, L_TEXT, buf, y0, y1);
    STAGE(4)
}
