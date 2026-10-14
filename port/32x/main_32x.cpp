/***************************************************************************
    Cannonball CD32X - milestone M1: the OutRun engine on the master SH2.

    1. OUTRUN.PAK (tools/pack_outrun.py) is copied from the CD into the RAM cart
       (Sub-CPU CMD 38 file 200, then CMD 46 per 32 KB chunk -> cart slot 4 =
       cart offset 0x080000 = SH2 address 0x02080000).  The disc and its Sub-CPU
       program are OpenLara CD32X's, unchanged: file 200 is TITLE.PKD there, so
       the pack goes on the disc under that name.
    2. cb_init() points the engine at the pack (no copies: the ROM data is read
       straight from the cart).
    3. cb_tick() runs the game logic 30 times a second with the pad from CMD 48.

    No picture of the game yet (M2) and no sound (M4): the screen shows the
    engine's state as text, so the logic can be checked on the console:
        state, speed, road position, score, timer, gear, last sound command,
        logic time per tick (ms, average and worst) and ticks per second.

    The Sub-CPU / 68000 side and the CD loader are the OpenLara CD32X ones.
***************************************************************************/
#include <string.h>
#include "32x.h"
#include "font8x8.h"
#include "cb_core.hpp"
#include "engine/outrun.hpp"
#include "engine/oinitengine.hpp"
#include "engine/oinputs.hpp"
#include "engine/oroad.hpp"
#include "engine/ostats.hpp"
#include "render_cd32x.hpp"
#include "globals.hpp"

#define CD_CMD_OPEN_FILE      38
#define CD_CMD_CHUNK_TO_CART  46
#define CD_CMD_GET_PAD        48
#define CD_CMD_TEXT_ONOFF     52
#define CD_FILE_OUTRUN        200           /* OpenLara Sub-CPU, unchanged: 200 = TITLE.PKD -> slot 4 */
#define CD_PACK_CART          0x02080000    /* cart offset 0x080000 as the SH2 sees it */
#define CD_COMM8_32           (*(volatile uint32_t *)0x20004028)
#define CD_COMM12_16          (*(volatile uint16_t *)0x2000402C)
#define CD_STATE(code)        (CD_COMM12_16 = (uint16_t)(code))
#define MARS_CMD_CACHE        0x7A5B        /* slave: clear your cache */
#define MARS_CMD_DRAW         0x4452        /* slave: draw the odd bands of this picture (M3) */
#define BAND                  16            /* lines per drawing band */
#define CB_DIAG_TEXT          0             /* Genesis text off: it covers the 32X screen */

#define SH2_WDT_RTCNT         (*(volatile unsigned char *)0xFFFFFE81)
#define SH2_WDT_WTCSR_TCNT    (*(volatile unsigned short *)0xFFFFFE80)
#define SH2_WDT_VCR           (*(volatile unsigned short *)0xFFFFFEE4)

#define FAST __attribute__((section(".data.fast"), noinline))   /* runs from SDRAM */
#define FRAME_WIDTH           320
#define FRAME_HEIGHT          224

extern "C" {
    volatile uint32_t mars_pwdt_ovf_count = 0;      /* crt0.s: watchdog overflows */
    volatile uint32_t mars_swdt_ovf_count = 0;
}
volatile int32_t gFrameIndex = 0;

extern "C" void pri_vbi_handler() { gFrameIndex++; }

extern "C" void sec_dma1_handler()
{
    SH2_DMA_CHCR1;
    SH2_DMA_CHCR1 = 0;
}

FAST static void draw_bands(int who, int first, bool profile);

extern "C" void secondary()
{
    while (1)
    {
        int cmd;
        while ((cmd = MARS_SYS_COMM4) == 0) {}
        if (cmd == MARS_CMD_CACHE)
        {
            CacheClear();                   /* two statements (32x.h macro) */
        }
        else if (cmd == MARS_CMD_DRAW)
        {
            CacheClear();                   /* see the master's new game state, not old cache lines */
            draw_bands(1, BAND, false);     /* the odd bands (M3) */
        }
        MARS_SYS_COMM4 = 0;
    }
}

