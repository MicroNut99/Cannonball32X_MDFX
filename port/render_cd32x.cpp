/***************************************************************************
    CD32X: Cannonball's frame drawn in horizontal bands.

    Upstream (video.cpp prepare_frame) draws the whole 320x224 frame into a
    16-bit buffer of 143 KB - more than half of the 32X's 256 KB of RAM.  Here
    the same layers are drawn, in the same order and with the same pixel
    rules, into one band of lines at a time; each finished band is converted
    to 32X pixels (main_32x.cpp) and the buffer is reused.

    Per frame (begin_frame): the tile layers' visible tiles are collected once
    (upstream scans the 128x64 tile map per layer per frame anyway).
    Per band (render_band): road background, background tiles, foreground
    tiles, road foreground, sprites, text - clipped to the band.

    Road, tile and sprite drawing is upstream's code (hwroad.cpp, hwtiles.cpp,
    hwsprites.cpp, lores paths) with a y range added; sprites jump straight to
    their first line in the band instead of stepping through every line.

    Based on Cannonball, Copyright Chris White.  See license.txt for details.
***************************************************************************/
#include <string.h>
#include "render_cd32x.hpp"
#include "video.hpp"
#include "globals.hpp"
#include "frontend/config.hpp"
#include "engine/oroad.hpp"
#include "hwvideo/hwtiles.hpp"
#include "hwvideo/hwsprites.hpp"
#include "hwvideo/hwroad.hpp"

#define W S16_WIDTH

/* M2b: the drawing loops run from SDRAM (crt0 copies .data there), not from the cart.
   No signed or variable shifts in them: the SH2 shifts only by 1, 2, 8 or 16 in one
   instruction, GCC turns the others into library calls (one per pixel in the road). */
#ifdef __32X__
#define FAST __attribute__((section(".data.fast"), noinline))
#else
#define FAST
#endif
#define H S16_HEIGHT

struct TileDraw { int16_t x, y; uint16_t code, pal; };

enum { L_BG, L_FG, L_TEXT, L_COUNT, MAX_TILES = 1280 };
static TileDraw gTiles[L_COUNT][MAX_TILES];
static int gTileCount[L_COUNT];
static bool gRoadFg;

static uint8_t road1_wins[2][64];        // road foreground: does road 1 win? (begin_frame)

// ------------------------------------------------------------------------- tiles
/* hwtiles::render_tile_layer's tile selection, kept as a list */
void Cd32xRender::collect_tile_layer(hwtiles* t, int list, uint8_t page_index, uint8_t priority_draw)
{
    int n = 0;
    uint16_t EffPage = t->page[page_index];
    uint16_t xScroll = t->scroll_x[page_index];
    uint16_t yScroll = t->scroll_y[page_index];

    if ((xScroll & 0x8000) != 0)
        xScroll = (t->text_ram[0xf80 + (0x40 * page_index) + 0] << 8) | t->text_ram[0xf80 + (0x40 * page_index) + 1];
    if ((yScroll & 0x8000) != 0)
        yScroll = (t->text_ram[0xf16 + (0x40 * page_index) + 0] << 8) | t->text_ram[0xf16 + (0x40 * page_index) + 1];

    for (int my = 0; my < 64; my++)
    {
        int y = 8 * my - (yScroll & 0x1ff);
        if (y < -288) y += 512;
        if (y <= -8 || y >= H) continue;                     // row not on screen

        for (int mx = 0; mx < 128; mx++)
        {
            uint32_t pages = EffPage, ActPage;
            if (my < 32) ActPage = (mx < 64) ? (pages & 0x0f) : ((pages >> 4) & 0x0f);
            else         ActPage = (mx < 64) ? ((pages >> 8) & 0x0f) : ((pages >> 12) & 0x0f);

            uint32_t TileIndex = 64 * 32 * 2 * ActPage + ((2 * 64 * (uint32_t)my) & 0xfff) + ((2 * (uint32_t)mx) & 0x7f);
            uint32_t Data = ((uint32_t)t->tile_ram[TileIndex + 0] << 8) | t->tile_ram[TileIndex + 1];

            if ((Data >> 15) != priority_draw) continue;

            uint32_t Code = Data & 0x1fff;
            Code = (uint32_t)t->tile_banks[Code >> 12] * 0x1000 + (Code & 0xfff);
            Code &= (hwtiles::NUM_TILES - 1);
            if (Code == 0) continue;

            int x = 8 * mx;
            x -= (t->x_clamp - xScroll) & 0x3ff;
            if (x < -t->x_clamp) x += 1024;
            if (x <= -8 || x >= W) continue;

            if (n < MAX_TILES)
            {
                TileDraw& d = gTiles[list][n++];
                d.x = (int16_t)x; d.y = (int16_t)y; d.code = (uint16_t)Code;
                d.pal = (uint16_t)(((Data >> 6) & 0x7f) << 3);   // (Colour << nColourDepth) | mask 0 (Data unsigned)
            }
        }
    }
    gTileCount[list] = n;
}

