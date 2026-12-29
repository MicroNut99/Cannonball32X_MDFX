/***************************************************************************
    OutRun 32X - two players over the link cable.

    Each console runs its own game. Every tick the two exchange 16 bytes over the
    cable (controller port 2): where the car is, how it is drawn, how the race stands.
    The other player's Ferrari is drawn in this console's world from them.

    Transport: link_xfer() - the 32X's in port/32x/main_32x.cpp (command 106, the
    68000 side in tools/merge_nocd.py), the PC test's in port/link_test.cpp.
***************************************************************************/
#pragma once
#include "stdint.hpp"

enum { LINK_OFF = 0, LINK_P1 = 1, LINK_P2 = 2 };
enum { LINK_WORDS = 8 };

// the platform's: tx = this console's newest words; rx = the last the other sent (true: rx is filled)
bool link_xfer(const uint16_t* tx, uint16_t* rx);

class Link
{
public:
    enum { PH_IDLE, PH_LOBBY, PH_GO, PH_START, PH_READY, PH_RACE, PH_FINISHED, PH_OUT };
    enum { RES_NONE, RES_WIN, RES_LOSE, RES_DRAW };

    int  role;              // LINK_OFF, LINK_P1, LINK_P2
    bool lobby;             // the waiting screen is up
    bool race;              // the race now running is a linked one
    int  result;            // RES_*

    void set_role(int r);
    void service();         // once a game tick (and once a frame in the waiting screen / the options window)
    bool peer() const { return role && quiet < 45; }          // heard in the last 1.5 s
    int  peer_phase() const { return peer() ? rxphase : -1; }

    bool peer_crash() const { return race && rseen && (rx[5] & 0x8000); }

    void open_lobby();
    void press_go(uint8_t level, uint16_t settings);          // player 1: start (again until player 2 has started)
    bool take_start(uint8_t* level, uint16_t* settings);      // true once, when the race is to begin on this console
    void leave_race() { race = false; }                       // (the options window started something else)

    // the engine's hooks (cannonball/src/main/engine/outrun.cpp)
    void grid();            // GS_INIT_GAME: the two cars side by side
    bool hold_start();      // GS_START3: wait for the other console before the green light
    void tick_race();       // GS_START1 ... GS_BONUS: the other car, the distance, the result
    bool race_over();       // a linked race has run to the attract mode: the waiting screen again

    uint32_t n_rx, n_bad;   // packets taken / thrown away (the waiting screen shows them)
    int32_t  gap;           // this car's lead, 1/256 road units

private:
    int      quiet, rxphase, phase;
    uint8_t  seq, rxseq, raceid;
    bool     go, start_due, rxnew;
    uint8_t  go_level;
    uint16_t go_settings;
    uint16_t rx[LINK_WORDS];
    int      held;
    uint16_t ticks, endticks, rivalticks;
    int      ended, rended; // 0 racing, 1 finished, 2 out of time
    int32_t  myprog, rprog, endprog;
    bool     rseen, gridded;
    uint8_t  hair;
    int      colour;
    char     last[16];
    uint16_t lastpal;
    int      textage;

    void build(uint16_t* tx);
    void parse(const uint16_t* w);
    void draw_rival();
    void draw_text();
    void judge();
};

extern Link link2p;