// ------------------------------------------------------------------- Sub-CPU commands
static void cdPause() { for (volatile int k = 0; k < 64; k++) {} }

static void cdCmd(uint16_t cmd)
{
    MARS_SYS_COMM0 = cmd;
    for (int n = 0; n < 2000000 && MARS_SYS_COMM0 != 0; n++)
        cdPause();
}

// --------------------------------------------------------------------- screen (256 colours)
enum { C_BLACK, C_WHITE, C_GREEN, C_RED, C_YELLOW, C_GREY, C_BLUE };
static const uint16_t gPal[] = { 0x0000, 0x7FFF, 0x03E0, 0x001F, 0x03FF, 0x4210, 0x5000 };   /* BGR555 */

static uint16_t pageIndex = 0;
static void pageWait() { while ((MARS_VDP_FBCTL & MARS_VDP_FS) != pageIndex) {} }
static void pageFlip() { pageIndex ^= 1; MARS_VDP_FBCTL = pageIndex; }
static volatile uint16_t* fbRow(int y) { return (volatile uint16_t*)&MARS_FRAMEBUFFER + 0x100 + y * (FRAME_WIDTH / 2); }

static void fill(int y0, int y1, uint8_t c)
{
    uint16_t w = (uint16_t)((c << 8) | c);
    for (int y = y0; y < y1; y++)
    {
        volatile uint16_t* r = fbRow(y);
        for (int x = 0; x < FRAME_WIDTH / 2; x++) r[x] = w;   /* frame buffer: 16-bit writes only */
    }
}

static void setPalette()
{
    for (int i = 0; i < 256; i++)
    {
        while ((MARS_VDP_FBCTL & MARS_VDP_PEN) == 0) {}   /* palette writable only in blanking */
        (&MARS_CRAM)[i] = i < (int)(sizeof(gPal) / 2) ? gPal[i] : 0;
    }
}

static void text(int col, int row, const char* s, uint8_t fg)   /* 40 x 28 characters */
{
    for (; *s && col < 40; s++, col++)
    {
        int ch = (uint8_t)*s - 0x20;
        if (ch < 0 || ch >= (int)(sizeof(font8x8) / 8)) ch = 0;
        for (int y = 0; y < 8; y++)
        {
            uint8_t bits = font8x8[ch][y];
            volatile uint16_t* r = fbRow(row * 8 + y) + col * 4;
            for (int x = 0; x < 4; x++, bits <<= 2)
                r[x] = (uint16_t)(((bits & 0x80) ? fg << 8 : C_BLUE << 8) | ((bits & 0x40) ? fg : C_BLUE));
        }
    }
}

/* tiny formatters (no sprintf: it would pull half of newlib in) */
static char* putHex(char* p, uint32_t v, int digits)
{
    for (int i = digits - 1; i >= 0; i--) *p++ = "0123456789ABCDEF"[(v >> (i * 4)) & 15];
    return p;
}
static char* putDec(char* p, int32_t v, int width)
{
    char t[12]; int n = 0;
    bool neg = v < 0; uint32_t u = neg ? -v : v;
    do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (neg) t[n++] = '-';
    while (width-- > n) *p++ = ' ';
    while (n) *p++ = t[--n];
    return p;
}
static char* putStr(char* p, const char* s) { while (*s) *p++ = *s++; return p; }

// --------------------------------------------------------------------- timing (watchdog)
static uint32_t now()                       /* watchdog ticks, 178 us each (clock / 4096) */
{
    uint32_t o1, o2; uint8_t c;
    do { o1 = mars_pwdt_ovf_count; c = SH2_WDT_RTCNT; o2 = mars_pwdt_ovf_count; } while (o1 != o2);
    return (o1 << 8) | c;
}
static int32_t tenthsMs(uint32_t ticks) { return (int32_t)((ticks * 178 + 50) / 100); }   /* 0.1 ms */
static char* putMs(char* p, int32_t tenths) { p = putDec(p, tenths / 10, 3); *p++ = '.'; *p++ = (char)('0' + tenths % 10); return p; }

