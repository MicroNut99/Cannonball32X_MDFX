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
#include "link.hpp"
#include "cb_core.hpp"
#include "engine/outrun.hpp"
#include "engine/oinitengine.hpp"
#include "engine/oinputs.hpp"
#include "engine/oferrari.hpp"
#include "engine/outils.hpp"
#include "main.hpp"
#include "engine/oroad.hpp"
#include "engine/ostats.hpp"
#include "engine/otraffic.hpp"
#include "engine/audio/osoundint.hpp"
#include "render_cd32x.hpp"
#include "globals.hpp"
#include "roms.hpp"

/* EDCD-1 (11 Nov 2026): the Mega EverDrive PRO build (edcd/build_edcd.sh), both switches off by default -
   off, this file builds the same program as before, byte for byte.
   CB_EDCD=1   the launcher is packed (tools/or_sdpack.py): OUTRUN.PAK comes with it from the SD card and is
               checked in the cart (its CRC) instead of being read from the CD; if it is not there, it is read
               from the CD with both SH2s off the cart during each copy (RV = 1 on the EverDrive gives an SH2
               cart read garbage: the slave parks in SDRAM, the master waits in SDRAM, as OpenLara CD32X EDCD).
   CB_ORDBG=1  the debug core (fpga/ordbg/, mega-pro.rbf beside the launcher): the boot screens say what it
               answered, every state code is posted to it, every picture marked, the timings set into its
               values; X on a 6-button pad shows its panel over the game. Without the core it shows NONE. */
#ifndef CB_EDCD
#define CB_EDCD  0
#endif
#ifndef CB_ORDBG
#define CB_ORDBG 0
#endif
/* M4a (11 Nov 2026): CB_MUSIC=1 the game's music commands play the disc's CD audio tracks (the owner's recordings,
   tools/or_music.py): 0x85 Magical Sound Shower = track 2, 0x81 Passing Breeze = 3, 0x82 Splash Wave = 4,
   0xA5 Last Wave = 5 (track 6, Vivacious, is on the disc but no command asks for it); 0x00 (FM_RESET) stops it.
   0x80 (RESET) does not: the game sends it at every car it passes (otraffic.cpp). */
#ifndef CB_MUSIC
#define CB_MUSIC 0
#endif
/* M4b: CB_SFX=1 the game's one-shot effects on the Sega CD's PCM chip: SFX01.BIN on the disc (tools/or_sfx.py: the
   arcade's own effects, rendered from your ROMs by Cannonball's sound code, tools/sfx_render), loaded with CMD 53
   at the start, each played with the next pad request (CMD 48, the effect in COMM0's high byte). The table
   gSfxOf below is or_sfx.py's EFFECTS order. Looped effects (slip, crowd, safety zone, waves) and the engine
   are not there: the stack can neither stop a sample nor bend its pitch. */
#ifndef CB_SFX
#define CB_SFX 0
#endif
/* M5 (11 Nov 2026, the owner: "music in the attract mode as well", "an options window that opens when the start
   button is held down, exactly like FBNeo_MetalSlug"): CB_MENU=1 - START held half a second in a race opens the
   options window (Metal Slug CD32X's pause menu: the game stops, UP/DOWN pick, LEFT/RIGHT change, A or START does
   it, B goes back); with CB_MUSIC the attract mode plays a CD track (the window's ATTRACT MUSIC, Magical Sound
   Shower at first). Unset: the program as before. */
#ifndef CB_MENU
#define CB_MENU 0
#endif
/* M6 (11 Nov 2026): CB_FX=1 - the picture is drawn by the FPGA renderer core on the Mega EverDrive PRO
   (fpga/orfx: mega-pro.rbf beside the launcher). The master runs the game and sends each frame's video state as
   reads of the core's command window (port/orfx/orfx_send.cpp); the slave copies the finished picture from the
   cart into the 32X frame buffer. Without the core (another rbf, no rbf, a RAM cart) the SH2s draw as before. */
#ifndef CB_FX
#define CB_FX 0
#endif
/* V12 (12 Nov 2026): CB_SAVE=1 - the 20 high scores and the options window's settings are kept in the Sega CD's own
   backup RAM, through the stack's commands as they are (56 load, 57 a word out, 58 a word in, 59 save: one file of
   64 blocks whose name the build sets, CANNONBALL_ - edcd/build_edcd.sh). On with the EverDrive build only: the first
   build's stack is OpenLara's, whose file those commands would write. */
#ifndef CB_SAVE
#define CB_SAVE CB_EDCD
#endif
#if CB_SAVE
#include "engine/ohiscore.hpp"
#include "frontend/config.hpp"
#endif
#if CB_PWM
#include "pwm_sound.hpp"
#include "roms.hpp"
#endif
#if CB_FX
#include "orfx/orfx_send.hpp"
#include "../../fpga/orfx/model/orfx.h"
#endif
#if CB_ORDBG
#include "ordbg.h"
#include "main.hpp"                       /* cannonball::state */
#include "frontend/config.hpp"            /* the window's settings */
bool g_ordbg = false;
#endif

#define CD_CMD_OPEN_FILE      38
#define CD_CMD_CHUNK_TO_CART  46
#define CD_CMD_GET_PAD        48
#define CD_CMD_TEXT_ONOFF     52
#define CD_CMD_PLAY_TRACK     45            /* COMM2 = track (bit 15: once) */
#define CD_CMD_STOP_AUDIO     54
#define CD_CMD_LOAD_PCM       53            /* COMM2 = n: SFXnn.BIN -> COMM12 = effects */
#define CD_FILE_OUTRUN        200           /* OpenLara Sub-CPU, unchanged: 200 = TITLE.PKD -> slot 4 */
#define CD_PACK_CART          0x02080000    /* cart offset 0x080000 as the SH2 sees it */
#define CD_COMM8_32           (*(volatile uint32_t *)0x20004028)
#define CD_COMM12_16          (*(volatile uint16_t *)0x2000402C)
#if CB_ORDBG
#define CD_STATE(code)        do { uint16_t c_ = (uint16_t)(code); CD_COMM12_16 = c_; ordbg_post(c_); } while (0)
#else
#define CD_STATE(code)        (CD_COMM12_16 = (uint16_t)(code))
#endif
#define MARS_CMD_CACHE        0x7A5B        /* slave: clear your cache */
#define MARS_CMD_DRAW         0x4452        /* slave: draw the odd bands of this picture (M3) */
#define BAND                  16            /* lines per drawing band */
#define CB_DIAG_TEXT          0             /* Genesis text off: it covers the 32X screen */

#define SH2_WDT_RTCNT         (*(volatile unsigned char *)0xFFFFFE81)
#define SH2_WDT_RTCSR_R       (*(volatile unsigned char *)0xFFFFFE80)   /* (read: bit 7 = overflowed, not yet counted) */
#define SH2_WDT_WTCSR_TCNT    (*(volatile unsigned short *)0xFFFFFE80)
#define SH2_WDT_VCR           (*(volatile unsigned short *)0xFFFFFEE4)

#define FAST __attribute__((section(".data.fast"), noinline))   /* runs from SDRAM */
#if CB_EDCD
#define MARS_CMD_PARK         0x7A60        /* master -> slave: wait in SDRAM (OpenLara CD32X EDCD's numbers) */
#define MARS_CMD_PARK_ACK     0x7A61        /* slave -> master: parked; stays while COMM4 holds this */
#define MARS_CMD_FXCOPY       0x4658        /* slave: copy the FPGA's finished picture into the frame buffer (M6) */

#define PACK_MARK             0x2207FFE0u   /* tools/or_sdpack.py: "ORPK", length, CRC-32, ~CRC-32 */
#endif
#define FRAME_WIDTH           320
#define FRAME_HEIGHT          224

extern "C" {
    volatile uint32_t mars_pwdt_ovf_count = 0;      /* crt0.s: watchdog overflows */
    volatile uint32_t mars_swdt_ovf_count = 0;
}
volatile int32_t gFrameIndex = 0;
/* V17 (the owner: "it runs better with the diags off ... toggle the ticker on the bottom of the screen in the
   options"): the two status rows, 0 off (the default), 1 on, 2 on with the loop's times. Z still cycles them; the
   options window's STATUS ROWS sets them, and they are kept with the settings. An old core turns them on (its
   warning is on the upper row). */
static int gShowStatus = 0;
static int32_t gProfShow[8], gProfShow2[8];
int  cb_pad_layout = 0;                     /* V19: cb_core.cpp's Input::set_pad: 0 B gas A brake C gear, 1 A gas B brake,
                                               2 C gas B brake A gear (X low, Y high for SEPARATE gears: always) */
static int  gTtStage = 0;                   /* (V18, the options window's) TIME TRIAL / LEVEL's stage, 0-14 */
static int  gTtLaps = 3, gTtTraffic = 3, gContTraffic = 3;
static uint16_t gTtBest[15];                /* the best lap of each stage (the engine's counter; 0: none yet) */

extern "C" void pri_vbi_handler() { gFrameIndex++; }

extern "C" void sec_dma1_handler()
{
    SH2_DMA_CHCR1;
    SH2_DMA_CHCR1 = 0;
#if CB_PWM
    pwm_sound_irq();                        /* V18: the next block to the PWM, the ended one made again */
#endif
}

FAST static void slave_bands();
#if CB_FX
FAST static void slave_fx_copy();
#endif
#if CB_EDCD
/* runs from SDRAM with interrupts masked: spin while (*reg == value) == whileEqual (bounded); ack != 0 is
   written first. OpenLara CD32X EDCD's csSpin (engine/openlara-edsave.patch), the same timings. */
FAST static void sdram_spin(volatile unsigned short* reg, uint16_t value, int whileEqual, uint16_t ack)
{
    uint32_t sr, masked;
    __asm__ volatile ("stc sr,%0" : "=r"(sr));
    masked = sr | 0xF0u;
    __asm__ volatile ("ldc %0,sr" : : "r"(masked));
    if (ack) *reg = ack;
    for (int32_t n = 0; n < 4000000; n++)
    {
        if (((*reg == value) ? 1 : 0) != whileEqual) break;
        for (volatile int32_t k = 0; k < 64; k++) {}
    }
    __asm__ volatile ("ldc %0,sr" : : "r"(sr));
}
static void park_here() { sdram_spin(&MARS_SYS_COMM4, MARS_CMD_PARK_ACK, 1, MARS_CMD_PARK_ACK); }
#endif

extern "C" void secondary()
{
    while (1)
    {
        int cmd;
        while ((cmd = MARS_SYS_COMM4) == 0) {}
#if CB_EDCD
        if (cmd == MARS_CMD_PARK) { park_here(); continue; }   /* the master clears COMM4, not this loop */
#endif
        if (cmd == MARS_CMD_CACHE)
        {
            CacheClear();                   /* two statements (32x.h macro) */
        }
        else if (cmd == MARS_CMD_DRAW)
        {
            CacheClear();                   /* see the master's new game state, not old cache lines */
            slave_bands();                  /* bands from the bottom up (M3b) */
        }
#if CB_FX
        else if (cmd == MARS_CMD_FXCOPY)
            slave_fx_copy();
#endif
#if CB_PWM
        else if (cmd == MARS_CMD_SND_START)
            pwm_sound_slave_start();
#endif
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
#if CB_EDCD
static void cdCmdRV(uint16_t cmd)           /* a command whose 68000 side copies into the cart with RV = 1 */
{
    MARS_SYS_COMM0 = cmd;
    sdram_spin(&MARS_SYS_COMM0, 0, 0, 0);   /* from SDRAM until COMM0 == 0 */
}
static bool parkSlave()                     /* the slave into SDRAM (it is idle in secondary()) */
{
    int32_t n;
    for (n = 0; n < 2000000 && MARS_SYS_COMM4 != 0; n++) cdPause();
    if (MARS_SYS_COMM4 != 0) return false;
    MARS_SYS_COMM4 = MARS_CMD_PARK;
    for (n = 0; n < 2000000 && MARS_SYS_COMM4 != MARS_CMD_PARK_ACK; n++) cdPause();
    if (MARS_SYS_COMM4 != MARS_CMD_PARK_ACK) { MARS_SYS_COMM4 = 0; return false; }
    return true;
}
#endif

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
    uint8_t ovf;
    do { o1 = mars_pwdt_ovf_count; c = SH2_WDT_RTCNT; ovf = SH2_WDT_RTCSR_R; o2 = mars_pwdt_ovf_count; } while (o1 != o2);
    /* V12: the counter wrapped and its interrupt has not counted it yet (the SH2 takes an interrupt an instruction or
       two late): the time went back 45 ms for that one reading - once in a long while a status row showed
       "W.FPGA4008634.6" for a second. The overflow flag says so; a small count was read after the wrap. */
    if ((ovf & 0x80) && c < 0x80) o1++;
    return (o1 << 8) | c;
}
static int32_t tenthsMs(uint32_t ticks) { return (int32_t)((ticks * 178 + 50) / 100); }   /* 0.1 ms */
static char* putMs(char* p, int32_t tenths) { p = putDec(p, tenths / 10, 3); *p++ = '.'; *p++ = (char)('0' + tenths % 10); return p; }

// --------------------------------------------------------------------- loading
/* V35: the OutRun picture instead of the blue text screens. The launcher carries the boot picture (IMAGE.RAW:
   320 x 224 bytes, then 256 colours) in the program's bank at 0x060000, "ORSP" + its length at 0x05FFF0
   (tools/or_sdpack.py). With it there, the loading screens draw nothing at all - no text under the picture - and
   only a stop (halt, red) brings the text screen back. */
#define SPLASH_MARK   0x2205FFF0u
#define SPLASH_AT     0x22060000u
static bool gSplash = false;
static bool splashShow()
{
    const volatile uint32_t* m = (const volatile uint32_t*)SPLASH_MARK;
    if (m[0] != 0x4F525350u || m[1] != (uint32_t)(FRAME_WIDTH * FRAME_HEIGHT + 512)) return false;
    const volatile uint16_t* src = (const volatile uint16_t*)SPLASH_AT;
    for (int i = 0; i < 2; i++)             /* both buffers */
    {
        pageWait();
        volatile uint16_t* r = fbRow(0);
        for (int n = 0; n < FRAME_WIDTH * FRAME_HEIGHT / 2; n++) r[n] = src[n];
        pageFlip();
    }
    pageWait();
    const volatile uint16_t* pal = src + FRAME_WIDTH * FRAME_HEIGHT / 2;
    for (int i = 0; i < 256; i++)
    {
        while ((MARS_VDP_FBCTL & MARS_VDP_PEN) == 0) {}
        (&MARS_CRAM)[i] = pal[i];
    }
    return true;
}
static void setPalette();
static void screenAll(const char* line1, const char* line2, uint8_t bg)
{
    if (gSplash)
    {
        if (bg != C_RED) return;            /* the picture stays; nothing is drawn */
        gSplash = false;                    /* a stop: the text screen and its colours */
        setPalette();
    }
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
#if CB_EDCD
        if (!parkSlave()) return -5;                /* each copy: the slave in SDRAM first (OpenLara: per copy) */
        cdCmdRV(CD_CMD_CHUNK_TO_CART);              /* the copy runs with RV = 1: the master waits in SDRAM */
        MARS_SYS_COMM4 = 0;                         /* the slave back to its loop */
#else
        cdCmd(CD_CMD_CHUNK_TO_CART);
#endif
        if (MARS_SYS_COMM0 != 0) return -4;
        if (CD_COMM12_16 != 0) bad++;
        CD_STATE(0x4E80 | (c & 0x7F));

        char buf[40], *p = putStr(buf, "LOADING OUTRUN.PAK ");
        p = putDec(p, (int32_t)((c + 1) * 100 / chunks), 3); p = putStr(p, "%"); *p = 0;
        if (!gSplash) { pageWait(); text(1, 3, buf, C_WHITE); pageFlip(); }
    }
    return bad ? -2 : len;
}

static void halt(const char* why, int32_t code)
{
    char buf[40], *p = putStr(buf, "CODE "); p = putDec(p, code, 0); *p = 0;
    screenAll(why, buf, C_RED);
    while (1) {}
}

// --------------------------------------------------------------------- the picture (M3b)
/* The frame is drawn 16 lines at a time (port/render_cd32x.cpp) straight into 8-bit
   32X palette slots; a finished band is copied to the frame buffer as it is.
   Both SH2s draw: the master takes bands from the top, the slave from the bottom, until
   they meet (a band may be drawn twice at the meeting point - harmless).  Palette slots:
   master 1 up, slave 253 down.  The new palette goes into the 32X in the same vertical
   blank as the buffer swap. */
#define SLOT_TEXT     254           /* status lines: white on black */
#define SLOT_TEXT_BG  255
#define BANDS         (S16_HEIGHT / BAND)

extern uint32_t cd32x_stage_time[6]; /* port/render_cd32x.cpp: time per drawing stage */
extern uint32_t (*cd32x_clock)();

static Cd32xColours gCol[2];
static uint8_t  gBand[2][S16_WIDTH * BAND] __attribute__((aligned(4)));
static int32_t  gClaim[2];          /* the band each SH2 took last (read cache-through) */
static int32_t  gNoOther = 254;     /* the slave's "next slot" when the master draws alone */
static int32_t  gBandsDrawn[2];
#define UNCACHED(p) ((__typeof__(p))((uint32_t)(p) | 0x20000000))   /* the other SH2's data */

FAST static void band_to_fb(const uint8_t* src, int y0, int y1)
{
    const uint32_t* s4 = (const uint32_t*)src;
    for (int y = y0; y < y1; y++)
    {
        volatile uint32_t* dst = (volatile uint32_t*)fbRow(y);
        for (int x = 0; x < S16_WIDTH / 4; x += 4, s4 += 4)
        {
            dst[x] = s4[0]; dst[x + 1] = s4[1]; dst[x + 2] = s4[2]; dst[x + 3] = s4[3];
        }
    }
}

