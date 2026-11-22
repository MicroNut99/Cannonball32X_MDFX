/* pwm_sound.cpp - V18: the arcade's own sound effects through the 32X PWM (CB_PWM=1).
 *
 * What was missing (the owner, 20 Nov 2026: "Add all missing"): the engine note, the traffic passing, the tyres'
 * squeal, the crowd, the waves, the safety zone - everything the arcade's Z80 plays on its SegaPCM chip and the
 * Sega CD's PCM chip cannot (looped, pitched, stopped). So the arcade's sound program runs here, as Cannonball runs
 * it: Cannonball's OSound (engine/audio/osound.cpp, the Z80's code ported to C++, unchanged), fed the game's
 * commands and the engine data, ticked 125 times a second; a SegaPCM mixer (hwaudio/segapcm.cpp's update, in
 * integer) plays its 16 channels from the PCM ROM in the cart (the pack's PACK_PCM section).
 *
 * Where: the SLAVE SH2, in the DMA 1 interrupt (crt0.s: vector 66 -> sec_irq level 4 -> sec_dma1_handler), as
 * OpenLara CD32X's SFX-2 (sfx.inc, console-proven 21 Oct 2026): DMA 1 feeds the PWM (mono) from one of two blocks,
 * paced by the PWM's DREQ; when a block ends the other starts and the ended one is made again. One block = 128
 * samples at 16 kHz = one OSound tick (125 Hz) exactly; each sample written twice: the PWM at 32 kHz.
 * The slave runs at interrupt level 3 once the sound starts: only the DMA (priority 4) gets in (its 32X interrupts
 * stay off). Parked for the cart copies (sdram_spin masks everything): the PWM holds its last value - silence.
 *
 * Not here: the FM chip (YM2151). Its effects (the start signals, the checkpoint ding, the beeps, the coin) stay
 * on the Sega CD's PCM chip (CB_SFX's pack), and the music is the CD's. The music commands never reach OSound (its
 * PCM drums would play under the CD). OSound's FM writes go to a stub.
 *
 * The master never touches the slave's state: commands go through a ring of 32 bytes, the engine data through 8
 * bytes, both cache-through. Based on Cannonball (Chris White, see cannonball/docs/license.txt).
 */
#include <stdint.h>
#include <string.h>
#ifdef __32X__
#include "32x.h"
#endif
#include "roms.hpp"
#include "hwaudio/ym2151.hpp"
#include "engine/audio/osound.hpp"
#include "pwm_sound.hpp"

/* #define PWM_DEBUG_COMM6 1   (ares: COMM6 = active channels, mute, the queue, engine pitch) */
#ifdef __32X__
#define SH(v)          (*(volatile __typeof__(v) *)((uint32_t)&(v) | 0x20000000))   /* the other SH2's data */
#define FAST           __attribute__((section(".data.fast"), noinline))             /* runs from SDRAM */
#else                                       /* the PC (port/host_main.cpp, CB_SOUND_WAV): the same mixer, one CPU */
#define SH(v)          (v)
#define FAST
#endif

/* ---------------------------------------------------------------- the FM chip: not here (see above) */
int  YM2151::read_status()          { return 0x01; }    /* timer A over, not busy: OSound writes what it wants */
void YM2151::write_reg(int, int)    {}

/* ---------------------------------------------------------------- shared (cache-through on both sides) */
enum { QLEN = 32 };
static uint8_t  gQ[QLEN];
static int32_t  gQHead;                     /* the master's */
static int32_t  gQTail;                     /* the slave's */
static uint8_t  gEngine[8];                 /* OSoundInt's engine_data[1..7], as the arcade's H-interrupt sends it */
static int32_t  gMute;                      /* the master: 1 = silence (the options window) */
static const uint8_t* gRom;                 /* the PCM ROM in the cart (cached address: it never changes) */
static uint32_t gRomLen;
int32_t pwm_peak;                           /* the slave: the loudest mixed sample of the last second (ordbg) */
int32_t pwm_blocks;                         /* the slave: blocks made */

/* ---------------------------------------------------------------- the slave's own */
enum { RATE = 16000, N = 128, MUL = 2 };    /* 16 kHz, a tick's worth a block, the PWM at 32 kHz */
static OSound   snd;
static uint8_t  pcmRam[0x100];              /* SegaPCM's registers, OSound writes them */
static uint8_t  low[16];                    /* each channel's address fraction */
static uint16_t gBuf[2][N * MUL] __attribute__((aligned(16)));
static int32_t  gPlaying, gRun, gCenter, gMax, gPeak;
static uint32_t gBank;                      /* SegaPCM::BANK_512: shift 12, mask 0x70 & the ROM's size */

