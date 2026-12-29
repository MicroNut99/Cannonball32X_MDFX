// tb_orfx.cpp - Verilator bench of orfx_core.sv against the C model (fpga/orfx/model/orfx.c).
//
// The stream the PC bench recorded (port/orfx/fx_host OUTRUN.PAK <frames> <folder>: stream.bin and the three
// graphics files) goes into the core as the 32X sends it: console reads of the command window, back to back with
// /OE held low (the 32X does that), each read CE/OE low CYC clocks (17: 340 ns - an SH2's cart read is 8 of its
// clocks, 348 ns). The same words go into the C model. After each GO the bench waits for the core (status reads),
// then compares the picture and the 256 slot colours with the model's: from the SRAM model directly, and every
// PIC_EVERY frames through the console's reads (SHOW, then the 35,840 words and the colours read as the slave
// does, the data taken SAMPLE clocks into each read: 15 = 300 ns unless given).
// While the core draws, the console reads the shown picture now and then (the slave copying).
//
// The console's bus as the owner's console showed it (run 11's blinking pixels): the address of a read moves on to
// the next one's EARLY clocks (2 = 40 ns unless EARLY=n) BEFORE the data is taken - the two SH2s share the cart bus.
// The data taken then must be the data that was there before the address moved: TRAP HOLD counts where it is not.
// (Kit 11's core, whose answer followed the pins, fails this with every read.) The longest time from a picture
// read's address to its answer is printed: it must be well under the 300 ns the console allows.
//
// The memories: the SRAM answers at once (10 ns parts); the second PSRAM answers only after the address has been
// steady 4 clocks with OE (70 ns parts; else garbage).
//
//   ./obj/Vorfx_core <folder> [frames] [sample clocks] [seed]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <string>
#include "Vorfx_core.h"
#include "verilated.h"
#include "Vorfx_core___024root.h"
extern "C" {
#include "../model/orfx.h"
#include "../model/orfx_snd.h"
}

static Vorfx_core* top;
static uint64_t st_hist[64];
static void prof() { }
static uint64_t clocks;
static std::vector<uint16_t> sram(1 << 18), psram(1 << 22);
static uint32_t ps_addr_last = 0xffffffff, ps_steady = 0;
static int SAMPLE = 15, CYC = 17, EARLY = 2;
static unsigned hold_viol = 0, late_max = 0, pic_reads = 0, late_hist[20];
static uint32_t rng = 1;
static uint32_t rnd() { rng = rng * 1103515245u + 12345u; return rng >> 8; }

static bool pin_we = false; static uint32_t pin_addr = 0; static unsigned sram_viol = 0;
static uint32_t sram_word() { return top->s_addr >> 1 & 0x3ffff; }     // (map_orfx.sv: the core's registers, nothing else)
static bool sram_we() { return top->s_we_lo || top->s_we_hi; }

// the memories, from the core's outputs (the wrapper's multiplexer as map_orfx.sv has it)
static void mem_eval()
{
    top->sram_do = sram[sram_word()];
    uint32_t pa = top->r_addr >> 1 & 0x3fffff;
    top->rom1_do = (top->r_oe && ps_steady >= 4) ? psram[pa] : 0xDEAD;
}

