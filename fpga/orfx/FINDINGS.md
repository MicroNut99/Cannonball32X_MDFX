# fpga/orfx – findings (for the next AI: read this before touching the renderer core)

The log of what was found while making OutRun CD32X's FPGA renderer, newest last. What the core is and its files:
[README.md](README.md). The definition of what it draws: [model/orfx.h](model/orfx.h), [model/orfx.c](model/orfx.c).

## Why a renderer core (11 Nov 2026)

- The game on the SH2s alone, on the owner's console (USB runs 1-2, the debug core `fpga/ordbg`): **6 FPS**. A
  race frame is 118 ms of drawing (sprites 78 ms, tiles 32, road 13) and 17-18 ms of game logic. Even a perfect
  split over both SH2s cannot reach 30 FPS: the SH2s read the graphics off the cart at ~340 ns a word.
- So the FPGA draws the whole picture (Cannonball's `video.cpp` order: road background, tile layers 1 and 0, road,
  sprites priority 3, text) a line at a time into its SRAM, as 8-bit 32X palette slots; the master SH2 runs the
  game and sends each frame's video state; the slave copies the finished picture into the frame buffer.
- The owner's rule, said plainly after the debug core alone was delivered: when the FPGA is asked for, it is for
  the speed. A debug core is a tool, not the deliverable.

## The model and the PC bench

- `port/orfx/fx_host` (the game from OUTRUN.PAK with a scripted pad) runs the SH2's sender, feeds the C model and
  compares its 13-bit pixels with Cannonball's own renderer: **3,600 frames, every pixel equal**.
- Workload (the worst frame of 3,600): sprite words 25K, sprite nibbles 203K, sprite pixels 81K, tile words 19K,
  road words 18K. Stream: 1,375 words a frame on average; the first frame 42K (all of tile RAM); a stage change
  ~39K.
- Cannonball keeps the last frame where no layer draws; the core starts each line at 0. No frame of the 3,600
  showed the difference.

## The RTL

- Rules that held (from README-FPGA-FINDINGS, Rayman CD32X, Metal Slug CD32X): the console always wins a memory
  (from the pins, at once); an engine access the console overlapped is done again; answers come from the pins
  (a multiplexer, or block RAM addressed by them); commands are reads.
- **Every block RAM's read address combinational from the current state** (data in the next state). A first draft
  set the addresses in registers: two clocks of latency, wrong data. Fixed before any test; noted because it is
  the easy mistake.
- **Quartus is the judge of names declared after use**: Verilator accepted a multiplexer that used signals declared
  further down; Quartus would not. The console's answer multiplexer is at the end of `orfx_core.sv` for that.
- **Block RAM**: the EP4CE15 has 56 M9K. krikzz's base takes ~14, the debug recorder 8 (its 64-bit rings use 2
  each). The first build needed 57 (Quartus: "needs more than 56 RAM locations"). The 8K pixel->slot table (8 M9K)
  went: every pixel's colour goes through the colour hash, which gives the same slot. Now 324,032 bits (63 %).
  Count M9K by shape, not bits: 4096 x 15 is 8 M9K, 32 x 64 is 2.
- Speed (Verilator, the attract mode, 51 frames): first draft 29 ms a frame. Then: a frame's sprite list built
  once (during the table clear) instead of scanning 128 entries a line; the next sprite word fetched while the
  current one is drawn; each tile row's 41 map words cached (they repeat 8 lines): **19 ms**. Merging the nibble
  step into the pixel clock gained 0.5 ms (the sprite fetch is the limit: 14 clocks a 32-bit word, 5 + 2 a read).
  Over 1,500 frames with the race: 13.7 ms average, 26 ms worst.
- Verilator bench (`sim/`): the PC bench's stream through the console's pins (reads 17 clocks, /OE held across
  back-to-back reads), the console reading the shown picture while the core draws, the data taken 40/60/80 ns
  into a read, the PSRAM giving garbage unless the address was steady 4 clocks. Every picture checked.
