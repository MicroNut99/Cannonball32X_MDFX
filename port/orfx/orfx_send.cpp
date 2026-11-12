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

/* ---- the words: a unit is SYNC, words, CHECK (their sum, their count) ----
   A unit is put together in ubuf first (SELECT m, address, DATA n, the words; again for each piece of memory) and
   sent with one call of the platform's loop: on the SH2 every word that goes through put() alone costs ~120 cycles,
   and a frame has a hundred small pieces (run 10). Sending it again is sending ubuf again. */
static void (*put_)(uint32_t);
static uint32_t (*putn_)(const uint16_t*, uint32_t);   /* n words in a row; returns their sum (the platform's fast loop) */
static bool (*state_)(OrfxState*);
uint32_t orfx_n_units, orfx_n_retry, orfx_n_skipped;

static uint32_t putn_slow(const uint16_t* w, uint32_t n)
{
    uint32_t t = 0;
    for (uint32_t i = 0; i < n; i++) { t += w[i]; put_(w[i]); }
    return t;
}

/* ---- the core's verdict on a unit (its status after it, once idle) ---- */
static uint16_t v_chk, v_fr;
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

/* ---- the pieces of memory gathered into units of UNIT data words, each sent, checked and read back ---- */
enum { UNIT = ORFX_PEND, PIECES = 64, UBUF = UNIT + 3 * PIECES };
static uint16_t ubuf[UBUF];
static uint32_t un, uwords;                /* words in ubuf; data words among them */
static int upieces;
static bool uok;                           /* every unit so far right */

static void unit_send()                    /* SYNC, the unit, CHECK with its sum and count */
{
    put_(ORFX_SYNC_WORD);
    uint32_t sum = putn_(ubuf, un);
    put_(ORFX_OP_CHECK);
    put_((uint16_t)sum);
    put_((uint16_t)un);
    orfx_n_units++;
}

static bool unit_flush()
{
    if (!un) return true;
    for (int tries = 0; tries < 32; tries++)
    {
        unit_send();
        OrfxState s;
        if (!state_(&s)) return false;
        if (verdict(&s, false)) { un = 0; uwords = 0; upieces = 0; return true; }
        orfx_n_retry++;
    }
    return false;                           /* (32 times wrong: the core is not usable) */
}

/* n words of memory m from word address a: b (a byte memory, big-endian words: Cannonball's tile and text RAM)
   or w (words) is the memory's start */
static void piece(int m, uint32_t a, uint32_t n, const uint8_t* b, const uint16_t* w)
{
    while (n && uok)
    {
        uint32_t k = n < UNIT - uwords ? n : UNIT - uwords;
        uint16_t* d = ubuf + un;
        d[0] = (uint16_t)(ORFX_OP_SELECT | m); d[1] = (uint16_t)a; d[2] = (uint16_t)(ORFX_OP_DATA | k);
        d += 3;
        if (w) memcpy(d, w + a, k * 2);
        else
        {
            const uint8_t* src = b + 2 * a;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
            memcpy(d, src, k * 2);          /* (the SH2: as it lies) */
#else
            for (uint32_t i = 0; i < k; i++) d[i] = (uint16_t)(src[2 * i] << 8 | src[2 * i + 1]);
#endif
        }
        un += 3 + k; uwords += k; upieces++; a += k; n -= k;
        orfx_stats.words += k;
        if (uwords >= UNIT || upieces == PIECES) uok = unit_flush();
    }
}
static void units_begin() { un = 0; uwords = 0; upieces = 0; uok = true; }
static bool units_end() { if (uok) uok = unit_flush(); return uok; }

/* ---- what changed ---- */
uint32_t orfx_dirty_tile[64], orfx_dirty_text[4], orfx_dirty_pal[8];
OrfxStats orfx_stats;
/* (a word more each, on a 4-byte boundary: a shadow starts where its memory does, on the boundary or 2 past it, so
   that blk_same compares 32 bits at a time - the memories are members of objects, laid where the compiler put them) */
static uint16_t shadow_spr_buf[0x400 + 2] __attribute__((aligned(4)));
static uint16_t shadow_road_buf[0x800 + 2] __attribute__((aligned(4)));
static inline uint16_t* shadow_of(uint16_t* buf, const uint16_t* mem) { return buf + (((uintptr_t)mem >> 1) & 1); }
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

/* a word memory against its shadow, in blocks of 16 words: the blocks with a word that differs, neighbours joined.
   (Until V9 this went word by word, with runs joined across gaps under 4: 40 SH2 cycles a word where the road's
   memory changes - 5.5 ms a picture in the race for 3,072 words, more than sending them all would cost. Blocks: 8
   compares of 32 bits each, a tenth of the pieces; a few unchanged words ride along.) */
