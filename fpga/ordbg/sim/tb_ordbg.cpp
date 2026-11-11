// tb_ordbg.cpp - ordbg_core against what it must record, through the console's pins (Verilator).
//
//   make            (sim/Makefile)        ./obj_dir/Vordbg_core [seed]
//
// The console here is a model of the 32X's cart bus as the findings describe it (ares_android
// README-FPGA-FINDINGS sections 2-3): the address first, CE and OE a clock or two later, the data taken EARLY
// (TBSAMPLE clocks after OE falls - 3 = 60 ns at 50 MHz), back-to-back reads with OE held low and only the
// address changing, and random reads and writes elsewhere in the cart between the game's reads of the window.
// The core runs with CLK_HZ = 50,000 (a millisecond is 50 clocks) and STALL_MS = 20 so the time-based counters
// can be checked in a short run. Everything checked is printed; the run ends with PASS or FAIL.
#include "Vordbg_core.h"
#include "verilated.h"
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <deque>

static Vordbg_core *t;
static uint64_t clocks = 0;
static int fails = 0, checks = 0;
static int TBSAMPLE = 3;                        // clocks after OE falls when the console takes its data
static uint32_t rng = 1;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static void tick()
{
    t->clk = 0; t->eval();
    t->clk = 1; t->eval();
    clocks++;
}
static void idle(int n) { t->ce_lo_n = 1; t->oe_n = 1; t->we_lo_n = 1; t->we_hi_n = 1; for (int i = 0; i < n; i++) tick(); }
static void check(bool ok, const char *what, long got, long want)
{
    checks++;
    if (!ok) { fails++; if (fails < 40) printf("  FAIL %s: got %lx want %lx\n", what, got, want); }
}