// kit 15's sound beside everything else: the model takes each command and each frame when the core does, every sample compared
static orfx_snd_t snd_m;
static std::vector<uint8_t> snd_sent; static size_t snd_done = 0;
static unsigned snd_ticks = 0, snd_bad = 0, snd_loud = 0, snd_late = 0, snd_most = 0;
static uint16_t snd_rd(void*, uint32_t at) { return psram[at >> 1 & 0x3fffff]; }
static void snd_follow(int st0, int n0)
{
    auto r = top->rootp;
    if (r->orfx_core__DOT__snd__DOT__n_cmd != n0) {
        if (snd_done >= snd_sent.size()) { if (snd_bad++ < 8) printf("SOUND: a command nobody sent (clock %llu)\n", (unsigned long long)clocks); }
        else orfx_snd_cmd(&snd_m, snd_sent[snd_done++], snd_rd, 0);
    }
    if (st0 == 7) {
        int16_t l, rr; orfx_snd_tick(&snd_m, snd_rd, 0, &l, &rr);
        snd_ticks++; if (l || rr) snd_loud++;
        if (l != (int16_t)top->snd_l || rr != (int16_t)top->snd_r)
            if (snd_bad++ < 8) printf("SOUND: frame %u: the core %d %d, the model %d %d\n", snd_ticks, (int16_t)top->snd_l, (int16_t)top->snd_r, l, rr);
    }
}
static void tick()
{
    const int snd_st0 = top->rootp->orfx_core__DOT__snd__DOT__st, snd_n0 = top->rootp->orfx_core__DOT__snd__DOT__n_cmd;
    static unsigned since = 0;
    top->snd_tick = !top->rst && clocks % 1134 == 1133;
    if (top->snd_tick && top->rootp->orfx_core__DOT__snd__DOT__t_due) snd_late++;       // (the last frame not begun yet)
    if (top->snd_tick) since = 0; else since++;
    // the PSRAM's settle time: the address and OE steady
    uint32_t pa = top->r_oe ? (top->r_addr >> 1) : 0xffffffff;
    if (pa == ps_addr_last) ps_steady++; else { ps_steady = 0; ps_addr_last = pa; }
    top->clk = 0; mem_eval(); top->eval();
    mem_eval(); top->eval();
    // TRAP (the SRAM's pins): the address must not change in the clock before, during or after a clock with WE.
    // A real SRAM writes wherever the address goes while WE is on: run 10's stray tiles and specks on the console.
    {
        bool we = sram_we();
        uint32_t a = sram_word();
        if ((we || pin_we) && a != pin_addr) { if (sram_viol++ < 5) printf("TRAP SRAM: the address changed %s WE (clock %llu)\n", we ? (pin_we ? "during" : "into") : "at the end of", (unsigned long long)clocks); }
        pin_we = we; pin_addr = a;
    }
    // the SRAM writes
    if (sram_we()) {
        uint32_t w = top->s_addr >> 1 & 0x3ffff;
        uint16_t old = sram[w], d = top->s_di;
        sram[w] = (uint16_t)((top->s_we_hi ? d & 0xff00 : old & 0xff00) | (top->s_we_lo ? d & 0xff : old & 0xff));
    }
    top->clk = 1; mem_eval(); top->eval();
    mem_eval(); top->eval();
    clocks++;
    if (!top->rst) snd_follow(snd_st0, snd_n0);
    if (snd_st0 == 7 && since > snd_most) snd_most = since;
    if (top->rootp->orfx_core__DOT__rendering) st_hist[top->rootp->orfx_core__DOT__r_st & 63]++;
}

// a console read of cart address a (22 bits); hold: /OE stays low after it (back to back)
static bool oe_low = false;
static uint32_t next_addr()                     /* where the bus goes next: the other SH2's read, anywhere */
{
    switch (rnd() % 5) {
        case 0:  return 0x100000 + (rnd() & 0xffffe);                    /* its code in the cart */
        case 1:  return ORFX_STATUS + 2 * (rnd() % 16);                  /* the core's status */
        case 2:  return ORFX_PIC_PAL + 2 * (rnd() % 256);
        case 3:  return ORFX_PIC_BASE + 2 * (rnd() % 35840);             /* another picture word */
        default: return ORFX_PIC_BASE + 0x1F000 + (rnd() & 0xffe);       /* (in the area, nothing there) */
    }
}
static uint16_t pins() { mem_eval(); top->eval(); return top->area_rd ? top->q : 0xFFFF; }
static uint16_t con_read(uint32_t a, bool hold)
{
    top->addr = a; top->ce_lo_n = 0; top->oe_n = 0; oe_low = true;
    const bool pic = a >= ORFX_PIC_BASE && a < ORFX_PIC_BASE + 71680;
    uint16_t v = 0, before = 0, last = 0;
    unsigned settled = 0;
    for (int c = 0; c < CYC; c++) {
        uint16_t now = pins();
        if (c == 0 || now != last) settled = c;
        last = now;
        if (c == SAMPLE) v = now;
        if (EARLY && c == CYC - EARLY) { before = now; top->addr = next_addr(); }   /* the bus moves on early */
        tick();
    }
    if (EARLY) {                                /* what the console takes at the read's end: still the same word? */
        uint16_t at_end = pins();
        const bool live = a >= ORFX_STATUS && a < ORFX_STATUS + 0x30;   /* (the status changes by itself) */
        if (at_end != before && !live) { if (hold_viol++ < 5) printf("TRAP HOLD: the answer changed %d ns after the address moved on (read of %06x: %04x, then %04x; clock %llu)\n", EARLY * 20, a, before, at_end, (unsigned long long)clocks); }
        if (SAMPLE >= CYC - EARLY) v = at_end;
    }
    if (pic) { pic_reads++; if (settled > late_max) late_max = settled; late_hist[settled < 19 ? settled : 19]++; }
    if (!hold) { top->ce_lo_n = 1; top->oe_n = 1; oe_low = false; tick(); tick(); }
    return v;
}
static void con_idle(int n) { top->ce_lo_n = 1; top->oe_n = 1; oe_low = false; for (int i = 0; i < n; i++) tick(); }

