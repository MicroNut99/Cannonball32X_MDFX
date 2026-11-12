/* orfx_send.cpp - see orfx_send.hpp. Based on Cannonball (Copyright Chris White): see cannonball/docs/license.txt. */
#include <string.h>
#include <stdint.h>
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

/* ---- the words: a unit is SYNC, words, CHECK (their sum, their count) ---- */
static void (*put_)(uint32_t);
static uint32_t (*putn_)(const uint16_t*, uint32_t);   /* n words in a row; returns their sum (the platform's fast loop) */
static bool (*state_)(OrfxState*);
static uint16_t sum, cnt;                  /* the words since the last CHECK: their sum, how many */
static void out(uint16_t w) { sum = (uint16_t)(sum + w); cnt++; put_(w); }
static void check()                        /* CHECK: the core compares both */
{
    put_(ORFX_OP_CHECK);
    put_(sum);
    put_(cnt);
    sum = 0; cnt = 0;
}
uint32_t orfx_n_units, orfx_n_retry, orfx_n_skipped;

static void block(int m, uint32_t addr, const uint16_t* src, uint32_t n)   /* SELECT m addr, DATA n, words */
{
    out((uint16_t)(ORFX_OP_SELECT | m));
    out((uint16_t)addr);
    while (n)
    {
        uint32_t k = n > 4095 ? 4095 : n;
        out((uint16_t)(ORFX_OP_DATA | k));
        sum = (uint16_t)(sum + putn_(src, k)); cnt = (uint16_t)(cnt + k);
        src += k; n -= k;
        orfx_stats.words += k;
    }
}

/* a byte memory as big-endian words (Cannonball keeps tile and text RAM as bytes) */
static uint16_t wbuf[0x200];
static void block_bytes(int m, uint32_t waddr, const uint8_t* src, uint32_t nwords)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    if (!((uintptr_t)src & 1)) { block(m, waddr, (const uint16_t*)src, nwords); return; }   /* (the SH2: as it lies) */
#endif
    while (nwords)
    {
        uint32_t k = nwords > 0x200 ? 0x200 : nwords;
        for (uint32_t i = 0; i < k; i++) wbuf[i] = (uint16_t)(src[2 * i] << 8 | src[2 * i + 1]);
        block(m, waddr, wbuf, k);
        waddr += k; src += 2 * k; nwords -= k;
    }
}

/* ---- the core's verdict on a unit (its status after it, once idle) ---- */
static uint16_t v_chk, v_fr;
static uint32_t putn_slow(const uint16_t* w, uint32_t n)
{
    uint32_t t = 0;
    for (uint32_t i = 0; i < n; i++) { t += w[i]; put_(w[i]); }
    return t;
}

void orfx_bind(void (*put)(uint32_t), uint32_t (*putn)(const uint16_t*, uint32_t), bool (*state)(OrfxState*))
{
    put_ = put; putn_ = putn ? putn : putn_slow; state_ = state;
    OrfxState s;
    if (state(&s)) { v_chk = s.checks; v_fr = s.frames; }
}

/* the unit arrived whole: its one CHECK done and right (and the frame drawn, if `go`). Otherwise (a word lost or
   read twice unseen, the SYNC lost, the GO lost) the core wrote nothing of it - its writes wait for a right CHECK -
   and the unit is simply sent again */
static bool verdict(const OrfxState* s, bool go)
{
    bool bad = (s->status & 0x200) != 0;
    bool chk = s->checks == (uint16_t)(v_chk + 1);
    bool fr = s->frames == (uint16_t)(v_fr + (go ? 1 : 0));
    v_chk = s->checks; v_fr = s->frames;
    return !bad && chk && fr;
}

/* ---- the pieces of memory gathered into units of UNIT words, each sent, checked and read back ---- */
enum { UNIT = ORFX_PEND, PIECES = 32 };
struct Piece { int m; uint32_t a, n; const uint8_t* b; const uint16_t* w; };
static Piece unit[PIECES];
static int npieces;
static bool uok;                           /* every unit so far right */
static uint32_t uwords;

