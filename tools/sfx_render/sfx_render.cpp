/* sfx_render.cpp - OutRun's sound effects, rendered on the PC by Cannonball's own sound code (M4b).
 *
 *   tools/sfx_render/build.sh && build/sfx_render OUTRUN.PAK <out dir>
 *
 * Runs Cannonball's translation of the arcade's Z80 sound program (engine/audio/osound.cpp) with its YM2151 and
 * Sega PCM chips (hwaudio/) on the sound program and samples in OUTRUN.PAK (made from your ROMs), one command at a
 * time from a silent start, and writes each as <out>/cmd_XX.wav (44,100 Hz, 16-bit stereo) until it falls silent
 * (or a limit, for the looped ones). tools/or_sfx.py then makes the Sega CD's PCM pack from them. These are the
 * arcade's own effects: nothing is taken from a recording. The WAVs are game data: never commit them.
 * Cannonball: Copyright Chris White (cannonball/docs/license.txt).
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "engine/audio/osound.hpp"
#include "hwaudio/segapcm.hpp"
#include "hwaudio/ym2151.hpp"
#include "roms.hpp"

RomLoader::RomLoader()  { rom = 0; length = 0; loaded = false; load = &RomLoader::load_rom; }
RomLoader::~RomLoader() {}
void RomLoader::init(uint32_t len) { length = len; }
int  RomLoader::load_rom(const char*, const int, const int, const int, const uint8_t, const bool) { return 1; }
int  RomLoader::load_crc32(const char*, const int, const int, const int, const uint8_t, const bool) { return 1; }
int  RomLoader::load_binary(const char*) { return 1; }
void RomLoader::unload(void) {}
Roms roms;
Roms::Roms()  { rom0p = &rom0; rom1p = &rom1; jap_rom_status = -1; }
Roms::~Roms() {}
OSound osound;

static const int RATE = 44100, TICKS = 125;                 /* the Z80 program runs 125 times a second */

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static bool section(std::vector<uint8_t>& pack, int i, RomLoader* r)
{
    uint32_t off = be32(&pack[12 + i * 8]), len = be32(&pack[16 + i * 8]);
    if (!off || !len || off + len > pack.size()) return false;
    r->rom = &pack[off]; r->length = len; r->loaded = true; return true;
}
static void wav(const char* path, const std::vector<int16_t>& s)
{
    FILE* f = fopen(path, "wb");
    uint32_t n = (uint32_t)s.size() * 2, v;
    fwrite("RIFF", 1, 4, f); v = 36 + n; fwrite(&v, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    v = 16; fwrite(&v, 4, 1, f); uint16_t h[2] = { 1, 2 }; fwrite(h, 2, 2, f);
    v = RATE; fwrite(&v, 4, 1, f); v = RATE * 4; fwrite(&v, 4, 1, f); h[0] = 4; h[1] = 16; fwrite(h, 2, 2, f);
    fwrite("data", 1, 4, f); fwrite(&n, 4, 1, f); fwrite(s.data(), 2, s.size(), f); fclose(f);
}

int main(int argc, char** argv)
{
    if (argc != 3) { fprintf(stderr, "usage: sfx_render OUTRUN.PAK <out dir>\n"); return 1; }
    FILE* f = fopen(argv[1], "rb"); if (!f) { perror(argv[1]); return 1; }
    std::vector<uint8_t> pack; int c; while ((c = fgetc(f)) != EOF) pack.push_back((uint8_t)c); fclose(f);
    if (pack.size() < 16 || memcmp(&pack[0], "OUTR", 4)) { fprintf(stderr, "not OUTRUN.PAK\n"); return 1; }
    if (!section(pack, 5, &roms.z80) || !section(pack, 6, &roms.pcm)) { fprintf(stderr, "no sound sections\n"); return 1; }

    /* the effects (engine/audio/commands.hpp); the looped ones get a fixed length */
    struct { uint8_t cmd; int max_s; } list[] = {
        {0x84, 4}, {0x86, 4}, {0x8F, 4}, {0x90, 4}, {0x92, 4}, {0x94, 4}, {0x95, 4}, {0x99, 4}, {0x9B, 4},
        {0x9D, 4}, {0x9E, 4}, {0x9F, 4}, {0x96, 4},
        {0x8A, 2}, {0x8D, 3}, {0x9C, 3}, {0xA0, 3}, {0xA4, 3}, {0x98, 3},
    };
    for (auto& e : list)
    {
        uint8_t pcm_ram[0x100]; memset(pcm_ram, 0, sizeof pcm_ram);
        SegaPCM pcm(4000000, &roms.pcm, pcm_ram, SegaPCM::BANK_512);
        YM2151 ym(0.5f, 4000000);
        pcm.init(RATE, TICKS); ym.init(RATE, TICKS);
        osound.init(&ym, pcm_ram);
        for (int i = 0; i < 8; i++) osound.engine_data[i] = 0;
        std::vector<int16_t> out;
        int quiet = 0, started = 0;
        for (int t = 0; t < e.max_s * TICKS; t++)
        {
            osound.command_input = (t == 2) ? e.cmd : sound::RESET;     /* two quiet ticks first, then the command */
            osound.tick();
            pcm.stream_update(); ym.stream_update();
            int16_t* a = pcm.get_buffer(); int16_t* b = ym.get_buffer();
            int peak = 0;
            for (uint32_t i = 0; i < pcm.buffer_size; i++)
            {
                int m = a[i] + b[i]; if (m > 32767) m = 32767; if (m < -32768) m = -32768;
                out.push_back((int16_t)m); if (abs(m) > peak) peak = abs(m);
            }
            if (peak > 64) { started = 1; quiet = 0; } else if (started && ++quiet > TICKS / 4) break;   /* 0.25 s of silence */
        }
        char p[512]; snprintf(p, sizeof p, "%s/cmd_%02X.wav", argv[2], e.cmd);
        wav(p, out);
        printf("    %02X  %.2f s%s\n", e.cmd, out.size() / 2.0 / RATE, started ? "" : "  (silent)");
    }
    return 0;
}