FAST static void draw_one(int who, int b, bool profile)
{
    int y = b * BAND;
    Cd32xRender::render_band(&gCol[who], gBand[who], y, y + BAND, profile);
    uint32_t tc = profile ? now() : 0;
    band_to_fb(gBand[who], y, y + BAND);
    if (profile) cd32x_stage_time[5] += now() - tc;
    gBandsDrawn[who]++;
}

/* master: bands 0, 1, 2 ... while the slave has not taken them */
FAST static void master_bands()
{
    volatile int32_t* mine = UNCACHED(&gClaim[0]);
    volatile int32_t* other = UNCACHED(&gClaim[1]);
    for (int b = 0; b < BANDS; b++)
    {
        *mine = b;
        int s = *other;
        if (b > s) break;
        draw_one(0, b, true);
        if (b == s) break;
    }
}

/* slave: bands 13, 12, 11 ... while the master has not taken them */
FAST static void slave_bands()
{
    Cd32xRender::colours_begin(&gCol[1], 253, -1, UNCACHED(&gCol[0].next));
    volatile int32_t* mine = UNCACHED(&gClaim[1]);
    volatile int32_t* other = UNCACHED(&gClaim[0]);
    for (int b = BANDS - 1; b >= 0; b--)
    {
        *mine = b;
        int m = *other;
        if (b < m) break;
        draw_one(1, b, false);
        if (b == m) break;
    }
}

