/***************************************************************************
    OutRun 32X - the link cable, tried on the PC: two copies of the game (two
    processes) joined by a socket in place of the cable, the arcade's own demo
    driver (OAttractAI) at both wheels.

        port/build_host.sh  &&  ./cb_link OUTRUN.PAK ticks [picture folder] [every n] [from] [stage] [lose %]

    Player 2's car is given CB_P2SPEED percent of its way (falls back, or gains over 100).
***************************************************************************/
#define main cb_host_main
#include "host_main.cpp"
#undef main
#include <unistd.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include "link.hpp"
#include "engine/oattractai.hpp"
#include "engine/oferrari.hpp"

bool cb_force_ai = true;
static int gSock, gLose;
bool link_xfer(const uint16_t* tx, uint16_t* rx)    /* one tick, both ways, in step; a lost one now and then */
{
    static uint16_t last[LINK_WORDS]; static bool have = false;
    uint16_t b[LINK_WORDS];
    if (write(gSock, tx, sizeof b) != sizeof b) return false;
    if (read(gSock, b, sizeof b) != sizeof b) return false;
    if (rand() % 100 >= gLose) { memcpy(last, b, sizeof b); have = true; }
    if (have) memcpy(rx, last, sizeof last);
    return have;
}

int main(int argc, char** argv)
{
    if (argc < 3) return 1;
    int s[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, s);
    const int who = fork() ? 1 : 2;
    gSock = s[who - 1]; close(s[2 - who]);
    FILE* f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* pack = (uint8_t*)malloc(len); if (fread(pack, 1, len, f) != (size_t)len) return 1; fclose(f);
    swap32(pack, PACK_TILES); swap32(pack, PACK_SPRITES);
    { const uint8_t* h = pack + 12 + PACK_ROADRUNS * 8;
      uint32_t off = (h[0] << 24) | (h[1] << 16) | (h[2] << 8) | h[3], l = (h[4] << 24) | (h[5] << 16) | (h[6] << 8) | h[7];
      for (uint32_t i = 0; i < l; i += 2) { uint8_t t = pack[off + i]; pack[off + i] = pack[off + i + 1]; pack[off + i + 1] = t; } }
    if (!cb_init(pack)) return 1;
    const int ticks = atoi(argv[2]);
    char dir[256] = ""; if (argc > 3 && argv[3][0]) snprintf(dir, sizeof dir, "%s/p%d", argv[3], who);
    const int every = argc > 4 ? atoi(argv[4]) : 60, from = argc > 5 ? atoi(argv[5]) : 0, stage = argc > 6 ? atoi(argv[6]) : 0;
    gLose = argc > 7 ? atoi(argv[7]) : 0;
    srand(who);
    const int pct = who == 2 && getenv("CB_P2SPEED") ? atoi(getenv("CB_P2SPEED")) : 100;
    link2p.set_role(who); link2p.open_lobby();
    int lr = -1, ls = -1;
    for (int i = 0; i < ticks; i++)
    {
        link2p.service();
        if (who == 1 && i > 20 && link2p.lobby) link2p.press_go((uint8_t)stage, 0);
        uint8_t lv; uint16_t set;
        if (link2p.take_start(&lv, &set))
        {
            printf("P%d tick %d: start, level %d\n", who, i, lv);
            outrun.start_level = lv; ostats.credits = 1; outrun.game_state = GS_INIT_GAME;
        }
        cb_tick(outrun.game_state == GS_INGAME ? 0x0010 : 0);
        if (pct != 100 && outrun.game_state == GS_INGAME && oroad.road_pos > 0x300000)
            oroad.road_pos -= (oinitengine.car_increment >> 16) * 303 / 100 * (100 - pct);
        const bool crash = getenv("CB_CRASHPICS") && ((osprites.jump_table[OSprites::SPRITE_CRASH].control & OSprites::ENABLE) || link2p.peer_crash());   /* only the crashes, either car's */
        const bool pic = dir[0] && i >= from && i % every == 0 && (crash || !getenv("CB_CRASHPICS"));
        if (pic) render_and_check(i, dir);
        if (outrun.game_state != ls || link2p.result != lr || i % 150 == 0)
            printf("P%d tick %5d state %2d stage %d look %02x split %2d pos %4u speed %3u time %02x  gap %6.1f result %d  rx %u bad %u\n", who, i, outrun.game_state,
                   ostats.cur_stage, oroad.stage_lookup_off, oinitengine.rd_split_state, (unsigned)(oroad.road_pos >> 16), (unsigned)(oinitengine.car_increment >> 16),
                   (unsigned)ostats.time_counter & 0xFF, link2p.gap / 256.0, link2p.result, link2p.n_rx, link2p.n_bad);
        ls = outrun.game_state; lr = link2p.result;
        if (link2p.race_over()) { printf("P%d tick %d: the race is over, the waiting screen\n", who, i); link2p.open_lobby(); }
        fflush(stdout);
    }
    if (who == 1) wait(0);
    return 0;
}