static int32_t acc[N];                      /* (not on the slave's 2 KB stack) */
FAST static void mixCore()
{
    for (int i = 0; i < N; i++) acc[i] = 0;
    if (!SH(gMute))
    {
        for (int ch = 0; ch < 16; ch++)
        {
            uint8_t* r = pcmRam + 8 * ch;
            if (r[0x86] & 1) continue;                          /* not active */
            const uint8_t* rom = gRom + ((r[0x86] & gBank) << 12);
            uint32_t addr = (uint32_t)r[0x85] << 16 | (uint32_t)r[0x84] << 8 | low[ch];
            const uint32_t loop = (uint32_t)r[0x05] << 16 | (uint32_t)r[0x04] << 8;
            const uint32_t end = (uint8_t)(r[0x06] + 1);
            const int32_t vol = r[2] + r[3];                    /* mono: left + right */
            const uint32_t inc = (uint32_t)r[7] * (32000 / RATE);
            const uint32_t mask = gRomLen - 1;
            for (int i = 0; i < N; i++)
            {
                if ((addr >> 16) == end)
                {
                    if (!(r[0x86] & 2)) addr = loop;
                    else { r[0x86] |= 1; break; }
                }
                acc[i] += ((int32_t)rom[(addr >> 8) & mask] - 0x80) * vol;
                addr = (addr + inc) & 0xFFFFFF;
            }
            r[0x84] = (uint8_t)(addr >> 8);
            r[0x85] = (uint8_t)(addr >> 16);
            low[ch] = (r[0x86] & 1) ? 0 : (uint8_t)addr;
        }
    }
}
#ifdef __32X__
FAST static void mix(uint16_t* out)
{
    mixCore();
    const int32_t c = gCenter, m = gMax;
    for (int i = 0; i < N; i++)
    {
        int32_t v = acc[i] >> 7;                                /* one channel at full volume: +-508 (clipped at the PWM's +-357) */
        if (v > gPeak) gPeak = v; else if (-v > gPeak) gPeak = -v;
        if (v > m) v = m; else if (v < -m) v = -m;
        const uint16_t w = (uint16_t)(c + v);
        *out++ = w; *out++ = w;
    }
}
#endif

FAST static void tick()                     /* one OSound tick: OSoundInt::play_queued_sound, then osound.tick() */
{
    const int32_t t = gQTail;
    if (t != SH(gQHead)) { snd.command_input = SH(gQ[t]); SH(gQTail) = gQTail = (t + 1) & (QLEN - 1); }
    else snd.command_input = sound::RESET;
    for (int i = 1; i < 8; i++) snd.engine_data[i] = SH(gEngine[i]);
    snd.tick();
}

#ifdef __32X__
static void dma(int b)
{
    SH2_DMA_CHCR1 = 0;
    SH2_DMA_SAR1 = (uint32_t)gBuf[b] | 0x20000000;
    SH2_DMA_DAR1 = (uint32_t)&MARS_PWM_MONO;
    SH2_DMA_TCR1 = N * MUL;
    SH2_DMA_CHCR1 = 0x14e5;                 /* dest fixed, source +, words, DREQ (edge), interrupt at the end */
}

extern "C" void pwm_sound_irq()             /* slave, DMA 1 ended: the other block plays, this one is made again */
{
    if (!gRun) return;
    const int ended = gPlaying;
    gPlaying ^= 1;
    dma(gPlaying);
    tick();
    mix((uint16_t*)((uint32_t)gBuf[ended] | 0x20000000));
    if ((++pwm_blocks & 127) == 0) { SH(pwm_peak) = gPeak; gPeak = 0; }
#ifdef PWM_DEBUG_COMM6
    { int na = 0; for (int ch = 0; ch < 16; ch++) if (!(pcmRam[8 * ch + 0x86] & 1)) na++;
      static int namax = 0; if (na > namax) namax = na;
      if ((pwm_blocks & 127) == 0) { MARS_SYS_COMM6 = (uint16_t)(namax | SH(gMute) << 4 | (SH(gQHead) & 7) << 5 | snd.engine_data[1] << 8); namax = 0; } }
#endif
}