/* after the buffer swap, in the vertical blank: this picture's colours into the 32X */
static void palette_to_cram()
{
    volatile uint16_t* cram = &MARS_CRAM;
    const Cd32xColours* m = &gCol[0];
    const Cd32xColours* sl = UNCACHED(&gCol[1]);           /* the slave wrote these */
    for (int i = 1; i < m->next; i++) cram[i] = m->pal[i];
    int snext = sl->next;
    if (sl->step != 0)
        for (int i = 253; i > snext; i--) cram[i] = sl->pal[i];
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

#if CB_FX
// --------------------------------------------------------------------- M6: the FPGA renderer (fpga/orfx)
#define FX_CART(a)    (0x22000000u + (uint32_t)(a))                 /* the cart, cache-through */
#define FX_STATUS(n)  (*(volatile uint16_t*)FX_CART(ORFX_STATUS + 2 * (n)))
static bool     g_fx = false;
static uint32_t gFxToggle;                  /* A17 of the command window: alternates word to word, 1 first */
static uint16_t gFxKey;                     /* the scramble: k += ORFX_KEY_STEP before each word, the word ^ k */
static uint32_t gFxWords;
static uint16_t gFxPal[256];                /* the shown picture's slot colours (the slave reads them) */
static bool     gFxRle = false;             /* the core can draw run-length pictures */

FAST static void fx_put(uint32_t w)         /* one word of the stream: a read of the command window (or SYNC) */
{
    if (w & ORFX_SYNC_WORD)
    {
        (void)*(volatile uint16_t*)FX_CART(ORFX_SYNC);
        gFxToggle = 0; gFxKey = 0;
        return;
    }
    gFxToggle ^= 0x20000;
    gFxKey = (uint16_t)(gFxKey + ORFX_KEY_STEP);
    (void)*(volatile uint16_t*)(FX_CART(ORFX_CMD_BASE) + gFxToggle + ((uint32_t)(uint16_t)(w ^ gFxKey) << 1));
    gFxWords++;
}

/* n data words in a row, from SDRAM, everything in registers: about 1 us a word (fx_put through orfx_send's out():
   7.6 us a word on the console, 12 ms a frame - run 10) */
FAST static uint32_t fx_putn(const uint16_t* src, uint32_t n)
{
    uint32_t tog = gFxToggle, key = gFxKey, sum = 0;
    const uint32_t base = FX_CART(ORFX_CMD_BASE);
    gFxWords += n;
    for (; n; n--)
    {
        uint32_t w = *src++;
        sum += w;
        tog ^= 0x20000;
        key = (key + ORFX_KEY_STEP) & 0xffff;
        (void)*(volatile uint16_t*)(base + tog + ((w ^ key) << 1));
    }
    gFxToggle = tog; gFxKey = (uint16_t)key;
    return sum;
}

/* A word the game decides on is read until two reads in a row agree (8 at most). The SH2s share the cart bus, and on
   the console a word read from the core now and then arrived as another (run 11's blinking pixels, FINDINGS): one
   wrong status would end a wait early or call a right unit wrong. gFxReread counts the reads that did not agree. */
static uint32_t gFxReread = 0;
FAST static uint16_t fx_rd2(uint32_t n)
{
    volatile uint16_t* p = (volatile uint16_t*)FX_CART(ORFX_STATUS + 2 * n);
    uint16_t a = *p;
    for (int i = 0; i < 8; i++)
    {
        uint16_t b = *p;
        if (a == b) break;
        gFxReread++;
        a = b;
    }
    return a;
}

static bool fx_idle(int32_t timeoutFrames)  /* the core done drawing (and loading) */
{
    int32_t t0 = gFrameIndex;
    while ((FX_STATUS(2) & 3) || (fx_rd2(2) & 3))           /* (idle only when read so twice more) */
        if (gFrameIndex - t0 > timeoutFrames) return false;
    return true;
}

static bool fx_state(OrfxState* s)          /* after a unit: the core idle, then its status words 2, 3, 7 */
{
    if (!fx_idle(120)) return false;
    s->status = fx_rd2(2);
    s->frames = fx_rd2(3);
    s->checks = fx_rd2(7);
    return true;
}

static void fx_show(int32_t b)              /* SHOW b (first after a SYNC), until the status says so */
{
    for (int i = 0; i < 4; i++)
    {
        fx_put(ORFX_SYNC_WORD);
        fx_put((uint16_t)(ORFX_OP_SHOW | b));
        if (((fx_rd2(2) >> 4) & 1) == (uint16_t)b) return;
    }
}

#if CB_ORDBG
static void fx_post_state()                 /* the core's state into the debug core's posts: 4BF0, then status, frames,
                                               then words 8-15 (orfx.h), each as a post */
{
    ordbg_post(0x4BF0);
    ordbg_post(FX_STATUS(2));
    ordbg_post(FX_STATUS(3));
    for (int i = 8; i < 16; i++) ordbg_post(FX_STATUS(i));
}
#endif

/* V11, a kit 13 core (status bit 6): the two memories of the core nothing checked - the graphics in its PSRAM and tile
   RAM in its SRAM, both read by the core alone. SUM makes the core add one up as it reads it (orfx.h); the game
   compares with its own:
    - the graphics once, before the first picture, against the sum of OUTRUN.PAK's sections in the cart (0.3 s for the
      game's sum, 0.14 s for the core's; a second time when they differ);
    - a page of tile RAM every 8th picture (16 pages: all of it every 4 s at 30 FPS), against the game's own sum taken
      when the last frame's units had gone. A wrong page is sent again, whole, with the next frame.
   The lower status row ends in K while every sum was right, in ! after one that was not: the upper row then shows
   them every other second (GFX <the core's>/<the game's> TILE <pages wrong> P<the last one> L<sums not made>). */
static bool     gFxSum = false;
/* V13: which core answered - 13 SUM (status bit 6), 12 the picture's sum (bit 5), 11 run-length pictures (bit 3),
   10 none of them. The console run of 13 Nov had the V12 disc and a kit 10 core still on the SD card (the new
   mega-pro.rbf was built but not the one loaded): plain pictures, no sums, the old blinking pixels - and nothing
   on the screen said so but "PL" and a missing K. An older core than FX_KIT now says so on the upper status row,
   every other second: LOADED FPGA CORE IS OLD: KIT 1<n>, WANT 13.
   V14: the kit is also found by what the core does (a SUM asked for: made or not), and a picture from a core
   without sums is verified by a second read of every line (slave_fx_copy). */
enum { FX_KIT = 16 };                       /* (V42: 16 - the FM effects come from the core; kit 15 played them wrong) */
static int32_t  gFxKit = 0;
static int32_t  gFxGfx = 0;                 /* the graphics' sum: 0 not asked, 1 right, 2 wrong, 3 the core made none */
static uint32_t gFxGfxCore = 0, gFxGfxWant = 0;
static uint32_t gFxTileErr = 0, gFxSumLost = 0;
static int32_t  gFxTileLast = -1;

/* SUM k: its unit, the core idle again, its word 18 saying this very sum was made (3 times at most).
   1: *sum is it; 0: not made; -1: the core is lost */
static int fx_sum(int32_t k, uint32_t* sum)
{
    for (int tries = 0; tries < 3; tries++)
    {
        const uint16_t n0 = fx_rd2(18) & 0x7ff;
        orfx_sum_ask(k);
        const int r = orfx_sum_done();
        if (r < 0) return -1;
        const uint16_t w = fx_rd2(18);
        if (r == 1 && (w >> 11) == (uint16_t)k && (w & 0x7ff) == ((n0 + 1) & 0x7ff))
        {
            *sum = (uint32_t)fx_rd2(16) << 16 | fx_rd2(17);
            return 1;
        }
    }
    return 0;
}

static bool fx_gfx_check()                  /* false: the core is lost */
{
    for (int round = 0; round < 2; round++)
    {
        gFxGfxWant = orfx_gfx_sum(roms.sprites.rom, roms.tiles.rom, roms.road.rom);
        const int r = fx_sum(ORFX_SUM_GFX, &gFxGfxCore);
        if (r < 0) return false;
        gFxGfx = r == 0 ? 3 : gFxGfxCore == gFxGfxWant ? 1 : 2;
        if (gFxGfx == 1) break;
    }
    return true;
}

static bool fxInit()                        /* the key; is the core there? then the tile graphics into its SRAM */
{
    static const uint16_t key[3] = { 0x0F, 0x58, 0xE1 };
    for (int i = 0; i < 3; i++) (void)*(volatile uint16_t*)FX_CART(ORFX_KEY0 + 2 * key[i]);
    gFxToggle = 0; gFxKey = 0;
    if (fx_rd2(0) != 0x4F52 || fx_rd2(1) != 0x4658) return false;           /* 'OR' 'FX' */
    fx_put(ORFX_SYNC_WORD);
    fx_put(ORFX_OP_LOAD);
    if (!fx_idle(120)) return false;
    const uint16_t can = fx_rd2(2);
    gFxRle = (can & 8) != 0;                /* (status bit 3: the core draws run-length pictures) */
    gFxSum = (can & 0x40) != 0;             /* (bit 6: SUM) */
    gFxKit = (can & 0x800) ? ((fx_rd2(19) >> 12) == 0xB ? 16 : 15) : (can & 0x80) ? 14 : (can & 0x40) ? 13 : (can & 0x20) ? 12 : (can & 8) ? 11 : 10;   /* bit 7: kit 14, the picture read ahead; bit 11: kit 15, the FM effects (word 19 says 16) */
    orfx_bind(fx_put, fx_putn, fx_state);
    if (!gFxSum)                            /* V14: the status says no SUM - ask for one all the same (an older
                                               core takes the word as nothing). A core that makes the sum is
                                               kit 13, whatever its status word read as */
    {
        uint32_t x;
        const int r = fx_sum(0, &x);
        if (r < 0) return false;
        if (r == 1) { gFxSum = true; gFxRle = true; if (gFxKit < 13) gFxKit = 13; }
    }
    if (gFxSum && !fx_gfx_check()) return false;
    orfx_mark_all();                        /* the first frame sends every memory */
    return true;
}

/* slave: the finished picture (cart PIC_BASE) into the frame buffer, and its 256 slot colours. The core's line table
   says which kind it is (ORFX_PIC_LT word 225): 320 x 224 bytes, or a run-length picture - a third of the words on
   average (both SH2s share one bus: 35,840 words a frame held the game at 15 FPS, run 11). The frame buffer's own
   line table is written for the kind every time; gFxCopied tells the master which display mode goes with this page
   (2: not to be shown - a run-length picture that did not fit, or one read wrong three times).

   V9: every word is checked. On the console single words of the picture arrived wrong (run 11: pixels blinking at
   the same places, FINDINGS "Run 11: blinking pixels"), so
    - the picture is read through the cache-through address, a word after the other (no cache lines, no purge);
    - a kit 12 core gives the picture's sum (line table words 226-227, flags bit 2): the slave adds up what it read
      and reads the picture again when the sums differ (3 times at most) - gFxPicErr counts the wrong copies,
      gFxPicBad the pictures still wrong after the third (those are not shown: the last picture stays);
    - the line table and the colours are read until two reads agree (gFxReread counts the others).
   The second status line shows E<wrong copies>; all three counts go to the debug core. */
enum { FX_OVL_BASE = 0x100 + ORFX_RLE_MAX, FX_OVL_LINE = 324 };   /* the status rows' own run-length lines (320
                                                                     words each, on a 4-byte boundary) */
static volatile int32_t gFxCopied = 0;
static volatile uint32_t gFxPicErr = 0, gFxPicBad = 0, gFxSlaveReread = 0;
static volatile uint32_t gFxVerify = 0, gFxFbErr = 0;   /* pipe bit 2: the frame buffer read back after the copy and
                                                           added up - gFxFbErr counts the pages that did not read
                                                           back as written (the 32X's side of the copy) */

FAST static uint16_t fx_lt2(uint32_t i, uint32_t* reread)      /* a line table word, two reads agreeing */
{
    volatile uint16_t* p = (volatile uint16_t*)FX_CART(ORFX_PIC_LT + 2 * i);
    uint16_t a = *p;
    for (int k = 0; k < 8; k++)
    {
        uint16_t b = *p;
        if (a == b) break;
        (*reread)++;
        a = b;
    }
    return a;
}

/* n words from the cart into the frame buffer; returns their sum as the core makes it (two words a 32-bit number,
   the first the high half; an odd last word: the high half alone) */
FAST static uint32_t fx_copy_words(const volatile uint32_t* src, volatile uint32_t* dst, uint32_t n)
{
    uint32_t sum = 0;
    uint32_t longs = n >> 1;
    for (; longs >= 4; longs -= 4, src += 4, dst += 4)
    {
        uint32_t a = src[0], b = src[1], c = src[2], d = src[3];
        dst[0] = a; dst[1] = b; dst[2] = c; dst[3] = d;
        sum += a; sum += b; sum += c; sum += d;
    }
    for (; longs; longs--) { uint32_t a = *src++; *dst++ = a; sum += a; }
    if (n & 1)
    {
        uint16_t w = *(const volatile uint16_t*)src;
        *(volatile uint16_t*)dst = w;
        sum += (uint32_t)w << 16;
    }
    return sum;
}

/* V25: the n words read again and compared with what the frame buffer holds; a long that differs is read from the
   cart until two reads agree and written. Returns the sum of what the frame buffer holds then. */
FAST static uint32_t fx_fix_words(const volatile uint32_t* src, volatile uint32_t* dst, uint32_t n)
{
    uint32_t sum = 0;
    for (uint32_t longs = n >> 1; longs; longs--, src++, dst++)
    {
        uint32_t a = *src;
        if (a != *dst)
        {
            for (int k = 0; k < 8; k++) { const uint32_t b = *src; if (a == b) break; a = b; }
            *dst = a;
        }
        sum += a;
    }
    if (n & 1)
    {
        uint16_t a = *(const volatile uint16_t*)src;
        if (a != *(volatile uint16_t*)dst)
        {
            for (int k = 0; k < 8; k++) { const uint16_t b = *(const volatile uint16_t*)src; if (a == b) break; a = b; }
            *(volatile uint16_t*)dst = a;
        }
        sum += (uint32_t)a << 16;
    }
    return sum;
}

FAST static uint32_t fx_sum_words(const volatile uint32_t* src, uint32_t n)    /* the same sum of n words where they are */
{
    uint32_t sum = 0;
    uint32_t longs = n >> 1;
    for (; longs >= 4; longs -= 4, src += 4) { uint32_t a = src[0], b = src[1], c = src[2], d = src[3]; sum += a; sum += b; sum += c; sum += d; }
    for (; longs; longs--) sum += *src++;
    if (n & 1) sum += (uint32_t)*(const volatile uint16_t*)src << 16;
    return sum;
}

FAST static void slave_fx_copy()
{
    volatile uint16_t* tab = &MARS_FRAMEBUFFER;
    const volatile uint32_t* src = (const volatile uint32_t*)FX_CART(ORFX_PIC_BASE);
    uint32_t reread = 0;
    const uint16_t flags = fx_lt2(ORFX_LT_FLAGS, &reread);
    int32_t kind = 0;
    uint32_t words = ORFX_RLE_MAX;
    if (flags & ORFX_LTF_RLE)               /* run-length: each line where the core says, then its words */
    {
        words = fx_lt2(ORFX_LT_WORDS, &reread);
        if ((flags & ORFX_LTF_OVF) || words > ORFX_RLE_MAX) kind = 2;
        else
        {
            uint16_t last = 0;
            for (int y = 0; y < FRAME_HEIGHT; y++) { last = (uint16_t)(0x100 + fx_lt2((uint32_t)y, &reread)); tab[y] = last; }
            for (int y = FRAME_HEIGHT; y < 256; y++) tab[y] = last;
            kind = 1;
        }
    }
    else
        for (int y = 0; y < 256; y++)
            tab[y] = (uint16_t)(0x100 + (y < FRAME_HEIGHT ? y : FRAME_HEIGHT - 1) * (FRAME_WIDTH / 2));
    if (kind != 2)
    {
        const bool summed = (flags & ORFX_LTF_SUM) != 0;
        const uint32_t want = summed ? (uint32_t)fx_lt2(ORFX_LT_SUM, &reread) << 16 | fx_lt2(ORFX_LT_SUM + 1, &reread) : 0;
        uint32_t sum = 0;
        if (!summed && kind == 0)
        {
            /* V14: a core that gives no sum (kit 11 and before; run 12 was such a core). Its picture words now and
               then arrive as other words (run 11; run 12's videos: line 205 x 12-46 and 108, line 202 x 116-118,
               line 183 x 44, a picture long). Each line is copied, then read a second time and added up: the two
               sums differ -> the line again (E counts those). Twice the reads: slower, but nothing wrong is shown. */
            for (int y = 0; y < FRAME_HEIGHT; y++)
            {
                const volatile uint32_t* sl = src + y * (FRAME_WIDTH / 4);
                volatile uint32_t* dl = (volatile uint32_t*)(tab + 0x100) + y * (FRAME_WIDTH / 4);
                uint32_t s1 = fx_copy_words(sl, dl, FRAME_WIDTH / 2);
                for (int tries = 0; tries < 4; tries++)
                {
                    if (fx_sum_words(sl, FRAME_WIDTH / 2) == s1) break;
                    (*UNCACHED(&gFxPicErr))++;
                    s1 = fx_copy_words(sl, dl, FRAME_WIDTH / 2);
                }
                sum += s1;
            }
        }
        else
        {
            /* V25: a wrong sum no longer copies the whole picture again. The console (V24, 22 Nov, videos 1163-1169)
               read about one word in 10,000 wrong: a 9,000-word picture was right the first time 4 times in 10, a
               30,000-word one almost never - copied three times and then not shown (FPS 2-8, E +100 a second).
               Now the picture is read a second time and compared with the frame buffer, long by long; where the two
               differ the cart is read until two reads agree, and that goes in. The sum of what stands there then
               must be the core's (once more if not; then the picture is not shown). */
            sum = fx_copy_words(src, (volatile uint32_t*)(tab + 0x100), words);
            for (int tries = 0; summed && sum != want; tries++)
            {
                (*UNCACHED(&gFxPicErr))++;
                if (tries == 2) { (*UNCACHED(&gFxPicBad))++; kind = 2; break; }
                sum = fx_fix_words(src, (volatile uint32_t*)(tab + 0x100), words);
            }
        }
        if (*UNCACHED(&gFxVerify) && fx_sum_words((const volatile uint32_t*)(tab + 0x100), words) != sum)
            (*UNCACHED(&gFxFbErr))++;       /* (what was read from the cart is not what the frame buffer holds) */
    }
    const volatile uint16_t* p = (const volatile uint16_t*)FX_CART(ORFX_PIC_PAL);
    uint16_t* q = UNCACHED(&gFxPal[0]);
    for (int i = 0; i < 256; i++)
    {
        uint16_t a = p[i];
        for (int k = 0; k < 8; k++) { uint16_t b = p[i]; if (a == b) break; reread++; a = b; }
        q[i] = a;
    }
    if (reread) *UNCACHED(&gFxSlaveReread) += reread;
    *UNCACHED(&gFxCopied) = kind;
}

/* The status rows (26, 27) on a run-length page: each row as its own 8 lines after the picture's room (every pixel a
   run of 1: 320 words a line), the page's line table pointed at them.
   V10: a row is drawn into a page only when its text changed (it changes once a second), one row a picture at most.
   Until V9 both rows were drawn into every picture: 5.2 ms of each - with the logic and the stream that was 34 ms, a
   picture every 4 vblanks where 2 were in reach (ares at the console's timing; FINDINGS "30 FPS: the game's own
   time"). Every picture now costs the 16 line-table words. */
static char     gOvlText[2][41];            /* [0] row 27, [1] row 26 */
static uint32_t gOvlTextVer = 1;            /* goes up when the text changes */
static uint32_t gOvlPageVer[2][2];          /* [page][row]: the text drawn there (0: none) */

FAST static void ovl_row(volatile uint16_t* fb, int row, const char* s)
{
    static const uint32_t pair[4] = {       /* two pixels: two runs of 1 */
        (uint32_t)SLOT_TEXT_BG << 16 | SLOT_TEXT_BG, (uint32_t)SLOT_TEXT_BG << 16 | SLOT_TEXT,
        (uint32_t)SLOT_TEXT << 16 | SLOT_TEXT_BG,    (uint32_t)SLOT_TEXT << 16 | SLOT_TEXT };
    int len = 0; while (s[len] && len < 40) len++;
    for (int y = 0; y < 8; y++)
    {
        volatile uint32_t* d = (volatile uint32_t*)(fb + FX_OVL_BASE + (uint32_t)(((row & 1) * 8 + y) * FX_OVL_LINE));
        for (int col = 0; col < 40; col++)
        {
            int ch = col < len ? (uint8_t)s[col] - 0x20 : 0;
            if (ch < 0 || ch >= (int)(sizeof(font8x8) / 8)) ch = 0;
            const uint32_t bits = font8x8[ch][y];
            d[0] = pair[bits >> 6 & 3]; d[1] = pair[bits >> 4 & 3]; d[2] = pair[bits >> 2 & 3]; d[3] = pair[bits & 3];
            d += 4;
        }
    }
}

static void fx_status_rle()                 /* on the page being filled (the one not shown) */
{
    volatile uint16_t* fb = &MARS_FRAMEBUFFER;
    const int pg = (pageIndex ^ 1) & 1;
    int budget = 1;
    for (int r = 0; r < 2; r++)
    {
        const int row = 27 - r;
        if (gOvlPageVer[pg][r] != gOvlTextVer && (budget || gOvlPageVer[pg][r] == 0))
        {
            if (gOvlPageVer[pg][r] != 0) budget--;      /* (a row never drawn on this page: at once) */
            ovl_row(fb, row, gOvlText[r]);
            gOvlPageVer[pg][r] = gOvlTextVer;
        }
        for (int y = 0; y < 8; y++)
            fb[row * 8 + y] = (uint16_t)(FX_OVL_BASE + (uint32_t)(((row & 1) * 8 + y) * FX_OVL_LINE));
    }
}

static int32_t gFxDispMode = 0;             /* the display's mode now: 0 packed pixels, 1 run length */
/* both pages back to plain 320 x 224 bytes, black, the display to packed pixels (before anything else draws: the
   options window, the SH2s' own renderer) */
static void fx_plain_screen()
{
    for (int32_t n = 0; n < 4000000 && MARS_SYS_COMM4 != 0; n++) {}
    gOvlPageVer[0][0] = gOvlPageVer[0][1] = gOvlPageVer[1][0] = gOvlPageVer[1][1] = 0;   /* (the rows: drawn again) */
    for (int k = 0; k < 2; k++)
    {
        pageWait();
        volatile uint16_t* tab = &MARS_FRAMEBUFFER;
        for (int y = 0; y < 256; y++)
            tab[y] = (uint16_t)(0x100 + (y < FRAME_HEIGHT ? y : FRAME_HEIGHT - 1) * (FRAME_WIDTH / 2));
        fill(0, FRAME_HEIGHT, SLOT_TEXT_BG);
        pageFlip();
        pageWait();
        if (k == 0) MARS_VDP_DISPMODE = MARS_224_LINES | MARS_VDP_MODE_256;
    }
    gFxDispMode = 0;
}

static void fx_palette_to_cram()
{
    volatile uint16_t* cram = &MARS_CRAM;
    const uint16_t* q = UNCACHED(&gFxPal[0]);
    for (int i = ORFX_SLOT_FIRST; i <= ORFX_SLOT_LAST; i++) cram[i] = q[i];
    cram[SLOT_TEXT] = 0x7FFF;
    cram[SLOT_TEXT_BG] = 0x0400;
}
#endif

#if CB_EDCD
// --------------------------------------------------------------------- EDCD-1: the pack from the SD card
static uint32_t gPackCrc = 0;               /* the CRC-32 computed over the pack in the cart */
static int      gPackFrom = 0;              /* 1 the SD card (the packed launcher), 2 the CD */
static uint32_t gCrcTab[256];

/* > 0: OUTRUN.PAK is in the cart as tools/or_sdpack.py put it (its length); < 0: not (why) */
static int32_t packInCart()
{
    const volatile uint32_t* m = (const volatile uint32_t*)PACK_MARK;
    if (m[0] != 0x4F52504Bu) return -10;                     /* no "ORPK": not a packed launcher */
    uint32_t len = m[1], want = m[2];
    if (m[3] != ~want || len < 16 || len > 0x3E0000u - 0x080000u) return -11;
    const volatile uint8_t* hdr = (const volatile uint8_t*)(CD_PACK_CART | 0x20000000);
    if (hdr[0] != 'O' || hdr[1] != 'U' || hdr[2] != 'T' || hdr[3] != 'R') return -12;
    for (uint32_t i = 0; i < 256; i++)
    {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        gCrcTab[i] = c;
    }
    CacheClear();
    const uint8_t* p = (const uint8_t*)CD_PACK_CART;         /* cached: lines of 16 bytes from the cart */
    uint32_t c = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < len; i++) c = gCrcTab[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    gPackCrc = ~c;
    return gPackCrc == want ? (int32_t)len : -13;
}
#endif

#if CB_ORDBG
// --------------------------------------------------------------------- the debug core's panel (X)
static void panelLine(int row, const char* s) { char b[41]; int i = 0; for (; s[i] && i < 40; i++) b[i] = s[i]; for (; i < 40; i++) b[i] = ' '; b[40] = 0; overlay(row, b); }
static char* putMs20(char* p, uint32_t u20) { int32_t t = (int32_t)((u20 + 2) / 5); return putMs(p, t); }  /* 20 us -> ms.t */

static void drawPanel(int fpsNow)
{
    char b[41], *p;
    int r = 0;
#if CB_EDCD
    p = putStr(b, "PACK "); p = putStr(p, gPackFrom == 1 ? "SD CARD" : gPackFrom == 2 ? "CD" : "?");
    p = putStr(p, " CRC "); p = putHex(p, gPackCrc, 8); p = putStr(p, " FPS"); p = putDec(p, fpsNow, 3); *p = 0;
#else
    p = putStr(b, "FPS"); p = putDec(p, fpsNow, 3); *p = 0;
#endif
    panelLine(r++, b);
    if (!g_ordbg) { panelLine(r++, "FPGA CORE: NONE (NO ORDBG MEGA-PRO.RBF)"); return; }
    uint16_t st = ordbg_reg(ORDBG_R_STATUS);
    uint32_t ms = ordbg_reg32(ORDBG_R_MS_HI);
    p = putStr(b, "ORDB V"); p = putDec(p, ordbg_reg(ORDBG_R_VERSION), 1);
    p = putStr(p, (st & ORDBG_ST_STALL) ? " STALL" : (st & ORDBG_ST_FROZEN) ? " FROZEN" : " ON");
    p = putStr(p, " UP "); p = putDec(p, (int32_t)(ms / 1000), 5); *p++ = '.'; p = putDec(p, (int32_t)(ms % 1000 / 100), 1);
    p = putStr(p, "S RST "); p = putHex(p, ordbg_reg(ORDBG_R_RESETS), 4); *p = 0;
    panelLine(r++, b);
    p = putStr(b, "BANKS");
    for (int i = 0; i < 8; i++) { *p++ = ' '; p = putHex(p, ordbg_reg(ORDBG_R_BANK0 + i), 2); }
    p = putStr(p, " W"); p = putDec(p, ordbg_reg(ORDBG_R_WRON) & 1, 1); *p = 0;
    panelLine(r++, b);
    p = putStr(b, "CTRL0 "); p = putHex(p, ordbg_reg(ORDBG_R_CTRL0), 4);
    p = putStr(p, " REGWR "); p = putDec(p, ordbg_reg(ORDBG_R_NREGS), 5);
    p = putStr(p, " WIN RD "); p = putDec(p, ordbg_reg(ORDBG_R_NAREA), 5); *p = 0;
    panelLine(r++, b);
    p = putStr(b, "RD "); p = putHex(p, ordbg_reg32(ORDBG_R_RD_HI), 8);
    p = putStr(p, " WR "); p = putHex(p, ordbg_reg32(ORDBG_R_WR_HI), 8);
    p = putStr(p, " "); p = putHex(p, ordbg_reg32(ORDBG_R_LWA_HI) & 0xFFFFFF, 6); *p++ = '=';
    p = putHex(p, ordbg_reg(ORDBG_R_LWD), 4); *p = 0;
    panelLine(r++, b);
    for (int h = 0; h < 2; h++)
    {
        p = putStr(b, "W");
        for (int i = 4 * h; i < 4 * h + 4; i++) { *p++ = ' '; p = putDec(p, i, 1); *p++ = ':'; p = putHex(p, ordbg_reg(ORDBG_R_WIN0 + i), 4); }
        *p = 0; panelLine(r++, b);
    }
    p = putStr(b, "FR "); p = putDec(p, (int32_t)ordbg_reg32(ORDBG_R_FR_HI), 6);
    p = putStr(p, " "); p = putMs20(p, ordbg_reg(ORDBG_R_F_LAST));
    p = putStr(p, " MIN"); p = putMs20(p, ordbg_reg(ORDBG_R_F_MIN));
    p = putStr(p, " MAX"); p = putMs20(p, ordbg_reg(ORDBG_R_F_MAX)); *p = 0;
    panelLine(r++, b);
    p = putStr(b, "STALLS "); p = putDec(p, ordbg_reg(ORDBG_R_STALLS), 3);
    p = putStr(p, " MAX "); p = putDec(p, ordbg_reg(ORDBG_R_STALL_MAX), 5);
    p = putStr(p, "MS GAP "); p = putHex(p, ordbg_reg32(ORDBG_R_GAP_HI), 8); *p = 0;
    panelLine(r++, b);
    int pi = ordbg_reg(ORDBG_R_POST_I), np = ordbg_reg(ORDBG_R_NPOSTS);
    p = putStr(b, "POSTS "); p = putDec(p, np, 5); p = putStr(p, " LAST "); p = putHex(p, ordbg_reg(ORDBG_R_LAST_CODE), 4); *p = 0;
    panelLine(r++, b);
    for (int k = 0; k < 3; k++)                         /* the newest posts, two a line, with their time */
    {
        p = b;
        for (int j = 0; j < 2; j++)
        {
            int slot = pi - 1 - (2 * k + j);
            uint32_t t = ordbg_post_ms(slot);
            p = putHex(p, ordbg_post_code(slot), 4); *p++ = '@'; p = putDec(p, (int32_t)(t / 1000), 5); *p++ = '.';
            p = putDec(p, (int32_t)(t % 1000), 3); p = putStr(p, j ? "" : "S  ");
        }
        *p = 0; panelLine(r++, b);
    }
    int ti = ordbg_reg(ORDBG_R_TRAIL_I);
    p = putStr(b, "TRAIL");
    for (int k = 0; k < 4; k++) { bool wr; uint32_t a = ordbg_trail_addr(ti - 1 - k, &wr); *p++ = ' '; *p++ = wr ? 'W' : 'R'; p = putHex(p, a, 6); }
    *p = 0; panelLine(r++, b);
}
#endif

#if CB_SFX
// --------------------------------------------------------------------- M4b: the effects on the PCM chip
static int     gSfxCount = 0;               /* effects in the pack (0: none loaded) */
static uint8_t gSfxQ[4]; static int gSfxN = 0;
#if CB_FX
/* V41 (the owner, 29 Dec 2026: "add these using the FPGA"): the FM chip's effects - the start signals, the checkpoint
   chime, the beeps, the coin - played by the core (kit 16, fpga/orfx/model/orfx_snd.h) from the cart, at the arcade's own
   44,100 Hz renders, whatever is attached. One read of the cart starts one. An older core: the Sega CD's PCM chip as
   before (without a Sega CD: nothing). */
#include "../../fpga/orfx/model/orfx_snd.h"
enum { FX_SND_VOL = 31 };                   /* 16 = as rendered (peaks 0.12-0.35 of the DAC's range): the music is near full */
static bool fxSound(uint8_t cmd)
{
    static const uint8_t cmds[] = { 0x94, 0x95, 0x86, 0x99, 0x9B, 0x84 };       /* tools/or_sdpack.py SND_CMDS */
    if (gFxKit < 16) return false;          /* (kit 15: noise in their place) */
    for (unsigned i = 0; i < sizeof cmds; i++)
        if (cmds[i] == cmd) { (void)*(volatile uint16_t*)FX_CART(ORFX_SND_CMD + 2 * (FX_SND_VOL << 3 | (i + 1))); return true; }
    return false;
}
#endif
static uint8_t sfxOf(uint8_t cmd)           /* the game's command -> the pack's effect (tools/or_sfx.py EFFECTS) */
{
    static const uint8_t cmds[] = { 0x9F, 0x9D, 0x9E, 0x94, 0x95, 0x86, 0x8F, 0x92, 0x90, 0x99, 0x9B, 0x84 };
    for (unsigned i = 0; i < sizeof cmds; i++) if (cmds[i] == cmd) return (uint8_t)(i + 1);
    return 0;
}
#endif
#if CB_MUSIC || CB_SFX
// --------------------------------------------------------------------- M4: the game's sound commands
static volatile int16_t gMusicReq = -1;     /* -1 nothing new, 0 stop, n: play disc track n */
static int16_t gMusicOn = 0;                /* the track playing (0: none) */
#if CB_MENU
static int16_t gAttractTrack = CB_MUSIC ? 2 : 0;   /* the attract mode's CD track (0: none); the window's ATTRACT MUSIC */
static bool inAttract()                     /* the title, the demo drive, the best outrunners, the logo */
{
    int g = outrun.game_state;
    return g <= GS_LOGO || g == GS_REINIT;
}
static void attractMusic()                  /* after each tick: in the attract mode, its track (the arcade's is silent) */
{
    if (inAttract() && gMusicReq < 0 && gMusicOn != gAttractTrack) gMusicReq = gAttractTrack;
}
#endif
void cb_sound_command(uint8_t cmd)          /* the game's sound queue (cb_core.cpp), in cb_tick() */
{
    cb_last_sound = cmd;
#if CB_PWM
    /* V18: the arcade's sound program on the slave gets every command but the music's (the CD plays it; OSound's
       PCM drums would play under it). Its PCM effects (voices, crashes, rebound, and all the looped ones) are its;
       the FM chip's (signals, checkpoint ding, beeps, coin) stay on the Sega CD's PCM chip below. */
    if (cmd != 0x81 && cmd != 0x82 && cmd != 0x83 && cmd != 0x85 && cmd != 0xA5 && cmd != 0x80)
        pwm_sound_command(cmd);
#endif
#if CB_SFX
    uint8_t fx = sfxOf(cmd);
#if CB_FX
    if (fxSound(cmd)) fx = 0;               /* V41: the FPGA plays it */
#endif
#if CB_PWM
    if (fx >= 1 && fx <= 3) fx = 0;         /* the voices: OSound's now */
    if (fx >= 7 && fx <= 9) fx = 0;         /* CRASH1, CRASH2, REBOUND: OSound's now */
#endif
    if (fx && fx <= gSfxCount && gSfxN < 4) gSfxQ[gSfxN++] = fx;
#endif
#if CB_ORDBG
    ordbg_post((uint16_t)(0x5C00 | cmd));   /* 5Cxx: the game's sound command xx (or_dump.py names them) */
#endif
#if CB_MENU
    if (inAttract()) return;                /* the attract mode's music is ours (attractMusic), not the game's */
#else
    if (outrun.game_state == GS_ATTRACT) return;   /* no music in the attract mode (Cannonball's osoundint.cpp) */
#endif
#if CB_MUSIC
    switch (cmd)
    {
        case 0x85: gMusicReq = 2; break;     /* MUSIC_MAGICAL */
        case 0x81: gMusicReq = 3; break;     /* MUSIC_BREEZE */
        case 0x82: gMusicReq = 4; break;     /* MUSIC_SPLASH */
        case 0xA5: gMusicReq = 5; break;     /* MUSIC_LASTWAVE */
        case 0x00: gMusicReq = 0; break;     /* FM_RESET: the music stops */
        default: break;
    }
#endif
}
#if CB_EDCD
/* V30: MD+ - the EverDrive plays the music itself, from <launcher>.cue and its tracks beside the launcher on the SD
   card (krikzz's mdp.sv, in the core since the first build: MDP_ON). Its registers are cart words the 68000 writes:
   0x3F7FA = 0xCD54 opens them, 0x3F7FE takes a command (0x11tt track tt once, 0x12tt repeating, 0x1300 stop), and
   0x3F7F6 / 0x3F7F8 then read "RATE". The SH2s cannot write the cart; the stack's command 61 has the 68000 copy the
   Sub-CPU's 4 KB buffer to cart 0x3F0000 + piece * 4 KB (RV = 1, in words: M1WORDS=1) - piece 7 ends in those two
   words, in that order. The rest of the piece lands in bank 7's RAM under the FPGA's windows, which nothing reads.
   Not run on a console when this was written: whether the EverDrive turns MD+ on for a .32X, whether its sound
   comes through the 32X, and whether a write made with RV = 1 reaches the registers. */
#define CD_CMD_MDP            105           /* COMM2 = the MD+ command -> COMM12 = 0x4D50 */
#define CD_CMD_BUF_PUT        58            /* COMM2 = word, COMM8 = its value (the Sub-CPU's 4 KB buffer) */
static int8_t gMdp = -1;                    /* 1: MD+ answered "RATE" */
static uint16_t gMdpDiag[6];
static bool mdpCmd(uint16_t c)
{
    /* V33: the registers are cart 0x03F7FA / 0x03F7FE, in window 0 (mdp.sv: addr[21:0] == 'h3F7FA). V30-V32 wrote
       0x3F7xxx through command 61 and never reached them. Command 105 (tools/merge_mdp.py, in the build's copy of
       the stack): the 68000 writes CD54, 0000, <c> at 0x03F7FA with RV = 1. */
    MARS_SYS_COMM2 = c;
    CD_COMM12_16 = 0;
    if (!parkSlave()) return false;
    cdCmdRV(CD_CMD_MDP);
    MARS_SYS_COMM4 = 0;
    return MARS_SYS_COMM0 == 0 && CD_COMM12_16 == 0x4D50;
}
static bool mdpProbe()
{
    gMdp = 0;
    gMdpDiag[0] = mdpCmd(0x1300) ? 1 : 0;                   /* the command went through */
    volatile uint16_t* id = (volatile uint16_t*)(0x22000000u + 0x03F7F6);
    gMdpDiag[1] = CD_COMM12_16;                             /* 105's answer: 4D50 */
    gMdpDiag[2] = id[0]; gMdpDiag[3] = id[1];               /* 0x3F7F6, 0x3F7F8: "RA", "TE" with MD+ open */
    gMdpDiag[4] = id[2]; gMdpDiag[5] = id[4];               /* 0x3F7FA, 0x3F7FE: the cart's RAM there (CD54, 1300
                                                               if the 68000's words arrived and MD+ is not open) */
    if (id[0] == 0x5241 && id[1] == 0x5445 && id[0] == 0x5241) gMdp = 1;
    return gMdp == 1;
}
#else
static const int8_t gMdp = 0;
static bool mdpCmd(uint16_t) { return false; }
#endif
static void musicService()                  /* after each tick: one CD command at most */
{
#if !CB_MUSIC
    return;
#endif
    int16_t r = gMusicReq;
    if (r < 0) return;
    gMusicReq = -1;
    if (r == 0) { if (gMusicOn) { if (gMdp == 1) mdpCmd(0x1300); else cdCmd(CD_CMD_STOP_AUDIO); gMusicOn = 0; } return; }
    if (r == gMusicOn) return;              /* already playing (the select screen asks again) */
    if (gMdp == 1) mdpCmd((uint16_t)(0x1200 | r));          /* V30: MD+ - the same track numbers as the disc's */
    else
    {
        MARS_SYS_COMM2 = (uint16_t)r;       /* repeat */
        cdCmd(CD_CMD_PLAY_TRACK);
    }
    gMusicOn = r;
}
#endif

#if CB_SAVE
// --------------------------------------------------------------------- V12: the scores and the settings, kept
/* The file (the Sub-CPU's 4 KB buffer, words): 'OR' 'S1', the payload's words, the payload, its FNV-1a (two words).
   The payload: 20 scores of 7 words (score, initials 1-2, initial 3, map tiles, time), the settings' word (bits 0-1
   TIME, 2-3 TRAFFIC, 4 INFINITE, 5 NONE, 6 automatic gear), the attract mode's track.
   Read once, at the game's start (Outrun::boot -> Config::load_scores): a file that is not ours, or not whole, is
   left alone and the arcade's table stays. Written when a new score's initials are in and when the options window
   closes - only if something differs from what was last read or written, so opening the window writes nothing.
   The Sega CD may refuse (no room for 64 blocks, RAM not formatted): the options window says what happened.
   CD32X-BootCamp docs/03 (56-59); Dracula X CD32X docs/118 keeps its saves the same way. */
#define CD_CMD_BRAM_LOAD      56            /* COMM12 = 1: the file is in the buffer */
#define CD_CMD_BRAM_GET       57            /* COMM2 = word -> COMM8 */
#define CD_CMD_BRAM_PUT       58            /* COMM2 = word, COMM8 = its value */
#define CD_CMD_BRAM_SAVE      59            /* COMM12 = 1: written */
/* V18: 'S2' adds 18 words after the attract track (the options of V18, the time trials' best laps); an 'S1' record
   (V12-V17) is still read, its new settings left as they are. */
enum { SV_SCORES = OHiScore::NO_SCORES, SV_PAY1 = SV_SCORES * 7 + 2, SV_EXTRA18 = SV_PAY1 + 18, SV_EXTRA = 20, SV_PAY = SV_PAY1 + SV_EXTRA,
       SV_WORDS = 3 + SV_PAY + 2 };
enum { SV_NONE, SV_READ, SV_NOFILE, SV_WRITTEN, SV_REFUSED, SV_NOANSWER, SV_SD_READ, SV_SD_NONE, SV_SD_WRITTEN, SV_SD_FAILED };
/* V15: on the Mega EverDrive PRO the record goes to the EverDrive's SD card instead - its battery RAM (bank 31),
   which its OS keeps as MEGA/gamedata/<the launcher's name>/bram.srm when the game goes back to the menu. The
   CD32X-BootCamp's sdcard/ kit: its two commands in the build's copy of the stack (74 the Sub-CPU's buffer -> a
   4 KB piece of the bank, read back and compared; 75 a piece -> the buffer, 0x8000 = only ask whether the bank is
   there), the launcher built with EDCD_SAVE=1 (edcd/build_edcd.sh). The record is the same 147 words, in piece 0.
   The 68000 copies with RV = 1: the slave is parked in SDRAM and the master waits there (parkSlave, cdCmdRV - as
   for the pack's chunks). No bank (an older launcher, a disc boot): the Sega CD's backup RAM as before. */
#define CD_CMD_SD_OUT         74
#define CD_CMD_SD_IN          75
static int      gSaveSd = -1;               /* the EverDrive's save bank: -1 not asked, 0 no, 1 there */
static int      gSaveState = SV_NONE;       /* what happened last (the options window shows it) */
static uint16_t gSaveLast[SV_PAY];          /* the payload as last read, written, or as the game started */
#if CB_MENU && (CB_MUSIC || CB_SFX)
#define SV_ATTRACT gAttractTrack
#endif

static uint32_t svHash(const uint16_t* w, int n)       /* FNV-1a over the words' bytes, the high byte first */
{
    uint32_t h = 0x811C9DC5u;
    for (int i = 0; i < n; i++) { h = (h ^ (uint32_t)(w[i] >> 8)) * 0x01000193u; h = (h ^ (uint32_t)(w[i] & 0xFF)) * 0x01000193u; }
    return h;
}
static void svPack(uint16_t* p)
{
    for (int i = 0; i < SV_SCORES; i++)
    {
        const score_entry* e = &ohiscore.scores[i];
        *p++ = (uint16_t)(e->score >> 16); *p++ = (uint16_t)e->score;
        *p++ = (uint16_t)(e->initial1 << 8 | e->initial2); *p++ = (uint16_t)(e->initial3 << 8);
        *p++ = (uint16_t)(e->maptiles >> 16); *p++ = (uint16_t)e->maptiles;
        *p++ = e->time;
    }
    *p++ = (uint16_t)((config.engine.dip_time & 3) | (config.engine.dip_traffic & 3) << 2 |
                      (config.engine.freeze_timer ? 0x10 : 0) | (config.engine.disable_traffic ? 0x20 : 0) |
                      (config.controls.gear == config.controls.GEAR_AUTO ? 0x40 : 0) | (gShowStatus % 3) << 7);
#ifdef SV_ATTRACT
    *p++ = (uint16_t)SV_ATTRACT;
#else
    *p++ = 0;
#endif
    const engine_settings_t& e = config.engine;
    *p++ = (uint16_t)((e.grippy_tyres ? 1 : 0) | (e.offroad ? 2 : 0) | (e.bumper ? 4 : 0) | (e.turbo ? 8 : 0) |
                      (e.car_pal & 7) << 4 | (e.new_attract ? 0x80 : 0) | (e.level_objects ? 0x100 : 0) |
                      (e.fix_bugs ? 0x200 : 0) | (e.fix_timer ? 0x400 : 0) | (e.prototype ? 0x800 : 0) | (e.jap ? 0x1000 : 0) |
                      (e.hiscore_delete ? 0x2000 : 0) | (e.freeplay ? 0 : 0x4000) | (e.randomgen ? 0 : 0x8000));
    *p++ = (uint16_t)((config.controls.steer_speed & 15) | (config.controls.pedal_speed & 15) << 4 |
                      (gTtLaps & 15) << 8 | (gTtTraffic & 15) << 12);
    *p++ = (uint16_t)((gContTraffic & 15) | (gTtStage & 15) << 4 | (config.controls.gear & 3) << 8 |
                      (cb_pad_layout & 3) << 10 | (config.sound.advertise ? 0x1000 : 0) | 0x2000 |
                      (config.sound.preview ? 0x4000 : 0) | 0x8000);
    for (int i = 0; i < 15; i++) *p++ = gTtBest[i];
    *p++ = (uint16_t)config.sound.music_timer;          /* (V21) the music select's and the name entry's seconds, BCD */
    *p++ = (uint16_t)config.engine.hiscore_timer;
}
static void svUnpack(const uint16_t* p, int len = SV_PAY)
{
    const uint16_t* x = p + SV_PAY1;        /* V18's words, when the record has them */
    for (int i = 0; i < SV_SCORES; i++)
    {
        score_entry* e = &ohiscore.scores[i];
        e->score = (uint32_t)p[0] << 16 | p[1];
        e->initial1 = (uint8_t)(p[2] >> 8); e->initial2 = (uint8_t)p[2]; e->initial3 = (uint8_t)(p[3] >> 8);
        e->maptiles = (uint32_t)p[4] << 16 | p[5];
        e->time = p[6];
        p += 7;
    }
    const uint16_t o = p[0];
    config.engine.dip_time = o & 3;
    config.engine.dip_traffic = (o >> 2) & 3;
    config.engine.freeze_timer = (o & 0x10) != 0;
    outrun.freeze_timer = config.engine.freeze_timer;
    config.engine.disable_traffic = (o & 0x20) != 0;
    config.controls.gear = config.controls.GEAR_AUTO;      /* V23: older records give AUTO; a V23 record restores its choice below */
    gShowStatus = (o >> 7) & 3; if (gShowStatus > 2) gShowStatus = 0;
#ifdef SV_ATTRACT
    if (p[1] == 0 || (p[1] >= 2 && p[1] <= 6)) SV_ATTRACT = (int16_t)p[1];
#endif
    if (len < SV_EXTRA18) return;
    engine_settings_t& e = config.engine;
    e.grippy_tyres = x[0] & 1; e.offroad = (x[0] & 2) != 0; e.bumper = (x[0] & 4) != 0; e.turbo = (x[0] & 8) != 0;
    e.car_pal = (x[0] >> 4) & 7; if (e.car_pal > 4) e.car_pal = 0;
    e.new_attract = (x[0] & 0x80) != 0; e.level_objects = (x[0] & 0x100) != 0;
    e.fix_bugs = e.fix_bugs_backup = (x[0] & 0x200) != 0; e.fix_timer = (x[0] & 0x400) != 0;
    e.prototype = (x[0] & 0x800) != 0; e.jap = (x[0] & 0x1000) && roms.j_rom0.loaded ? 1 : 0;
    int v = x[1] & 15; if (v >= 1 && v <= 9) config.controls.steer_speed = v;
    v = (x[1] >> 4) & 15; if (v >= 1 && v <= 9) config.controls.pedal_speed = v;
    v = (x[1] >> 8) & 15; if (v >= 1 && v <= 5) gTtLaps = v;
    v = (x[1] >> 12) & 15; if (v <= 8) gTtTraffic = v;
    v = x[2] & 15; if (v <= 8) gContTraffic = v;
    v = (x[2] >> 4) & 15; if (v <= 14) gTtStage = v;
    if (x[2] & 0x2000)                      /* (V19's: the gear's four modes, the buttons, the attract sound) */
    {
        config.controls.gear = (x[2] >> 8) & 3;
        if (!(x[2] & 0x8000)) config.controls.gear = config.controls.GEAR_AUTO;   /* V23: older saves held BUTTON (low gear) */
        v = (x[2] >> 10) & 3; cb_pad_layout = v <= 2 ? v : 0;
        config.sound.advertise = (x[2] & 0x1000) ? 1 : 0;
        config.sound.preview = (x[2] & 0x4000) ? 1 : 0;
        e.hiscore_delete = (x[0] & 0x2000) ? 1 : 0;
        e.freeplay = (x[0] & 0x4000) ? 0 : 1;
        e.randomgen = (x[0] & 0x8000) ? 0 : 1;
    }
    if (len < SV_PAY) return;
    if (x[18] >= 0x10 && x[18] <= 0x99) config.sound.music_timer = (uint8_t)x[18];
    if (x[19] >= 0x10 && x[19] <= 0x99) e.hiscore_timer = (uint8_t)x[19];
    for (int i = 0; i < 15; i++) gTtBest[i] = x[3 + i];
}
static bool svCmd(uint16_t cmd) { cdCmd(cmd); return MARS_SYS_COMM0 == 0; }
static void svDone(int state)
{
    gSaveState = state;
    CD_STATE(0x4B70 | state);               /* 4B71 read, 4B72 no file of ours, 4B73 written, 4B74 refused, 4B75 no answer */
    CD_STATE(0x4B10);
}

#if CB_EDCD
#ifndef CB_SDSAVE
#define CB_SDSAVE 0                         /* V19 (the owner: "SD card scores can be dropped"): the Sega CD's RAM */
#endif
static bool svSdThere()
{
    if (!CB_SDSAVE) return false;           /* (the stack has no 74/75 then: never asked) */
    if (gSaveSd < 0)
    {
        MARS_SYS_COMM2 = 0x8000;            /* only ask: no copy, no park */
        CD_COMM12_16 = 0;
        gSaveSd = (svCmd(CD_CMD_SD_IN) && (CD_COMM12_16 & 0x200)) ? 1 : 0;
    }
    return gSaveSd == 1;
}
static bool svSdCopy(uint16_t cmd)          /* piece 0 <-> the Sub-CPU's buffer: both SH2s off the cart */
{
    MARS_SYS_COMM2 = 0;
    CD_COMM12_16 = 0;
    if (!parkSlave()) return false;
    cdCmdRV(cmd);
    MARS_SYS_COMM4 = 0;
    return MARS_SYS_COMM0 == 0 && CD_COMM12_16 == 0x201;
}
#else
static bool svSdThere() { return false; }
static bool svSdCopy(uint16_t) { return false; }
#endif

void cb_load_scores()                       /* (the default table is in ohiscore already) */
{
    static bool asked = false;
    if (asked) { svUnpack(gSaveLast); return; }             /* (a second boot of the engine: what is kept) */
    asked = true;
    uint16_t w[SV_WORDS];
    svPack(gSaveLast);                      /* the arcade's table and the first settings: nothing to write yet */
    const bool sd = svSdThere();
    if (sd)
    {
        if (!svSdCopy(CD_CMD_SD_IN)) { svDone(SV_SD_FAILED); return; }
    }
    else
    {
    CD_COMM12_16 = 0;
    if (!svCmd(CD_CMD_BRAM_LOAD)) { svDone(SV_NOANSWER); return; }
    if (CD_COMM12_16 != 1) { svDone(SV_NOFILE); return; }
    }
    for (int i = 0; i < SV_WORDS; i++)
    {
        MARS_SYS_COMM2 = (uint16_t)i;
        if (!svCmd(CD_CMD_BRAM_GET)) { svDone(SV_NOANSWER); return; }
        w[i] = MARS_SYS_COMM8;
    }
    const int len = w[1] != 0x5332 ? SV_PAY1 : w[2] == SV_EXTRA18 ? SV_EXTRA18 : SV_PAY;   /* 'S1' V12-V17, 'S2' V18-20, V21 */
    const uint32_t h = svHash(w + 3, len);
    if (w[0] != 0x4F52 || (w[1] != 0x5331 && w[1] != 0x5332) || w[2] != len ||
        w[3 + len] != (uint16_t)(h >> 16) || w[4 + len] != (uint16_t)h) { svDone(sd ? SV_SD_NONE : SV_NOFILE); return; }
    svUnpack(w + 3, len);
    svPack(gSaveLast);                      /* (an 'S1' record: written again as 'S2' at the next change) */
    if (len == SV_PAY1) gSaveLast[SV_PAY - 1] ^= 1;
    svDone(sd ? SV_SD_READ : SV_READ);
}

void cb_save_scores()
{
    if (outrun.cannonball_mode != Outrun::MODE_ORIGINAL) return;   /* (V18: a continuous game's table is not the arcade's) */
    uint16_t w[SV_WORDS];
    w[0] = 0x4F52; w[1] = 0x5332; w[2] = SV_PAY;
    svPack(w + 3);
    if (!memcmp(w + 3, gSaveLast, sizeof gSaveLast)) return;        /* nothing new */
    const uint32_t h = svHash(w + 3, SV_PAY);
    w[3 + SV_PAY] = (uint16_t)(h >> 16); w[4 + SV_PAY] = (uint16_t)h;
    for (int i = 0; i < SV_WORDS; i++)
    {
        MARS_SYS_COMM2 = (uint16_t)i;
        MARS_SYS_COMM8 = w[i];
        if (!svCmd(CD_CMD_BRAM_PUT)) { svDone(SV_NOANSWER); return; }
    }
    if (svSdThere())
    {
        if (!svSdCopy(CD_CMD_SD_OUT)) { svDone(SV_SD_FAILED); return; }     /* (written, read back, compared) */
        memcpy(gSaveLast, w + 3, sizeof gSaveLast);
        svDone(SV_SD_WRITTEN);
        return;
    }
    CD_COMM12_16 = 0;
    if (!svCmd(CD_CMD_BRAM_SAVE)) { svDone(SV_NOANSWER); return; }
    if (CD_COMM12_16 != 1) { svDone(SV_REFUSED); return; }   /* (asked again at the next change) */
    memcpy(gSaveLast, w + 3, sizeof gSaveLast);
    svDone(SV_WRITTEN);
}
#endif

#if CB_MENU
// --------------------------------------------------------------------- M5: the options window (START held)
/* Metal Slug CD32X's pause menu (FBNeo_MetalSlug m3/m3main.c pause_menu): START held half a second in a race; the
   game stops under it; UP / DOWN pick, LEFT / RIGHT change, A or START does it, B goes back. MUSIC is a CD player: the
   track changes at once (the race's own choice comes back at the next race); ATTRACT MUSIC is the attract mode's;
   TIME and TRAFFIC are the arcade's DIP switches (the next stage's time and traffic; INFINITE / NONE at once). */
static int gStartHeld = 0;
static bool inRace() { int g = outrun.game_state; return g >= GS_START1 && g <= GS_BONUS; }
#if CB_MUSIC
static const char* const kTracks[6] = { "MAGICAL SOUND SHOWER", "PASSING BREEZE", "SPLASH WAVE", "LAST WAVE",
                                        "VIVACIOUS", "OFF" };
static int trackIdx(int t) { return t >= 2 && t <= 6 ? t - 2 : 5; }   /* disc track 2-6 -> 0-4, none -> OFF */
#endif
static const char* const kLevels[5] = { "EASY", "NORMAL", "HARD", "HARDEST", "" };
/* V17 (the owner: "the options menu is missing restart and level select"): LEVEL SELECT starts a new race at any of
   the 15 stages - stage n, route A (the left road at every fork) to the right; RESTART a new race from stage 1.
   The engine: Outrun::start_level (a stage lookup offset, 8 x stage + left turns) for the next GS_INIT_GAME,
   OInitEngine::start_at_stage (the stage count, the route so far for the course map at the end). */
static uint8_t stageLevel(int i)            /* 0-14 -> stage s, route p from the left: 8 s + the left turns (s - p) */
{
    int s = 0; while (i > s) { i -= s + 1; s++; }
    return (uint8_t)(8 * s + (s - i));
}
static char* stageName(char* p, int i)
{
    int s = 0; while (i > s) { i -= s + 1; s++; }
    p = putStr(p, "STAGE "); *p++ = (char)('1' + s);
    if (s) { p = putStr(p, " ROUTE "); *p++ = (char)('A' + i); }
    *p = 0; return p;
}
static void startRace(uint8_t level)        /* after the window: a new race from that stage */
{
    outrun.start_level = level;
    if (ostats.credits == 0) ostats.credits = 1;
    osoundint.queue_clear();
    outrun.game_state = GS_INIT_GAME;
}
static uint16_t menuPad() { cdCmd(CD_CMD_GET_PAD); uint16_t p = MARS_SYS_COMM8; return (p & SEGA_CTRL_TYPE) == SEGA_CTRL_NONE ? 0 : p; }
static void menuLine(int row, int col, const char* s)
{
    char b[41]; int i = 0;
    for (; i < col && i < 40; i++) b[i] = ' ';
    for (; *s && i < 40; s++, i++) b[i] = *s;
    for (; i < 40; i++) b[i] = ' ';
    b[40] = 0; overlay(row, b);
}
static char* putItem(char* p, char sel, const char* name, const char* val)
{
    *p++ = sel; *p++ = ' '; p = putStr(p, name);
    if (val) { p = putStr(p, " < "); p = putStr(p, val); p = putStr(p, " >"); }
    *p = 0; return p;
}
/* V18 (the owner, 20 Nov 2026: "Add all missing"): everything Cannonball's own menus set, that the 32X can do -
   TIME TRIAL (a stage, 1-5 laps, its own traffic, the best lap kept), CONTINUOUS (all 15 stages one after another),
   the COURSE (the arcade's, or the prototype Coconut Beach; the Japanese one when its ROMs are in the pack), the
   handling (grippy tyres, off-road, bumper, turbo), the car's colour, the steering and pedal speeds, the attract
   mode's views, the level objects, the arcade's bugs and timer. A list longer than the window: it scrolls. */
static const char* const kOnOff[2] = { "OFF", "ON" };
static const char* const kColours[5] = { "RED", "BLUE", "YELLOW", "GREEN", "CYAN" };
static void bcd(char* v, uint8_t t) { v[0] = (char)('0' + (t >> 4)); v[1] = (char)('0' + (t & 15)); v[2] = 0; }
static uint8_t nextTime(uint8_t t, int d)   /* 15, 20, 30, 45, 60, 99 seconds (BCD, as the engine counts them) */
{
    static const uint8_t k[6] = { 0x15, 0x20, 0x30, 0x45, 0x60, 0x99 };
    int i = 0; while (i < 5 && k[i] < t) i++;
    return k[(i + 6 + d) % 6];
}
static void startTimeTrial()
{
    outrun.cannonball_mode = Outrun::MODE_TTRIAL;
    outrun.ttrial.level = stageLevel(gTtStage);
    outrun.ttrial.laps = (uint8_t)gTtLaps;
    outrun.custom_traffic = (uint8_t)gTtTraffic;
    outrun.ttrial.current_lap = 0;
    const uint16_t best = gTtBest[gTtStage] ? gTtBest[gTtStage] : 10000;
    outrun.ttrial.best_lap_counter = best;
    outils::convert_counter_to_time(best, outrun.ttrial.best_lap);
    outrun.ttrial.new_high_score = false;
    outrun.ttrial.overtakes = outrun.ttrial.crashes = outrun.ttrial.vehicle_cols = 0;
    ostats.credits = 1;
    osoundint.queue_clear();
    cannonball::state = cannonball::STATE_INIT_GAME;   /* Cannonball's TTrial: the engine booted in the mode */
}
void cb_menu_return()                       /* cb_core.cpp: the game asked for Cannonball's menu (a time trial ended) */
{
    const bool best = outrun.cannonball_mode == Outrun::MODE_TTRIAL && outrun.ttrial.new_high_score;
    if (best) { gTtBest[gTtStage] = (uint16_t)outrun.ttrial.best_lap_counter; outrun.ttrial.new_high_score = false; }
    outrun.cannonball_mode = Outrun::MODE_ORIGINAL;   /* back to the arcade's game, its attract mode */
    outrun.freeze_timer = config.engine.freeze_timer;
#if CB_SAVE
    if (best) cb_save_scores();
#endif
}
/* V39: two players over the link cable (port/link.cpp). Command 106 of the 68000's program without a Sega CD
   (tools/merge_nocd.py): part 0 and 1 give it this console's 8 words and bring the other's last 8; the cable itself
   is worked by the 68000 between the commands. Only there: a disc boot's Sub-CPU listener has no such command. */
#define CD_CMD_LINK           106
#if CB_EDCD && CB_MUSIC
static bool linkThere() { return gMdp == 1; }       /* (MD+ answered: the no-Sega-CD program is the one running) */
#else
static bool linkThere() { return false; }
#endif
static bool linkCmd(int part, uint16_t* w)
{
    MARS_SYS_COMM2 = w[0]; MARS_SYS_COMM8 = w[1]; MARS_SYS_COMM10 = w[2]; CD_COMM12_16 = w[3];
    cdCmd((uint16_t)(CD_CMD_LINK | part << 8));
    if (MARS_SYS_COMM0 != 0) return false;
    w[0] = MARS_SYS_COMM2; w[1] = MARS_SYS_COMM8; w[2] = MARS_SYS_COMM10; w[3] = CD_COMM12_16;
    return true;
}
bool link_xfer(const uint16_t* tx, uint16_t* rx)
{
    if (!linkThere()) return false;
    memcpy(rx, tx, LINK_WORDS * 2);
    return linkCmd(0, rx) && linkCmd(1, rx + 4);
}
static bool linkRole(int role)
{
    if (!linkThere()) return false;
    uint16_t w[4] = { (uint16_t)role, 0, 0, 0 };
    if (!linkCmd(2, w) || w[3] != 0x4C4B) return false;
    link2p.set_role(role);
    return true;
}
static int gLinkRole = 0;                   /* the options window's choice: 0 off, 1 player 1, 2 player 2 */
static engine_settings_t gLinkMine;         /* this console's own options: back after a linked race */
static bool gLinkSwapped = false;
static void linkOwnSettings()
{
    if (!gLinkSwapped) return;
    gLinkSwapped = false;
    config.engine = gLinkMine;
    outrun.freeze_timer = config.engine.freeze_timer;
    outrun.select_course(config.engine.jap != 0, config.engine.prototype != 0);
#if CB_SAVE
    cb_save_scores();                       /* (writes only if the race's save had the other's options in it) */
#endif
}
static void linkSettings(uint16_t s)        /* player 1's, for this race on both consoles */
{
    if (!gLinkSwapped) { gLinkMine = config.engine; gLinkSwapped = true; }
    engine_settings_t& e = config.engine;
    e.jap = 0;
    e.dip_time = s & 3; e.dip_traffic = (s >> 2) & 3;
    e.freeze_timer = (s & 0x10) != 0; outrun.freeze_timer = e.freeze_timer;
    e.disable_traffic = (s & 0x20) != 0;
    e.turbo = (s & 0x40) != 0; e.grippy_tyres = (s & 0x80) != 0; e.offroad = (s & 0x100) != 0; e.bumper = (s & 0x200) != 0;
    e.prototype = (s & 0x400) != 0;
    outrun.select_course(e.jap != 0, e.prototype != 0);
}
static uint16_t linkSettingsWord()
{
    const engine_settings_t& e = config.engine;
    return (uint16_t)((e.dip_time & 3) | (e.dip_traffic & 3) << 2 | (e.freeze_timer ? 0x10 : 0) | (e.disable_traffic ? 0x20 : 0) |
                      (e.turbo ? 0x40 : 0) | (e.grippy_tyres ? 0x80 : 0) | (e.offroad ? 0x100 : 0) | (e.bumper ? 0x200 : 0) |
                      (e.prototype ? 0x400 : 0));
}
/* the waiting screen: until the race begins on both consoles (true) or B (false, the link off) */
static bool linkLobby()
{
    static const char* const kRes[4] = { "", "LAST RACE: YOU WON", "LAST RACE: YOU LOST", "LAST RACE: A DRAW" };
    const int last = link2p.result;
    linkOwnSettings();
    link2p.open_lobby();
    uint16_t prev = (uint16_t)(menuPad() | SEGA_CTRL_START | SEGA_CTRL_A);
    int shown = -2, wait = 0;
    bool asked = false;
    for (;;)
    {
        link2p.service();
        uint8_t level; uint16_t set;
        if (link2p.take_start(&level, &set)) 
        {
            linkSettings(set);
            outrun.cannonball_mode = Outrun::MODE_ORIGINAL;
            startRace(level);
            return true;
        }
        const int ph = link2p.peer_phase();
        const int state = asked ? 3 : ph < 0 ? 0 : ph == Link::PH_LOBBY || ph == Link::PH_GO ? 1 : 2;
        const uint16_t pad = menuPad(), hit = pad & ~prev;
        prev = pad;
        bool redraw = state != shown || ++wait >= 60;       /* (the counts: once a second) */
        if (link2p.role == LINK_P1)
        {
            if (hit & (SEGA_CTRL_LEFT | SEGA_CTRL_RIGHT)) { gTtStage = (gTtStage + (hit & SEGA_CTRL_RIGHT ? 1 : 14)) % 15; redraw = true; }
            if ((hit & (SEGA_CTRL_A | SEGA_CTRL_START)) && state == 1) { link2p.press_go(stageLevel(gTtStage), linkSettingsWord()); asked = true; }
        }
        if (hit & SEGA_CTRL_B) { linkRole(0); gLinkRole = 0; return false; }
        if (redraw)
        {
            shown = state; wait = 0;
            uint16_t w[4] = { 0, 0, 0, 0 };
            linkCmd(3, w);
            for (int k = 0; k < 2; k++)
            {
                pageWait();
                fill(0, FRAME_HEIGHT, SLOT_TEXT_BG);
                char b[41], v[24], *q;
                menuLine(4, 9, "TWO PLAYERS: LINK CABLE");
                menuLine(7, 9, link2p.role == LINK_P1 ? "THIS CONSOLE: PLAYER 1" : "THIS CONSOLE: PLAYER 2");
                menuLine(9, 5, state == 0 ? "WAITING FOR THE OTHER CONSOLE" : state == 1 ? "THE OTHER CONSOLE IS READY" :
                               state == 2 ? "THE OTHER CONSOLE IS BUSY" : "STARTING");
                if (link2p.role == LINK_P1)
                {
                    stageName(v, gTtStage); putItem(b, '>', "START", v); menuLine(12, 5, b);
                    menuLine(14, 3, "A/START: RACE   LEFT/RIGHT: STAGE");
                }
                else menuLine(12, 7, "PLAYER 1 STARTS THE RACE");
                if (last) menuLine(16, 10, kRes[last]);
                if (state == 0)
                {
                    menuLine(18, 3, "THE CABLE: PORT 2 OF BOTH CONSOLES");
                    menuLine(19, 3, link2p.role == LINK_P1 ? "THE OTHER ONE: SET TO PLAYER 2" : "THE OTHER ONE: SET TO PLAYER 1");
                }
                menuLine(22, 3, "B: BACK, THE LINK OFF");
                q = putStr(b, "PACKETS"); q = putDec(q, w[0] % 100000, 6); q = putStr(q, "  BROKEN OFF"); q = putDec(q, w[1] % 100000, 6); *q = 0;
                menuLine(25, 3, b);
                pageFlip();
            }
            pageWait();
        }
        else { const int32_t f = gFrameIndex; while (gFrameIndex == f) {} }
    }
}

/* V23 (the owner: "nothing happens at the check point and then the time runs out"): a guard for the checkpoint.
   The engine adds the time when the checkpoint sign has passed (OLevelObjs case 6) or the next stage's road begins
   (OInitEngine, its checkpoint_marker); on the PC and in ares both happen together. If a new stage starts and the
   time has not been added within 2 s, the marker is set here, so the engine adds it. Posted (USB poll): 4B7n the
   stage n+1 began, 4B78 the time was added, 4B7F the guard had to set it. */
#if CB_ORDBG
#define CP_POST(c) ordbg_post(c)            /* (not COMM12: the Sub-CPU's text stays off) */
#else
#define CP_POST(c) ((void)0)
#endif
static void checkpointGuard()
{
    static int lastStage = -1, wait = 0;
    if (outrun.game_state != GS_INGAME || outrun.cannonball_mode == Outrun::MODE_TTRIAL)
    {
        if (outrun.game_state < GS_START1 || outrun.game_state > GS_BONUS) lastStage = -1;
        wait = 0;
        return;
    }
    if (lastStage < 0) lastStage = ostats.cur_stage;
    if (ostats.cur_stage > lastStage)
    {
        lastStage = ostats.cur_stage;
        wait = 90;                          /* game ticks: 60 for the engine's own, 30 more for the forced marker */
        CP_POST((uint16_t)(0x4B70 | (lastStage & 7)));
    }
    if (wait)
    {
        if (ostats.extend_play_timer > 0) { wait = 0; CP_POST(0x4B78); }
        else if (--wait == 30) { oinitengine.checkpoint_marker = -1; CP_POST(0x4B7F); }
        else if (wait == 0)                 /* the forced marker gave nothing either: add the stage's time here */
        {
            oinitengine.checkpoint_marker = 0;
            if (!outrun.freeze_timer)
            {
                ostats.time_counter = outils::bcd_add(ostats.time_counter, outrun.cannonball_mode == Outrun::MODE_CONT
                                      ? 0x55 : ostats.TIME[(config.engine.dip_time & 3) * 40 + ((uint16_t)oroad.stage_lookup_off < 40 ? oroad.stage_lookup_off : 0)]);
                if (ostats.time_counter > 0x99) ostats.time_counter = 0x99;
            }
            osoundint.queue_sound(sound::YM_CHECKPOINT);
            CP_POST(0x4B7E);
        }
    }
}
static void modeBack()                      /* after each tick: a continuous game over, its attract mode is the arcade's */
{
    if (outrun.cannonball_mode == Outrun::MODE_CONT && outrun.game_state == GS_ATTRACT)
    {
        outrun.cannonball_mode = Outrun::MODE_ORIGINAL;
#if CB_SAVE
        cb_load_scores();                   /* (the arcade's table back, as last kept) */
#endif
    }
}
static bool optionsMenu()                   /* true: to the link cable's waiting screen */
{
    gLinkRole = link2p.role;
    enum { RESUME, RESTART, LINK, LEVEL, TTRIAL, TTLAPS, TTTRAFFIC, CONT, CONTTRAFFIC, COURSE, MUSIC, ATTRACT, TIME, TRAFFIC,
           GEAR, BUTTONS, STEER, PEDAL, SOUNDS, PREVIEW, MUSICTIME, CREDITS, RANDOM, NAMETIME, NAMEDEL, GRIP, OFFROAD, BUMPER, TURBO, COLOUR, VIEWS, OBJECTS, BUGS, TIMERFIX, ROWS, NITEM };
    enum { TOP = 4, SHOWN = 15 };           /* the list: rows 4-18 */
    static const char* const kRows[3] = { "OFF", "ON", "ON + TIMES" };
    int sel = 0, first = 0;
    int start = -1;                         /* the race to start when the window closes (-1: none) */
    int mode = -1;                          /* or a mode: TTRIAL, CONT */
    const bool jap = roms.j_rom0.loaded && roms.j_rom1.loaded;
#if CB_MUSIC
    int music = trackIdx(gMusicOn), attract = trackIdx(gAttractTrack);
#endif
    int time = config.engine.freeze_timer ? 4 : config.engine.dip_time & 3;
    int traffic = config.engine.disable_traffic ? 4 : config.engine.dip_traffic & 3;
    static const char* const kGears[4] = { "MANUAL: C TOGGLES", "MANUAL: HOLD C = LOW", "MANUAL: X LOW, Y HIGH",
                                           "AUTOMATIC" };
    static const char* const kButtons[3] = { "B GAS, A BRAKE, C GEAR", "A GAS, B BRAKE, C GEAR", "C GAS, B BRAKE, A GEAR" };
    uint16_t prev = (uint16_t)(menuPad() | SEGA_CTRL_START);   /* what is held now (the accelerator) counts once let go */
    bool redraw = true;
    int32_t mark = gFrameIndex;
#if CB_ORDBG
    ordbg_post(0x4B50);                     /* 4B50: the options window open (the core's frame marks every 0.5 s) */
#endif
    for (;;)
    {
        if (redraw)
        {
            if (sel < first) first = sel;
            if (sel >= first + SHOWN) first = sel - SHOWN + 1;
            for (int k = 0; k < 2; k++)     /* both buffers */
            {
                pageWait();
                fill(0, FRAME_HEIGHT, SLOT_TEXT_BG);
                char b[41], v[24];
                menuLine(2, 12, "OutRun 32X MDFX");
                for (int i = first; i < NITEM && i < first + SHOWN; i++)
                {
                    char c = sel == i ? '>' : ' ';
                    switch (i)
                    {
                    case RESUME:      putItem(b, c, "RESUME", 0); break;
                    case RESTART:     putItem(b, c, "RESTART FROM STAGE 1", 0); break;
                    case LINK:        putItem(b, c, "TWO PLAYERS", !linkThere() ? "NEEDS MD+" : gLinkRole == 0 ? "OFF" : gLinkRole == 1 ? "PLAYER 1" : "PLAYER 2"); break;
                    case LEVEL:       stageName(v, gTtStage); putItem(b, c, "LEVEL", v); break;
                    case TTRIAL:      stageName(v, gTtStage); putItem(b, c, "TIME TRIAL", v); break;
                    case TTLAPS:      v[0] = (char)('0' + gTtLaps); v[1] = 0; putItem(b, c, "  LAPS", v); break;
                    case TTTRAFFIC:   v[0] = (char)('0' + gTtTraffic); v[1] = 0; putItem(b, c, "  TRAFFIC", gTtTraffic ? v : "NONE"); break;
                    case CONT:        putItem(b, c, "CONTINUOUS: ALL 15 STAGES", 0); break;
                    case CONTTRAFFIC: v[0] = (char)('0' + gContTraffic); v[1] = 0; putItem(b, c, "  TRAFFIC", gContTraffic ? v : "NONE"); break;
                    case COURSE:      putItem(b, c, "COURSE", config.engine.jap ? "JAPANESE" : config.engine.prototype ? "PROTOTYPE BEACH" : "ARCADE"); break;
#if CB_MUSIC
                    case MUSIC:       putItem(b, c, "MUSIC", kTracks[music]); break;
                    case ATTRACT:     putItem(b, c, "ATTRACT", kTracks[attract]); break;
#else
                    case MUSIC:       putItem(b, c, "MUSIC", "NONE ON THE DISC"); break;
                    case ATTRACT:     putItem(b, c, "ATTRACT", "NONE ON THE DISC"); break;
#endif
                    case TIME:        putItem(b, c, "TIME", time == 4 ? "INFINITE" : kLevels[time]); break;
                    case TRAFFIC:     putItem(b, c, "TRAFFIC", traffic == 4 ? "NONE" : kLevels[traffic]); break;
                    case GEAR:        putItem(b, c, "GEAR", kGears[config.controls.gear & 3]); break;
                    case BUTTONS:     putItem(b, c, "BUTTONS", kButtons[cb_pad_layout % 3]); break;
                    case SOUNDS:      putItem(b, c, "ATTRACT SOUND", config.sound.advertise ? "ON" : "OFF"); break;
                    case PREVIEW:     putItem(b, c, "MUSIC SELECT", config.sound.preview ? "PLAYS EACH TRACK" : "WAVES (ARCADE)"); break;
                    case MUSICTIME:   bcd(v, config.sound.music_timer); putItem(b, c, "MUSIC SELECT TIME", v); break;
                    case CREDITS:     putItem(b, c, "CREDITS", config.engine.freeplay ? "FREE PLAY" : "COINS (Z, OR C)"); break;
                    case RANDOM:      putItem(b, c, "TRAFFIC PATTERN", config.engine.randomgen ? "ARCADE" : "RANDOM"); break;
                    case NAMETIME:    bcd(v, config.engine.hiscore_timer); putItem(b, c, "NAME ENTRY TIME", v); break;
                    case NAMEDEL:     putItem(b, c, "NAME ENTRY: DELETE", kOnOff[config.engine.hiscore_delete ? 1 : 0]); break;
                    case STEER:       v[0] = (char)('0' + config.controls.steer_speed); v[1] = 0; putItem(b, c, "STEERING SPEED", v); break;
                    case PEDAL:       v[0] = (char)('0' + config.controls.pedal_speed); v[1] = 0; putItem(b, c, "PEDAL SPEED", v); break;
                    case GRIP:        putItem(b, c, "GRIPPY TYRES", kOnOff[config.engine.grippy_tyres]); break;
                    case OFFROAD:     putItem(b, c, "OFF-ROAD", kOnOff[config.engine.offroad]); break;
                    case BUMPER:      putItem(b, c, "BUMPER", kOnOff[config.engine.bumper]); break;
                    case TURBO:       putItem(b, c, "TURBO", kOnOff[config.engine.turbo]); break;
                    case COLOUR:      putItem(b, c, "CAR COLOUR", kColours[config.engine.car_pal % 5]); break;
                    case VIEWS:       putItem(b, c, "ATTRACT VIEWS", config.engine.new_attract ? "NEW" : "ARCADE"); break;
                    case OBJECTS:     putItem(b, c, "OBJECTS", config.engine.level_objects ? "ENHANCED" : "ARCADE"); break;
                    case BUGS:        putItem(b, c, "ARCADE BUGS", config.engine.fix_bugs ? "FIXED" : "KEPT"); break;
                    case TIMERFIX:    putItem(b, c, "TIMER", config.engine.fix_timer ? "FIXED" : "ARCADE"); break;
                    default:          putItem(b, c, "STATUS ROWS", kRows[gShowStatus % 3]); break;
                    }
                    menuLine(TOP + i - first, 3, b);
                }
                if (first > 0) menuLine(TOP - 1, 36, "^");
                if (first + SHOWN < NITEM) menuLine(TOP + SHOWN, 36, "v");
                const char* hint = 0;
                switch (sel)
                {
                case RESTART:   hint = "A/START: A NEW RACE FROM COCONUT BEACH"; break;
                case LINK:      hint = !linkThere() ? "LINK CABLE: THE MD+ .CUE IS NEEDED" : gLinkRole ? "A/START: GO  (LINK CABLE, PORT 2)" : "LEFT/RIGHT: PLAYER 1 OR 2 (LINK CABLE)"; break;
                case LEVEL:     hint = "A/START: RACE IT (ROUTE A = LEFT ROAD)"; break;
                case TTRIAL:    hint = gTtBest[gTtStage] ? "A/START: GO  (THE BEST LAP IS KEPT)" : "A/START: GO  (NO BEST LAP YET)"; break;
                case CONT:      hint = "A/START: GO  (THE BEST SCORES: 15 STAGES)"; break;
                case COURSE:    hint = jap ? "FROM THE NEXT RACE STARTED HERE" : "JAPANESE: ITS ROMS ARE NOT IN THE PACK"; break;
                case MUSIC:     hint = "MUSIC: THE CD TRACK PLAYS AT ONCE"; break;
                case ATTRACT:   hint = "ATTRACT: THE TITLE AND DEMO'S MUSIC"; break;
                case TIME: case TRAFFIC: hint = "FROM THE NEXT STAGE ON"; break;
                case TURBO: case COLOUR: hint = "FROM THE NEXT RACE ON"; break;
                case SOUNDS:    hint = "THE DEMO DRIVE'S ENGINE AND EFFECTS"; break;
                case MUSICTIME: hint = "THE ARCADE: 15 SECONDS"; break;
                case CREDITS:   hint = config.engine.freeplay ? 0 : "A COIN: Z, OR C OUTSIDE A RACE"; break;
                case RANDOM:    hint = "ARCADE: THE SAME CARS EVERY GAME"; break;
                case GEAR:      hint = config.controls.gear == 2 ? "X/Y: A 6-BUTTON PAD (C: LOW TOO)" : 0; break;
                case OBJECTS: case BUGS: hint = "FROM THE NEXT RACE ON"; break;
                default: break;
                }
                if (hint) menuLine(19, 1, hint);
#if CB_SAVE
                {   /* the scores and these settings: what happened last */
                    static const char* const kSave[10] = { "", "SCORES+SETTINGS: READ FROM SEGA CD RAM",
                        "SCORES+SETTINGS: NONE KEPT YET", "SCORES+SETTINGS: KEPT IN SEGA CD RAM",
                        "NOT KEPT: THE SEGA CD'S RAM SAID NO", "NOT KEPT: THE SEGA CD DID NOT ANSWER",
                        "SCORES+SETTINGS: READ FROM THE SD CARD", "SD CARD: NO SCORES KEPT YET",
                        "KEPT: ON THE SD CARD AT THE ED MENU", "NOT KEPT: THE SD CARD COPY FAILED" };
                    menuLine(20, 1, kSave[gSaveState]);
                }
#endif
                menuLine(22, 4, "UP/DOWN PICK  LEFT/RIGHT CHANGE");
                menuLine(23, 4, "A/START: DO IT   B: BACK");
                menuLine(25, 10, "Ported by MicroNut99");
                pageFlip();
            }
            pageWait();
            redraw = false;
        }
        else { int32_t f = gFrameIndex; while (gFrameIndex == f) {} }
#if CB_ORDBG
        if (gFrameIndex - mark >= 30) { mark = gFrameIndex; ordbg_frame(); }   /* (no stall while the window is open) */
#endif
        link2p.service();                   /* (the other console goes on seeing this one) */
        uint16_t pad = menuPad(), hit = pad & ~prev;
        prev = pad;
        if (hit & SEGA_CTRL_UP) { sel = (sel + NITEM - 1) % NITEM; redraw = true; }
        if (hit & SEGA_CTRL_DOWN) { sel = (sel + 1) % NITEM; redraw = true; }
        int d = (hit & SEGA_CTRL_RIGHT) ? 1 : (hit & SEGA_CTRL_LEFT) ? -1 : 0;
        const bool go = (hit & (SEGA_CTRL_A | SEGA_CTRL_START)) != 0;
        if (go && (sel == RESTART || sel == LEVEL)) { start = sel == RESTART ? 0 : stageLevel(gTtStage); break; }
        if (sel == LINK && linkThere())
        {
            if (d) { gLinkRole = (gLinkRole + 3 + d) % 3; redraw = true; }
            if (go && gLinkRole) { mode = sel; break; }
        }
        else
        if (go && (sel == TTRIAL || sel == CONT)) { mode = sel; break; }
        if ((sel == LEVEL || sel == TTRIAL) && d) { gTtStage = (gTtStage + 15 + d) % 15; redraw = true; d = 0; }
        if (!d && go && sel != RESUME) d = 1;   /* A on a setting: the next value */
        if (d)
        {
            switch (sel)
            {
#if CB_MUSIC
            case MUSIC:
                music = (music + 6 + d) % 6;
                gMusicReq = music == 5 ? 0 : music + 2;
                musicService();
                break;
            case ATTRACT: attract = (attract + 6 + d) % 6; gAttractTrack = attract == 5 ? 0 : attract + 2; break;
#endif
            case TIME:
                time = (time + 5 + d) % 5;
                config.engine.freeze_timer = time == 4;
                outrun.freeze_timer = time == 4;
                if (time < 4) config.engine.dip_time = time;
                break;
            case TRAFFIC:
                traffic = (traffic + 5 + d) % 5;
                config.engine.disable_traffic = traffic == 4;
                if (traffic < 4) config.engine.dip_traffic = traffic;
                else otraffic.disable_traffic();
                break;
            case TTLAPS:      gTtLaps = (gTtLaps + 4 + d) % 5 + 1; break;            /* 1-5 */
            case TTTRAFFIC:   gTtTraffic = (gTtTraffic + 9 + d) % 9; break;          /* 0-8 */
            case CONTTRAFFIC: gContTraffic = (gContTraffic + 9 + d) % 9; break;
            case COURSE:
            {
                int cv = config.engine.jap ? 2 : config.engine.prototype ? 1 : 0;
                cv = (cv + (jap ? 3 : 2) + d) % (jap ? 3 : 2);
                config.engine.prototype = cv == 1; config.engine.jap = cv == 2;
                break;
            }
            case GEAR:    config.controls.gear = (config.controls.gear + 4 + d) % 4; break;
            case BUTTONS: cb_pad_layout = (cb_pad_layout + 3 + d) % 3; break;
            case SOUNDS:  config.sound.advertise ^= 1; break;
            case PREVIEW: config.sound.preview ^= 1; break;
            case MUSICTIME: config.sound.music_timer = nextTime(config.sound.music_timer, d); break;
            case NAMETIME:  config.engine.hiscore_timer = nextTime(config.engine.hiscore_timer, d); break;
            case CREDITS: config.engine.freeplay ^= 1; if (config.engine.freeplay && !ostats.credits) ostats.credits = 1; break;
            case RANDOM:  config.engine.randomgen ^= 1; break;
            case NAMEDEL: config.engine.hiscore_delete ^= 1; break;
            case STEER: config.controls.steer_speed = (config.controls.steer_speed + 8 + d) % 9 + 1;
                        oinputs.set_speeds(); break;
            case PEDAL: config.controls.pedal_speed = (config.controls.pedal_speed + 8 + d) % 9 + 1;
                        oinputs.set_speeds(); break;
            case GRIP:    config.engine.grippy_tyres ^= 1; break;
            case OFFROAD: config.engine.offroad ^= 1; break;
            case BUMPER:  config.engine.bumper ^= 1; break;
            case TURBO:   config.engine.turbo ^= 1; break;
            case COLOUR:  config.engine.car_pal = (config.engine.car_pal + 5 + d) % 5; oferrari.apply_options(); break;
            case VIEWS:   config.engine.new_attract ^= 1; break;
            case OBJECTS: config.engine.level_objects ^= 1; break;
            case BUGS:    config.engine.fix_bugs = config.engine.fix_bugs_backup = !config.engine.fix_bugs; break;
            case TIMERFIX: config.engine.fix_timer ^= 1; break;
            case ROWS:    gShowStatus = (gShowStatus + 3 + d) % 3; break;
            default: break;
            }
            redraw = true;
        }
        if (hit & SEGA_CTRL_B) break;
        if (go && sel == RESUME) break;
    }
#if CB_SAVE
    cb_save_scores();                       /* (writes only when a setting changed) */
#endif
    if (gLinkRole == 0 && link2p.role) { linkRole(0); linkOwnSettings(); }
    if (start >= 0 || (mode >= 0 && mode != LINK)) { link2p.leave_race(); linkOwnSettings(); }
    if (start >= 0 || mode >= 0)
        outrun.select_course(config.engine.jap != 0, config.engine.prototype != 0);   /* COURSE: the next race's */
    if (start >= 0)
    {
        outrun.cannonball_mode = Outrun::MODE_ORIGINAL;
        outrun.freeze_timer = config.engine.freeze_timer;
        startRace((uint8_t)start);
    }
    else if (mode == TTRIAL) startTimeTrial();
    else if (mode == CONT)
    {
        outrun.cannonball_mode = Outrun::MODE_CONT;
        outrun.custom_traffic = (uint8_t)gContTraffic;
        outrun.freeze_timer = config.engine.freeze_timer;
        startRace(0);
    }
    gStartHeld = -1;                        /* not again until START is let go (no wait for the buttons: B is the
                                               accelerator, held through the window) */
#if CB_ORDBG
    ordbg_post(0x4B51);                     /* 4B51: the window closed */
#endif
    return mode == LINK && linkRole(gLinkRole);
}
#endif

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
        fill(0, FRAME_HEIGHT, C_BLACK);
    }
    setPalette();
    gSplash = splashShow();
    if (!gSplash)
        for (int page = 0; page < 2; page++) { pageWait(); fill(0, FRAME_HEIGHT, C_BLUE); pageFlip(); }

    SH2_WDT_VCR = (65 << 8) | (SH2_WDT_VCR & 0x00FF);       /* watchdog = timer, 178 us ticks */
    SH2_INT_IPRA = (SH2_INT_IPRA & 0xFF0F) | 0x0020;
    SH2_WDT_WTCSR_TCNT = 0x5A00;
    SH2_WDT_WTCSR_TCNT = 0xA53E;

    MARS_SYS_COMM4 = 0;