static uint32_t copy_done_at = 0;
static int rle_frames = 0, lt_bad = 0;
static uint32_t tog = 0;
static uint16_t key = 0;
static int dropped = 0;
static void sync_rd() { con_read(ORFX_SYNC, true); tog = 0; key = 0; }
static bool drop_sum = false;
static void put(uint16_t w)                     /* a word: A17 alternating, scrambled (orfx.h) */
{
    tog ^= 1;
    key = (uint16_t)(key + ORFX_KEY_STEP);
    uint32_t a = ORFX_CMD_BASE + (tog << 17) + ((uint32_t)(uint16_t)(w ^ key) << 1);
    /* (DROP=n, DROP2=n: 1 word in n, n > 1; 3000 and 6000 otherwise) */
    static const uint32_t drop1 = getenv("DROP") ? (atoi(getenv("DROP")) > 1 ? atoi(getenv("DROP")) : 3000) : 0;
    static const uint32_t drop2 = getenv("DROP2") ? (atoi(getenv("DROP2")) > 1 ? atoi(getenv("DROP2")) : 6000) : 0;
    if (drop1 && rnd() % drop1 == 0) { dropped++; return; }           /* a word lost on the bus */
    if (drop_sum && rnd() % 6 == 0) { dropped++; return; }            /* (SUMDROP: 1 in 6 of a SUM unit's words) */
    if (drop2 && rnd() % drop2 == 0) { dropped += 2; tog ^= 1; key = (uint16_t)(key + ORFX_KEY_STEP); return; }
    con_read(a, true);
    if (getenv("DUPS") && rnd() % 50 == 0) {    /* the console reads a word twice (another read between) */
        con_read(ORFX_PIC_BASE + 2 * (rnd() % 1000), true);
        con_read(a, true);
    }
    if (getenv("GLITCH") && rnd() % 40 == 0) {  /* the address bus passes through another address for 40 ns */
        top->addr = ORFX_CMD_BASE + ((tog ^ 1) << 17) + (rnd() & 0x1fffe);
        tick(); tick();
    }
}

static uint16_t status() { return con_read(ORFX_STATUS + 4, false); }
static uint16_t frames_() { return con_read(ORFX_STATUS + 6, false); }
static uint16_t checks() { return con_read(ORFX_STATUS + 14, false); }

/* SUM k (kit 13): its unit - SYNC, CHECK 0 0, SUM - sent until the core says it made the sum (as the game does);
   the console reads the shown picture meanwhile. The sum; the core's clocks for it in *dt */