/* hwtiles::render_text_layer's tile selection */
void Cd32xRender::collect_text_layer(hwtiles* t, int list, uint8_t priority_draw)
{
    int n = 0, TileIndex = 0;
    for (int my = 0; my < 32; my++)
    {
        for (int mx = 0; mx < 64; mx++, TileIndex += 2)
        {
            uint32_t Code = ((uint32_t)t->text_ram[TileIndex + 0] << 8) | t->text_ram[TileIndex + 1];
            if ((Code >> 15) != priority_draw) continue;
            uint32_t Colour = (Code >> 9) & 0x07;
            Code &= 0x1ff;
            Code += t->tile_banks[0] * 0x1000;
            Code &= (hwtiles::NUM_TILES - 1);
            if (Code == 0) continue;
            int x = 8 * mx - 192, y = 8 * my;
            if (x <= -8 || x >= W || y >= H) continue;
            if (n < MAX_TILES)
            {
                TileDraw& d = gTiles[list][n++];
                d.x = (int16_t)x; d.y = (int16_t)y; d.code = (uint16_t)Code; d.pal = (uint16_t)(Colour << 3);
            }
        }
    }
    gTileCount[list] = n;
}

/* render8x8_tile_mask(_clip)_lores, clipped to the band */
FAST void Cd32xRender::draw_tiles(const uint32_t* tiles, int list, uint16_t* buf, int y0, int y1)
{
    const TileDraw* d = gTiles[list];
    for (int i = gTileCount[list]; i > 0; i--, d++)
    {
        int ty0 = d->y, ty1 = d->y + 8;
        if (ty1 <= y0 || ty0 >= y1) continue;
        int r0 = ty0 < y0 ? y0 - ty0 : 0;
        int r1 = ty1 > y1 ? 8 - (ty1 - y1) : 8;
        const uint32_t* pTileData = tiles + (d->code << 3) + r0;
        uint16_t* row = buf + (ty0 + r0 - y0) * W + d->x;
        uint32_t nPalette = d->pal;
        bool clipx = d->x < 0 || d->x > W - 8;

        for (int r = r0; r < r1; r++, row += W)
        {
            uint32_t p0 = *pTileData++;
            if (p0 == 0) continue;
            if (!clipx)
            {
                uint32_t c;
                if ((c = (p0 >> 28)))       row[0] = nPalette + c;
                if ((c = (p0 >> 24) & 0xf)) row[1] = nPalette + c;
                if ((c = (p0 >> 20) & 0xf)) row[2] = nPalette + c;
                if ((c = (p0 >> 16) & 0xf)) row[3] = nPalette + c;
                if ((c = (p0 >> 12) & 0xf)) row[4] = nPalette + c;
                if ((c = (p0 >> 8) & 0xf))  row[5] = nPalette + c;
                if ((c = (p0 >> 4) & 0xf))  row[6] = nPalette + c;
                if ((c = p0 & 0xf))         row[7] = nPalette + c;
            }
            else
            {
                for (int k = 0; k < 8; k++, p0 <<= 4)        // fixed shifts only
                {
                    uint32_t c = p0 >> 28;
                    int sx = d->x + k;
                    if (c && sx >= 0 && sx < W) row[k] = nPalette + c;
                }
            }
        }
    }
}

// -------------------------------------------------------------------------- road
/* HWRoad::render_background_lores for lines y0..y1-1 */
FAST void Cd32xRender::road_background(HWRoad& r, uint16_t* buf, int y0, int y1)
{
    uint16_t* roadram = r.ramBuff;
    for (int y = y0; y < y1; y++)
    {
        int data0 = roadram[0x000 + y];
        int data1 = roadram[0x100 + y];
        int color = -1;
        switch (r.road_control & 3)
        {
            case 0: if (data0 & 0x800) color = data0 & 0x7f; break;
            case 1: if (data0 & 0x800) color = data0 & 0x7f; else if (data1 & 0x800) color = data1 & 0x7f; break;
            case 2: if (data1 & 0x800) color = data1 & 0x7f; else if (data0 & 0x800) color = data0 & 0x7f; break;
            case 3: if (data1 & 0x800) color = data1 & 0x7f; break;
        }
        if (color != -1)
        {
            uint16_t* p = buf + (y - y0) * W;
            uint16_t c = (uint16_t)(color | r.color_offset3);
            for (int x = 0; x < W; x++) p[x] = c;
        }
    }
}