enum { DBLK = 16 };
static inline bool blk_same(const uint16_t* a, const uint16_t* b)
{
    const uintptr_t al = ((uintptr_t)a | (uintptr_t)b) & 3;
    if (al == 0)                            /* both on a 4-byte boundary: 8 compares */
    {
        const uint32_t* p = (const uint32_t*)a; const uint32_t* q = (const uint32_t*)b;
        return ((p[0] ^ q[0]) | (p[1] ^ q[1]) | (p[2] ^ q[2]) | (p[3] ^ q[3]) |
                (p[4] ^ q[4]) | (p[5] ^ q[5]) | (p[6] ^ q[6]) | (p[7] ^ q[7])) == 0;
    }
    if (al == 2 && !(((uintptr_t)a ^ (uintptr_t)b) & 3))     /* both 2 past one: a word, 7 compares, a word */
    {
        const uint32_t* p = (const uint32_t*)(a + 1); const uint32_t* q = (const uint32_t*)(b + 1);
        return ((uint32_t)(a[0] ^ b[0]) | (uint32_t)(a[15] ^ b[15]) |
                (p[0] ^ q[0]) | (p[1] ^ q[1]) | (p[2] ^ q[2]) | (p[3] ^ q[3]) |
                (p[4] ^ q[4]) | (p[5] ^ q[5]) | (p[6] ^ q[6])) == 0;
    }
    uint32_t d = 0;                         /* (one of each: word by word - the shadows are laid to avoid it) */
    for (int i = 0; i < DBLK; i++) d |= (uint32_t)(a[i] ^ b[i]);
    return d == 0;
}
static uint32_t diff(int m, const uint16_t* now, uint16_t* shadow, uint32_t n)     /* n: a multiple of DBLK */
{
    uint32_t total = 0;
    for (uint32_t i = 0; i < n; )
    {
        if (sent_once && blk_same(now + i, shadow + i)) { i += DBLK; continue; }
        uint32_t e = i + DBLK;
        while (e < n && !(sent_once && blk_same(now + e, shadow + e))) e += DBLK;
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
    /* (the sprite and road memories are the halves the game is not writing: Cannonball swaps them by pointer, so
       each shadow belongs to a memory number, not to an address) */
    static uint16_t* sh_spr = 0; static uint16_t* sh_road = 0;      /* (laid once: a shadow never moves) */
    if (!sh_spr) { sh_spr = shadow_of(shadow_spr_buf, OrfxAccess::spr()); sh_road = shadow_of(shadow_road_buf, OrfxAccess::road()); }
    orfx_stats.spr  = diff(ORFX_M_SPR, OrfxAccess::spr(), sh_spr, 0x400);
    orfx_stats.road = diff(ORFX_M_ROAD, OrfxAccess::road(), sh_road, 0x800);
    sent_once = true;
    if (!units_end()) return false;

    uint16_t reg[5];                        /* the frame's own unit: the registers, CHECK, GO */
    reg[ORFX_R_ROADCTL] = OrfxAccess::road_control();
    reg[ORFX_R_BANK0] = OrfxAccess::bank(0);
    reg[ORFX_R_BANK1] = OrfxAccess::bank(1);
    reg[ORFX_R_FLAGS] = (uint16_t)((video.enabled ? 1 : 0) |
                        ((!config.engine.fix_bugs || oroad.horizon_base != ORoad::HORIZON_OFF) ? 2 : 0));
    reg[ORFX_R_XCLAMP] = OrfxAccess::x_clamp();
    units_begin();
    piece(ORFX_M_REG, 0, 5, 0, reg);
    unit_send();
    put_((uint16_t)(ORFX_OP_GO | (buf & 3)));    /* (bit 1: a run-length picture) */
    return true;
}

/* ---- SUM (kit 13): the two memories of the core nothing else checks ---- */
void orfx_sum_ask(int k)
{
    units_begin();
    unit_send();                            /* SYNC, CHECK of nothing: a SUM, like a GO, only straight after one */
    put_((uint16_t)(ORFX_OP_SUM | (k & 31)));
}

int orfx_sum_done()
{
    OrfxState s;
    if (!state_(&s)) return -1;
    return verdict(&s, false) ? 1 : 0;
}

typedef uint32_t __attribute__((may_alias)) long_be;    /* (a big-endian CPU's own 32 bits, wherever they lie) */
static uint32_t sum_bytes(const uint8_t* p, uint32_t n)  /* n bytes (a multiple of 4) as big-endian 32-bit numbers */
{
    uint32_t sum = 0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    if (!((uintptr_t)p & 3))                /* (the SH2: on a 4-byte boundary, as they lie) */
    {
        const long_be* q = (const long_be*)p;
        for (n >>= 2; n; n--) sum += *q++;
        return sum;
    }
#endif
    for (uint32_t i = 0; i < n; i += 4)
        sum += (uint32_t)p[i] << 24 | (uint32_t)p[i + 1] << 16 | (uint32_t)p[i + 2] << 8 | p[i + 3];
    return sum;
}

uint32_t orfx_tile_sum(int k)
{
    return sum_bytes(video.tile_layer->tile_ram + ((uint32_t)(k & 15) << 12), 0x1000);
}

void orfx_tile_again(int k)                 /* page k: 128 blocks of 32 bytes */
{
    for (int i = 0; i < 4; i++) orfx_dirty_tile[(k & 15) * 4 + i] = 0xffffffffu;
}

uint32_t orfx_gfx_sum(const uint8_t* sprites, const uint8_t* tiles, const uint8_t* road512)
{
    uint32_t sum = sum_bytes(sprites, 0x100000) + sum_bytes(tiles, 0x40000);
    for (uint32_t i = 0; i < 512 * 512; i += 16)        /* the road as the core has it: 8 pixels of 2 bits a word */
    {
        uint32_t v = 0;
        for (int x = 0; x < 16; x++) v = v << 2 | (road512[i + x] & 3);
        sum += v;
    }
    return sum;
}

int orfx_frame_done()
{
    OrfxState s;
    if (!state_(&s)) return -1;
    if (verdict(&s, true)) return 1;
    orfx_n_skipped++;                       /* (its registers come again with the next frame) */
    return 0;
}