- Quartus 25.1 Lite (owner's PC): V4 core 7,970 LEs, worst hold slack 0.114 ns; V5 core 8,429 LEs, 0.146 ns.

## The console (Mega EverDrive PRO, USB from Linux; the reports are or_runN_out.zip)

- **Run 4 (V4 disc, core 603205ec, 11 Nov 17:30):** the core came up, the game found it (`4B60` at 24.2 s) and
  the FPGA drew the first **56 frames at ~15-20 FPS** (frame marks 47-67 ms apart; the SH2s alone: 166 ms). At
  28.9 s the core stayed busy past the game's 0.5 s timeout: `4B6E`, the SH2s took over at 6 FPS. Nothing in
  that run says why.
- **What the console's bus does** (the debug core's trail, runs 1-4): reads are ~17 clocks (340 ns) apart in cache
  line bursts, /OE held low across them; and **the address bus shows other addresses for ~2 clocks (40 ns) now
  and then** (`R w7 3F10xx ... -2 clk` in the trail, between words of one cache line). A detector that takes an
  address steady 2 clocks sees those as reads. ares has none of this.
- The likely failure of run 4 (not proven): a command word taken twice or a stray address taken as a command
  word: the stream goes out of step, data is read as commands, a GO is lost or garbage reaches the sprite RAM, and
  a garbage sprite can read 65,536 words a line for 256 lines - seconds of drawing. ares with words dropped on
  purpose (below) shows the out-of-step half of this at once.
- **V5** (the answer): commands taken only after the address was steady 4 clocks (80 ns); a 0-3 count in A18-A17
  (the command window moved to 0x300000, 512 KB): a word read twice is dropped, a gap counted; the core's state
  words (status +0x10-0x1F) posted to the debug core when it stops (`4BF0` and the words after it); the repeats
  and gaps reported every second. Verilator with repeats and 40 ns glitches injected: 1,500 frames exact, 40,692
  repeats dropped, no gap.