// --------------------------------------------------------------------- loading
static void screenAll(const char* line1, const char* line2, uint8_t bg)
{
    for (int i = 0; i < 2; i++)             /* both buffers */
    {
        pageWait();
        fill(0, FRAME_HEIGHT, bg);
        text(1, 1, "CANNONBALL CD32X  M1", C_YELLOW);
        if (line1) text(1, 3, line1, C_WHITE);
        if (line2) text(1, 4, line2, C_WHITE);
        pageFlip();
    }
    pageWait();
}

/* returns the length, -1 not on the disc, -2 bad chunk(s), -3/-4 no answer */
static int32_t cdLoadToCart(uint16_t file)
{
    MARS_SYS_COMM2 = file;
    cdCmd(CD_CMD_OPEN_FILE);
    if (MARS_SYS_COMM0 != 0) return -3;
    int32_t len = (int32_t)CD_COMM8_32;
    if (len <= 0) return -1;

    int bad = 0;
    uint32_t chunks = ((uint32_t)len + 32767) >> 15;
    for (uint32_t c = 0; c < chunks; c++)
    {
        MARS_SYS_COMM2 = (uint16_t)(c | 0x8000);    /* no read-back (faster) */
        CD_COMM12_16 = 0;
        cdCmd(CD_CMD_CHUNK_TO_CART);
        if (MARS_SYS_COMM0 != 0) return -4;
        if (CD_COMM12_16 != 0) bad++;
        CD_STATE(0x4E80 | (c & 0x7F));

        char buf[40], *p = putStr(buf, "LOADING OUTRUN.PAK ");
        p = putDec(p, (int32_t)((c + 1) * 100 / chunks), 3); p = putStr(p, "%"); *p = 0;
        pageWait(); text(1, 3, buf, C_WHITE); pageFlip();
    }
    return bad ? -2 : len;
}

static void halt(const char* why, int32_t code)
{
    char buf[40], *p = putStr(buf, "CODE "); p = putDec(p, code, 0); *p = 0;
    screenAll(why, buf, C_RED);
    while (1) {}
}

// --------------------------------------------------------------------- the picture (M2/M3)
/* The frame is drawn 16 lines at a time (port/render_cd32x.cpp) in System 16 colour
   numbers (13 bits: 4096 colours + shadow).  Each band is converted straight into the
   32X frame buffer in 256-colour mode: every colour gets a palette slot the first time it
   appears (OutRun frames use at most ~160 colours, measured on the PC).  The new palette
   goes into the 32X in the same vertical blank as the buffer swap.
   M3: the master SH2 draws the even bands, the slave SH2 the odd ones, at the same time.
   Each SH2 has its own colour slots (master 1..126, slave 127..253), so they never wait
   for each other; a colour used in both halves simply gets two slots. */
#define SLOT_TEXT     254           /* status lines: white on black */
#define SLOT_TEXT_BG  255

extern uint16_t cd32x_palette[];     /* port/video_cd32x.cpp: the game's palette, BGR555 */
extern uint32_t cd32x_stage_time[6]; /* port/render_cd32x.cpp: time per drawing stage */
extern uint32_t (*cd32x_clock)();

struct Colours                       /* one SH2's share of the palette */
{
    uint8_t  map[0x2000];            /* System 16 colour -> slot (0 = none yet this picture) */
    uint16_t used[256];              /* slot -> System 16 colour */
    uint16_t pal[256];               /* slot -> 32X colour */
    int32_t  first, last, next, overflow;
};
static Colours  gCol[2];
static uint16_t gBand[2][S16_WIDTH * BAND];
#define UNCACHED(p) ((__typeof__(p))((uint32_t)(p) | 0x20000000))   /* the other SH2's results */

FAST static uint16_t s16_to_32x(uint16_t pix)
{
    uint16_t c = cd32x_palette[pix & 0xfff];
    if (pix & 0x1000) c = (uint16_t)((c >> 1) & 0x3def);    /* shadow: half brightness */
    return c ? c : 0x0400;                                   /* 0x0000 is see-through: black = 0x0400 */
}

