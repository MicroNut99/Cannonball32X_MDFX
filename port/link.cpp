/***************************************************************************
    OutRun 32X - two players over the link cable (link.hpp).

    A packet, 8 words:
      0  1010 pppp iiss ssss   p the phase, i the race's number, s a count
      1  the car's place in the race, 1/256 road units (24 bits), the high 16
      2  its low 8 | the speed / 2
      3  the car's sprite (address / 2)      FINISHED / OUT: the race's ticks
      4  across the road, from the middle of the road half it is on
      5  0-5 the stage (engine's lookup), 6 the fork is chosen, 7 on the right half, 8 mirrored, 9 passengers,
         10-11 the palette: wheels and brake light, or with 15: 1 = the flipped car's, 12-14 the car's colour, 15 crashing
      6  height over the road (8) | the passengers' row (4) | -
      7  sum
    GO (player 1's start): 1 the stage to start at, 2 the settings that must be the same (bits 0-11: main_32x.cpp's;
    12-14 player 1's colour).
***************************************************************************/
#include <string.h>
#include "link.hpp"
#include "main.hpp"
#include "roms.hpp"
#include "frontend/config.hpp"
#include "engine/outrun.hpp"
#include "engine/oferrari.hpp"
#include "engine/oinitengine.hpp"
#include "engine/oroad.hpp"
#include "engine/osprites.hpp"
#include "engine/ostats.hpp"
#include "engine/ohud.hpp"
#include "engine/oaddresses.hpp"
#include "globals.hpp"

Link link2p;

/* the stretch of a stage: 0x79D units, then the fork's (the next stage begins when it passes 0x180) */
static const int32_t STAGE_LEN = 0x79D, FORK_LEN = 0x181;

static const int FAR_PAL = 276;            /* engine/data/sprite_pals.hpp */

static uint16_t sum(const uint16_t* w)
{
    uint16_t s = 0x4F52;
    for (int i = 0; i < LINK_WORDS - 1; i++) { s = (uint16_t)(s << 1 | s >> 15); s += w[i]; }
    return s;
}
static bool forked() { const int s = oinitengine.rd_split_state; return s > 0 && s < 0x10; }
static bool chosen() { const int s = oinitengine.rd_split_state; return s >= 4 && s < 0x10 && (s > 4 || (oroad.road_width >> 16) > 0x168); }
static int32_t progress()
{
    return (int32_t)((ostats.cur_stage * (STAGE_LEN + FORK_LEN) + (forked() ? STAGE_LEN : 0)) << 8) + (int32_t)(oroad.road_pos >> 8);
}
/* the flipped car's palette (ocrash.cpp, crash_flip): the red one's is in the ROM's frame table, the others' +4 */
static uint16_t flip_palette(int c) { return c == 0 ? roms.rom0p->read8(outrun.adr.sprite_crash_flip + 4) : OFerrari::palette_of(c) + 4; }
static int kind(uint16_t pal) { const int k = pal - oferrari.ferrari_pal; return k >= 0 && k <= 3 ? k : 1; }
static bool racing() { const int g = outrun.game_state; return g >= GS_START1 && g <= GS_BONUS; }

void Link::set_role(int r)
{
    if (r == role) return;
    role = r; race = lobby = go = start_due = false; quiet = 1000; rxphase = -1; n_rx = n_bad = 0; result = 0;
    phase = PH_IDLE;
}

void Link::open_lobby() { lobby = true; race = false; go = start_due = false; phase = PH_LOBBY; }

void Link::press_go(uint8_t level, uint16_t settings)
{
    if (role != LINK_P1 || go || peer_phase() != PH_LOBBY) return;
    go = true; go_level = level; go_settings = (uint16_t)((settings & 0x0FFF) | (config.engine.car_pal & 7) << 12); raceid = (raceid + 1) & 3; phase = PH_GO;
}

bool Link::take_start(uint8_t* level, uint16_t* settings)
{
    if (!start_due) return false;
    start_due = false; go = false; lobby = false; race = true; phase = PH_START;
    *level = go_level; *settings = go_settings;
    result = RES_NONE; ended = rended = 0; ticks = 0; held = 0; rseen = false; gap = 0;
    return true;
}