- **Run 5 (V5 disc, core e3352ae4, 11 Nov 18:14): the core never came up.** For 2 minutes the MCU's reads of the
  mapper (edlink memrd 0x1830000) were all zero (run 4: the debug core's ID after ~5 s). The build was clean, the
  files the right ones, the size fine (DraculaX's cores of ~290 KB load). **The screen was black**: the console did
  not reach the launcher - the FPGA was running no working design (neither the core nor krikzz's mapper). Open:
  run 4's kit again decides between "the V5 core does not start / stops the bus" and "the cart was in a bad state".

- **Run 5 was the cart's state, not the core**: run 6 (the same kit 6, V5 core e3352ae4, after a power-off) came
  up. The game found the core (`4B60` at 23.0 s) and stayed on it the whole run: 15 FPS, no fallback, no word read
  twice, no gap; game logic 18.9 ms a tick, the stream 15.8 ms a frame (2,082 words: 7.6 us a word - slow), never
  a wait for the core or the copy. **But the screen was mostly black and frozen (the music played)**, and the core's
  "last frame time" read 0 all run: either the core never drew a frame, or the console's reads of the status words
  past the first two (and so of the colours) come back 0. The console's own reads cannot tell these apart.
- So the core's state now goes to the debug core by wire: registers 80-95, which the MCU reads over USB (edlink
  memrd 0x1830000 + 0xA0) without the console: frames drawn, words taken / twice / gaps, GO and SHOW done, lines
  out, the renderer's state and line, the queue, SRAM words written and read, PSRAM words read, the console's
  picture reads. `or_poll.py` prints them every poll ("FPGA: ..."), `or_dump.py` in the report.
- Lesson for any core: **give the MCU a view of the core's internals from the start**. A protocol that only the
  console can query is blind exactly when the console's reads are what fails.

- **Run 7 (kit 7, 11 Nov):** the boot stalled before the game: the 68000 sat in its vblank loop (cart reads only at
  0x2AE-0x2B2), waiting for the CD. Not the core: a power-off and a new start got past it (run 8). Noted because a
  stall there looks like a core fault from the poll alone.
- **Run 8 (kit 7, 11 Nov): the console's reads of cart window 6 (0x300000-0x37FFFF) never reach the cart.** The debug
  core counted 0 accesses of window 6 in the whole run while the game sent its stream there (V5's command window):
  the core never got a command, so it never drew (runs 5-6's black screen). Window 7 (0x380000-0x3FFFFF) works.
  The game itself ran at **30 FPS** with the copy path and pacing: logic 18.9 ms a tick, the stream 10.5 ms a frame;
  the picture was garbage (dark blue, white dots) because the core had drawn nothing into it.
- **Run 8 also showed a packing bug in the debug words**: the flags word was 18 bits wide, so every word above it in
  the 256-bit `dbg` bus was shifted. Each word is now exactly 16 bits; count the widths of a concatenation that feeds
  fixed slots.

## V6: the command stream made safe against the console's bus (11 Nov 2026)

What a lost or doubled word did in V4-V5: the decoder went out of step, data was taken as commands, garbage reached
the memories (and a garbage sprite can draw for seconds). V6 makes every loss detectable and harmless:

1. **Back in window 7, with A17 as a toggle**: a word is a read at 0x380000 + T*0x20000 + 2*a, T alternating, 1
   first after the key or a SYNC.
2. **Scrambled**: a = w ^ k, k += 0x9E37 before each word (0 after the key or a SYNC). Without it a lost word followed
   by an equal one (runs of zeros in tile RAM) looked like a read seen twice and went unseen: the PC bench lost the
   whole first frame that way. With it, same T and same address = the read seen twice (dropped); same T and another
   address = a word lost (**a gap**).
3. **Units**: SYNC (a read of 0x3D3C00), words, CHECK (0x6000, then the sum, then the count of the SELECT/DATA words
   and their words). A gap makes the core ignore the rest of the unit.
4. **The writes wait**: a unit's writes (256 at most, one M9K) are made only after its right CHECK. A unit out of step
   (two words lost together, a lost SYNC) writes nothing. So every failure has one answer: send that unit again.
5. **GO only straight after a right CHECK**, in a unit that has not failed. SHOW and LOAD only as the first word after
   a SYNC, so a data word out of step is never taken as one.
6. **The game reads every unit's verdict back** (status bit 9 = the unit failed, bit 10 = it had a gap, word 7 = the
   CHECKs done, word 3 = frames drawn) and resends a wrong unit, up to 32 times (then `4B6C`: the SH2s draw). A frame
   = its changed memories in units of 256 words, then its own unit (registers, CHECK, GO); a wrong frame unit is just
   not drawn, and the next frame comes (port/orfx/orfx_send.cpp).

Checked:
- **PC bench** (`FX_FAULT=gap=N,pair=N,dup=N`, random): 1,500 frames, every drawn frame equal to Cannonball's pixels,
  with a word in 2,000 lost (11 frames not drawn), in 300 lost (47 not drawn), pairs lost 1 in 1,500, 1 in 40 read
  twice, all three at once. At 1 word in 150 lost a unit is wrong 32 times and the game gives up: that bus would be
  broken anyway.
- **Verilator** (the RTL, the same stream unit by unit, the verdict read through the console's pins): lost words,
  lost pairs, reads seen twice, 40 ns address glitches, sampled at 40/60/80 ns: every picture equal to the model.
  The long run (1,500 frames, the race included, all four faults at once): **every picture equal**; 1,491 words
  lost on purpose, 47,655 reads seen twice dropped, 972 units wrong and 1,057 sent again; the core 13.7 ms a frame
  on average, 25.8 ms the worst.

- **ares** (V6 disc, 4,800 frames each, 11 Nov): no faults - no trap, 29-30 FPS, the right picture; `gap=2000` -
  only SEQ_GAP (1,804, each unit resent), the right picture at 29-30 FPS (V5 with the same fault: a black screen);
  `pair=1500,dup=30` - the right picture at 30 FPS; its BAD_OP / DATA_OVERRUN lines are units out of step being
  decoded, each dropped at its CHECK (UNIT_WRONG): nothing of them written. (A first run also showed 60
  WORD_WHILE_BUSY: ares checked "busy" before seeing that an injected repeat of a GO was a repeat - an ares fault,
  fixed.)
- **ares, `ARES_EDP_USB=period=3000,len=2048,at=0x1ff800`** (a USB read of chip 0 every 3 s, as DraculaX's kit did):
  **OutRun froze** in the attract mode (the frame count stopped at 0x051F, the music went on) after 1,656 console reads
  got the MCU's word. The same freeze DraculaX CD32X had on the console: the rule below is not optional.

## Run 9 (kit 8: V6 disc, core cb575fba, 11 Nov 23:16): the commands arrive; the renderer stuck in its 3rd frame

- **V6's stream works on the console**: 15,136 words taken, none read twice, no unit wrong, no MCU access. The core
  drew 2 frames and started the 3rd (GO 3, SHOW 2).
- **It stopped at line 163 of the 3rd frame**, for good: renderer state 42 (R_SW: waiting for a sprite word), the
  sprite fetcher waiting for its second PSRAM word (sf_ph 3), **the PSRAM channel idle** and no word on the way; the
  PSRAM read count stood still for 20 s. After 2 s the game posted `4B6E` and the SH2s drew (6 FPS).
- By the RTL that state cannot be reached (every request gives one answer), and 1,500 frames in Verilator - with
  random sprite graphics too - never reach it. The 3rd frame is the first one drawn **while the console reads the
  picture**. The cause is not proven. What was wrong by construction: the two memory channels decided "busy / again
  / done" on the console's pins themselves (`con_r`, `con_s` = the pin OR its synchronised copies): **an asynchronous
  signal into several registers of one decision** - each can take it differently, leaving a channel idle with its
  answer never given. Changed for kit 9:
  1. the channels decide on the 2-flip-flop copies only (the pins still switch the memory's bus at once);
  2. a PSRAM request made while the channel is busy is kept (p_pend), as the SRAM channel always did;
  3. the sprite fetcher asks again when it waits and nothing is on the way (counted: "requests asked again");
  4. **a watchdog**: the renderer 21 ms in one state at one line hands the line on as it is and goes on; the first
     bite's state and line are kept for the report ("WATCHDOG" in the poll line).
- Rule for any core: **an asynchronous input goes through two flip-flops before any state machine reads it, and
  every wait has a way out that is counted.** The pin itself only for what must follow the pin (the bus mux).

## Run 10 (kit 9: V6 disc, core da4db833, 12 Nov 00:16): the FPGA draws the game on the console

- **1,534 frames drawn by the core, no unit wrong, no request asked again, no watchdog bite, no MCU access.** The
  owner: "it looks and plays really great". So run 9's stop was the channels deciding on the console's pins
  (the asking-again and the watchdog never had to act).
- **15 FPS in the race, 30 only in the light scenes** (the poll: frames 67 ms apart from 26 s to 93 s). The stream
  took 12-23 ms a frame (the owner's videos: SEND 9.3 ms at 118 words, 23.5 ms at 2,233): with 17-21 ms of logic a
  tick that is over one frame (33.3 ms); then two ticks are due each frame, 2 x 20 + 12 > 50 ms, and the game can
  never catch up: **it sits at 15 FPS until the scene gets light**. Two causes of the slow stream: (1) every word
  went through three calls (orfx_send's out() -> a pointer -> fx_put, statics in memory): ~120 SH2 cycles a word,
  the same in ares (11.4 ms); (2) the slave's copy of the picture runs at the same time and both SH2s share the
  cart bus (ares has no such contention: the ~9 ms that do not depend on the word count).
  V7: the data words go through one loop in SDRAM with everything in registers (`fx_putn`): ares 11.4 -> 6.3 ms.
  And, to measure on the console, **Y cycles the "pipe"** (shown as P0-P3 on the status line and in the poll's
  "game:" line): bit 0 the slave copies cache-through, a long word at a time (the master waits for 2 cart reads at
  most, not for a cache line of 8); bit 1 the stream and GO go before the copy starts.
- **Stray tiles in the sky and specks in the picture** (the owner's videos; never in ares or the bench's pictures).
  The stray tiles stay where they are and scroll with the layer: tile RAM itself (in the SRAM) is wrong. Cause:
  **the SRAM's pins followed pic_rd itself** - when the console came to read the picture (or pic_rd's decode
  glitched, as it does whenever the console's address changes with /OE low) the address, the data and WE of the SRAM
  all changed at that moment. A core write caught there has its address changing while WE is on, and an SRAM writes
  wherever the address goes: tile codes landed in other cells of tile RAM, pixels in other places of the picture.
  The bench's pictures were right all along because its SRAM is ideal; a new **SRAM pin trap** in the bench (the
  address must not change in the clock before, during or after a clock with WE) counted **77,476** such moments in
  12 frames. Kit 10's core: nothing asynchronous reaches the SRAM's pins. pic_rd goes into a flip-flop; WE is cut
  by it at once, the address goes to the console a clock later and stays 4 clocks past pic_rd's end, WE returns a
  clock after the address. The bench: 0 traps, every picture equal, with lost words, strays of the console's address
  through the picture's range (STRAY=1) and the whole picture copied while the core draws (COPY=50: +2 ms a frame).
  The long run (600 frames, lost words, pairs, doubles, glitches and strays at once): 0 traps, every picture equal.
  The console's first word of a burst is 20-40 ns later for it: about 70 ns from the read's start with the pins'
  delays and a fast SRAM (the core's own 60 ns reads and 40 ns writes work on the console, so the SRAM is a fast
  part); krikzz's own mapper answers from a 70 ns PSRAM (95 ns and more) and every game runs on it. If the console
  did take it sooner, kit 10 would show a wrong pixel pair at the start of every 16 pixels: the thing to look for.
  Kit 10's core (3889131a): 9,357 LEs, worst hold slack 0.137 ns, no setup slack negative.
- V7's sender puts a whole unit together in a buffer and sends it with one call (the pieces' SELECT, address and
  DATA words went one by one through the slow path: a frame has a hundred pieces).
- Rule for any core that shares a memory with the console: **the memory's address and WE come from registers, in
  an order (WE off, then the address; the address, then WE on); "the console wins at once from the pins" is right
  for a memory the core only reads, and wrong for one it writes.** And a bench with ideal memories proves the logic,
  not the pins: give the bench the memory's own rules as traps.

## Run 11 (kit 10's core 3889131a, V7 disc, started from the SD card, 12 Nov 02:26): the picture clean, still 15 FPS

- **No stray tile, no speck, in any scene of the owner's videos**: the SRAM's pins from registers were the cure. And
  no wrong pixels every 16: the console takes the picture's first word of a burst late enough (20-40 ns more).
- **Still 15 FPS in the race** (P0): SEND 7.8 ms at 228 words, 15.1 at 2,440 (7 ms that do not depend on the
  words + 3.3 us a word), and **the logic went from 17-21 ms to 22-27 ms a tick**. The stream got shorter, so the
  slave's copy of the picture now runs into the next tick's logic - and slows it. **The 32X has one bus for both
  SH2s** (the cart, the SDRAM, the frame buffer): the slave copying 35,840 words from the cart and writing them to
  the frame buffer keeps that bus busy for ~17 ms a frame, and everything the master does outside its 4 KB cache
  waits behind it. Logic + stream + copy is ~38 ms of work that only partly overlaps: over one frame, whatever the
  order. (ares has no shared bus: 30 FPS there. README-FPGA-FINDINGS section 7, item 2.)
- **V8 / kit 11: the picture as the 32X's run length mode.** The core's output unit also makes runs
  ((pixels - 1) << 8 | slot; a run ends where the slot changes, at 256 pixels, at the line's end) and a line table
  (0x3D2400: each line's first word, the words in all, flags); GO + 2 asks for it. The slave copies those words and
  writes the frame buffer's line table; the master sets the display's mode when the page comes in. Measured on the
  PC over 3,600 frames of the game: **11,300 words a frame on average, 22,008 the most, against 35,840** - a third
  of the bus time, and of the core's SRAM writes. A picture over 35,840 words is flagged and not shown (none seen).
  The status rows are their own run-length lines; the debug panel and the options window use plain pages
  (`fx_plain_screen`). Y: P0 run-length, P1 plain, P2/P3 the same with the stream before the copy.
  The PC bench decodes every run-length picture against the slots (3,375 frames equal); Verilator: 400 frames with
  every fault (375 run-length), the line table read through the console, 0 SRAM pin traps; ares shows it through the
  32X's own run length mode: the right picture, "wait copy" 0.
- An old core with the V8 disc: status bit 3 is 0, the game asks for plain pictures as before.
- Kit 11's core (a18b59fc, built 12 Nov 03:10): 9,529 LEs, 342,976 memory bits, worst hold slack 0.122 ns, no
  setup slack negative. Not yet run on the console.

## Traps: what catches a fault, in the core, the game, ares and the scripts

| Trap | Where | What it catches | Seen |
|---|---|---|---|
| a gap (same A17, another address) | the core (`orfx_core.sv`, the queue writer) | a word lost on the bus: the unit is dropped, status bit 10 | V6 benches |
| CHECK sum + count | the core | a unit out of step without a gap (two words lost, a SYNC lost): nothing written | V6 benches |
| words read twice | the core, status word 11; registers 80-95 word 3 | the same read seen twice: dropped and counted | V5 Verilator 40,692 |
| units wrong | the core, status word 12; registers word 4; `or_poll.py` "units wrong" | every failed unit | |
| **MCU memory accesses** | the core, registers 80-95 word 15 bits 11-8; `or_poll.py` "!! MCU MEMORY ACCESSES"; `or_dump.py` | the USB side reading or writing the cart's memory while the core is on: it takes the memory from the console and the core (krikzz mem_ctrl; DraculaX CD32X docs/177-178, what froze its v14-v25) | |
| requests asked again / the watchdog | the core, registers 80-95 word 15 (bits 3-0 / 7-4; MCU accesses bits 11-8), word 12 after a bite; `or_poll.py` "!!" | the sprite fetcher waiting with no PSRAM read on the way; the renderer 21 ms in one state (the line handed on, the frame goes on) | run 9: the stop these now catch |
| **SRAM pin trap** | the Verilator bench (`sim/tb_orfx.cpp`): "TRAP SRAM", a count at the end, FAIL if any | the SRAM's address changing in the clock before, during or after a clock with WE (a real SRAM writes wherever the address goes) | kit 9's core: 77,476 in 12 frames = run 10's stray tiles and specks |
| the verdict | the game (`orfx_frame_done`, unit_flush) | a unit or frame that did not arrive whole: sent again / not drawn; `4B6C` after 32 tries | |
| the core stopped / the slave stopped | the game (`fx_idle` 2 s; the copy wait) | `4B6E` / `4B6D`, then `4BF0` and the core's state words posted; the SH2s draw | run 4 |
| ordbg window counts and trail | `fpga/ordbg` (registers 0-79), `or_dump.py` | which cart windows the console reaches, the last accesses | run 8: window 6 never |
| ares `ARES_ORFX_TRAP`, `ARES_ORFX_FAULT` | ares_android board/orfx | see the table in ares' README-CD32X.md ("Error traps and injected faults") | |
| ares `ARES_EDP_USB` | ares_android everdrive-pro.cpp | injects a USB read of the cart's memory during a run (what the console does; ares has no MCU) | |

**The rule from DraculaX CD32X docs/177-178, kept by `or_usb.sh`:** during a run the USB side reads only the
status page at 0x1830000. It never reads the cart's memory (0x0000000-0x17FFFFF): such a read takes the PSRAM chip
from the console and the core, nothing waits and nothing is told. (The kit's last cart read, after the poll, was
removed.)

## ares: traps and faults (ares_android, `fpga/orfx/ares-orfx-model.patch`; the board's `orfx/orfx_board.h`)

ares answers every read at once and has no address glitches: **a green ares run is never a console pass**. So the
model traps what the real core would get wrong, and can inject the console's kinds of faults:

```
ARES_ORFX_TRAP=log|stop|off        (log: "[orfx trap] CODE frame N t=..: what", a summary at the end;
                                    stop: the first fatal trap ends the run with exit code 77)
ARES_ORFX_FAULT=dup=N,gap=N,pair=N,slow=K,hang=F
ARES_EDP_USB=period=P,len=L,at=A,chip=C   (any EverDrive model: a USB read of the cart's memory)
```

| trap | fatal | |
|---|---|---|
| WORD_WHILE_BUSY | yes | a command word while the core draws (the real core queues 1024 and applies them after the frame; the model would at once) |
| SEQ_GAP | yes | a word lost on the bus (its count skips) |
| SEQ_DUP | | a word read twice (dropped, counted) |
| NOT_ON | yes | a command word before the key (after a console reset the core is off) |
| BAD_OP / DATA_OVERRUN | yes | an unknown command, DATA with nothing selected, DATA past the end of a memory |
| SHOW_DRAWING / READ_DRAWING | yes | the buffer being drawn shown or read |
| SLOW / STUCK | / yes | a frame over 33 ms / over 500 ms of core time |
| RUNAWAY | yes | a sprite line over 1024 words (garbage sprite data) |
| SLOTS | | more than 253 colours in a frame |
| ROM1_READ | yes | the console read banks 16-30 while the core is on (it takes the core's PSRAM) |

Checked (V5, 11 Nov): no faults - no trap; `gap=400` - SEQ_GAP at once, then WORD_WHILE_BUSY, BAD_OP,
DATA_OVERRUN, SHOW_DRAWING, READ_DRAWING: **the game does not notice a lost word and goes on with a wrong
stream** (a lost word needs the game to resend: still to do); `hang=100` - the game waits 2 s, posts `4B6E`, the
SH2s draw.

## Getting files to the owner's PC (the device bridge)

- A copy to the PC (device_commit_files) can report "written" and still leave the old file when the staged path
  was used before: **stage each new version under a new name, and check its md5 on the PC afterwards - never in
  the same parallel batch as the copy** (a check sent beside the copy ran before it). Found on 11 Nov when the old
  orfx_core.sv was still on S: after a "written".
- The disc (~225 MB) goes in 25 MB pieces to `_to_delete\parts_vN` and is joined there with cat; its md5 checked.

## To do (in order)

1. Kit 8 (V6 disc + V6 core): does the core draw on the console now that the stream is in window 7? The poll's
   "FPGA:" line: frames, units wrong, MCU accesses (must be 0).
2. A guard in the core against garbage sprites (a cap on words a sprite line, the same in the model) - less urgent
   now that nothing out of step is ever written.
3. Speed: the stream is 7.5 us a word on the console (10.5 ms a frame); the core draws in 7-19 ms; logic 18.9 ms.
   30 FPS needs the stream sent while the core draws the previous frame, and the sprite fetch (14 clocks a word).