/* HWRoad::render_foreground_lores for lines y0..y1-1 */
FAST void Cd32xRender::road_foreground(HWRoad& r, uint16_t* buf, int y0, int y1)
{
    /* upstream: if ((priority_map[n][pix0] >> pix1) & 1) road 1 wins - here the table
       road1_wins (begin_frame): a variable shift per pixel is a library call on the SH2 */
    uint16_t* roadram = r.ramBuff;
    const uint8_t* roads = r.roads;

    for (int y = y0; y < y1; y++)
    {
        uint16_t color_table[32] = { 0 };
        uint16_t both[64];
        const uint32_t data0 = roadram[0x000 + y];
        const uint32_t data1 = roadram[0x100 + y];
        if (((data0 & 0x800) != 0) && ((data1 & 0x800) != 0))
            continue;

        uint16_t* pPixel = buf + (y - y0) * W;
        int32_t hpos0, hpos1;
        uint32_t color0, color1, bgcolor;
        int32_t control = r.road_control & 3;
        const uint8_t *src0, *src1;

        src0   = ((data0 & 0x800) != 0) ? roads + 256 * 2 * 512 : (roads + (0x000 + ((data0 >> 1) & 0xff)) * 512);
        hpos0  = roadram[0x200 + (((r.road_control & 4) != 0) ? y : (data0 & 0x1ff))] & 0xfff;
        color0 = roadram[0x600 + (((r.road_control & 4) != 0) ? y : (data0 & 0x1ff))];
        src1   = ((data1 & 0x800) != 0) ? roads + 256 * 2 * 512 : (roads + (0x100 + ((data1 >> 1) & 0xff)) * 512);
        hpos1  = roadram[0x400 + (((r.road_control & 4) != 0) ? (0x100 + y) : (data1 & 0x1ff))] & 0xfff;
        color1 = roadram[0x600 + (((r.road_control & 4) != 0) ? (0x100 + y) : (data1 & 0x1ff))];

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

        uint16_t s16_x = 0x5f8 + config.s16_x_off;
        int x;
        switch (control)
        {
            case 0:
                if (data0 & 0x800) continue;
                hpos0 = (hpos0 - (s16_x + r.x_offset)) & 0xfff;
                for (x = 0; x < W; x++)
                {
                    int pix0 = (hpos0 < 0x200) ? src0[hpos0] : 3;
                    pPixel[x] = color_table[0x00 + pix0];
                    hpos0 = (hpos0 + 1) & 0xfff;
                }
                break;
            case 1:
            case 2:
            {
                const uint8_t* wins = road1_wins[control - 1];
                for (int i = 0; i < 64; i++)             // this line's 8x8 colour choices
                    both[i] = wins[i] ? color_table[0x10 + (i & 7)] : color_table[i >> 3];
                hpos0 = (hpos0 - (s16_x + r.x_offset)) & 0xfff;
                hpos1 = (hpos1 - (s16_x + r.x_offset)) & 0xfff;
                for (x = 0; x < W; x++)
                {
                    uint32_t pix0 = (hpos0 < 0x200) ? src0[hpos0] : 3;
                    uint32_t pix1 = (hpos1 < 0x200) ? src1[hpos1] : 3;
                    pPixel[x] = both[(pix0 << 3) | pix1];
                    hpos0 = (hpos0 + 1) & 0xfff;
                    hpos1 = (hpos1 + 1) & 0xfff;
                }
                break;
            }
            case 3:
                if (data1 & 0x800) continue;
                hpos1 = (hpos1 - (s16_x + r.x_offset)) & 0xfff;
                for (x = 0; x < W; x++)
                {
                    int pix1 = (hpos1 < 0x200) ? src1[hpos1] : 3;
                    pPixel[x] = color_table[0x10 + pix1];
                    hpos1 = (hpos1 + 1) & 0xfff;
                }
                break;
        }
    }
}

// ----------------------------------------------------------------------- sprites
#define draw_pixel()                                                    \
{                                                                       \
    if (x >= 0 && x < W && pix != 0 && pix != 15)                       \
    {                                                                   \
        if (shadow && pix == 0xa)                                       \
        {                                                               \
            pPixel[x] &= 0xfff;                                         \
            pPixel[x] += S16_PALETTE_ENTRIES;                           \
        }                                                               \
        else                                                            \
            pPixel[x] = (pix | color);                                  \
    }                                                                   \
}