void Link::service()
{
    if (!role) return;
    if (quiet < 1000) quiet++;
    if (race)
    {
        const int g = outrun.game_state;
        if (!ended && g >= GS_INIT_GAMEOVER && g <= GS_REINIT) { ended = 2; endticks = ticks; endprog = myprog; }
        if (g >= GS_INIT_GAMEOVER && g <= GS_MAP)
        {
            judge();
            if (g == GS_GAMEOVER || g == GS_MAP) draw_text();
        }
        if (ended) phase = ended == 1 ? PH_FINISHED : PH_OUT;
        else if (g == GS_INGAME) phase = PH_RACE;
        else if (g < GS_INGAME) phase = held ? PH_READY : PH_START;
    }
    else if (!lobby) phase = PH_IDLE;

    uint16_t tx[LINK_WORDS], w[LINK_WORDS];
    build(tx);
    rxnew = false;
    if (link_xfer(tx, w)) parse(w);
    if (race && rseen && !rxnew && rended == 0)     /* nothing new: the other car goes on at its speed */
        rprog += ((rx[2] & 0xFF) * 2 * 303) >> 8;
}

void Link::build(uint16_t* t)
{
    memset(t, 0, LINK_WORDS * 2);
    seq = (seq + 1) & 63;
    t[0] = (uint16_t)(0xA000 | phase << 8 | raceid << 6 | seq);
    if (phase == PH_GO) { t[1] = go_level; t[2] = go_settings; }
    else if (race)
    {
        myprog = progress();
        const int32_t p = ended ? endprog : myprog;
        t[1] = (uint16_t)(p >> 8);
        t[2] = (uint16_t)((p & 0xFF) << 8 | ((oinitengine.car_increment >> 17) & 0xFF));
        const oentry* f = &osprites.jump_table[OSprites::SPRITE_FERRARI];
        const oentry* c = &osprites.jump_table[OSprites::SPRITE_CRASH];
        const bool crash = (c->control & OSprites::ENABLE) != 0;
        if (crash) f = c;
        const int32_t rw = oroad.road_width >> 16;
        const bool rhs = oinitengine.car_x_pos <= 0;
        t[3] = ended ? endticks : (uint16_t)(f->addr >> 1);
        t[4] = (uint16_t)((rhs ? -oinitengine.car_x_pos - rw : rw - oinitengine.car_x_pos) + f->x);
        int32_t up = 221 - f->y; if (up < -20) up = -20; if (up > 127) up = 127;
        t[5] = (uint16_t)((oroad.stage_lookup_off & 63) | (chosen() ? 0x40 : 0) | (rhs ? 0x80 : 0) |
                          ((f->control & OSprites::HFLIP) ? 0x100 : 0) | (crash ? 0x8000 : 0x200) |
                          kind(f->pal_src) << 10 | colour << 12);
        t[6] = (uint16_t)((up & 0xFF) << 8 | (oferrari.sprite_pass_y & 15) << 4);
    }
    t[7] = sum(t);
}

void Link::parse(const uint16_t* w)
{
    if ((w[0] & 0xF000) != 0xA000 || sum(w) != w[7]) { if (w[0] | w[7]) n_bad++; return; }
    if (quiet < 1000 && (w[0] & 63) == rxseq && rxphase >= 0) return;       /* the same as last time */
    rxseq = w[0] & 63;
    n_rx++; quiet = 0; rxnew = true;
    memcpy(rx, w, sizeof rx);
    rxphase = (w[0] >> 8) & 15;
    const int id = (w[0] >> 6) & 3;

    if (lobby)
    {
        if (role == LINK_P2 && rxphase == PH_GO)    /* player 1 started: so does this console */
        {
            go_level = (uint8_t)w[1]; go_settings = w[2]; raceid = (uint8_t)id; start_due = true;
        }
        if (role == LINK_P1 && go && id == raceid && rxphase >= PH_START) start_due = true;
        return;
    }
    if (!race || id != raceid || rxphase < PH_START) return;

    int32_t p = (int32_t)w[1] << 8 | w[2] >> 8;
    const int32_t v = (w[2] & 0xFF) * 2;
    if (rxphase == PH_FINISHED || rxphase == PH_OUT)
    {
        rended = rxphase == PH_FINISHED ? 1 : 2; rivalticks = w[3]; rprog = p; rseen = true;
        return;
    }
    p += (v * 303 * 3) >> 9;                        /* a tick and a half on the way */
    if (!rseen) { rprog = p; rseen = true; }
    else
    {
        rprog += (v * 303) >> 8;
        const int32_t e = p - rprog;
        if (e > 0x1400 || e < -0x1400) rprog = p; else rprog += e >> 2;
    }
}