#if CB_ORDBG
    ordbg_init();                                           /* the debug core's key; then every code is posted */
#endif
    MARS_SYS_COMM2 = CB_DIAG_TEXT;                          /* Genesis text: on while troubleshooting */
    cdCmd(CD_CMD_TEXT_ONOFF);
    CD_STATE(0x4B00);                                       /* engine main() reached */

    for (long i = __CTOR_LIST__[0]; i >= 1; i--)          /* C++ constructors (engine objects), */
        ((void (*)())__CTOR_LIST__[i])();                   /* crt0.s does not call them          */

    CD_STATE(0x4B01);                                       /* constructors done, load starts */
#if CB_EDCD
    {
        char l2[40], *q = putStr(l2, "FPGA CORE: ");
#if CB_ORDBG
        q = putStr(q, g_ordbg ? "ORDBG ANSWERED" : "NONE");
#else
        q = putStr(q, "NOT USED");
#endif
        *q = 0;
        screenAll("CHECKING OUTRUN.PAK FROM THE SD CARD", l2, C_BLUE);
    }
    int32_t len = packInCart();
    if (len > 0) { gPackFrom = 1; CD_STATE(0x4B21); }       /* 4B21: the pack from the SD card, CRC right */
    else
    {
        CD_STATE((uint16_t)(0x4B2A - 10 - len));            /* 4B2A no mark, 4B2B bad mark, 4B2C no header, 4B2D CRC */
        screenAll("LOADING OUTRUN.PAK FROM THE CD", len == -13 ? "(THE SD CARD'S COPY HAS A BAD CRC)" : 0, C_BLUE);
        len = cdLoadToCart(CD_FILE_OUTRUN);
        gPackFrom = 2;
    }