// the expected record
struct Acc { uint32_t phys; bool wr; int win; };
static std::deque<Acc> trail;                   // the last accesses outside the window, as the core keeps them
static uint32_t banks[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
static uint64_t banks_bits() { uint64_t b = 0; for (int i = 0; i < 8; i++) b |= (uint64_t)banks[i] << (5 * i); return b; }

// one console read of a cart address; hold = keep OE low into the next read (back-to-back)
static bool oe_low = false;
static uint16_t cread(uint32_t a, int len = 8, bool hold_after = false)
{
    t->addr = a; t->eval();
    if (!oe_low) { tick(); t->ce_lo_n = 0; tick(); t->oe_n = 0; }
    uint16_t got = 0; bool seen = false;
    for (int i = 0; i < len; i++) {
        tick();
        if (i + 1 == TBSAMPLE) { t->eval(); got = t->area_rd ? t->q : 0xEEEE; seen = t->area_rd; }
    }
    (void)seen;
    if (hold_after) oe_low = true;
    else { t->oe_n = 1; t->ce_lo_n = 1; oe_low = false; tick(); }
    bool inwin = ((a >> 16) & 0x3F) == 0x3E;
    if (!inwin) { trail.push_back({ (banks[(a >> 19) & 7] << 19) | (a & 0x7FFFF), false, (int)((a >> 19) & 7) }); if (trail.size() > 128) trail.pop_front(); }
    return got;
}
static void cwrite(uint32_t a, uint16_t d)
{
    t->addr = a; t->data = d; tick(); t->ce_lo_n = 0; tick(); t->we_lo_n = 0; t->we_hi_n = 0;
    for (int i = 0; i < 6; i++) tick();
    t->we_lo_n = 1; t->we_hi_n = 1; t->ce_lo_n = 1; tick();
    trail.push_back({ (banks[(a >> 19) & 7] << 19) | (a & 0x7FFFF), true, (int)((a >> 19) & 7) });
    if (trail.size() > 128) trail.pop_front();
}
static const uint32_t W = 0x3E0000;
static uint16_t reg(int w) { return cread(W + 2 * w); }
static void noise(int n)                         // reads elsewhere in the cart (code fetches, data)
{
    for (int i = 0; i < n; i++) {
        uint32_t a;
        do a = (rnd() & 0x3FFFFE); while (((a >> 16) & 0x3F) == 0x3E);
        cread(a, 4 + rnd() % 8, (rnd() & 3) == 0);
    }
    if (oe_low) { t->oe_n = 1; t->ce_lo_n = 1; oe_low = false; tick(); }
}
static uint16_t pi_word(int off)                 // the MCU's two bytes, high first
{
    t->pi_addr = off; tick(); tick(); tick(); uint8_t h = t->pi_q;
    t->pi_addr = off + 1; tick(); tick(); tick(); uint8_t l = t->pi_q;
    return (uint16_t)((h << 8) | l);
}

int main(int argc, char **argv)
{
    Verilated::commandArgs(argc, argv);
    if (argc > 2) TBSAMPLE = atoi(argv[2]);
    if (argc > 1) rng = (uint32_t)atoi(argv[1]) * 2654435761u | 1;
    uint32_t seed = rng;
    t = new Vordbg_core;
    t->banks = banks_bits(); t->rst = 1; t->map_rst = 0; t->sys_rst = 0; t->regs_we = 0; t->regs_a = 0; t->wr_on = 0;
    idle(10); t->rst = 0; idle(10);

    printf("1. off until the key: the window gives nothing\n");
    check(reg(0) == 0xEEEE, "window answered before the key", reg(0), 0xEEEE);
    noise(50);
    printf("2. the key, with other reads between its steps\n");
    cread(W + 0x9000 + 2 * 0x123); noise(5);
    cread(W + 0x9000 + 2 * 0x456); noise(5); reg(3);
    cread(W + 0x9000 + 2 * 0x789); noise(5);
    check(t->on, "on after the key", t->on, 1);
    check(reg(0) == 0x4F52 && reg(1) == 0x4442, "ID OR DB", reg(0), 0x4F52);
    check((reg(3) & 0xF001) == 0xA001, "status: on", reg(3), 0xA001);

    printf("3. posts, values and frames, with reads between and early sampling\n");
    uint16_t codes[40];
    for (int i = 0; i < 40; i++) {
        codes[i] = (uint16_t)(rnd());
        cread(W + 0xA000 + 2 * (codes[i] >> 8)); if (rnd() & 1) noise(3);
        cread(W + 0xA200 + 2 * (codes[i] & 0xFF)); noise(2);
    }
    check(reg(35) == 40, "posts counted", reg(35), 40);
    check(reg(36) == codes[39], "last code", reg(36), codes[39]);
    for (int e = 0; e < 32; e++) {                // the ring: entry (40 + e) % 32 is post 8 + e
        int post = 8 + e, slot = post % 32;
        uint16_t c = cread(W + 0x400 + 8 * slot);
        check(c == codes[post], "post ring", c, codes[post]);
    }
    for (int s = 0; s < 16; s++) {
        uint16_t v = (uint16_t)(rnd());
        cread(W + 0xB000 + 0x200 * s + 2 * (v >> 8)); noise(1);
        cread(W + 0xD000 + 0x200 * s + 2 * (v & 0xFF));
        check(reg(64 + s) == v, "value slot", reg(64 + s), v);
    }
    // frames 3 ms apart (CLK_HZ 50,000: 150 clocks = 3 ms = 150 x 20 us units at 50 clocks / 20 us?)
    // 20 us = CLK_HZ / 50000 = 1 clock here: a frame period in 20 us units = clocks between the marks
    uint64_t c0 = 0; int nf = 10;
    for (int f = 0; f < nf; f++) {
        cread(W + 0xA400);
        if (f == 0) c0 = clocks;
        noise(20 + f);
    }
    check(((reg(26) << 16) | reg(27)) == (unsigned)nf, "frames", reg(27), nf);
    check(reg(28) > 100 && reg(30) >= reg(28) && reg(29) <= reg(28), "frame period last/min/max", reg(28), 0);
    printf("   frame period: last %u min %u max %u (clocks)\n", reg(28), reg(29), reg(30));

    printf("4. the trail: the accesses outside the window, banks applied\n");
    banks[5] = 21; t->banks = banks_bits();
    cread(W + 0xA406);                            // run again, cleared
    trail.clear();
    for (int i = 0; i < 300; i++) {
        if ((rnd() & 15) == 0) { uint32_t a; do a = rnd() & 0x3FFFFE; while (((a >> 16) & 0x3F) == 0x3E); cwrite(a, (uint16_t)rnd()); }
        else noise(1);
        if ((rnd() & 7) == 0) reg(rnd() & 63);    // window reads: never in the trail
        if (i % 20 == 0) cread(W + 0xA400);        // the game's frame marks (no stall here)
    }
    int ti = reg(38);
    int bad = 0;
    for (int k = 0; k < 128; k++) {               // entry (ti - 1 - k) is trail[size - 1 - k]
        int slot = (ti - 1 - k) & 127;
        const Acc &a = trail[trail.size() - 1 - k];
        uint16_t w0 = cread(W + 0x800 + 8 * slot), w1 = cread(W + 0x800 + 8 * slot + 2);
        uint32_t phys = ((w0 & 0xFF) << 16) | w1;
        bool wr = w0 >> 15;
        if (phys != a.phys || wr != a.wr || ((w0 >> 8) & 7) != a.win) { bad++; if (bad < 5 || getenv("TBV")) printf("  trail %d: %06x %d, want %06x %d\n", k, phys, wr, a.phys, a.wr); }
    }
    check(bad == 0, "trail entries", bad, 0);
    // the trail as the MCU sees it, the same
    int pbad = 0;
    for (int k = 0; k < 16; k++) {
        int slot = (ti - 1 - k) & 127;
        if (pi_word(0x800 + 8 * slot + 2) != cread(W + 0x800 + 8 * slot + 2)) pbad++;
    }
    check(pbad == 0, "MCU trail = console trail", pbad, 0);
    check(pi_word(0) == 0x4F52 && pi_word(2) == 0x4442, "MCU ID", pi_word(0), 0x4F52);
    check(pi_word(0x400 + 8 * (39 % 32)) == codes[39], "MCU post ring", pi_word(0x400 + 8 * 7), codes[39]);

    printf("5. a stall: no frame for longer than STALL_MS freezes the trail; the next frame runs it again\n");
    cread(W + 0xA400); noise(10);
    int stalls0 = reg(33);                        // (the checks above took longer than STALL_MS too)
    for (int i = 0; i < 20 * 50 * 2; i++) tick();    // 40 ms, no frame
    check((reg(3) & 4) != 0, "auto-frozen after the stall", reg(3), 4);
    int ti_frozen = reg(38);
    noise(40);
    check(reg(38) == ti_frozen, "frozen trail does not move", reg(38), ti_frozen);
    check(reg(31) >= 40, "ms since the frame", reg(31), 40);
    cread(W + 0xA400);
    check((reg(3) & 4) == 0 && reg(33) == stalls0 + 1, "running again, one more stall counted", reg(33), stalls0 + 1);
    check(reg(34) >= 15, "the stall's length (ms)", reg(34), 15);

    if (const char *f = getenv("TBDUMP")) {      // the MCU's 4 KB, as or_usb.bat reads them (for usb/or_dump.py)
        FILE *fp = fopen(f, "wb");
        for (int o = 0; o < 0x1000; o += 2) { uint16_t v = pi_word(o); fputc(v >> 8, fp); fputc(v & 0xFF, fp); }
        fclose(fp);
    }
    printf("6. clear, and a console reset turns it off\n");
    cread(W + 0xA402);
    check(reg(35) == 0 && reg(27) == 0, "cleared", reg(35), 0);
    t->sys_rst = 1; t->rst = 1; tick(); tick(); t->sys_rst = 0; t->rst = 0; idle(4);   // (map_ordbg: rst = map_rst | sys_rst)
    check(!t->on && reg(0) == 0xEEEE, "off after the reset", t->on, 0);
    check((pi_word(36) & 0xFF) == 1, "MCU: one console reset counted", pi_word(36), 1);

    printf("%s: %d checks, %d failed (seed %u, sample %d clocks)\n", fails ? "FAIL" : "PASS", checks, fails, seed, TBSAMPLE);
    delete t;
    return fails ? 1 : 0;
}