void Link::grid()
{
    if (!race) return;
    colour = config.engine.car_pal;                 /* two of the same: player 2's is another one in this race */
    if (role == LINK_P2 && ((go_settings >> 12) & 7) == colour) colour = colour == 1 ? 0 : 1;
    oferrari.ferrari_pal = OFerrari::palette_of(colour);
    gridded = false;                                /* (tick_race: once the engine has put the car on its road) */
    ticks = 0; held = 0;
}

bool Link::hold_start()
{
    if (!race) return false;
    held++;
    if (!peer() || rxphase >= PH_READY || held > 90) return false;          /* 3 s at most */
    return true;
}

bool Link::race_over()
{
    if (!role || !race) return false;
    const int g = outrun.game_state;
    if (!(g <= GS_LOGO)) return false;
    race = false;
    return true;
}

// ------------------------------------------------------------------------------------------ the other car
/* How far down the road a thing d units ahead is on the screen: the engine moves its scenery by z/64 for each of its
   fine steps (ROM table 0x28000), 3.38 steps a road unit: z = 509 * 2^(-d / 13.11). (2^(-i/16)) */
static const uint16_t kExp[17] = { 32768, 31379, 30048, 28774, 27554, 26386, 25268, 24196, 23170, 22188, 21247, 20347,
                                   19484, 18658, 17867, 17109, 16384 };
static int32_t depth(int32_t d)                     /* d: 1/256 road units; -7 units and more */
{
    int32_t sh = 0, e = (d * 5000) >> 12;           /* 16 * 256 / 13.11 / 256 = 1.2204 -> 1/256 sixteenths */
    int32_t up = 0;
    while (e < 0) { e += 4096; up++; }
    sh = e >> 12; e &= 4095;
    if (sh > 9) return 0;
    const int i = e >> 8;
    const int32_t f = kExp[i] - (((kExp[i] - kExp[i + 1]) * (e & 255)) >> 8);
    return ((509 * f) >> 15 << up) >> sh;
}