#else
    screenAll("LOADING OUTRUN.PAK", 0, C_BLUE);
    int32_t len = cdLoadToCart(CD_FILE_OUTRUN);
#endif
    if (len < 0)
    {
        CD_STATE(len == -1 ? 0x4BE1 : len == -2 ? 0x4BE2 : 0x4BE4);   /* not on disc / bad chunk / no answer */
        halt(len == -1 ? "OUTRUN.PAK IS NOT ON THE DISC" : "OUTRUN.PAK DID NOT LOAD", len);
    }
    CD_STATE(0x4B02);                                       /* pack in the cart */
    CacheClear();                                           /* the cart changed under the cache */
    MARS_SYS_COMM4 = MARS_CMD_CACHE;
    while (MARS_SYS_COMM4) {}

    cb_prof_now = now;
    if (!cb_init((const uint8_t*)CD_PACK_CART))
    {
        CD_STATE(0x4BE3);                                   /* pack header wrong */
        halt("OUTRUN.PAK IS NOT A VALID PACK", 0);
    }
    CD_STATE(0x4B03);                                       /* engine initialised */
#if CB_SFX
    MARS_SYS_COMM2 = 1;                                     /* SFX01.BIN -> the PCM chip (a CD read: before any music) */
    CD_COMM12_16 = 0;
    cdCmd(CD_CMD_LOAD_PCM);
    gSfxCount = MARS_SYS_COMM0 == 0 ? CD_COMM12_16 : 0;
    CD_STATE((uint16_t)(0x4B30 | (gSfxCount & 15)));        /* 4B3n: n effects loaded (4B30: none) */