static int sums = 0, sum_bad = 0, sum_missed = 0, sum_retries = 0;
static uint64_t sum_worst[2];
static bool core_sum(int k, uint16_t& chk0, uint32_t* got, uint16_t* w18)
{
    uint16_t n0 = con_read(ORFX_STATUS + 0x24, false) & 0x7ff;
    for (int tries = 0; tries < 50; tries++) {
        sync_rd();
        drop_sum = getenv("SUMDROP") != 0;
        put(ORFX_OP_CHECK); put(0); put(0); put((uint16_t)(ORFX_OP_SUM | k));
        drop_sum = false;
        con_idle(4);
        uint64_t t0 = clocks;
        uint32_t guard = 0;
        while (status() & 1) {
            for (int j = 0; j < 40; j++) {
                if (getenv("NOCON") == 0 && rnd() % 3 == 0) con_read(ORFX_PIC_BASE + (rnd() % 35840) * 2, rnd() & 1);
                else con_idle(1 + rnd() % 20);
            }
            if (++guard > 2000000) { printf("FAIL: SUM %d never finished\n", k); return false; }
        }
        uint64_t dt = clocks - t0;
        uint16_t st = status(), c = checks(), w = con_read(ORFX_STATUS + 0x24, false);
        bool ok = !(st & 0x200) && c == (uint16_t)(chk0 + 1) && (w & 0x7ff) == ((n0 + 1) & 0x7ff) && (w >> 11) == k;
        chk0 = c;
        if (ok) {
            *got = (uint32_t)con_read(ORFX_STATUS + 0x20, false) << 16 | con_read(ORFX_STATUS + 0x22, false);
            *w18 = w;
            if (dt > sum_worst[k >> 4]) sum_worst[k >> 4] = dt;
            return true;
        }
        sum_retries++;
    }
    printf("FAIL: SUM %d wrong 50 times\n", k);
    return false;
}

static std::vector<uint8_t> load(const std::string& f)
{
    FILE* fp = fopen(f.c_str(), "rb");
    if (!fp) { printf("can't open %s\n", f.c_str()); exit(1); }
    fseek(fp, 0, SEEK_END); long n = ftell(fp); fseek(fp, 0, SEEK_SET);
    std::vector<uint8_t> d(n);
    if (fread(d.data(), 1, n, fp) != (size_t)n) exit(1);
    fclose(fp);
    return d;
}