void Link::draw_rival()
{
    oentry* car = &osprites.jump_table[OSprites::SPRITE_RIVAL];
    oentry* p1 = &osprites.jump_table[OSprites::SPRITE_RIVAL_P1];
    oentry* p2 = &osprites.jump_table[OSprites::SPRITE_RIVAL_P2];
    car->control = p1->control = p2->control = 0;
    if (!peer() || !rseen || rended || rxphase < PH_START || rxphase > PH_RACE) return;
    if (outrun.game_state > GS_INGAME || oferrari.state == OFerrari::FERRARI_END_SEQ) return;

    const int32_t d = -gap;
    if (d < -(8 << 8) || d > (100 << 8)) return;

    // on the same road?
    const int mine = oroad.stage_lookup_off & 63, his = rx[5] & 63;
    const int ms = mine >> 3, hs = his >> 3;
    const bool mc = chosen(), hc = (rx[5] & 0x40) != 0;
    if (ms == hs) { if (mine != his && mc && hc) return; }
    else if (hs == ms + 1) { if (mc && his - 8 != mine) return; }
    else if (ms == hs + 1) { if (hc && mine - 8 != his) return; }
    else return;

    int32_t z = depth(d);
    if (z < 6) return;
    const int32_t zr = z > 0x1FF ? 0x1FF : z;       /* the engine's road ends at 0x1FF: beyond, carried on */

    bool rhs = (rx[5] & 0x80) != 0;
    if (oroad.road_ctrl == ORoad::ROAD_R0_SPLIT) rhs = false;
    else if (oroad.road_ctrl == ORoad::ROAD_R1_SPLIT) rhs = true;
    const int16_t* road_x = rhs ? oroad.road1_h : oroad.road0_h;
    int32_t y = -(oroad.road_y[oroad.road_p0 + zr] >> 4) + 223, x = road_x[zr];
    if (z > 0x1FF)
    {
        y += ((z - 0x1FF) * 100) >> 9;
        x += ((road_x[0x1FF] - road_x[0x17F]) * (z - 0x1FF)) >> 7;
    }
    x += ((int32_t)(int16_t)rx[4] * z) >> 9;
    if (x < -400 || x > 400) return;
    const int32_t up = (int8_t)(rx[6] >> 8);

    car->control = OSprites::ENABLE | OSprites::SHADOW | OSprites::TRAFFIC_SPRITE;
    car->draw_props = oentry::BOTTOM;
    car->shadow = 3;
    car->width = 0;
    car->x = (int16_t)x;
    car->y = (int16_t)(y - 2 - ((up * z) >> 9));
    car->priority = car->road_priority = (uint16_t)zr;
    int32_t zoom = (z >> 2) + 4; if (zoom > 0xFE) zoom = 0xFE;

    int pal = (rx[5] >> 12) & 7; if (pal > 4) pal = 0;

    if (z < 130)
    {   /* far: the Ferrari has one size only and the hardware stops at a quarter of it - from there on the traffic's
           open two-seater, which has the small sizes, at the Ferrari's width */
        const int32_t rw = oroad.road_width >> 16;
        int32_t t = oinitengine.car_x_pos + (rhs ? rw : -rw) + (oroad.road_x[zr] - oroad.road_x[zr - 5]);
        if (t > 0x190) t = 0x190; else if (t < -0x190) t = -0x190;
        t = (t >> 2) + ((int16_t)rx[4] >> 2);
        const int32_t a = t < 0 ? -t : t;
        const int frame = a < 0x10 ? 1 : a < 0x30 ? 2 : 3;
        if (t >= 0) car->control |= OSprites::HFLIP;
        const int32_t dy = oroad.road_y[oroad.road_p0 - 8] - oroad.road_y[oroad.road_p0];
        car->addr = roms.rom0p->read32(outrun.adr.traffic_data + (3 << 5) + (frame << 2) + (dy < 0x12 ? 0x10 : 0));
        car->pal_src = (uint16_t)(FAR_PAL + pal);
        car->fix_zoom = 0;
        zoom += zoom >> 1;
        car->zoom = (uint8_t)zoom;
        osprites.map_palette(car);
        osprites.do_spr_order_shadows(car);
        return;
    }
    if (rx[5] & 0x100) car->control |= OSprites::HFLIP;
    car->addr = (uint32_t)rx[3] << 1;
    car->pal_src = (rx[5] & 0x8000) ? ((rx[5] >> 10) & 3) ? flip_palette(pal) : oferrari.palette_of(pal)
                                    : oferrari.palette_of(pal) + ((rx[5] >> 10) & 3);
    int32_t fz = (0x200 * 509) / z; if (fz > 0x7FF) fz = 0x7FF;
    car->fix_zoom = (uint16_t)fz;
    car->zoom = (uint8_t)zoom;
    osprites.map_palette(car);
    osprites.do_spr_order_shadows(car);

    if (!(rx[5] & 0x200)) return;
    const int32_t v = (rx[2] & 0xFF) * 2;
    uint32_t off = ((rx[6] >> 4) & 15) << 3;
    if (v >= 0x14 && !(rx[5] & 0x100)) off += 4;
    if (v) hair++;
    const uint32_t hf = v ? (hair >> (v > 128 ? 1 : 2) & 1) << 3 : 0;
    const bool skid = (off >> 3) >= 9;
    for (int i = 0; i < 2; i++)
    {
        oentry* s = i ? p2 : p1;
        uint32_t t = (i ? PASS2_OFFSET : PASS1_OFFSET) + off;
        const int32_t ox = (int16_t)roms.rom0.read16(t), oy = (int16_t)roms.rom0.read16(t + 2);
        s->control = OSprites::ENABLE;
        s->draw_props = oentry::BOTTOM;
        s->shadow = 3;
        s->width = 0;
        s->x = (int16_t)(car->x + ((ox * z) >> 9));
        s->y = (int16_t)(car->y + ((oy * z) >> 9));
        s->priority = (uint16_t)(zr < 0x1FF ? zr + 1 : zr);
        s->road_priority = (uint16_t)zr;
        if (skid)
        {
            s->pal_src = i ? 0x8 : 0xA;
            s->addr = (rx[5] & 0x100) ? (i ? outrun.adr.sprite_pass2_skidr : outrun.adr.sprite_pass1_skidr)
                                      : (i ? outrun.adr.sprite_pass2_skidl : outrun.adr.sprite_pass1_skidl);
        }
        else
        {
            s->pal_src = i ? 0x2E : 0x2D;
            s->addr = roms.rom0p->read32(outrun.adr.sprite_pass_frames + (i ? 4 : 0) + hf);
        }
        s->fix_zoom = (uint16_t)fz;
        s->zoom = (uint8_t)zoom;
        osprites.map_palette(s);
        osprites.do_spr_order_shadows(s);
    }
}