#endif
#if CB_EDCD && CB_MUSIC
    mdpProbe();                                             /* V30: MD+ */
    CD_STATE(gMdp == 1 ? 0x4B41 : 0x4B40);                  /* 4B41: MD+ plays the music; 4B40: the CD does */
    {
        char d[40], *q = d;                                 /* V31: what the probe saw */
        for (int i = 0; i < 6; i++) { q = putHex(q, gMdpDiag[i], i < 1 ? 1 : 4); *q++ = ' '; }
        *q = 0;
        screenAll(gMdp == 1 ? "MD+: THE MUSIC FROM THE SD CARD" : "MD+: NOT THERE - THE MUSIC FROM THE CD", d, C_BLUE);
    }
    if (!gSplash) for (volatile int n = 0; n < 12000000; n++) {}
#endif

#if CB_FX
    g_fx = fxInit();                                        /* the FPGA renderer core (fpga/orfx)? */
    CD_STATE(g_fx ? 0x4B60 : 0x4B6F);                       /* 4B60: it draws; 4B6F: no core, the SH2s draw */
#endif
#if CB_PWM
    {   /* V18: the arcade's sound program, on the slave. V22: never waits for ever (the owner: a black screen after
           the core was found) - 4B61 asked, 4B62 the slave answered, 4B63 it did not (then no sound) */
        pwm_sound_setup(roms.pcm.rom, roms.pcm.length);
        for (int n = 0; n < 4000000 && MARS_SYS_COMM4; n++) {}
        CD_STATE(0x4B61);
        MARS_SYS_COMM4 = MARS_CMD_SND_START;
        for (int n = 0; n < 20000000 && MARS_SYS_COMM4; n++) {}
        CD_STATE(MARS_SYS_COMM4 ? 0x4B63 : 0x4B62);
    }
