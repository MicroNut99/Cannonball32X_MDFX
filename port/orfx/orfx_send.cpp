/* orfx_send.cpp - see orfx_send.hpp. Based on Cannonball (Copyright Chris White): see cannonball/docs/license.txt. */
#include <string.h>
#include "orfx_send.hpp"
#include "../../fpga/orfx/model/orfx.h"
#include "video.hpp"
#include "globals.hpp"
#include "frontend/config.hpp"
#include "engine/oroad.hpp"
#include "hwvideo/hwtiles.hpp"
#include "hwvideo/hwsprites.hpp"
#include "hwvideo/hwroad.hpp"

extern uint16_t cd32x_palette[];

struct OrfxAccess                                  /* friend of hwtiles, hwsprites, HWRoad (CD32X) */
{
    static uint16_t* spr()          { return video.sprite_layer->ramBuff; }
    static uint16_t* road()         { return hwroad.ramBuff; }
    static uint16_t road_control()  { return hwroad.road_control; }
    static uint16_t bank(int i)     { return video.tile_layer->tile_banks[i]; }
    static uint16_t x_clamp()       { return (uint16_t)video.tile_layer->x_clamp; }
};

uint32_t orfx_dirty_tile[64], orfx_dirty_text[4], orfx_dirty_pal[8];
OrfxStats orfx_stats;
static uint16_t shadow_spr[0x400], shadow_road[0x800];
static bool sent_once = false;

void orfx_mark_all()
{
    memset(orfx_dirty_tile, 0xff, sizeof(orfx_dirty_tile));
    memset(orfx_dirty_text, 0xff, sizeof(orfx_dirty_text));
    memset(orfx_dirty_pal, 0xff, sizeof(orfx_dirty_pal));
    sent_once = false;
}

static void (*out)(uint16_t);

static void block(int m, uint32_t addr, const uint16_t* src, uint32_t n)   /* SELECT m addr, DATA n, words */
{
    out((uint16_t)(ORFX_OP_SELECT | m));
    out((uint16_t)addr);
    while (n)
    {
        uint32_t k = n > 4095 ? 4095 : n;
        out((uint16_t)(ORFX_OP_DATA | k));
        for (uint32_t i = 0; i < k; i++) out(src[i]);
        src += k; n -= k;
        orfx_stats.words += k;
    }
}

/* a byte memory as big-endian words (Cannonball keeps tile and text RAM as bytes) */
static uint16_t wbuf[0x200];
static void block_bytes(int m, uint32_t waddr, const uint8_t* src, uint32_t nwords)
{
    while (nwords)
    {
        uint32_t k = nwords > 0x200 ? 0x200 : nwords;
        for (uint32_t i = 0; i < k; i++) wbuf[i] = (uint16_t)(src[2 * i] << 8 | src[2 * i + 1]);
        block(m, waddr, wbuf, k);
        waddr += k; src += 2 * k; nwords -= k;
    }
}

/* the dirty blocks of a bitmap, as runs: `per` words a block */
static uint32_t runs(uint32_t* bits, int nblocks, int per, void (*send)(uint32_t first, uint32_t count))
{
    uint32_t total = 0;
    for (int b = 0; b < nblocks; )
    {
        if (!(bits[b >> 5] & (1u << (b & 31)))) { b++; continue; }
        int e = b;
        while (e < nblocks && (bits[e >> 5] & (1u << (e & 31)))) e++;
        send((uint32_t)b * per, (uint32_t)(e - b) * per);
        total += (uint32_t)(e - b) * per;
        b = e;
    }
    memset(bits, 0, (size_t)(nblocks / 8));
    return total;
}
static void send_tile(uint32_t w, uint32_t n) { block_bytes(ORFX_M_TILE, w, video.tile_layer->tile_ram + 2 * w, n); }
static void send_text(uint32_t w, uint32_t n) { block_bytes(ORFX_M_TEXT, w, video.tile_layer->text_ram + 2 * w, n); }
static void send_pal(uint32_t i, uint32_t n)  { block(ORFX_M_PAL, i, cd32x_palette + i, n); }

/* a word memory against its shadow: the words that differ, runs joined across gaps of < 4 */
static uint32_t diff(int m, const uint16_t* now, uint16_t* shadow, uint32_t n)
{
    uint32_t total = 0;
    for (uint32_t i = 0; i < n; )
    {
        if (sent_once && now[i] == shadow[i]) { i++; continue; }
        uint32_t e = i + 1, gap = 0;
        while (e < n && gap < 4) { if (!sent_once || now[e] != shadow[e]) gap = 0; else gap++; e++; }
        e -= gap;
        block(m, i, now + i, e - i);
        memcpy(shadow + i, now + i, (e - i) * 2);
        total += e - i;
        i = e;
    }
    return total;
}

void orfx_send_frame(void (*put)(uint16_t), int buf)
{
    out = put;
    memset(&orfx_stats, 0, sizeof(orfx_stats));
    uint16_t reg[5];
    reg[ORFX_R_ROADCTL] = OrfxAccess::road_control();
    reg[ORFX_R_BANK0] = OrfxAccess::bank(0);
    reg[ORFX_R_BANK1] = OrfxAccess::bank(1);
    reg[ORFX_R_FLAGS] = (uint16_t)((video.enabled ? 1 : 0) |
                        ((!config.engine.fix_bugs || oroad.horizon_base != ORoad::HORIZON_OFF) ? 2 : 0));
    reg[ORFX_R_XCLAMP] = OrfxAccess::x_clamp();
    block(ORFX_M_REG, 0, reg, 5);
    orfx_stats.tile = runs(orfx_dirty_tile, 2048, 16, send_tile);
    orfx_stats.text = runs(orfx_dirty_text, 128, 16, send_text);
    orfx_stats.pal  = runs(orfx_dirty_pal, 256, 16, send_pal);
    orfx_stats.spr  = diff(ORFX_M_SPR, OrfxAccess::spr(), shadow_spr, 0x400);
    orfx_stats.road = diff(ORFX_M_ROAD, OrfxAccess::road(), shadow_road, 0x800);
    sent_once = true;
    put((uint16_t)(ORFX_OP_GO | (buf & 1)));
}