// ------------------------------------------------------------------------------------- distance and result
/* Finishing beats running out of time; two finishers: the shorter time; two out of time: the longer way. */
void Link::judge()
{
    if (result || !rseen) return;
    if (ended == 1 && rended == 1) result = endticks < rivalticks ? RES_WIN : endticks > rivalticks ? RES_LOSE : RES_DRAW;
    else if (ended == 1 && (rended == 2 || (peer() && ticks > endticks + 15))) result = RES_WIN;
    else if (rended == 1 && ended == 2) result = RES_LOSE;
    else if (rended == 1 && ended == 0 && ticks > rivalticks) result = RES_LOSE;
    else if (rended == 2 && ended == 0 && myprog > rprog) result = RES_WIN;
    else if (rended == 2 && ended == 2) result = endprog > rprog ? RES_WIN : endprog < rprog ? RES_LOSE : RES_DRAW;
}

static char* num(char* p, int32_t v)
{
    char t[8]; int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 7);
    while (n) *p++ = t[--n];
    return p;
}
static char* str(char* p, const char* s) { while (*s) *p++ = *s++; return p; }

void Link::draw_text()
{
    char b[41], *p = b;
    uint16_t pal = OHud::GREEN;
    if (result)
    {
        p = str(p, result == RES_WIN ? "YOU WIN" : result == RES_LOSE ? "YOU LOSE" : "DRAW");
        pal = result == RES_LOSE ? OHud::PINK : OHud::GREEN;
        if (outrun.tick_counter & 8) p = b;         /* it blinks */
    }
    else if (!peer()) { if (outrun.tick_counter & 8) p = str(p, "LINK LOST"); pal = OHud::PINK; }
    else if (outrun.game_state >= GS_INGAME && rseen)
    {
        int32_t m = (gap < 0 ? -gap : gap) >> 7;    /* a road unit is 2 m by the speedometer */
        if (m < 3) p = str(p, "SIDE BY SIDE");
        else
        {
            p = str(p, gap > 0 ? "AHEAD " : "BEHIND ");
            p = num(p, m); *p++ = 'M';
        }
        pal = gap >= 0 ? OHud::GREEN : OHud::PINK;
    }
    const int n = (int)(p - b);
    char l[17]; memset(l, ' ', 16); l[16] = 0;
    for (int i = 0; i < n && i < 16; i++) l[(16 - n) / 2 + i] = b[i];
    if (pal == lastpal && !memcmp(l, last, 16) && ++textage < 30) return;   /* as it stands (once a second again) */
    textage = 0; lastpal = pal; memcpy(last, l, 16);
    ohud.blit_text_new(12, 4, l, pal);
}

void Link::tick_race()
{
    if (!race || !racing()) return;
    const int g = outrun.game_state;
    if (!gridded && g == GS_START1 && oinitengine.car_x_pos > 0 && ostats.frame_counter < ostats.frame_reset + 45)
    {
        gridded = true;
        const int16_t off = role == LINK_P1 ? 54 : -54;
        oinitengine.car_x_pos += off; oinitengine.car_x_old += off; oroad.car_x_bak += off;
    }
    if (g >= GS_INGAME && ticks < 0xFFF0) ticks++;
    myprog = progress();
    if (!ended && (g == GS_INIT_BONUS || g == GS_BONUS)) { ended = 1; endticks = ticks; endprog = myprog; }
    gap = myprog - rprog;
    judge();
    draw_rival();
    draw_text();
}