static bool unit_flush()
{
    if (!npieces) return true;
    for (int tries = 0; tries < 32; tries++)
    {
        put_(ORFX_SYNC_WORD);
        sum = 0; cnt = 0;
        for (int i = 0; i < npieces; i++)
        {
            const Piece& p = unit[i];
            if (p.b) block_bytes(p.m, p.a, p.b + 2 * p.a, p.n);
            else block(p.m, p.a, p.w + p.a, p.n);
        }
        check();
        orfx_n_units++;
        OrfxState s;
        if (!state_(&s)) return false;
        if (verdict(&s, false)) { npieces = 0; uwords = 0; return true; }
        orfx_n_retry++;
    }
    return false;                           /* (32 times wrong: the core is not usable) */
}

static void piece(int m, uint32_t a, uint32_t n, const uint8_t* b, const uint16_t* w)
{
    while (n && uok)
    {
        uint32_t k = n < UNIT - uwords ? n : UNIT - uwords;
        unit[npieces].m = m; unit[npieces].a = a; unit[npieces].n = k; unit[npieces].b = b; unit[npieces].w = w;
        npieces++; uwords += k; a += k; n -= k;
        if (uwords >= UNIT || npieces == PIECES) uok = unit_flush();
    }
}
static void units_begin() { npieces = 0; uwords = 0; uok = true; }
static bool units_end() { if (uok) uok = unit_flush(); return uok; }

/* ---- what changed ---- */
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

/* the dirty blocks of a bitmap, as runs: `per` words a block */
static uint32_t runs(uint32_t* bits, int nblocks, int per, int m, const uint8_t* b, const uint16_t* w)
{
    uint32_t total = 0;
    for (int k = 0; k < nblocks; )
    {
        if (!bits[k >> 5]) { k = (k | 31) + 1; continue; }      /* (32 clean blocks at once) */
        if (!(bits[k >> 5] & (1u << (k & 31)))) { k++; continue; }
        int e = k;
        while (e < nblocks && (bits[e >> 5] & (1u << (e & 31)))) e++;
        piece(m, (uint32_t)k * per, (uint32_t)(e - k) * per, b, w);
        total += (uint32_t)(e - k) * per;
        k = e;
    }
    memset(bits, 0, (size_t)(nblocks / 8));
    return total;
}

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
        piece(m, i, e - i, 0, now);
        memcpy(shadow + i, now + i, (e - i) * 2);
        total += e - i;
        i = e;
    }
    return total;
}

bool orfx_send_frame(int buf)
{
    memset(&orfx_stats, 0, sizeof(orfx_stats));
    units_begin();
    orfx_stats.tile = runs(orfx_dirty_tile, 2048, 16, ORFX_M_TILE, video.tile_layer->tile_ram, 0);
    orfx_stats.text = runs(orfx_dirty_text, 128, 16, ORFX_M_TEXT, video.tile_layer->text_ram, 0);
    orfx_stats.pal  = runs(orfx_dirty_pal, 256, 16, ORFX_M_PAL, 0, cd32x_palette);
    orfx_stats.spr  = diff(ORFX_M_SPR, OrfxAccess::spr(), shadow_spr, 0x400);
    orfx_stats.road = diff(ORFX_M_ROAD, OrfxAccess::road(), shadow_road, 0x800);
    sent_once = true;
    if (!units_end()) return false;

    put_(ORFX_SYNC_WORD);                   /* the frame's own unit: the registers, CHECK, GO */
    sum = 0; cnt = 0;
    uint16_t reg[5];
    reg[ORFX_R_ROADCTL] = OrfxAccess::road_control();
    reg[ORFX_R_BANK0] = OrfxAccess::bank(0);
    reg[ORFX_R_BANK1] = OrfxAccess::bank(1);
    reg[ORFX_R_FLAGS] = (uint16_t)((video.enabled ? 1 : 0) |
                        ((!config.engine.fix_bugs || oroad.horizon_base != ORoad::HORIZON_OFF) ? 2 : 0));
    reg[ORFX_R_XCLAMP] = OrfxAccess::x_clamp();
    block(ORFX_M_REG, 0, reg, 5);
    check();
    put_((uint16_t)(ORFX_OP_GO | (buf & 1)));
    return true;
}

int orfx_frame_done()
{
    OrfxState s;
    if (!state_(&s)) return -1;
    if (verdict(&s, true)) return 1;
    orfx_n_skipped++;                       /* (its registers come again with the next frame) */
    return 0;
}
