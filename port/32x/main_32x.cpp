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
#define CB_DIAG_TEXT          1             /* CB-M1b: Genesis text (green STATE) stays on */

#define SH2_WDT_RTCNT         (*(volatile unsigned char *)0xFFFFFE81)
#define SH2_WDT_WTCSR_TCNT    (*(volatile unsigned short *)0xFFFFFE80)
#define SH2_WDT_VCR           (*(volatile unsigned short *)0xFFFFFEE4)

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

extern "C" void secondary()
{
    while (1)
    {
        int cmd;
        while ((cmd = MARS_SYS_COMM4) == 0) {}
        if (cmd == MARS_CMD_CACHE)
            CacheClear();
        MARS_SYS_COMM4 = 0;                         /* M3: the slave gets the drawing */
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

// --------------------------------------------------------------------- status screen
static void status(uint16_t pad, int32_t avgTenths, int32_t maxTenths, int tps)
{
    char b[41], *p;
    p = putStr(b, "STATE "); p = putDec(p, outrun.game_state, 2);
    p = putStr(p, "   TICKS/S "); p = putDec(p, tps, 2); *p = 0;
    text(1, 3, b, C_WHITE);

    p = putStr(b, "SPEED "); p = putDec(p, (int32_t)(oinitengine.car_increment >> 16), 4);
    p = putStr(p, "  ROAD "); p = putDec(p, (int32_t)(oroad.road_pos >> 16), 6); *p = 0;
    text(1, 5, b, C_WHITE);

    p = putStr(b, "SCORE "); p = putHex(p, ostats.score, 8);
    p = putStr(p, "  TIME "); p = putHex(p, ostats.time_counter, 2); *p = 0;
    text(1, 6, b, C_WHITE);

    p = putStr(b, "GEAR "); p = putStr(p, oinputs.gear ? "HI" : "LO");
    p = putStr(p, "   SOUND "); p = putHex(p, cb_last_sound, 2);
    p = putStr(p, "   PAD "); p = putHex(p, pad, 4); *p = 0;
    text(1, 7, b, C_WHITE);

    p = putStr(b, "LOGIC MS "); p = putMs(p, avgTenths);
    p = putStr(p, "  MAX "); p = putMs(p, maxTenths); *p = 0;
    text(1, 9, b, maxTenths > 333 ? C_RED : C_GREEN);  /* 33.3 ms = one 30 fps frame */

    text(1, 12, "B GAS  A BRAKE  C GEAR  START", C_GREY);
    text(1, 13, "MODE VIEW    (NO PICTURE YET: M2)", C_GREY);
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

    int32_t last = gFrameIndex;
    int32_t secFrame = last;
    int ticks = 0, tps = 0;
    uint32_t sum = 0, worst = 0, n = 0;
    int32_t avgShow = 0, maxShow = 0;
    uint16_t pad = 0;
    int vsync = (MARS_VDP_DISPMODE & MARS_NTSC_FORMAT) ? 60 : 50;

    while (1)
    {
        int32_t frame;
        while ((frame = gFrameIndex) - last < 2) {}         /* 30 ticks a second (NTSC) */
        last = frame;                                       /* M1: late ticks are dropped */

        MARS_SYS_COMM2 = 0;
        cdCmd(CD_CMD_GET_PAD);
        pad = MARS_SYS_COMM8;
        if ((pad & SEGA_CTRL_TYPE) == SEGA_CTRL_NONE) pad = 0;

        uint32_t t0 = now();
        cb_tick(pad);
        uint32_t dt = now() - t0;
        sum += dt; n++; if (dt > worst) worst = dt;
        ticks++;

        if (frame - secFrame >= vsync)
        {
            secFrame += vsync;
            tps = ticks; ticks = 0;
            avgShow = tenthsMs(sum / (n ? n : 1));
            maxShow = tenthsMs(worst);
            sum = worst = n = 0;
        }

        pageWait();
        status(pad, avgShow, maxShow, tps);
        pageFlip();
    }
    return 0;
}