/* hwsprites::render(priority) for lines y0..y1-1 */
FAST void Cd32xRender::draw_sprites(hwsprites* s, uint16_t* buf, int y0, int y1, uint8_t priority)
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

        int32_t bank   = (int32_t)((w0 >> 9) & 7);
        int32_t top    = (int32_t)(w0 & 0x1ff) - 0x100;
        uint32_t addr  = ramBuff[data+1];
        int32_t pitch  = (int32_t)(((w2 >> 1) | ((w4 & 0x1000) << 3)) >> 8);   // as upstream: 0..255
        int32_t xpos   = ramBuff[data+6];
        uint32_t shadow = (w3 >> 14) & 1;
        int32_t vzoom  = (int32_t)(w3 & 0x7ff);
        int32_t ydelta = ((w4 & 0x8000) != 0) ? 1 : -1;
        int32_t flip   = (int32_t)(((~w4) >> 14) & 1);
        int32_t xdelta = ((w4 & 0x2000) != 0) ? 1 : -1;
        int32_t hzoom  = (int32_t)(w4 & 0x7ff);
        int32_t color  = hwsprites::COLOR_BASE + (int32_t)((w5 & 0x7f) << 4);
        int32_t x, pix;

        if (xpos < 0x80 && xdelta < 0) xpos += 0x200;
        xpos -= 0xbe;
        /* upstream keeps the line's read position in ramBuff[data+7]; here it is a local
           (uint16_t, wraps the same way): both SH2s draw sprites at the same time (M3) */
        if (numbanks) bank %= numbanks;
        const uint32_t* spritedata = s->sprites + 0x10000 * bank;
        if (vzoom < 0x40) vzoom = 0x40;
        if (hzoom < 0x40) hzoom = 0x40;
        xpos += config.s16_x_off;

        /* lines k = 0..height-1 are at y = top + k * ydelta; only those in the band.
           After k lines upstream has added pitch * ((k * vzoom) >> 9) to addr. */
        int32_t k0, k1;
        if (ydelta > 0) { k0 = y0 - top;     k1 = y1 - top; }
        else            { k0 = top - y1 + 1; k1 = top - y0 + 1; }
        if (k0 < 0) k0 = 0;
        if (k1 > height) k1 = height;

        for (int32_t k = k0; k < k1; k++)
        {
            int32_t y = top + k * ydelta;
            uint32_t laddr = addr + pitch * (int32_t)(((uint32_t)k * (uint32_t)vzoom) >> 9);
            uint16_t* pPixel = buf + (y - y0) * W;
            int32_t xacc = 0;

            if (flip == 0)
            {
                uint16_t cur = (uint16_t)(laddr - 1);
                for (x = xpos; (xdelta > 0 && x < W) || (xdelta < 0 && x >= 0); )
                {
                    uint32_t pixels = spritedata[++cur];
                    pix = (pixels >> 28) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >> 24) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >> 20) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >> 16) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >> 12) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >>  8) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >>  4) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >>  0) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    if ((pixels & 0x000000f0) == 0x000000f0) break;
                }
            }
            else
            {
                uint16_t cur = (uint16_t)(laddr + 1);
                for (x = xpos; (xdelta > 0 && x < W) || (xdelta < 0 && x >= 0); )
                {
                    uint32_t pixels = spritedata[--cur];
                    pix = (pixels >>  0) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >>  4) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >>  8) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >> 12) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >> 16) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >> 20) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >> 24) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
                    pix = (pixels >> 28) & 0xf; while (xacc < 0x200) { draw_pixel(); x += xdelta; xacc += hzoom; } xacc -= 0x200;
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

uint32_t cd32x_stage_time[6];                   // profiler hook (main_32x.cpp), 0 = off
uint32_t (*cd32x_clock)() = 0;
#define STAGE(n) if (cd32x_clock) { uint32_t t_ = cd32x_clock(); cd32x_stage_time[n] += t_ - t_last; t_last = t_; }

FAST void Cd32xRender::render_band(uint16_t* buf, int y0, int y1, bool profile)
{
    uint32_t (*cd32x_clock)() = profile ? ::cd32x_clock : 0;
    uint32_t t_last = cd32x_clock ? cd32x_clock() : 0;
    uint32_t* z = (uint32_t*)buf;                   // upstream keeps the last frame here
    for (int i = (y1 - y0) * W / 2; i > 0; i--) *z++ = 0;
    if (!video.enabled)
        return;

    hwtiles* t = video.tile_layer;
    road_background(hwroad, buf, y0, y1);
    STAGE(0)
    draw_tiles(t->tiles, L_BG, buf, y0, y1);
    draw_tiles(t->tiles, L_FG, buf, y0, y1);
    STAGE(1)
    if (gRoadFg)
        road_foreground(hwroad, buf, y0, y1);
    STAGE(2)
    draw_sprites(video.sprite_layer, buf, y0, y1, 8);
    STAGE(3)
    draw_tiles(t->tiles, L_TEXT, buf, y0, y1);
    STAGE(4)
}