FAST static uint32_t new_slot(Colours* c, uint32_t pix)
{
    if (c->next > c->last) { c->overflow++; return (uint32_t)c->last; }
    uint32_t sl = (uint32_t)c->next++;
    c->map[pix] = (uint8_t)sl;
    c->used[sl] = (uint16_t)pix;
    c->pal[sl] = s16_to_32x((uint16_t)pix);
    return sl;
}

FAST static void colours_reset(Colours* c)
{
    for (int i = c->first; i < c->next; i++) c->map[c->used[i]] = 0;
    c->next = c->first;
}

FAST static void band_to_fb(Colours* cl, const uint16_t* src, int y0, int y1)
{
    uint8_t* map = cl->map;
    for (int y = y0; y < y1; y++)
    {
        volatile uint32_t* dst = (volatile uint32_t*)fbRow(y);
        for (int x = 0; x < S16_WIDTH / 4; x++, src += 4)
        {
            uint32_t p0 = src[0] & 0x1fff, p1 = src[1] & 0x1fff, p2 = src[2] & 0x1fff, p3 = src[3] & 0x1fff;
            uint32_t a = map[p0]; if (!a) a = new_slot(cl, p0);
            uint32_t b = map[p1]; if (!b) b = new_slot(cl, p1);
            uint32_t c = map[p2]; if (!c) c = new_slot(cl, p2);
            uint32_t d = map[p3]; if (!d) d = new_slot(cl, p3);
            dst[x] = (a << 24) | (b << 16) | (c << 8) | d;   /* 4 pixels, one 32-bit write */
        }
    }
}

/* the bands one SH2 draws: first = 0 (master: even bands) or BAND (odd bands) */
FAST static void draw_bands(int who, int first, bool profile)
{
    Colours* c = &gCol[who];
    colours_reset(c);
    for (int y = first; y < S16_HEIGHT; y += 2 * BAND)
    {
        Cd32xRender::render_band(gBand[who], y, y + BAND, profile);
        uint32_t tc = profile ? now() : 0;
        band_to_fb(c, gBand[who], y, y + BAND);
        if (profile) cd32x_stage_time[5] += now() - tc;
    }
}

/* after the buffer swap, in the vertical blank: this picture's colours into the 32X */
static void palette_to_cram()
{
    volatile uint16_t* cram = &MARS_CRAM;
    for (int w = 0; w < 2; w++)
    {
        const Colours* c = UNCACHED(&gCol[w]);              /* the slave wrote gCol[1] */
        int next = c->next;
        for (int i = c->first; i < next; i++) cram[i] = c->pal[i];
    }
    cram[SLOT_TEXT] = 0x7FFF;
    cram[SLOT_TEXT_BG] = 0x0400;
}

static void overlay(int row, const char* s)                /* one line of 8x8 text */
{
    for (int col = 0; *s && col < 40; s++, col++)
    {
        int ch = (uint8_t)*s - 0x20;
        if (ch < 0 || ch >= (int)(sizeof(font8x8) / 8)) ch = 0;
        for (int y = 0; y < 8; y++)
        {
            uint8_t bits = font8x8[ch][y];
            volatile uint16_t* r = fbRow(row * 8 + y) + col * 4;
            for (int x = 0; x < 4; x++, bits <<= 2)
                r[x] = (uint16_t)((((bits & 0x80) ? SLOT_TEXT : SLOT_TEXT_BG) << 8) |
                                  ((bits & 0x40) ? SLOT_TEXT : SLOT_TEXT_BG));
        }
    }
}

// --------------------------------------------------------------------- main
extern "C" long __CTOR_LIST__[];        /* mars.ld: count, then the constructors, then 0 */