#endif
    CD_STATE(0x4B10);                                       /* game loop running: Sub-CPU quiet */
    if (gSplash)                                            /* the picture's last frame, then black for the game */
    {
        gSplash = false;
        setPalette();
        for (int page = 0; page < 2; page++) { pageWait(); fill(0, FRAME_HEIGHT, C_BLACK); pageFlip(); }
        pageWait();
    }
    else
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
    uint32_t prepSum = 0, waitSum = 0, masterBands = 0;
    int32_t bandsShow = 0;
    int32_t waitShow = 0;
    cd32x_clock = now;
    bool useSlave = true, slaveFailed = false;      /* Y on a 6-button pad: slave on/off */
#if CB_FX
    int32_t fxBuf = 0, fxDrawn = -1;                /* the buffer the next GO draws into; the last one drawn */
    bool fxShown = false;                           /* the slave copied a picture into the back buffer */
    bool fxSent = false;                            /* a frame was sent (orfx_frame_done says if it was drawn) */
    int32_t fxPipe = 0;                             /* Y cycles it (to measure on the console): bit 0 plain pictures
                                                       (no run-length), bit 1 the stream and GO go before the copy
                                                       starts, not after, bit 2 the slave reads the frame buffer
                                                       back after its copy (the status line's E becomes F) */
    int32_t fxCopyWords = 0;                        /* the words of the picture being copied */
    int32_t fxPlainFor = 0, fxPlainWait = 45;       /* V27: plain pictures for this many frames (the arches) */
    uint32_t fxSendSum = 0, fxWaitSum = 0, fxCopySum = 0, fxWordsSum = 0;
    int32_t fxSendShow = 0, fxWaitShow = 0, fxCopyShow = 0, fxWordsShow = 0;
#endif

    uint16_t pad = 0, padOld = 0;
    int& showStatus = gShowStatus;          /* Z: 1 the status lines, 2 the loop's other parts on the upper one, 0 none */
#if CB_FX
    /* the loop's parts nothing else measures (V10: L + S = 28 ms held 15 FPS in the race): the Sub-CPU talk of a tick
       (pad, effects, music), the wait for a tick to come due, the status rows, the wait for the flip, the colours
       and SHOW - a picture's worth each, averaged over a second like the rest */
    uint32_t fxPadSum = 0, fxTopSum = 0, fxOvlSum = 0, fxFlipSum = 0, fxPalSum = 0;
    int32_t fxPadShow = 0, fxTopShow = 0, fxOvlShow = 0, fxFlipShow = 0, fxPalShow = 0;
    bool fxTextDue = true;                  /* the status rows' text is to be made again */
    int32_t fxTextKind = -1;
    int32_t fxSumK = -1, fxSumPage = 0, fxSumTick = 0;     /* V11: the page of tile RAM to ask the core's sum of */
    uint32_t fxSumWant = 0;
    bool fxTrapRow = false;                 /* the upper row: the sums' row this second (after a wrong one) */
#endif
#if CB_MENU
    bool linkReq = false;                   /* a linked race is over: the waiting screen */
    bool menuReq = false;                   /* START held half a second in a race */
#endif
#if CB_ORDBG
    bool showPanel = false;                 /* X on a 6-button pad: the debug core's panel */