void pwm_sound_slave_start()                /* slave: MARS_CMD_SND_START */
{
    gRun = 0;
    SH2_DMA_CHCR1 = 0;
    CacheClear();                           /* the master's engine and ROM pointers, not old lines */
    gRom = SH(gRom); gRomLen = SH(gRomLen);
    {   /* SegaPCM's bank mask (BANK_512): 0x70 & (the ROM's size rounded up to a power of two - 1) >> 12 */
        uint32_t m = 1; while (m < gRomLen) m <<= 1;
        gBank = 0x70 & ((m - 1) >> 12);
        gRomLen = m;
    }
    memset(pcmRam, 0xFF, sizeof pcmRam);
    memset(low, 0, sizeof low);
    static uint32_t ymStub[16];             /* (the FM chip: the stub's calls touch nothing) */
    snd.init((YM2151*)ymStub, pcmRam);
    gQTail = SH(gQTail);

    const int32_t clock = (MARS_VDP_DISPMODE & MARS_NTSC_FORMAT) ? 23011361 : 22801467;
    const int32_t cycle = (((clock << 1) / (RATE * MUL) + 1) >> 1) + 1;
    gCenter = cycle >> 1;
    gMax = gCenter - 2;

    SH2_DMA_DRCR1 = 0;
    SH2_DMA_DMAOR = 1;
    SH2_DMA_VCR1 = 66;                                          /* crt0.s: the DMA's slot -> sec_irq level 4 */
    SH2_INT_IPRA = (SH2_INT_IPRA & 0xF0FF) | 0x0400;            /* the DMA at priority 4 */
    MARS_PWM_CYCLE = (uint16_t)cycle;
    MARS_PWM_CTRL = 0x0185;                                     /* L/R on, DREQ every PWM cycle (OpenLara, Vic's) */
    for (int v = 1; v != gCenter; v++)                          /* slowly to the middle: no click on a real 32X */
        for (int i = 0; i < 16; i++)
        {
            int k = 0;
            while ((MARS_PWM_MONO & 0x8000) && ++k < 20000) {}  /* V22: the FIFO full for ever = no PWM: no sound */
            if (k >= 20000) { MARS_PWM_CTRL = 0; return; }
            MARS_PWM_MONO = (uint16_t)v;
        }

    for (int i = 0; i < N * MUL; i++) gBuf[0][i] = gBuf[1][i] = (uint16_t)gCenter;
    __asm__ volatile ("" ::: "memory");
    {   /* interrupt level 3: only the DMA (4) gets in */
        uint32_t sr;
        __asm__ volatile ("stc sr,%0" : "=r"(sr));
        sr = (sr & ~0xF0u) | 0x30u;
        __asm__ volatile ("ldc %0,sr" : : "r"(sr));
    }
    gPlaying = 0;
    gRun = 1;
    dma(0);
}

#else
static void soundInit()
{
    memset(pcmRam, 0xFF, sizeof pcmRam);
    memset(low, 0, sizeof low);
    static uint32_t ymStub[16];
    snd.init((YM2151*)ymStub, pcmRam);
    uint32_t m = 1; while (m < gRomLen) m <<= 1;
    gBank = 0x70 & ((m - 1) >> 12);
    gRomLen = m;
}
int pwm_host_block(int16_t* out)           /* the PC: one tick and its 128 samples at 16 kHz (16-bit, mono) */
{
    static bool started = false;
    if (!started) { soundInit(); started = true; }
    tick();
    mixCore();
    int peak = 0;
    for (int i = 0; i < N; i++)
    {
        int32_t v = acc[i] >> 7;            /* as the 32X */
        if (v > 357) v = 357; else if (v < -357) v = -357;
        if (v > peak) peak = v; else if (-v > peak) peak = -v;
        out[i] = (int16_t)(v * 90);
    }
    return peak;
}
#endif

/* ---------------------------------------------------------------- the master */
void pwm_sound_setup(const uint8_t* rom, uint32_t len)
{
    SH(gRom) = rom; SH(gRomLen) = len;
    SH(gQHead) = SH(gQTail) = 0;
    gQHead = 0;
    for (int i = 0; i < 8; i++) SH(gEngine[i]) = 0;
    SH(gMute) = 0;
}

void pwm_sound_command(uint8_t cmd)
{
    const int32_t next = (gQHead + 1) & (QLEN - 1);
    if (next == SH(gQTail)) return;         /* full: dropped */
    SH(gQ[gQHead]) = cmd;
    SH(gQHead) = gQHead = next;
}

void pwm_sound_engine(const uint8_t* data)
{
    for (int i = 1; i < 8; i++) SH(gEngine[i]) = data[i];
}

void pwm_sound_mute(bool on) { SH(gMute) = on ? 1 : 0; }