int main(int argc, char** argv)
{
    if (argc < 2) { printf("usage: Vorfx_core <folder> [frames] [sample] [seed]\n"); return 1; }
    std::string dir = argv[1];
    int maxf = argc > 2 ? atoi(argv[2]) : 100;
    if (argc > 3) SAMPLE = atoi(argv[3]);
    if (getenv("EARLY")) EARLY = atoi(getenv("EARLY"));
    if (argc > 4) rng = (uint32_t)atoi(argv[4]);
    auto stream = load(dir + "/stream.bin");
    auto gs = load(dir + "/gfx_sprites.bin"), gt = load(dir + "/gfx_tiles.bin"), gr = load(dir + "/gfx_road.bin");
    auto put_ps = [](const std::vector<uint8_t>& d, uint32_t at) {
        for (size_t i = 0; i + 1 < d.size(); i += 2) psram[(at + i) >> 1] = (uint16_t)(d[i] << 8 | d[i + 1]);
    };
    put_ps(gs, 0x000000); put_ps(gt, 0x100000); put_ps(gr, 0x140000);
    for (auto& w : sram) w = (uint16_t)rnd();
    {   // kit 15: a bank of noise, six effects of 0.1-5 thousand frames
        uint32_t at = ORFX_SND_AT + 64;
        for (int n = 1; n <= 6; n++) {
            uint32_t fr = 100 + rnd() % 5000, t = (ORFX_SND_AT + 8 * n) >> 1;
            psram[t] = at >> 16; psram[t + 1] = (uint16_t)at; psram[t + 2] = fr >> 16; psram[t + 3] = (uint16_t)fr;
            for (uint32_t i = 0; i < fr * 2; i++) psram[(at >> 1) + i] = (uint16_t)(rnd() >> (n == 6 ? 0 : 3));
            at += fr * 4;
        }
        orfx_snd_reset(&snd_m);
    }

    static orfx_t m;
    orfx_init(&m, gs.data(), gt.data(), gr.data());

    top = new Vorfx_core;
    top->banks = 0x0398A418ull | 0;     // banks 0-7: (computed below)
    uint64_t b = 0; for (int i = 0; i < 8; i++) b |= (uint64_t)i << (5 * i);
    top->banks = b;
    top->ce_lo_n = 1; top->oe_n = 1; top->we_lo_n = 1; top->we_hi_n = 1; top->addr = 0; top->mcu_mem = 0;
    top->rst = 1; for (int i = 0; i < 10; i++) tick(); top->rst = 0; tick();

    // off: the picture area is not answered
    if (con_read(ORFX_STATUS, false) != 0xFFFF || top->on) { printf("FAIL: answers before the key\n"); return 1; }
    con_read(ORFX_KEY0 + 2 * 0x0F, false); con_read(0x123456, false); con_read(ORFX_KEY0 + 2 * 0x0F, false);
    con_read(ORFX_KEY0 + 2 * 0x58, false); con_read(ORFX_KEY0 + 2 * 0xE1, false);
    if (con_read(ORFX_STATUS, false) != 0x4F52 || con_read(ORFX_STATUS + 2, false) != 0x4658) {
        printf("FAIL: no ID after the key\n"); return 1;
    }
    if (!(status() & 0x40)) { printf("FAIL: no SUM bit in the status (bit 6)\n"); return 1; }

    size_t pos = 0;
    int frame = 0, bad = 0, retries = 0;
    uint64_t worst = 0, sum = 0;
    int shown = 0;
    auto entry = [&](size_t at) {
        return (uint32_t)stream[at] << 24 | (uint32_t)stream[at + 1] << 16 | stream[at + 2] << 8 | stream[at + 3];
    };
    uint16_t chk0 = checks(), fr0 = frames_();
    while (pos + 3 < stream.size() && frame < maxf) {
        // a unit: SYNC, its words (to the next SYNC); sent until the core says it arrived whole (as the game does)
        if (!(entry(pos) & ORFX_SYNC_WORD)) { printf("FAIL: the stream does not start a unit at %zu\n", pos / 4); return 1; }
        pos += 4;
        std::vector<uint16_t> u;
        while (pos + 3 < stream.size() && !(entry(pos) & ORFX_SYNC_WORD)) { u.push_back((uint16_t)entry(pos)); pos += 4; }
        bool go = !u.empty() && (u.back() & 0xf000) == ORFX_OP_GO;
        const bool sum_u = !u.empty() && (u.back() & 0xf000) == ORFX_OP_SUM;   // (its verdict: one more sum made)
        const uint16_t nsum0 = sum_u ? con_read(ORFX_STATUS + 0x24, false) & 0x7ff : 0;
        uint64_t dt = 0;
        for (int tries = 0; ; tries++) {
            if (tries == 50) { printf("FAIL: a unit wrong 50 times (frame %d)\n", frame); return 1; }
            sync_rd();
            for (uint16_t w : u) put(w);
            con_idle(4);
            uint64_t t0 = clocks;
            int guard = 0;
            // COPY=G: as the slave SH2 copies the shown picture while the core draws - cache lines of 8 words back to
            // back (/OE low), G clocks between them (its 4 writes to the frame buffer), the whole picture once
            int copy_gap = getenv("COPY") ? atoi(getenv("COPY")) : 0;
            uint32_t copy_at = 0;
            while (copy_gap && go && copy_at < 35840 && (status() & 1)) {
                for (int k = 0; k < 8; k++) con_read(ORFX_PIC_BASE + (copy_at + k) * 2, k < 7);
                copy_at += 8;
                con_idle(copy_gap);
            }
            if (copy_gap && go) copy_done_at = copy_at;
            while (status() & 1) {              // (the core draws; the console reads the shown picture now and then)
                if (getenv("PROFILE")) prof();
                for (int k = 0; k < 40; k++) {
                    if (rnd() % 3000 == 0) {                    // kit 15: an effect now and then, three at once sometimes
                        for (int n = 1 + (rnd() % 4 == 0) * 2; n && snd_sent.size() - snd_done < 4; n--) {     // (4 wait at most: more are dropped, as in the core)
                            const uint8_t c = (uint8_t)((rnd() % 40 == 0 ? 7 : rnd() % 7) | (rnd() & 31) << 3);
                            snd_sent.push_back(c); con_read(ORFX_SND_CMD + 2 * c, false);
                        }
                    }
                    if (getenv("STRAY") && rnd() % 5 == 0) {    // the console reads its ROM, /OE low, and its address
                        top->ce_lo_n = 0; top->oe_n = 0;        // passes through the picture's range for 1-2 clocks
                        top->addr = 0x100000 + (rnd() & 0xffffe); for (int n = 1 + rnd() % 6; n; n--) tick();
                        top->addr = ORFX_PIC_BASE + (rnd() % 35840) * 2; for (int n = 1 + rnd() % 2; n; n--) tick();
                        top->addr = 0x100000 + (rnd() & 0xffffe); for (int n = 1 + rnd() % 6; n; n--) tick();
                    }
                    if (go && getenv("NOCON") == 0 && rnd() % 3 == 0) con_read(ORFX_PIC_BASE + (rnd() % 35840) * 2, rnd() & 1);
                    else con_idle(1 + rnd() % 20);
                }
                con_idle(2);
                if (++guard > 200000) { printf("FAIL: frame %d never finished\n", frame); return 1; }
            }
            dt = clocks - t0;
            uint16_t st = status(), c = checks(), f = frames_();
            bool ok = !(st & 0x200) && c == (uint16_t)(chk0 + 1) && (!go || f == (uint16_t)(fr0 + 1));
            if (sum_u && (con_read(ORFX_STATUS + 0x24, false) & 0x7ff) != ((nsum0 + 1) & 0x7ff)) ok = false;
            chk0 = c; fr0 = f;
            if (ok) break;
            retries++;
        }
        orfx_sync(&m);                          // the model: the unit, in step
        for (uint16_t w : u) orfx_word(&m, w);
        if (!u.empty() && (u.back() & 0xf000) == ORFX_OP_SUM) {     // the stream's own SUM (the game asks for a page)
            const uint32_t got = (uint32_t)con_read(ORFX_STATUS + 0x20, false) << 16 | con_read(ORFX_STATUS + 0x22, false);
            const uint16_t w18 = con_read(ORFX_STATUS + 0x24, false);
            sums++;
            if (got != m.sum_q || (w18 & 0x7ff) != m.n_sum || (w18 >> 11) != m.sum_k) {
                if (sum_bad++ < 8) printf("frame %d: the stream's SUM %d: the core %08x (word 18 %04x), the model %08x (%u made)\n",
                                          frame, m.sum_k, got, w18, m.sum_q, m.n_sum);
            }
        }
        if (!go) continue;
        int buf = u.back() & 1;
        sum += dt; if (dt > worst) worst = dt;
        if (getenv("COPY")) printf("frame %4d: drawn in %.2f ms; the copy had done %u of 35840 words\n", frame, dt / 50000.0, copy_done_at);
        // the picture, from the SRAM model
        uint32_t base = buf ? 0x10000 : 0;
        int diffs = 0, first = -1;
        const bool rle = (m.lt[buf][225] & 1) != 0;             // a run-length picture: its words, no more
        const int nbytes = rle ? 2 * m.lt[buf][224] : ORFX_W * ORFX_H;
        if (rle) rle_frames++;
        for (int i = 0; i < nbytes; i += 2) {
            uint16_t w = sram[base + i / 2];
            if ((w >> 8) != m.pic[buf][i]) { if (first < 0) first = i; diffs++; }
            if ((w & 0xff) != m.pic[buf][i + 1]) { if (first < 0) first = i + 1; diffs++; }
        }
        if (diffs && rle && getenv("RLEDBG")) {
            int w0 = first / 2, y = 0; while (y < 223 && m.lt[buf][y + 1] <= w0) y++;
            printf("frame %d: first wrong word %d (line %d starts at %u, total %u)\n  core :", frame, w0, y, m.lt[buf][y], m.lt[buf][224]);
            for (int k = -4; k < 8; k++) printf(" %04x", sram[base + w0 + k]);
            printf("\n  model:");
            for (int k = -4; k < 8; k++) printf(" %02x%02x", m.pic[buf][2 * (w0 + k)], m.pic[buf][2 * (w0 + k) + 1]);
            printf("\n");
        }
        // the colours and the picture through the console's reads, every 25th frame (and the first two)
        bool full = frame < 2 || frame % 25 == 0;
        int cdiffs = 0;
        if (full) {
            for (int k = 0; k < 8 && ((status() >> 4) & 1) != buf; k++) { sync_rd(); put((uint16_t)(ORFX_OP_SHOW | buf)); con_idle(4); }
            orfx_sync(&m); orfx_word(&m, (uint16_t)(ORFX_OP_SHOW | buf)); shown = buf;
            for (int i = 0; i < nbytes; i += 2) {
                uint16_t w = con_read(ORFX_PIC_BASE + i, (i & 15) != 14);
                if ((w >> 8) != m.pic[buf][i] || (w & 0xff) != m.pic[buf][i + 1]) { cdiffs++;
                    if (getenv("DBG") && cdiffs < 12) printf("  word %d: got %04x want %02x%02x (before %02x%02x after %02x%02x) pf_a %x pf_vld %d\n", i / 2, w, m.pic[buf][i], m.pic[buf][i+1], i ? m.pic[buf][i-2] : 0, i ? m.pic[buf][i-1] : 0, m.pic[buf][i+2], m.pic[buf][i+3], top->rootp->orfx_core__DOT__pf_a, top->rootp->orfx_core__DOT__pf_vld); }
            }
            con_idle(2);
        }
        if (full || rle)                                        // the line table (0x3D2400), as the slave reads it
        {
            if (!full) { for (int k = 0; k < 8 && ((status() >> 4) & 1) != buf; k++) { sync_rd(); put((uint16_t)(ORFX_OP_SHOW | buf)); con_idle(4); }
                         orfx_sync(&m); orfx_word(&m, (uint16_t)(ORFX_OP_SHOW | buf)); shown = buf; }
            for (int i = rle ? 0 : 224; i < 228; i++)
                if (con_read(ORFX_PIC_LT + 2 * i, false) != m.lt[buf][i]) { cdiffs++; if (lt_bad++ < 5) printf("frame %d: line table word %d: the core %04x, the model %04x\n", frame, i, con_read(ORFX_PIC_LT + 2 * i, false), m.lt[buf][i]); }
        }
        int pdiffs = 0;
        for (int s = 1; s <= 253; s++) {
            uint16_t c = full ? con_read(ORFX_PIC_PAL + 2 * s, false) : 0;
            if (full && c != m.slotpal[buf][s] && s <= m.slots[buf]) pdiffs++;
        }
        uint16_t nslots = con_read(ORFX_STATUS + 10, false);
        if (getenv("SLOTS")) printf("frame %d slots core %u model %d ovf %u/%d next-in-core %u  bad: core %u model %d\n", frame, nslots, m.slots[buf], con_read(ORFX_STATUS + 12, false), m.overflow[buf], top->rootp->orfx_core__DOT__o_next, con_read(ORFX_STATUS + 24, false), m.n_bad);
        if (diffs || cdiffs || pdiffs || (full && nslots != m.slots[buf])) {
            bad++;
            if (bad < 8) printf("frame %4d: %d pixels differ in the SRAM (first %d: %02x, the model %02x), %d through the "
                                "console, %d colours, slots %u / %d\n", frame, diffs, first,
                                first >= 0 ? (first & 1 ? sram[base + first / 2] & 0xff : sram[base + first / 2] >> 8) : 0,
                                first >= 0 ? m.pic[buf][first] : 0, cdiffs, pdiffs, nslots, m.slots[buf]);
        }
        if (frame % 25 == 0)
            printf("frame %4d: %.2f ms to draw (%llu clocks)%s%s\n", frame, dt / 50000.0, (unsigned long long)dt,
                   diffs ? " DIFFERS" : " ok", full ? " (read through the console)" : "");
        // SUM (kit 13): a page of tile RAM after every 3rd frame, the graphics after frame 2 (NOSUMGFX: not) - against
        // the model's sum; then the same memory with one bit turned over, which the sum must show
        if (!getenv("NOSUM") && (frame % 3 == 1 || frame == 2)) {
            const int k = frame == 2 ? (getenv("NOSUMGFX") ? 15 : ORFX_SUM_GFX) : (frame / 3) % 16;
            uint32_t got = 0; uint16_t w18 = 0;
            if (!core_sum(k, chk0, &got, &w18)) return 1;
            orfx_sync(&m); orfx_word(&m, ORFX_OP_CHECK); orfx_word(&m, 0); orfx_word(&m, 0); orfx_word(&m, (uint16_t)(ORFX_OP_SUM | k));
            sums++;
            if (got != m.sum_q || (w18 & 0x7ff) != m.n_sum || (w18 >> 11) != m.sum_k) {
                if (sum_bad++ < 8) printf("frame %d: SUM %d: the core %08x (word 18 %04x), the model %08x (%d, %u made)\n",
                                          frame, k, got, w18, m.sum_q, m.sum_k, m.n_sum);
            }
            if (frame == 2 || frame % 12 == 1) {            // one bit wrong where the core reads it
                uint16_t& cell = (k & 16) ? psram[rnd() % ORFX_GFX_WORDS] : sram[0x20000 + k * 0x800 + rnd() % 0x800];
                const uint16_t bit = (uint16_t)(1u << (rnd() % 16));
                cell ^= bit;
                if (!core_sum(k, chk0, &got, &w18)) return 1;
                orfx_sync(&m); orfx_word(&m, ORFX_OP_CHECK); orfx_word(&m, 0); orfx_word(&m, 0); orfx_word(&m, (uint16_t)(ORFX_OP_SUM | k));
                sums++;
                if (got == m.sum_q) { sum_missed++; printf("frame %d: SUM %d did not show a bit turned over\n", frame, k); }
                cell ^= bit;
            }
        }
        frame++;
    }
    (void)shown;
    printf("\n%d frames, %d differ; the core's time to draw: average %.2f ms, worst %.2f ms (sample at %d clocks)\n",
           frame, bad, sum / 50000.0 / (frame ? frame : 1), worst / 50000.0, SAMPLE);
    if (getenv("PROFILE")) {
        uint64_t tot = 0; for (int i = 0; i < 64; i++) tot += st_hist[i];
        for (int i = 0; i < 64; i++) if (st_hist[i]) printf("  state %2d: %5.1f %%  (%.2f ms a frame)\n", i, 100.0 * st_hist[i] / tot, st_hist[i] / 50000.0 / frame);
    }
    printf("the core: %u words taken, %u read twice (dropped), %u units wrong (%d words dropped on purpose), %d units sent again\n",
           con_read(ORFX_STATUS + 26, false), con_read(ORFX_STATUS + 22, false), con_read(ORFX_STATUS + 24, false), dropped, retries);
    printf("run-length pictures among them: %d\n", rle_frames);
    printf("SRAM pin traps (the address changing around WE): %u\n", sram_viol);
    printf("hold traps (the answer changing within %d ns of the address moving on): %u\n", EARLY * 20, hold_viol);
    printf("picture reads through the console: %u; the latest answer %u ns after its address\n", pic_reads, late_max * 20);
    printf("sums asked (SUM): %d, %d not the model's, %d of the turned-over bits not shown, %d units sent again; "
           "a page of tile RAM %.2f ms at most, the graphics %.1f ms\n", sums, sum_bad, sum_missed, sum_retries,
           sum_worst[0] / 50000.0, sum_worst[1] / 50000.0);
    const uint16_t snd_w = con_read(ORFX_STATUS + 0x26, false);
    if ((snd_w & 0xf0ff) != (orfx_snd_status(&snd_m) & 0xf0ff) || snd_done != snd_sent.size()) { snd_bad++; printf("SOUND: status %04x, the model %04x; %zu commands sent, %zu taken\n", snd_w, orfx_snd_status(&snd_m), snd_sent.size(), snd_done); }
    printf("the effects (kit 15): %zu commands, %u frames (%u not silent), %u wrong, %u late; a frame made %u clocks after its tick at most (of 1134)\n",
           snd_sent.size(), snd_ticks, snd_loud, snd_bad, snd_late, snd_most);
    printf("  when the picture's answer was there (kit 14: the next word read ahead):");
    for (int i = 0; i < 20; i++) if (late_hist[i]) printf(" %d ns %.1f%%", i * 20, 100.0 * late_hist[i] / pic_reads);
    printf("\n");
    const bool late = late_max > 13;            /* 260 ns: the console takes it at about 320 */
    if (late) printf("TRAP LATE: a picture word took more than 260 ns\n");
    const bool fail = bad || sram_viol || hold_viol || late || sum_bad || sum_missed || snd_bad || snd_late;
    printf("%s\n", fail ? "FAIL" : "PASS");
    delete top;
    return fail ? 2 : 0;
}