int main()
{
    while ((MARS_SYS_INTMSK & MARS_SH2_ACCESS_VDP) == 0) {}
    MARS_VDP_DISPMODE = MARS_224_LINES | MARS_VDP_MODE_256;

    for (int page = 0; page < 2; page++)
    {
        pageFlip();
        pageWait();
        volatile uint16_t* lineTable = &MARS_FRAMEBUFFER;
        for (int i = 0; i < 256; i++)
            lineTable[i] = (uint16_t)(0x100 + (i < FRAME_HEIGHT ? i : FRAME_HEIGHT - 1) * (FRAME_WIDTH / 2));
        fill(0, FRAME_HEIGHT, C_BLUE);
    }
    setPalette();

    SH2_WDT_VCR = (65 << 8) | (SH2_WDT_VCR & 0x00FF);       /* watchdog = timer, 178 us ticks */
    SH2_INT_IPRA = (SH2_INT_IPRA & 0xFF0F) | 0x0020;
    SH2_WDT_WTCSR_TCNT = 0x5A00;
    SH2_WDT_WTCSR_TCNT = 0xA53E;

    MARS_SYS_COMM4 = 0;
    MARS_SYS_COMM2 = CB_DIAG_TEXT;                          /* Genesis text: on while troubleshooting */
    cdCmd(CD_CMD_TEXT_ONOFF);
    CD_STATE(0x4B00);                                       /* engine main() reached */

    for (long i = __CTOR_LIST__[0]; i >= 1; i--)          /* C++ constructors (engine objects), */
        ((void (*)())__CTOR_LIST__[i])();                   /* crt0.s does not call them          */

    CD_STATE(0x4B01);                                       /* constructors done, load starts */
    screenAll("LOADING OUTRUN.PAK", 0, C_BLUE);
    int32_t len = cdLoadToCart(CD_FILE_OUTRUN);
    if (len < 0)
    {
        CD_STATE(len == -1 ? 0x4BE1 : len == -2 ? 0x4BE2 : 0x4BE4);   /* not on disc / bad chunk / no answer */
        halt(len == -1 ? "OUTRUN.PAK IS NOT ON THE DISC" : "OUTRUN.PAK DID NOT LOAD", len);
    }
    CD_STATE(0x4B02);                                       /* pack in the cart */
    CacheClear();                                           /* the cart changed under the cache */
    MARS_SYS_COMM4 = MARS_CMD_CACHE;
    while (MARS_SYS_COMM4) {}

    if (!cb_init((const uint8_t*)CD_PACK_CART))
    {
        CD_STATE(0x4BE3);                                   /* pack header wrong */
        halt("OUTRUN.PAK IS NOT A VALID PACK", 0);
    }
    CD_STATE(0x4B03);                                       /* engine initialised */

    CD_STATE(0x4B10);                                       /* game loop running: Sub-CPU quiet */
    screenAll(0, 0, C_BLUE);

    /* Game logic: 30 ticks a second (one per 2 vblanks), at most 2 ticks per picture, so
       the game keeps its speed while drawing is slower than the logic (M3: drawing split
       over both SH2s).  Status line at the bottom: Z on a 6-button pad hides/shows it. */
    int32_t lastTick = gFrameIndex;
    int32_t secFrame = lastTick;
    int vsync = (MARS_VDP_DISPMODE & MARS_NTSC_FORMAT) ? 60 : 50;
    int pictures = 0, fps = 0;
    uint32_t tickSum = 0, drawSum = 0, tickN = 0, drawN = 0;
    int32_t tickShow = 0, drawShow = 0;
    int32_t stageShow[8] = { 0 };       /* PR BG TL RD SP TX CV (ms per picture) */
    uint32_t prepSum = 0, waitSum = 0;
    int32_t waitShow = 0;
    cd32x_clock = now;
    bool useSlave = true, slaveFailed = false;      /* Y on a 6-button pad: slave on/off */
    gCol[0].first = 1;   gCol[0].last = 126; gCol[0].next = 1;
    gCol[1].first = 127; gCol[1].last = 253; gCol[1].next = 127;
    uint16_t pad = 0, padOld = 0;
    bool showStatus = true;

    while (1)
    {
        int32_t due;
        while ((due = (gFrameIndex - lastTick) >> 1) < 1) {}
        if (due > 2) { lastTick = gFrameIndex - 4; due = 2; }   /* too far behind: let time go */

        for (int i = 0; i < due; i++)
        {
            MARS_SYS_COMM2 = 0;
            cdCmd(CD_CMD_GET_PAD);
            pad = MARS_SYS_COMM8;
            if ((pad & SEGA_CTRL_TYPE) == SEGA_CTRL_NONE) pad = 0;
            if ((pad & SEGA_CTRL_Z) && !(padOld & SEGA_CTRL_Z)) showStatus = !showStatus;
            if ((pad & SEGA_CTRL_Y) && !(padOld & SEGA_CTRL_Y) && !slaveFailed)
            {
                useSlave = !useSlave;
                CacheClear();               /* the master may hold old lines of the slave's colours */
            }
            padOld = pad;

            uint32_t t0 = now();
            cb_tick(pad);
            tickSum += now() - t0; tickN++;
            lastTick += 2;
        }

        uint32_t t1 = now();
        Cd32xRender::begin_frame();
        uint32_t t2 = now();
        prepSum += t2 - t1;
        if (useSlave)
        {
            MARS_SYS_COMM4 = MARS_CMD_DRAW;         /* slave: odd bands, at the same time */
            draw_bands(0, 0, true);                 /* master: even bands */
            uint32_t tw = now();
            int32_t n;
            for (n = 0; n < 4000000 && MARS_SYS_COMM4 != 0; n++)
                for (volatile int k = 0; k < 8; k++) {}
            if (MARS_SYS_COMM4 != 0)        /* no answer: draw alone from now on */
            {
                useSlave = false; slaveFailed = true;
                CacheClear();
            }
            waitSum += now() - tw;
        }
        else
        {
            draw_bands(0, 0, true);
            draw_bands(1, BAND, true);
        }
        drawSum += now() - t1; drawN++;

        if (gFrameIndex - secFrame >= vsync)
        {
            secFrame += vsync;
            fps = pictures; pictures = 0;
            tickShow = tenthsMs(tickSum / (tickN ? tickN : 1));
            drawShow = tenthsMs(drawSum / (drawN ? drawN : 1));
            uint32_t dn = drawN ? drawN : 1;
            stageShow[0] = tenthsMs(prepSum / dn);
            for (int i = 0; i < 6; i++) { stageShow[i + 1] = tenthsMs(cd32x_stage_time[i] / dn); cd32x_stage_time[i] = 0; }
            waitShow = tenthsMs(waitSum / dn);
            prepSum = waitSum = 0;
            tickSum = drawSum = tickN = drawN = 0;
        }
        if (showStatus)
        {
            int cols = (gCol[0].next - gCol[0].first) + (UNCACHED(&gCol[1])->next - gCol[1].first);
            char b[41], *p = putStr(b, "FPS"); p = putDec(p, fps, 3);
            p = putStr(p, " LOGIC"); p = putMs(p, tickShow);
            p = putStr(p, " DRAW"); p = putMs(p, drawShow);
            p = putStr(p, " COL"); p = putDec(p, cols, 4);
            *p = 0;
            overlay(27, b);
            /* master's share, ms per picture: PR prepare, BG road sky, TL tiles, RD road,
               SP sprites, TX text, CV convert to 32X pixels, W wait for the slave */
            static const char* const names[7] = { "PR", "BG", "TL", "RD", "SP", "TX", "CV" };
            p = b;
            for (int i = 0; i < 7; i++) { p = putStr(p, names[i]); p = putDec(p, (stageShow[i] + 5) / 10, 2); }
            p = putStr(p, " W"); p = putDec(p, (waitShow + 5) / 10, 2);
            p = putStr(p, useSlave ? " 2CPU" : (slaveFailed ? " S!" : " 1CPU"));
            *p = 0;
            overlay(26, b);
        }

        pageFlip();                     /* swaps at the next vertical blank */
        pageWait();                     /* ...which has begun now */
        palette_to_cram();              /* still in the blank: the new frame's colours */
        pictures++;
    }
    return 0;
}