#endif

    while (1)
    {
        int32_t due;
#if CB_FX
        const uint32_t tTop = now();
#endif
        while ((due = (gFrameIndex - lastTick) >> 1) < 1) {}
        if (due > 2) { lastTick = gFrameIndex - 4; due = 2; }   /* too far behind: let time go */
#if CB_FX
        fxTopSum += now() - tTop;
#endif

        for (int i = 0; i < due; i++)
        {
#if CB_FX
            const uint32_t tPad = now();
#endif
            MARS_SYS_COMM2 = 0;
#if CB_SFX
            if (gSfxN)                      /* an effect rides on the pad request (COMM0's high byte) */
            {
                uint16_t fx = gSfxQ[0];
                for (int k = 1; k < gSfxN; k++) gSfxQ[k - 1] = gSfxQ[k];
                gSfxN--;
                cdCmd((uint16_t)(CD_CMD_GET_PAD | fx << 8));
            }
            else
#endif
            cdCmd(CD_CMD_GET_PAD);
            pad = MARS_SYS_COMM8;
            if ((pad & SEGA_CTRL_TYPE) == SEGA_CTRL_NONE) pad = 0;
            if ((pad & SEGA_CTRL_Z) && !(padOld & SEGA_CTRL_Z))
            {
                showStatus = showStatus == 1 ? 2 : showStatus == 2 ? 0 : 1;
#if CB_FX
                fxTextDue = true;
#endif
            }
#if CB_ORDBG
            if ((pad & SEGA_CTRL_X) && !(padOld & SEGA_CTRL_X)) showPanel = !showPanel;
#endif
#if CB_FX
            if ((pad & SEGA_CTRL_Y) && !(padOld & SEGA_CTRL_Y) && g_fx) { fxPipe = (fxPipe + 1) & 7; fxTextDue = true; }
            else
#endif
            if ((pad & SEGA_CTRL_Y) && !(padOld & SEGA_CTRL_Y) && !slaveFailed)
            {
                useSlave = !useSlave;
                CacheClear();               /* the master may hold old lines of the slave's colours */
            }
            padOld = pad;
#if CB_MENU
            if ((pad & SEGA_CTRL_START) && inRace())        /* half a second of real time (30 vblanks): a tick */
            {                                               /* can be 2-9 vblanks apart at this frame rate */
                if (gStartHeld == 0) gStartHeld = gFrameIndex | 1;
                else if (gStartHeld > 0 && gFrameIndex - gStartHeld >= 30) { menuReq = true; gStartHeld = -1; }
            }
            else gStartHeld = 0;
#endif

            uint32_t t0 = now();
#if CB_FX
            fxPadSum += t0 - tPad;
#endif
#if CB_MENU
            link2p.service();               /* V39: the other console's car (nothing while the link is off) */
#endif
            cb_tick(pad);
#if CB_MENU
            modeBack();
            checkpointGuard();
#endif
#if CB_PWM
            pwm_sound_engine(osoundint.engine_data);    /* the engine's note and the traffic, as the H-interrupt sent them */
            pwm_sound_mute(inAttract() && !config.sound.advertise);   /* the attract mode: ATTRACT SOUND */
#endif
            tickSum += now() - t0; tickN++;
#if CB_FX
            const uint32_t tMus = now();
#endif
#if CB_MENU && CB_MUSIC
            attractMusic();
#endif
#if CB_MUSIC || CB_SFX
            musicService();
#endif
#if CB_FX
            fxPadSum += now() - tMus;
#endif
            lastTick += 2;
        }

#if CB_MENU
        if (link2p.race_over()) linkReq = true;
        if (menuReq || linkReq)                        /* the options window: the game stops under it */
        {
            const bool toLobby = linkReq;
            menuReq = linkReq = false;
#if CB_FX
            if (g_fx) { fx_plain_screen(); fxShown = false; }   /* (the window draws plain pages) */
#endif
#if CB_PWM
            pwm_sound_mute(true);
#endif
            if (toLobby || optionsMenu()) linkLobby();
            lastTick = gFrameIndex;         /* the game goes on from where it stopped */
            secFrame = gFrameIndex; pictures = 0;
            padOld = SEGA_CTRL_START;
        }
#endif
#if CB_FX
        if (g_fx)                           /* M6: the FPGA draws; the slave copies; the master sends */
        {
            uint32_t t1 = now();
            bool ok = fx_idle(120);         /* the picture sent last time is drawn (2 s at most) */
            uint32_t t2 = now();
            for (int32_t n = 0; n < 4000000 && MARS_SYS_COMM4 != 0; n++) {}   /* the slave's copy is done */
            uint32_t t3 = now();
            int done = ok && fxSent ? orfx_frame_done() : 1;   /* the frame sent last time: drawn? */
            if (done < 0) ok = false;
            if (!ok || MARS_SYS_COMM4 != 0)
            {
                CD_STATE((uint16_t)(ok ? 0x4B6D : 0x4B6E));   /* 4B6E: the core stopped; 4B6D: the slave did */
#if CB_ORDBG
                if (g_ordbg) fx_post_state();
#endif
                if (MARS_SYS_COMM4 != 0) { useSlave = false; slaveFailed = true; }
                else fx_plain_screen();
                g_fx = false;               /* the SH2s draw from now on */
                CacheClear();
                continue;
            }
            fxWaitSum += t2 - t1; fxCopySum += t3 - t2;
            if (done == 0) { fxBuf = fxDrawn; fxDrawn = -1; }  /* its unit arrived wrong: not drawn, nothing written;
                                                              that buffer again, nothing new to show */
            if (fxSumK >= 0)                /* V11: the core's sum of a page of tile RAM (the bus is the master's
                                               alone now: the slave is done, the next stream not begun) */
            {
                uint32_t got = 0;
                const int r = fx_sum(fxSumK, &got);
                if (r == 0) { gFxSumLost++; fxTextDue = true; }
                else if (r == 1 && got != fxSumWant)
                {
                    gFxTileErr++; gFxTileLast = fxSumK; fxTextDue = true;
                    orfx_tile_again(fxSumK);    /* the page again, whole, with this frame */
                }
                fxSumK = -1;
                fxWaitSum += now() - t3;    /* (r < 0: the core stopped - the next fx_idle says so) */
            }
            const int32_t kind = *UNCACHED(&gFxCopied);        /* the page the slave filled: 0 plain, 1 run-length */
            if (fxShown && kind != 2)       /* the copied picture: the status lines on it, then show it */
            {
                const uint32_t tOvl = now();
                if (showStatus && (fxTextDue || kind != fxTextKind))   /* the rows' text: once a second, and when
                                                                          a key or the kind of picture changed it */
                {
                    fxTextDue = false; fxTextKind = kind;
                    gOvlTextVer++;
                    char* b = gOvlText[0];
                    char* p = putStr(b, "FPS"); p = putDec(p, fps, 3);
                    p = putStr(p, " LOGIC"); p = putMs(p, tickShow);
                    const bool trapped = gFxGfx >= 2 || gFxTileErr || gFxSumLost;
                    p = putStr(p, " FPGA"); p = putDec(p, fxWordsShow, 5);
                    p = putStr(p, " P"); p = putDec(p, fxPipe, 1);
                    p = putStr(p, kind ? " RL" : " PL"); p = putDec(p, fxCopyWords, 5);
                    /* V11: the core's sums (K: all right so far; !: one was not); V13: - = a core without them */
                    p = putStr(p, !gFxSum ? " -" : trapped ? " !" : gFxKit >= 14 ? " F" : " K");   /* F: kit 14 */
                    *p = 0;
                    b = gOvlText[1];
                    const bool oldCore = gFxKit < FX_KIT;
                    fxTrapRow = (trapped || oldCore) && showStatus == 1 && !fxTrapRow;
                    if (fxTrapRow && oldCore)   /* V13: not the core this disc was made for */
                    {
                        p = putStr(b, "LOADED FPGA CORE IS OLD: KIT 1");   /* (which core answered, not which file
                                                                              is where) */
                        *p++ = (char)('0' + gFxKit % 10);
                        p = putStr(p, ", WANT 16"); *p = 0;
                    }
                    else
                    if (fxTrapRow)              /* the sums, every other second after a wrong one */
                    {
                        p = putStr(b, "GFX ");
                        if (gFxGfx == 2) { p = putHex(p, gFxGfxCore, 8); *p++ = '/'; p = putHex(p, gFxGfxWant, 8); }
                        else p = putStr(p, gFxGfx == 1 ? "OK" : gFxGfx == 3 ? "NO SUM" : "--");
                        p = putStr(p, " TILE"); p = putDec(p, (int32_t)(gFxTileErr % 1000), 4);
                        if (gFxTileLast >= 0) { p = putStr(p, " P"); p = putHex(p, (uint32_t)gFxTileLast, 1); }
                        p = putStr(p, " L"); p = putDec(p, (int32_t)(gFxSumLost % 100), 2);
                        *p = 0;
                    }
                    else
                    if (showStatus == 2)        /* the loop's other parts (ms a picture) */
                    {
                        if (gFrameIndex & 128)      /* V26: every other 2 s - a tick's parts (0.1 ms): sprites'
                                                       set-up, level objects, traffic, Ferrari, sprite copy, road,
                                                       the vertical interrupts */
                        {
                            static const char nm[7] = { 'S', 'O', 'T', 'F', 'C', 'R', 'V' };
                            p = b;
                            if (gFrameIndex & 256)      /* the road's eight parts */
                                for (int i = 0; i < 8; i++) { *p++ = (char)('a' + i); p = putDec(p, gProfShow2[i], 3); *p++ = ' '; }
                            else
                            for (int i = 0; i < 7; i++) { *p++ = nm[i]; p = putDec(p, gProfShow[i], 3); *p++ = ' '; }
                            *p = 0;
                        }
                        else {
                        p = putStr(b, "PAD"); p = putMs(p, fxPadShow);
                        p = putStr(p, "TOP"); p = putMs(p, fxTopShow);
                        p = putStr(p, "OVL"); p = putMs(p, fxOvlShow);
                        p = putStr(p, "FLP"); p = putMs(p, fxFlipShow);
                        p = putStr(p, "PAL"); p = putMs(p, fxPalShow);
                        *p = 0; }
                    }
                    else
                    {
                    p = putStr(b, "SEND"); p = putMs(p, fxSendShow);
                    p = putStr(p, " W.FPGA"); p = putMs(p, fxWaitShow);
                    p = putStr(p, " W.COPY"); p = putMs(p, fxCopyShow);
                    if (fxPipe & 4)             /* F: pages that did not read back as written (the frame buffer) */
                        { p = putStr(p, " F"); p = putDec(p, (int32_t)(*UNCACHED(&gFxFbErr) % 1000), 3); }
                    else                        /* E: picture copies read wrong from the cart (each read again) */
                        { p = putStr(p, " E"); p = putDec(p, (int32_t)(*UNCACHED(&gFxPicErr) % 1000), 3); }
                    {   /* /n: pictures wrong three times running (not shown); 9 = 9 or more */
                        uint32_t bad = *UNCACHED(&gFxPicBad);
                        p = putStr(p, "/"); p = putDec(p, (int32_t)(bad > 9 ? 9 : bad), 1);
                    }
                    *p = 0;
                    }
                }
                if (showStatus)
                {
                    if (kind) fx_status_rle();
                    else { overlay(27, gOvlText[0]); overlay(26, gOvlText[1]); }
                }
#if CB_ORDBG
                if (showPanel && kind == 0) drawPanel(fps);     /* (the panel: on plain pages; they are asked for) */
#endif
                const uint32_t tFlip = now();
                fxOvlSum += tFlip - tOvl;
                pageFlip();
                pageWait();
                const uint32_t tPal = now();
                fxFlipSum += tPal - tFlip;
                if (kind != gFxDispMode)    /* (the page is in: its display mode, valid from the next line) */
                {
                    MARS_VDP_DISPMODE = MARS_224_LINES | (kind ? MARS_VDP_MODE_RLE : MARS_VDP_MODE_256);
                    gFxDispMode = kind;
                }
                fx_palette_to_cram();
                pictures++;
#if CB_ORDBG
                ordbg_frame();
#endif
                fxPalSum += now() - tPal;
            }
            fxShown = false;
            const uint16_t copyCmd = MARS_CMD_FXCOPY;
            if (fxDrawn >= 0)               /* the picture just drawn: the console reads it; the slave copies it */
            {
                fx_show(fxDrawn);
                fxCopyWords = (fx_rd2(2) & 8) ? *(volatile uint16_t*)FX_CART(ORFX_PIC_LT + 2 * ORFX_LT_WORDS) : ORFX_RLE_MAX;
                /* V27: the stone arches. Their run-length pictures are as long as plain ones and now and then longer
                   than the room (35,840 words): such a picture is not shown - on the console (kit 14, V26) FPS 3-16
                   for seconds, the "freeze". A run-length picture over 33,000 words (or one that did not fit): plain
                   pictures for the next 45 frames (they always fit), then one run-length picture to see; still long:
                   45 frames more each time, 180 at most. */
                {
                    const uint16_t fl = *(volatile uint16_t*)FX_CART(ORFX_PIC_LT + 2 * ORFX_LT_FLAGS);
                    if (fl & ORFX_LTF_RLE)
                    {
                        if ((fl & ORFX_LTF_OVF) || fxCopyWords > 33000)
                            { fxPlainFor = fxPlainWait; if (fxPlainWait < 180) fxPlainWait += 45; }
                        else fxPlainWait = 45;
                    }
                    else fxCopyWords = ORFX_RLE_MAX;
                }
                *UNCACHED(&gFxVerify) = (fxPipe & 4) ? 1 : 0;   /* V24: pipe bit 2 only again (V17-V23: every copy,
                                               for the stray pixels - a hardware fault, fixed; a whole extra read) */
                if (!(fxPipe & 2)) MARS_SYS_COMM4 = copyCmd;
                fxShown = true;
            }
            uint32_t t4 = now();
            gFxWords = 0;
            /* a run-length picture unless the core cannot (kit 10 and before), pipe bit 0 says plain, or the debug
               panel (plain rows) is up */
            int rle = gFxRle && !(fxPipe & 1) && fxPlainFor == 0;
            if (fxPlainFor) fxPlainFor--;
#if CB_ORDBG
            if (showPanel) rle = 0;
#endif
            if (!orfx_send_frame(fxBuf | rle << 1))   /* this frame's video state in checked units, then GO */
            {
                CD_STATE(0x4B6C);           /* 4B6C: a unit wrong 32 times - the bus loses too many words */
#if CB_ORDBG
                if (g_ordbg) fx_post_state();
#endif
                fx_plain_screen();
                g_fx = false;
                CacheClear();
                continue;
            }
            if (fxShown && (fxPipe & 2)) MARS_SYS_COMM4 = copyCmd;   /* (the copy after the stream and GO) */
            if (gFxSum && ++fxSumTick >= 8)     /* every unit has gone: the core's tile RAM is the game's now */
            {
                fxSumTick = 0;
                fxSumK = fxSumPage; fxSumPage = (fxSumPage + 1) & 15;
                fxSumWant = orfx_tile_sum(fxSumK);
            }
            fxSent = true;
            fxDrawn = fxBuf; fxBuf ^= 1;
            fxSendSum += now() - t4; fxWordsSum += gFxWords;
            drawSum += now() - t1; drawN++;
            if (gFrameIndex - secFrame >= vsync)
            {
                uint32_t dn = drawN ? drawN : 1;
                secFrame += vsync;
                fps = pictures; pictures = 0;
                for (int i = 0; i < 8; i++) { gProfShow[i] = tenthsMs(cb_prof[i] / (tickN ? tickN : 1)); cb_prof[i] = 0; }
                for (int i = 0; i < 8; i++) { gProfShow2[i] = tenthsMs(cb_prof2[i] / (tickN ? tickN : 1)); cb_prof2[i] = 0; }
                tickShow = tenthsMs(tickSum / (tickN ? tickN : 1));
                drawShow = tenthsMs(drawSum / dn);
                fxSendShow = tenthsMs(fxSendSum / dn); fxWaitShow = tenthsMs(fxWaitSum / dn);
                fxCopyShow = tenthsMs(fxCopySum / dn); fxWordsShow = (int32_t)(fxWordsSum / dn);
                fxSendSum = fxWaitSum = fxCopySum = fxWordsSum = 0;
                fxPadShow = tenthsMs(fxPadSum / dn); fxTopShow = tenthsMs(fxTopSum / dn); fxOvlShow = tenthsMs(fxOvlSum / dn);
                fxFlipShow = tenthsMs(fxFlipSum / dn); fxPalShow = tenthsMs(fxPalSum / dn);
                fxPadSum = fxTopSum = fxOvlSum = fxFlipSum = fxPalSum = 0;
                fxTextDue = true;
                tickSum = drawSum = tickN = drawN = 0;
#if CB_ORDBG
                if (g_ordbg)                /* PR = send, BG = wait for the core, TL = wait for the copy (0.1 ms),
                                               RD = words a frame, FLAGS bit 2 = the FPGA draws */
                {
                    ordbg_val(ORDBG_V_FPS, (uint16_t)fps);
                    ordbg_val(ORDBG_V_LOGIC, (uint16_t)tickShow);
                    ordbg_val(ORDBG_V_DRAW, (uint16_t)drawShow);
                    ordbg_val(ORDBG_V_PR, (uint16_t)fxSendShow);
                    ordbg_val(ORDBG_V_PR + 1, (uint16_t)fxWaitShow);
                    ordbg_val(ORDBG_V_PR + 2, (uint16_t)fxCopyShow);
                    ordbg_val(ORDBG_V_PR + 3, (uint16_t)fxWordsShow);
                    ordbg_val(ORDBG_V_PR + 4, FX_STATUS(11));         /* the core: words read twice */
                    ordbg_val(ORDBG_V_PR + 5, FX_STATUS(12));         /* units wrong (words lost: sent again) */
                    ordbg_val(ORDBG_V_PR + 6, FX_STATUS(4));          /* its last frame's time, 20 us units */
                    ordbg_val(ORDBG_V_WAIT, (uint16_t)orfx_n_retry);  /* units sent again (in all) */
                    {   /* low byte: frames not drawn (in all); high byte: picture copies the slave read wrong */
                        uint32_t e = *UNCACHED(&gFxPicErr); if (e > 255) e = 255;
                        ordbg_val(ORDBG_V_BANDS, (uint16_t)((orfx_n_skipped & 0xFF) | e << 8));
                    }
                    ordbg_val(ORDBG_V_FLAGS, (uint16_t)(4 | (CB_EDCD ? 0x100 : 0) | fxPipe << 4 | gFxDispMode << 7));
                    ordbg_val(ORDBG_V_COLOURS, (uint16_t)fxCopyWords);   /* the picture's words (35,840 plain) */
                    {   /* V17, a second's worth, in DRAW: low byte the copies whose frame buffer read back differed (writes into
                           the 32X went wrong), high byte the copies read again for a wrong sum (reads of the cart went wrong) */
                        static uint32_t fbLast = 0, peLast = 0;
                        const uint32_t fb = *UNCACHED(&gFxFbErr), pe = *UNCACHED(&gFxPicErr);
                        uint32_t f1 = fb - fbLast, p1 = pe - peLast; if (f1 > 255) f1 = 255; if (p1 > 255) p1 = 255;
                        ordbg_val(ORDBG_V_DRAW, (uint16_t)(f1 | p1 << 8));   /* (DRAW: the SH2s' drawing, unused here) */
                        fbLast = fb; peLast = pe;
                    }
                    ordbg_val(ORDBG_V_PAD, pad);
                    {   /* low byte: the game's state; high byte: reads of the core that had to be made again (both SH2s) */
                        uint32_t r = gFxReread + *UNCACHED(&gFxSlaveReread); if (r > 255) r = 255;
                        ordbg_val(ORDBG_V_STATE, (uint16_t)(((uint32_t)cannonball::state & 0xFF) | r << 8));
                    }
                }
#endif
            }
            continue;
        }
#endif
        uint32_t t1 = now();
        Cd32xRender::begin_frame();
        uint32_t t2 = now();
        prepSum += t2 - t1;
        gBandsDrawn[0] = gBandsDrawn[1] = 0;
        if (useSlave)
        {
            *UNCACHED(&gClaim[0]) = -1;
            *UNCACHED(&gClaim[1]) = BANDS;
            *UNCACHED(&gCol[1].next) = 253;         /* the slave starts its slots again */
            Cd32xRender::colours_begin(&gCol[0], 1, 1, UNCACHED(&gCol[1].next));
            MARS_SYS_COMM4 = MARS_CMD_DRAW;         /* slave: bands from the bottom */
            master_bands();                         /* master: bands from the top */
            uint32_t tw = now();
            int32_t n;
            for (n = 0; n < 4000000 && MARS_SYS_COMM4 != 0; n++)
                for (volatile int k = 0; k < 8; k++) {}
            if (MARS_SYS_COMM4 != 0)                /* no answer: draw alone from now on */
            {
                useSlave = false; slaveFailed = true;
                CacheClear();
            }
            waitSum += now() - tw;
            masterBands += gBandsDrawn[0];
        }
        else
        {
            gCol[1].step = 0;                       /* no slave slots in this picture */
            *UNCACHED(&gCol[1].step) = 0;
            Cd32xRender::colours_begin(&gCol[0], 1, 1, &gNoOther);
            for (int b = 0; b < BANDS; b++) draw_one(0, b, true);
            masterBands += BANDS;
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
            bandsShow = (int32_t)((masterBands + dn / 2) / dn);
            masterBands = 0;
            prepSum = waitSum = 0;
            tickSum = drawSum = tickN = drawN = 0;
#if CB_ORDBG
            if (g_ordbg)                    /* once a second: the timings into the core's values (USB reads them) */
            {
                ordbg_val(ORDBG_V_FPS, (uint16_t)fps);
                ordbg_val(ORDBG_V_LOGIC, (uint16_t)tickShow);
                ordbg_val(ORDBG_V_DRAW, (uint16_t)drawShow);
                for (int i = 0; i < 7; i++) ordbg_val(ORDBG_V_PR + i, (uint16_t)stageShow[i]);
                ordbg_val(ORDBG_V_WAIT, (uint16_t)waitShow);
                ordbg_val(ORDBG_V_BANDS, (uint16_t)bandsShow);
                ordbg_val(ORDBG_V_FLAGS, (uint16_t)((useSlave ? 1 : 0) | (slaveFailed ? 2 : 0) | (CB_EDCD ? 0x100 : 0)));
                ordbg_val(ORDBG_V_PAD, pad);
                ordbg_val(ORDBG_V_STATE, (uint16_t)cannonball::state);
            }
#endif
        }
        if (showStatus)
        {
            const Cd32xColours* sl = UNCACHED(&gCol[1]);
            int cols = (gCol[0].next - 1) + (sl->step ? 253 - sl->next : 0);
            char b[41], *p = putStr(b, "FPS"); p = putDec(p, fps, 3);
            p = putStr(p, " LOGIC"); p = putMs(p, tickShow);
            p = putStr(p, " DRAW"); p = putMs(p, drawShow);
            p = putStr(p, " COL"); p = putDec(p, cols, 4);
            *p = 0;
            overlay(27, b);
            /* master's share, ms per picture: PR prepare, BG sky lines, TL tiles, RD road,
               SP sprites, TX text, CP copy to the frame buffer, W wait for the slave,
               then the bands the master drew (of 14) */
            static const char* const names[7] = { "PR", "BG", "TL", "RD", "SP", "TX", "CP" };
            p = b;
            for (int i = 0; i < 7; i++) { p = putStr(p, names[i]); p = putDec(p, (stageShow[i] + 5) / 10, 2); }
            p = putStr(p, " W"); p = putDec(p, (waitShow + 5) / 10, 2);
            p = putStr(p, " B"); p = putDec(p, bandsShow, 2);
            p = putStr(p, useSlave ? " 2" : (slaveFailed ? " S!" : " 1"));
            *p = 0;
            overlay(26, b);
        }
#if CB_ORDBG
        if (showPanel) drawPanel(fps);
#endif

        pageFlip();                     /* swaps at the next vertical blank */
        pageWait();                     /* ...which has begun now */
        palette_to_cram();              /* still in the blank: the new frame's colours */
        pictures++;
#if CB_ORDBG
        ordbg_frame();                  /* the core times the pictures and watches for a stall */
#endif
    }
    return 0;
}
