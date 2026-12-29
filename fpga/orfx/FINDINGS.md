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
  **(Two of them did not hold on the console. "The console wins a memory from the pins" is wrong for a memory the
  core writes: run 10. "Answers come from the pins" is wrong for an answer faster than a ROM: run 11's blinking
  pixels. From kit 12 the core's memories are its own, their pins from registers, and every answer is a register
  that changes 80 ns or more after the address - "Run 11: blinking pixels" below.)**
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

- **No stray tile and no lasting speck in any scene of the owner's videos**: the SRAM's pins from registers were the
  cure for those. (Written first as "no speck" from frames looked at as a whole. **Wrong: single words of the
  picture were still wrong for a frame at a time - the owner saw pixels blinking and filmed them close up. The next
  section.**)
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

## Run 11: blinking pixels (the owner's close-up videos read pixel by pixel, 12 Nov) -> kit 12, the V9 disc

**What the owner saw:** on the start line, pixels blinking - many of them, always in the same places.

**How it was read** (`fpga/orfx/tools/blink_video.py`; a phone filming the TV, 1920 x 1080, 30 frames a second, a
game pixel about 7 x 8 camera pixels): 60 frames of a still scene, each registered to the middle one (the phone
drifts 2-8 pixels a frame: without this every edge "changes"), the camera's picture mapped onto the game's 320 x
224 pixels (features matched against the PC bench's picture of the same scene), then every game pixel's colour in
every frame against its median. Looking at frames by eye, or differencing unregistered frames, shows nothing of
this - the first two attempts did exactly that and found nothing.

**What it shows** (kit 10's core, the V7 disc, plain pictures; two views of the start line, 4 s in all):
- The wrong pixels come **in pairs: one 16-bit word of the picture**, wrong in the frame buffer for one picture
  (two video frames: the game ran at 15), right again in the next. Not single pixels, not groups of 16 (an SH2
  cache line), not parts of a sprite.
- **Always the same few places**: picture words 0x5277, 0x5A7A/7B/7F, 0x5E76/77/7A/7B/7F, 0x7276/77/7A/7B/7F,
  0x767F (lines 131, 144, 151, 183, 189; word = y x 160 + x / 2) - words 0x276-0x27F of every 1,024, in five of
  the twelve such places in view. Lines 151 and 183 (0x1400 words apart) were always wrong together, at the same
  one of those five words; about every second picture had one. Nothing anywhere else in 2 x 21,000 pixels
  (the palms' dither flips with the registration: one channel by ~60 - not the console; the script marks it).
- The wrong colours are colours of the scene, not the same one each time at a place.
- The game's own art has white dots in the palms and the START letters (Cannonball's picture has them too): those
  do not blink.

**What that means.** Words at fixed places, with everything else right: not the renderer (its picture is the
model's, bit for bit, in 1,500 frames of Verilator), not the SRAM's pins (that was run 10: stray writes stay until
the word is drawn again), not the SH2's cache (lines of 16 bytes). It is single reads of the cart going wrong where
the slave's copy and the master's own cart reads (its program runs from the cart) take turns on the bus - the
scene is still, so both do the same thing at the same place in every frame, give or take a few words.
**Taken from that, not measured (the console cannot be probed):** when the bus passes from one SH2 to the other,
the address moves on at about the moment the first one's data is taken. A ROM keeps its data for tens of ns after
an address change. Kit 10/11's answer did not: the picture came straight from a 10 ns SRAM at the console's
address pins, and the core stopped answering the moment the address left its area.
The Verilator bench has that bus now (`EARLY`, on in every run: the address moves on 40 ns before the data is
taken, to another read anywhere): **kit 11's core gives another word in 149,481 of 200,000 picture reads.**

**Kit 12 (the core) - every answer from a register, and held:**
- A picture word: when the synchronised address has been the same 2 clocks, the core's SRAM channel reads it (first
  in line) into the answer register; it is there 140-200 ns after the address (a 32X cart read from an SH2 is 8 of
  its clocks, 348 ns: hardware manual 1.12) and stays until the next word is. The colours, the line table and the
  status go through the same register (taken once the address was the same 4 clocks).
- The core drives the data pins from 4 clocks after an address came into its area until 4 clocks after one left
  (CE and OE gate the pins at once): **the data never changes less than 80 ns after the address did.** The bench:
  0 changes with the address moving on 40, 60, 80 and 100 ns early (TRAP HOLD), the latest answer 200 ns (TRAP
  LATE at 260).
- **Nothing asynchronous at a memory's pins any more**: the SRAM and the second PSRAM are the core's alone, their
  pins from its registers (the console's address no longer reaches the SRAM; the block RAMs are read at the
  synchronised address - an M9K can lose its contents to an address changing at its clock edge).
- A side effect worth having: the SRAM is the core's between the console's words, not only between its bursts -
  **with the slave copying a whole plain picture the core draws a frame in 20.1 ms on average instead of 29.5**
  (Verilator, COPY=12, the same 24 frames; worst 24.9 against 34.2).
- The PSRAM read: the address and OE 7 clocks, the data taken at the 7th (it was taken at the 5th, then 2 clocks of
  watching for the console): the same time a word, 40 ns more for the data.
- The picture's sum: the output unit adds the picture's words up (two words a 32-bit number, modulo 2^32) into line
  table words 226-227, flags bit 2. Status bit 5 = kit 12.

**The V9 disc (the game) - nothing read from the core is believed unchecked:**
- The slave reads the picture through the cache-through address (no cache lines, no purge), adds it up and
  compares with the core's sum: a wrong copy is counted and the picture read again (3 times at most; still wrong:
  not shown, the last picture stays). **The second status line ends in `E<n>/<m>`: the copies read wrong so far,
  and the pictures wrong three times running (9 = 9 or more).** With kit 12 it should stay E0/0. E counting alone:
  the bus still gives wrong words now and then and the game heals them. The second number counting: the same wrong
  words every time - the picture in the core's SRAM is not what the core drew.
- The line table, the colours and every status word the game decides on are read until two reads agree.
- The debug core's values: NOT DRAWN's high byte = pictures read wrong, STATE's high byte = reads made again.
- An older core with V9: no sum (flags bit 2 is 0), nothing compared, the pictures as before.

**Checked:** PC bench 1,200 frames equal to Cannonball, the sums right as the slave adds them. Verilator: plain and
run-length pictures, every fault (words lost, read twice, strays, the slave copying), the address moving on early:
every picture, line table and sum equal to the model's; 0 SRAM pin traps, 0 hold traps. ares: 30 FPS, the right
picture, E0; with `ARES_ORFX_FAULT=pic=30000,st=300` (wrong words on purpose) the picture is the clean run's pixel
for pixel at 29-30 FPS and the line shows E241/0 (241 copies read again, none shown wrong) - the V8 disc shows the
wrong pixels there, as the console did (`pic=300`: 6,516 pixels of the frame checked). Y at P4-P7 (pipe bit 2): the
slave also reads the frame buffer back after its copy and the line shows `F<n>`, the pages that did not read back
as written - the 32X's side of the copy, for the case that pixels blink with E0.
**Not yet run on the console.**

Verilator runs behind this (each: every picture, line table, sum and colour equal to the model's, 0 SRAM pin
traps, 0 hold traps, the latest picture word 200 ns after its address): plain pictures 60 frames (1.5 M picture
words through the console); run-length 60 frames with every fault, the address moving on 60 ns early, the data
taken at 260 ns; 150 frames run-length with every fault and the slave copying (4.7 M words); 150 frames plain with
strays, glitches and repeats (2.5 M words); the address moving on 80 and 100 ns early.
**Kit 12's core, built by the owner (12 Nov 09:44, Quartus 25.1std):** `disc\mega-pro.rbf` md5
**ce861f950b9a0f8d0575c6fa738555e0** from `orfx_core.sv` 7f0c5c28... and `map_orfx.sv` 24d71ffc...; 9,624 logic
elements (62 %), 342,976 memory bits (66 %), every slack positive (worst setup 1.814 ns at slow 85C, worst hold
0.138 ns at fast 0C). The V9 disc (66558ac1...) was put on the owner's PC and never burned: V10 replaced it the
same morning ("30 FPS: the game's own time"). V10: `disc\OR_CD32X_EDCD14_V10.bin` 935fe24a..., `.cue`
cacf903c...; the launcher `EDCD_OR_CD32X_EDCD14_V10.32X` 7fe430a2... (the same bytes as V8's and V9's: the
program is on the disc).

**For the next AI:**
- A video of the TV is evidence only after registration to the game's pixels. "I looked at the frames and saw
  nothing" is not a finding.
- **A core's answer to the console must have a ROM's manners: nothing changes on the data pins for 80 ns after
  the address changes** - register the answer, hold the drive. The fastest path on the cart is the one that
  shows what the bus does between two readers. krikzz's own mappers answer from a 70 ns PSRAM and get this for
  free; a core that answers from registers, block RAM or SRAM does not.
- **Whatever the game reads from the cart and acts on needs a check the game makes** (a sum, two reads agreeing):
  the commands had one from V6 on, the picture had none until V9.

## 30 FPS: the game's own time (12 Nov, ares at the console's timing) -> the V10 disc

The console held 15 FPS in the race (run 11) and the status line said logic + send = 30-40 ms. V8/V9 cut the
copy; that was not all of it. **Where the rest went was found without the console:** ares with
`ARES_32X_TIMING=console` (the costs measured on the owner's console, both SH2s on one bus) shows this game's
logic at 15-19 ms a tick - the console's own 17-21 - and `ares-headless --profile <frame>:<file>` gives the SH2
clocks of every block, which `sh-elf-nm` turns into time a function.

**What the profile of the race showed (V9, per picture):**

| | ms | what |
|---|---|---|
| the status rows (`overlay_rle`) | **5.2** | both text rows built pixel by pixel into every picture - the instrument itself |
| `diff()` (sprite and road memory against their shadows) | **5.5** | word by word, 40 SH2 cycles a word where the road's memory changes - more than sending all 3,072 words would cost |
| `HWRoad::read_road_control` + `hwsprites::swap` | 1.6 a tick | Cannonball swaps the two halves of each memory word by word |
| the stream itself (`fx_putn`) | 2.3 | ~1 us a word |
| logic | 15-19 | |

Logic 18.7 + send 9.6 looked like 28 ms of 33; with the rows it was 34, a picture every 4 vblanks. **The status
lines that were there to measure the frame rate were the largest single cost of the frame.** The loop had timers
for the parts expected to be slow (logic, send, the waits) and none for the rest.

**V10 (the game):**
- The status rows are drawn into a page only when their text changes (once a second; one row a picture at most):
  16 line-table words a picture, 0.2 ms instead of 5.2.
- `diff()` compares blocks of 16 words, 32 bits at a time, and sends the blocks that differ: 1.1 ms instead of
  5.5; about 20 % more words in the stream (a few unchanged ones ride along), a tenth of the pieces.
- The two memories change halves by their pointers (`#ifdef CD32X` in hwroad and hwsprites): 1.6 ms a tick less.
  The pictures of 1,500 frames are the same as before the change, file for file.
- Z now steps the status lines: the usual two, then the upper one as **`PAD TOP OVL FLP PAL`** (ms a picture: the
  Sub-CPU talk of a tick, the wait for a tick to come due, the status rows, the wait for the flip - the slack -
  and the colours with SHOW), then none.

**In ares at the console's timing, the same race, the same 7 moments:**

| | FPS | logic | send | status rows | slack before the flip |
|---|---|---|---|---|---|
| V9 | 30, 15, 21, 15, 15, 29, 15 | 15.3-18.9 | 8.2-10.0 | 5.2 | - |
| V10 | **30 at all 7** | 13.7-17.6 | 4.8-8.0 | 0.2 | 6.4-10.5 ms |

ares' default timing: logic 8.2, send 2.3 (V9: 9.6 and 5.9). Checked on V10: the game's picture the same as V9's
pixel for pixel (only the status rows differ); wrong words on purpose (`pic=30000,st=300`): the picture right,
`E244/9`; words lost and doubled: the picture right at 30 FPS; Z off, P1 (plain) and P5 (plain, the frame buffer
read back: `F 0/0`) as they should be.
**The console decides**: ares' timing is a model fitted to other games; 6 ms of slack there is not a promise.

**For the next AI:**
- Before a console run that is about speed: `ARES_32X_TIMING=console`, the race, `--profile`, the list by
  function. Three of the four largest items here were not game logic and were invisible on the status line.
- Time the whole loop, not the parts you suspect: whatever is left over needs a name (the `PAD TOP OVL FLP PAL`
  line). And an instrument's own cost belongs in the measurement.

## Kit 13 + the V11 disc: the two memories nothing checked (12 Nov)

After kit 12 every word that crosses the cart bus is checked (the commands by gap, sum and count; the picture by
its sum; status, line table and colours by two reads). Two memories were left that only the core reads, so no
check on the bus sees them: **the graphics in the second PSRAM** (a wrong word is a wrong sprite or tile pixel,
for the whole run) and **tile RAM in the SRAM** (a stray write stays until the game writes that word again - run
10's stray tiles were such words).

**The core (kit 13, status bit 6): `SUM k`** (`0x7000 | k`; like GO only straight after a right CHECK, so its unit
is SYNC, CHECK of nothing, SUM). The core adds the memory up through the same read paths the renderer uses:
`k` 0-15 a page of tile RAM (2,048 words; 0.3 ms with the console reading the picture meanwhile), `k` 16 the
graphics (688,128 words at 10 clocks: 138 ms). The sum is a picture's kind (two words a 32-bit number, the first
the high half). Status words 16-17 (0x3D3020, 0x3D3022) hold it; word 18 says which `k` (bits 15-11) and how many
sums were made (bits 10-0), so the game knows this very sum was made and not an older one read.

**The game (V11), only when the core says it can:**
- before the first picture: `orfx_gfx_sum` over OUTRUN.PAK's sprites, tiles and road in the cart (the road packed
  as the core has it; 0.3 s) against `SUM 16`; a second round when they differ. No change to the launcher: its
  bytes are V8's.
- every 8th picture: straight after a frame's units have gone (the core's tile RAM is the game's then) the game
  adds up one page of its own; when the core is idle again, before the next stream, it asks for that page's sum.
  Different: the page is marked to be sent again, whole, with this frame. All 16 pages in 4 s at 30 FPS; about
  half a millisecond every 8th picture (an estimate: 1,024 additions and the core's 0.3 ms).
- the status rows: the lower one ends in `K` (every sum right so far) or `!`; after a wrong one the upper row is
  `GFX OK|<the core's>/<the game's>|NO SUM  TILE <pages wrong> P<the last page> L<sums not made>` every other
  second. Its two numbers were made narrower for the mark (`FPGA` and `RL`/`PL`: 5 digits).

**Checked:**
- PC (`fx_host`, 3,600 frames): after every frame all 16 pages of the game's tile RAM add up to the model's - with
  words lost and read twice too (`FX_FAULT=gap=400,pair=1500,dup=50`: 28,003 units failed and sent again) - so
  the dirty marks miss nothing; 449 pages asked through the stream, none wrong; the graphics' sum from the pack
  equals the model's of its copy (`6023cefa` for the owner's pack).
- Verilator (kit 13's core): the sums equal the model's for every page and the graphics, with the console reading
  the picture meanwhile, at 13, 15 and 16 clocks, with words lost, read twice, glitches and strays; **one bit
  turned over** in the SRAM's or the PSRAM's model shows in the sum every time; a SUM unit with words lost on
  purpose (`SUMDROP=1`: 26 sent again) never gives an old sum for a new one. Pictures, line tables, hold and SRAM
  pin traps as kit 12.
- ares (the model as kit 13, the console's timing, the race): `K`, 30 FPS; `tile=200`: all 10 bits found, their
  pages sent again (`GFX OK TILE 10 PC L 0`, `!`); `gfx=1`: `GFX 6013CEFA/6023CEFA`; everything at once
  (`gap=400,pair=3000,dup=50,st=300,pic=30000,tile=150`): 27-29 FPS, the tile pages found, `L 0`;
  `ARES_ORFX_KIT=12`: no SUM sent, no mark, 30 FPS.
- **Not yet: the console; kit 13's core is not built** (the owner's build_orfx.bat; kit 12's had 1.8 ns of setup
  slack - the report says whether the added counter and adder fit).

A sum that differs says a memory is wrong, not why. The graphics: the same two numbers at every start = the
contents (the file, the load); the core's number changing = the core's reads of the PSRAM (7 clocks). Tile RAM:
`P` always the same page, or pages wrong right after heavy drawing = look at the SRAM channel (console reads
going before the core's writes).

## V12: the scores and the settings kept (12 Nov)

`Config::save_scores` was empty: every power-on began with the arcade's table. **Where they go: the Sega CD's own
backup RAM, through the stack's commands as they are** (56 load, 57 a word out, 58 a word in, 59 save; BootCamp
docs/03) - no change to the stack, the launcher or the core. The file is `CANNONBALL_` (the name
`edcd/build_edcd.sh` already set in its copy of `game_files.h`), 64 blocks: half of the console's 8 KB, the
stack's fixed size. Dracula X CD32X keeps its saves the same way (its docs/118).

Why not the EverDrive's battery RAM (bank 31): it needs the launcher built with a save entry, the listener's
bank-31 route, a command the stack does not have (`sdcard/`'s 74 / 75, or the ports' 61 / 62) and both SH2s parked
off the cart for every write (BootCamp docs/12, ledger section 16) - a change to the stack's copy, which is the
owner's to ask for. And the shared cart's 16 save pieces all have owners (ledger section 5). No new command
number or save piece is taken; the ledger's row for 56 / 59 (section 3) lists each game's file name, and
`CANNONBALL_` belongs there once the console has kept a score.

- **The record** (147 words of the Sub-CPU's buffer): `OR` `S1`, the payload's length, the 20 scores (score,
  initials, map tiles, time), the options window's settings (TIME, TRAFFIC, the gear, the attract mode's track),
  the payload's FNV-1a. A file that is not ours, or not whole, is left alone and the arcade's table stays.
- **Read once**, at the engine's start (`Outrun::boot` -> `Config::load_scores` -> `cb_load_scores`, main_32x.cpp
  `CB_SAVE`). **Written** when a new score's initials are in and when the options window closes - only if something
  differs from what was last read or written, so no file is made by looking at the window.
- **The options window says what happened** (the row under the settings): `READ FROM SEGA CD RAM`, `NONE KEPT YET`,
  `KEPT IN SEGA CD RAM`, `NOT KEPT: THE SEGA CD'S RAM SAID NO` (no room for 64 blocks, or the RAM not formatted:
  the Sega CD's own screen shows and clears it), `NOT KEPT: THE SEGA CD DID NOT ANSWER`. Codes `4B71`-`4B75`.
- On with the EverDrive build only (`CB_SAVE` = `CB_EDCD`): the first build's stack is OpenLara's byte for byte,
  and its 56 / 59 would write OpenLara's file.

**Checked in ares** (the console's timing, the model as kit 13): a setting changed in the window - `KEPT`; the
next power-on with that backup RAM - the setting back, `READ`; the file as written holds the arcade's 20 scores
(5,000,000 `YU.` ... 1,000,000), read out of ares' backup RAM image; the same file with the first score made
9,876,540 `CLD` (and its sum made right) - `1. 9876540 CLD` on the attract mode's BEST OUTRUNNERS; with one bit
wrong - the arcade's table. 30 FPS and `K` through all of it; with `tile=300` beside it, the pages found as before.
**Not checked: a score entered by playing** (the table's last place is 1,000,000) - it is the same write as the
window's. **Not on the console.** SuperTux's backup RAM saves never worked on the owner's console (BootCamp
docs/03) and nobody found out why: the window's row is there to say which case it is.

**Found on the way: the status rows' clock could go back 45 ms.** One screenshot in a few hundred showed
`W.FPGA4008634.6`. `now()` reads the watchdog's count and the interrupt's overflow counter; when the count wrapped
an instruction or two before the read, the interrupt had not counted it yet and that reading was 256 ticks early:
one wait came out negative. `now()` now reads the timer's overflow flag with the count. Numbers only - nothing in
the game uses that clock - but a wrong number on the instrument is a wrong finding waiting to be made.

## V18: what Cannonball has and the port did not (20 Nov, the owner: "Add all missing")

| Missing before | V18 |
|---|---|
| The arcade's sound program: engine note, traffic passing, tyre squeal, crowd (2 loops), waves, safety zone, voices, crashes | `port/32x/pwm_sound.cpp`: Cannonball's OSound (unchanged) + a SegaPCM mixer on the **slave**, DMA 1 interrupt, out of the 32X **PWM** (OpenLara's console-proven SFX-2 way). 16 kHz, one 128-sample block per OSound tick (125 Hz), the PWM at 32 kHz. The FM effects (signals, checkpoint ding, beeps, coin) stay on the Sega CD's PCM pack; the music stays on CD; the music commands never reach OSound |
| Time Trial | options window: TIME TRIAL < stage >, LAPS 1-5, TRAFFIC 0-8; Cannonball's own mode (MODE_TTRIAL, booted as its TTrial does); the best lap per stage kept with the settings |
| Continuous mode (15 stages) | CONTINUOUS, its TRAFFIC 0-8; back to the arcade's mode at its attract mode (the arcade's score table reloaded: the continuous game's are not kept) |
| Course choice | COURSE < ARCADE / PROTOTYPE BEACH / JAPANESE >; Japanese only when `tools/pack_outrun.py` finds its eight program ROMs (pack version 3, sections 8-9) |
| Handling, car colour | GRIPPY TYRES, OFF-ROAD, BUMPER, TURBO, CAR COLOUR (5) |
| Controls | STEERING SPEED, PEDAL SPEED 1-9 (at once) |
| Engine switches | ATTRACT VIEWS (new/arcade), OBJECTS (enhanced/arcade), ARCADE BUGS (fixed/kept), TIMER (arcade/fixed) |

The save record is 'S2' (165 payload words: V12's 142, then the options and the 15 best laps); an 'S1' record is read.
Checked: the PC (`CB_SOUND_WAV=x.wav ./cb_host`: sound in the attract mode and the race, peaks 30-105 of the
PWM's 357 at >>8); ares at console timing (`ARES_PWM_LOG=1`: the PWM moves in the race, 6-8 channels on, the
engine pitch follows; TIME TRIAL from the window: music select, TIME TO BEAT, the lap timer; CONTINUOUS starts a
race). Not on the console. Not possible on the 32X: widescreen, hi-res, 60 fps, the cabinet's motor and diagnostics.

## V15: the scores and the settings on the EverDrive's SD card (13 Nov, at the owner's request)

The game never writes the card. It writes the cart's battery RAM (bank 31), and the EverDrive's menu keeps
that RAM on the card as `MEGA/gamedata/EDCD_OUTRUN/bram.srm` (the folder is the launcher's file name), when
the game is left for the menu. Three conditions, all in the build now:

| What | Where |
|---|---|
| The launcher's header declares save RAM (`RA` at 0x1B0) | `edcd/build_edcd.sh`: `EDCD_SAVE=1` |
| The Sub-CPU has the bank-31 commands 74 (out) / 75 (in) | the BootCamp's `sdcard/` kit, merged into the build's copy of the stack (`merge_sdsave.py`, `SDSAVE=1`); `stack/` itself untouched |
| The launcher's name is the same for every version | `disc/EDCD_OUTRUN.32X` (the same bytes as `EDCD_<NAME>.32X`) |

The game (`port/32x/main_32x.cpp`): the 147-word record of V12, unchanged. At start-up it asks 75 with
COMM2 = 0x8000 ("is the bank there?"). Yes: load = 75 (piece 0 -> the Sub-CPU's buffer) then 147 x 57;
save = 147 x 58 then 74 (buffer -> piece 0, read back by the 68000, COMM12 = 0x201). No (4 MB cart, 16MB-PCB):
the Sega CD's backup RAM as in V12. During 74 / 75 the slave is parked (COMM4 0x7A60) and the master waits in
SDRAM: an SH2 cart read with RV = 1 returns garbage on the EverDrive. Options window, row 20:
`SCORES+SETTINGS: READ FROM THE SD CARD`, `SD CARD: NO SCORES KEPT YET`, `KEPT: ON THE SD CARD AT THE ED MENU`,
`NOT KEPT: THE SD CARD COPY FAILED`.

Bank 31 is not the core's: krikzz's `map_ssf.sv` sends bank 31 to `bram` (`mem_ce` 2), the orfx core owns
rom1 (banks 16-30) and the SRAM. ares's ROM1_READ trap fired on bank 31; that was the model's mistake, fixed.

Checked in ares only (kit 13 model, console timing): a setting changed -> `KEPT: ON THE SD CARD AT THE ED MENU`;
power off and on with the same cart RAM -> `READ FROM THE SD CARD`, the setting is back; 30 FPS, `K`, no traps.
Not checked: the console, and the EverDrive's menu writing `bram.srm`. Console test: change a setting, reset
to the EverDrive menu, power off, start again; then `MEGA/gamedata/EDCD_OUTRUN/bram.srm` has a new date.

## Run 12 (13 Nov, the owner's videos and photos): the V12 disc ran on an old core -> V13 says so

The owner built kit 13 (09:54, `1e851f9d`, 238,815 bytes; 9,887 LEs, worst setup slack 2.898 ns, worst hold
0.129 ns), burned V12 and filmed the attract mode and a race: stray pixels as before, 15-20 FPS.

**What the screen says** (the one video with the status rows in view, read at eight moments across its 24 s -
all the same - and the owner's three photos; the other seven videos are close-ups above the rows):
`SEND .. W.FPGA 0.0 W.COPY 2.5-5.7 E 0/0` over `FPS 19-20 LOGIC 18-20 FPGA .. P0 PL35840` and then a grey block
where ` K` belongs. `PL` = plain pictures: the core's status has no bit 3. No `K`: no bit 6 (the block is the road
showing through - the row was 38 characters long). Both bits are constants in kit 11's and kit 13's status
register, so **the core that answered is kit 10 or older**: the mega-pro.rbf beside the launcher on the SD card
was still the one of run 11. Neither kit 12 nor kit 13 has run on the console yet.

**Checked:** the V12 disc in ares with `ARES_ORFX_KIT=10` (new: the model's status without bits 3, 5, 6) gives the
same two rows to the character, grey block included.

So the stray pixels are run 11's (a kit 10 core's answers follow the pins), `E 0/0` means nothing (a kit 10 core
gives no sum to compare), and 15-20 FPS is the plain picture's 35,840 words a copy.

**The stray pixels, frame by frame** (`tools/rows_video.py`: the video with the status rows, frames 380-745; each
frame registered to game pixels by the rows' own text - the game's font laid over it by ECC, 273 of 366 frames
at correlation 0.86 - then every word of lines 150-207 compared with the frames two before and two after):
single 16-bit words wrong for one picture, at **fixed places**:

| line | x | picture word | times in 273 frames |
|---|---|---|---|
| 205 | 12, 14 | 0x8026, 0x8027 | 10 |
| 205 | 28, 30 | 0x802E, 0x802F | seen in the strips and in the wide shot |
| 205 | 40, 44, 46 | 0x8034, 0x8036, 0x8037 | 22 |
| 205 | 108, 216 | 0x8056, 0x808C | a few |
| 202 | 116, 118 | **0x7E7A, 0x7E7B** | 6 |
| 183 | 44 | **0x7276** | 1 |

The last three are words of run 11's own list. The colours are no neighbour's (white, cyan, pink, orange on
grey road): data of another access. On line 205 they sit 8 words apart (the 4th long of the slave's 4-long
read) - the read just before the slave turns to the frame buffer and the master takes the cart. The same fault
as run 11, measured; it is what kit 12's held answers and the picture's sum are for. The other seven videos are
close-ups with no edge or row to measure from: looked through, not measured.

**The owner says the SD card holds the new mega-pro.rbf.** What answered on the console had no status bits 3, 5,
6, which kit 13's RTL has as constants (and the bench reads). Not settled from here which file the EverDrive
loaded (the launcher is the same file since V8: any older copy of it on the card starts the new disc, with the
core beside that copy). **V14 does not depend on the answer:**
- the game asks an unknown core for a SUM all the same: a core that makes it is kit 13 whatever its status said;
- **a picture from a core without sums is verified by the game itself**: every line copied, read a second time,
  the two sums compared, the line again when they differ (`E` counts) - twice the reads, a clean picture;
- the upper row says `LOADED FPGA CORE IS OLD: KIT 1<n>, WANT 13` every other second.
ares: kit 10 with a wrong word in 20,000 (`pic=20000`): 2,062 given wrong, E 634 -> 745, no speck, 15-16 FPS
(30 without the second read: the price on an old core); kit 13: `RL .. K`, 30 FPS, as before.

**No effects on the console** (the owner, 13 Nov): only the CD music. ares with `ARES_PCM_LOG=1` (new) shows the
game asking and the PCM chip switched on - GET READY, the start lights' beeps - so the game's side is there; why
the console's chip stays silent is open (12 effects were loaded there, run 1). The port has 12 one-shot effects
(3 voices, beeps, checkpoint, crashes, rebound, coin); the engine, the tyres and the crowd were never in it. Nothing new was learned about
kit 12 / 13 - except that **ares at the console's timing shows 30 FPS for those plain pictures where the console
shows 19-20** (W.COPY 0.9 ms against 2.5-5.7): its model of two SH2s on one cart bus is too kind, and its
"30 FPS" for run-length pictures is not a forecast.

**What was missing: nothing on the screen named the core.** The game adapts to whatever answers - right for an
old core on purpose, wrong when the old core is there by mistake. **V13**: the game works out the core's kit from
what it says it can do (13 SUM, 12 the picture's sum, 11 run-length pictures, 10 none); older than the disc was
made for -> the upper status row reads `OLD FPGA CORE ON SD: COPY MEGA-PRO.RBF <kit's last digit>` every other
second, and the lower row ends in `-` (never a gap: `K`, `!` or `-`). ares: `ARES_ORFX_KIT=10`, `=12`, none -
the message with 0, with 2, no message and `K`.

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
| **hold trap** | the bench: "TRAP HOLD" (`EARLY=n` clocks, 2 unless given), FAIL if any | the core's answer changing when the console's address moves on before the data is taken (the two SH2s taking turns on the cart bus) | kit 11's core: 3 reads of 4 = run 11's blinking pixels |
| late trap | the bench: "TRAP LATE"; the latest answer printed | a picture word later than 260 ns after its address (the console takes it at ~320) | kit 12: 200 ns |
| **the picture's sum** | the core (line table words 226-227, flags bit 2); the slave SH2 (`slave_fx_copy`); the status line's `E<n>`; debug value NOT DRAWN's high byte | a picture word that arrived wrong: counted, the picture read again (3 times at most) | ares `pic=N` |
| two reads agreeing | the game (`fx_rd2`, `fx_lt2`, the colours); debug value STATE's high byte | a status, line table or colour word that arrived wrong | ares `st=N` |
| **the core's kit** (V13) | the game at its start (status bits 3, 5, 6); the status rows: `OLD FPGA CORE ON SD: COPY MEGA-PRO.RBF <n>` every other second, `-` at the end of the lower row | a core older than the disc was made for - an old mega-pro.rbf beside the launcher (run 12: a whole console run spent on kit 10 by mistake) | ares `ARES_ORFX_KIT=10`, `11`, `12` |
| **the graphics' sum** (kit 13, V11) | the core (`SUM 16`: its PSRAM as it reads it, status words 16-18); the game before the first picture (`fx_gfx_check`, against its own sum of OUTRUN.PAK); the status rows: `!` and `GFX <the core's>/<the game's>` | a word of the core's graphics wrong - loaded wrong, or read wrong by the core (the two sums the same at every start: the contents; changing: the read) | ares `gfx=1` |
| **tile RAM's sums** (kit 13, V11) | the core (`SUM 0-15`: a page of its SRAM); the game every 8th picture (`fx_sum`, against its own tile RAM when nothing waits to be sent); the status rows: `!` and `TILE <pages> P<the last>` | a word of tile RAM in the SRAM that is not the game's (a stray write, a lost bit): counted, the page sent again | ares `tile=N`; the bench turns a bit over |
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
ARES_ORFX_FAULT=dup=N,gap=N,pair=N,slow=K,hang=F,pic=N,st=N,tile=N,gfx=1
                                   (pic: a word of the picture, colours or line table arrives as another, 1 in N -
                                    run 11's blinking pixels; st: a status word with a bit wrong; tile: every N
                                    frames a bit of the core's tile RAM turns over; gfx: a bit of its graphics)
ARES_ORFX_KIT=12                   (the core without SUM: what a V11 disc meets on a kit 12 rbf)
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

0. **Kit 13's mega-pro.rbf on the SD card** (`disc\mega-pro.rbf`, 238,815 bytes, 13 Nov), beside the launcher, over
   the old one; then the V12 or V13 disc. The lower status row must read `RL` and end in `K`.
1. **Kit 12 + the V10 disc on the console**: is the blinking gone, what does `E<n>/<m>` say, the FPS in the race
   (P0 run-length; Y steps the pipe; Z once: the loop's other parts, FLP = the slack). `E` counting with kit 12 = the bus still gives wrong words (the game heals
   them): then the hold is too short or the cause is another. Blinking with E0/0 = the fault is after the read:
   Y to P4 (the frame buffer read back) and `F<n>` says whether the frame buffer holds what was written.
2. 30 FPS in the race: V10 holds it in ares at the console's timing with 6-10 ms to spare. If the console is still
   short, the status line's parts say where: logic (OSprites::do_sprite and the road's routines are its largest
   functions; they run from the cart, 348 ns a word on a cache miss), the stream (~1 us a word in `fx_putn`), the
   wait for the core or the copy.
3. A guard in the core against garbage sprites (a cap on words a sprite line, the same in the model).
4. The status lines off unless asked for (Z shows them), once the speed is settled.
5. Kit 13 (SUM) built by the owner and run with the V11 disc: the lower status row must end in `K`.
6. The V12 disc's saves on the console: change a setting in the options window (START held in a race), close it,
   open it again - the row under the settings must read `KEPT IN SEGA CD RAM`; power off and on - `READ FROM SEGA
   CD RAM` and the setting as left. `SAID NO` = the Sega CD's RAM has no room for 64 blocks or is not formatted
   (its own screen: the RAM's free blocks). If the Sega CD's RAM cannot be used at all, the next place is the
   EverDrive's bank 31 - a change to the stack's copy and the launcher, for the owner to ask for.

## V23 on the console (22 Nov, the owner's videos 1156-1160 and PXL_20261122_195610475): 8 FPS with the panel up

Checkpoints work (the owner). All five videos have the debug core's panel up (X), which makes every picture plain:
`PL35840`, not run-length. Read off the screen, a second apart over a minute:

| | read |
|---|---|
| FPS | 8-9 (6-11 at the extremes) |
| FR (the debug core's frame time) | 116.8 ms average, min 29.8, max 1310.7 |
| LOGIC (a game tick) | 17.1-22.1 ms; two ticks a picture |
| SEND | 5.3-8.0 ms |
| W.FPGA | 0.0-0.2 ms: the core is never what we wait for |
| W.COPY | 45.2-53.9 ms: the slave's copy, after the logic and the send |
| E | 823 -> 946 in 15 s: about 8 a second at 8 FPS - nearly every picture read wrong once, copied again whole |

The slave's copy of a picture is the frame: about 35,840 words from the cart, again for each wrong sum (E), and
again from the frame buffer (V17's check, every copy). V12 on the console with plain pictures and none of these
(kit 10's core, no sum): FPS 19-20, W.COPY 2.5-5.7. Since then the slave also mixes the arcade's sound (V18: the PCM
samples read from the cart, 16,000 a second per channel).

V24: the frame buffer check only with pipe bit 2 again (the stray pixels were a hardware fault, fixed by the owner).
Next to measure, panel off (X) with the status rows on (Z): FPS, W.COPY and E on run-length pictures; then V22N
(no 32X sound) the same way, to see what the slave's mixing costs and whether the wrong reads come with it.

## V24 on the console (22 Nov, videos 1163-1169, status rows on, run-length pictures): wrong reads are the frame rate

Read off the rows, a second apart, 396 s: `W.FPGA 0.0` throughout; LOGIC 17.6-21 ms in the race (10-13 in light
attract scenes), SEND 3-9.6 ms; E goes up 30-60 a second at 9,000-word pictures, 90-130 a second at 30,000+ (the
stone arches), and the pictures-not-shown count stands at its cap (`/9`). FPS: 28-30 where the picture is under
~5,000 words (E +1-3 a second), 17-25 at 8-13,000, 2-14 at 25-35,000. About one word in 10,000 read from the cart
by the slave arrives wrong; one wrong word had the whole picture copied again, three wrong copies had it dropped.
The pictures themselves, a frame a second from all eight videos: no stray pixels, no missing tiles.

ares, `ARES_ORFX_FAULT=pic=10000`, the same race: V24 FPS 16 / 12 / 9, `E../9` (the console's figures); **V25**
(the picture read a second time and compared with the frame buffer, differing longs read until two reads agree,
then the sum again) FPS 27 / 20 / 20, `E../0`, the picture the same pixel for pixel.

Not known: why the slave's reads go wrong (both SH2s on the cart at once; V18's sound interrupt reads samples from
the cart in the middle of a copy; the console's bus). V22N (no 32X sound) with the rows on would say whether the
sound is part of it. The other 30 FPS limit is the game's own: LOGIC 18-20 + SEND 8 leaves 5 ms of a 33.3 ms frame.

## V22N on the console (22 Nov, videos 1170-1176): the wrong reads are not the 32X sound's

The disc without the slave's sound, rows on, 386 s, a frame a second: E +40-60 a second at 8-13,000-word pictures
(FPS 14-28), the arches at 30-35,000 words FPS 4-13 with W.COPY 17-37 ms, light scenes 28-30 with E +0-2; `/9`
throughout. The same figures as V24 with the sound. So the sound interrupt is not what makes the slave's reads go
wrong; what is left: both SH2s on the cart at once, or the console's bus. Pictures: nothing stray, nothing missing.

## V25 on the console (22 Nov, videos 1177-1182) and kit 14: the picture read ahead

V25 (the repair in place): pictures not shown `/1` where V24 stood at its cap - but FPS 16-22 in the race as
before, W.COPY 6-10 ms (V24: 3-6), E +30-40 a second at 20 FPS: nearly every first copy has a wrong word, and
the second read costs what the whole copy did. The repair stops the drops; it cannot make the copy cheap. The
reads themselves have to come right.

**What is taken from it (not measured: the console's bus cannot be probed).** Kit 12 put the picture's answer in
a register 140-200 ns after the address (2 clocks steady, 3 of SRAM read), for a read the 32X manual gives 348 ns.
About a word in 10,000 is wrong at the slave all the same, with the sound and without (V22N), on every picture
size: the answer is not always there when the slave takes it. Kit 10's direct path (20-30 ns) had only the
bus-turn words wrong (run 11).

**Kit 14 (status bit 7; the lower status row ends in `F`):** after a console word the SRAM channel reads the
next picture word (before the core's own reads) into `pf_q`; when that address has been the same 2 clocks, `q`
takes `pf_q` at once - the answer 80 ns after the address for a copy in order, no SRAM read in between. Another
address: the read as before (140-200 ns); one such word leaves `pf_q` (the other SH2's turn on the bus), the
second in a row moves the read-ahead after it. A SHOW drops `pf_q`, and so does a write of the word it holds.
The hold rule is kept: no answer changes sooner than 80 ns after its address.

Verilator: the pictures equal to the model's through the console's reads; a copy in order with nothing between
(`NOCON=1 EARLY=0`): 87.4 % of the words there at 80 ns, 12.5 % at 120 (the first of each 8 after /OE went up),
none later. (Two hours went on a bench binary that was not the new RTL: `make ... | tail -0` kills make.)

Also measured (ares, console timing, the race): a tick's 18 ms = road 6.1-6.8, sprite copy 3.8, level objects
3.2-3.7, traffic 1.1, Ferrari 0.5; the road's = x (curves, offsets) 1.4-2.3, h-scroll out 1.2, colours 0.7,
y set-up 0.5, road data 0.5, blit 0.4. The road object's code in SDRAM instead of the cart: 0.6 ms less.
V26: these on the status rows (Z twice; alternating with PAD/TOP/OVL).

## Kit 14 on the console (22 Nov 16:30, the owner's build `eb4b6b06`, V26, video PXL_20261123_003036770)

Every slack positive (worst setup 2.834 ns, worst hold 0.156 ns). The lower row ends in `F`. 83 s, a frame a
second: **`E 0/0` from the first second to the last** (V25: +30-40 a second), W.COPY 0.0 in the race and 1-5 ms
only at 24-32,000-word pictures (the arches), **FPS 30** through the race, 25-27 for a second or two in the
arches (one second at 14); LOGIC 17-20, SEND 6-9. The wrong words were the answer coming late; read ahead, it is
there. In the arches the picture has blocks and sky-coloured gaps between the stones: Cannonball's own renderer
draws the same on the PC (`CB_START_LEVEL=9 cb_host_ai`), so they are the game's, not the core's or the rows'.

## V29-V30 (23 Nov): the cart without the disc - the program in the launcher, MD+ for the music

V29: the BootCamp's PACKED-1 (ledger section 35): `GAME.32X` in the launcher's bank 8 (`PROGBANK=8`,
`tools/or_sdpack.py`), nothing of the program read from the disc. ares, with the disc: the race as before.

V30: MD+. krikzz's `mapper/lib_base/mdp.sv` is in the core as built (`topcfg.sv`: `MDP_ON`; `audio_out.sv`, the DAC
pins): cart 0x3F7FA = 0xCD54 opens its registers, 0x3F7FE takes a command, 0x3F7F6/8 read "RATE"; `cfg.fea_mdp`
(the EverDrive's OS sets it) turns it on. 0x3F0000-0x3FFFFF is neither orfx's (0x380000-0x3DFFFF) nor ordbg's
(0x3E0000-0x3EFFFF). No stack change: the stack's command 61 copies the Sub-CPU's 4 KB buffer to cart
0x3F0000 + piece x 4 KB with RV = 1; piece 7 ends in the two words (58 puts them: words 0x7FD and 0x7FF). The
build has `M1WORDS=1` now (the copy in words: a register write is one word). The game: `mdpProbe()` at start
(`MD+: THE MUSIC FROM THE SD CARD` / `MD+: NOT THERE - THE MUSIC FROM THE CD`, STATE 4B41 / 4B40); with MD+
the music is 0x12tt (the disc's track numbers) and 0x1300, never a CD command.
ares has no MD+: `NOT THERE`, the CD's music as before. **Not known, the console's to say:** whether the
EverDrive's OS turns MD+ on for a `.32X` with `EDCD_OUTRUN.cue` beside it, whether the cart's sound comes through
the 32X, whether the 68000's write with RV = 1 reaches the registers, and the SD-card save with `M1WORDS=1`.

**23 Nov, later: V30-V32's MD+ never reached the registers - my misreading.** `mdp.sv` compares `addr[21:0]` with
`'h3F7FA`: cart **0x03F7FA** (window 0), not 0x3F7xxx. V30/V31 wrote 0x3F7FFA, V32 0x3F77FA (ares, `ed.ram`). ares
showed `1 1 0000 0000 0000 0000` before V31 went to the console, which showed the same: that run should not have
been asked for. What it takes: a 68000 write on the bus at 0x03F7FA / 0x03F7FE with RV = 1 - no stack command does
that (MODE1-3 routes window-0 writes through window 1, another bus address), so a listener routine in the build's
copy of the stack, behind a switch, with a ledger entry. Not known: whether such a write reaches the cart with the
32X on (the kit's 25 Oct note: writes at the cart's first bytes did not land), and whether the OS turns MD+ on.

**V33 (23 Nov): the MD+ words on the bus at their own address.** `tools/merge_mdp.py` (run by `edcd/build_edcd.sh` on
the build's copy of the stack, `MDP=1 M1MDP=1`): Sub-CPU command 103 (COMM2 = the MD+ command; the 68000 copies
CD54, 0000, command to cart 0x03F7FA; COMM12 = 0x4D50) and a listener route (`hw_md.s`: a copy at cart 0x03F7FA goes
straight out with RV = 1, not through window 1). ares (`ARES_W0_LOG=1`, new): `W0 write 03f7fa = cd54`, `03f7fc =
0000`, `03f7fe = 1300`; its model drops them (the 25 Oct console note), so `NOT THERE` there, the race and the CD's
music as before. The start screen's line: command ok, 103's answer, 0x03F7F6, 0x03F7F8 ("5241 5445" = MD+ open),
0x03F7FA, 0x03F7FE. The ledger entry for 103 is still to be written.

**V33 on the console (23 Nov 16:30): MD+ answers.** With the Sega CD attached: `MD+: THE MUSIC FROM THE SD CARD`,
`1 4D50 5241 5445 CD54 0000` - the 68000's write at cart 0x03F7FA with RV = 1 reaches the cart on a 32X, the
EverDrive's OS has MD+ on for a .32X with its .cue beside it (the owner's names: `OutRun_MD+_MEDPro_v33.*`), and the
game runs with the drive's lid open. Without the Sega CD: the launcher's blue screen.

**V34: no Sega CD.** `tools/merge_nocd.py` (the copy's `edboot/edcd_md.s`): where the launcher found no Sega CD it
now copies a 68000 program to work RAM that does the Sub-CPU's and the listener's part for this game (the start,
commands 48, 52, 38, 53, 56-59, 74, 75, 103). ares, a 32X and the EverDrive alone (`--machine 32x --game <launcher>
--ramcart-type everdrive`, the frontend changed to allow it without a disc): the start screens, the pad, the race at
30 FPS, the MD+ words on the bus. With the disc as before. Missing without the Sega CD: its PCM chip's effects
(signals, checkpoint chime, beeps, coin) and the boot picture. Not run: the save bank through the new program.

**V34 on the console (23 Nov): the game runs with no Sega CD** (the owner: "that works"). V35: the boot picture in
the launcher (bank 8 + 0x60000, `ORSP`), drawn by the game; the loading text screens are not drawn at all (a stop
still shows its red text screen). V36: the MD+ command is **105** - 103 and 104 were TPSG's and CDFADE's in the
ledger (sections 36, 38), which the build's pinned copy of the manuals did not have yet; ledger section 40.

**V38 (24 Nov): MD+ first, the Sega CD only without it.** The owner: V36 with the Sega CD attached went to the disc and
stopped black, though MD+ played the music. As Mega Man X CD32X (its docs/15, `crt0.s`): the launcher opens MD+ and
reads "RATE" (RV = 1, from work RAM) before it looks for the Sega CD; with MD+ the Sega CD is never started (its start
writes 0xA12000, which puts MD+ in its Mega-CD mode - Mega Man X's note) and the game runs on the 68000 program of
`merge_nocd.py`; without MD+ the Sega CD and its disc as before. Command 105 waits (~1 ms) while 0x03F7FE reads
non-zero, as Mega Man X's `mdp_send`. ares, three ways: Sega CD + disc + `.cue` (MD+, no Sub-CPU: the same frames as
no Sega CD), Sega CD + disc without a `.cue` (the CD's start and audio), no Sega CD + `.cue` (MD+).

**V39 (29 Dec): two players over the link cable.** The owner: "Add two player support over the serial link cable. The
D32XR project has code". docs/LINK_CABLE.md. No change to the core (kit 14). ares only when written.

**V40 (29 Dec):** the options window's title is "OutRun 32X MDFX" (the owner's words). The other player's flipped car has
the flip's palette (V39 gave it a wheel's). **A scan for missing graphics** (the owner: "there might be some when the car
crashes"): `fx_host` over five routes, 33,000 frames, the demo driver and its crashes: 0 pixels differ from Cannonball's
renderer, no colour without a slot. `CB_SCAN=1 cb_host` over ten runs, 3.7 million sprites, 44 crashes: none left out
for want of room (111 at most of 123), 35 with nothing in them, the nine looked at each a single blank line of a far object
at the picture's edge. The car is not drawn in the demo's in-car view, crashes included: the engine's own rule.

**V41 / kit 15 (29 Dec): the FM effects from the FPGA; the scores without a Sega CD.** The owner: "Without the Sega CD, the
sounds from its PCM chip are missing: signals, checkpoint chime, beeps and coin - add these using the FPGA" and "Saving high
scores and settings without the Sega CD was never tested - use the SDFX method to save to the SD card".

- **The effects** (`model/orfx_snd.h` the definition, `rtl/orfx_snd.sv`): the arcade's own renders (`tools/sfx_render`),
  44,100 Hz, 16-bit stereo, uncompressed, in the second PSRAM at cart 0x950000 (`tools/or_sdpack.py`, 982 KB with this ROM
  set); one console read of 0x3D3A00 + 2c starts one (c = volume << 3 | effect), four voices. The sound's words come through
  the renderer's PSRAM channel when the renderer asks for none. Status word 2 bit 11 says kit 15, word 19 what plays.
  The game (`main_32x.cpp` fxSound) uses it whenever the core is kit 15, Sega CD or not; an older core: as before.
- **With MD+** krikzz's `everdrive.sv` sends MD+'s sound alone to the DAC. `mapper/everdrive.sv` is his file with that line
  changed: MD+'s and the mapper's added, held at 16 bits. His own file is not touched; only this project builds with ours.
- Volume 31 of 16 (x 1.94): the renders peak at 0.12-0.35 of the range, the music near all of it. `FX_SND_VOL`.
- Verilator (`sim/`): 57 frames, sampled at 13 and at 16 clocks: 0 pictures differ, 52,087 and 52,093 sound frames all equal
  to the model's with 2,000 commands among the drawing; a sound frame is ready 199 clocks after its tick at the latest (of
  1,134). The cost to a picture with the voices nearly always playing: 19.14 ms on average, kit 14 18.62 (this stream).
- ares (`orfx15`): the start signals are in its recorded sound, at their places, at the gain set. The checkpoint chime, the
  beeps and the coin were not reached in a run. The sum with MD+ in `everdrive.sv` is not simulated; the whole
  project was only read through by Verilator's checker (nothing wrong in our files).
- **The scores**: MD+ and the MCU's file commands exclude each other (SDCard-DeepStorage medpro, 4b), so a file on the card
  cannot be written while MD+ plays the music. The way is DOOM32X_SDFX's PRO one: the save bank (31), which the
  EverDrive's OS keeps on the card. The launcher declares the save RAM and `merge_nocd.py`'s 74 / 75 do it; no code change
  was needed. ares, no Sega CD: a setting changed - `KEPT: ON THE SD CARD AT THE ED MENU`; started again with that save -
  `READ FROM THE SD CARD`, the setting as left.
- **Built by the owner, 29 Dec 13:20** (Quartus 25.1): 10,901 LEs (71 %), 342,976 memory bits, 14 multiplier elements, every
  slack positive (worst setup 2.646 ns, worst hold 0.113 ns); `mega-pro.rbf` 246,237 bytes, md5
  `0f8b69d449220284b746729d5de83b6a`. Quartus' warning about a constant at `orfx_snd.sv` line 39 (-32768) is harmless: the
  bits are right. **Not on the console yet.**

## Kit 15 on the console (29 Dec 13:26, the owner's video, V41): noise in place of the effects -> kit 16, V42

The owner: "The new sounds are not correct". The recording has bursts of noise at each effect's moment, each as long as its
effect. Compared with the cart's own bytes: the core played the right number of frames from **the address with its upper 7
bits gone** (0x000040 for 0x150040, 0x008E4C for 0x1C8E4C): the sprites' graphics. Correlation 0.60-0.63 for all four, the
checkpoint's too (0.05 with the real effect).
- **Why**: `orfx_snd.sv` wrote an address register (an array of four) in two goes, upper bits then lower. Verilator does
  what that says. Quartus' log: `RAM logic ... v_at is uninferred due to inappropriate RAM size`: it took the array for a
  RAM, then made registers of it, and the second write took the upper bits with it. `v_left`, written the same way but
  cleared by reset, was not taken for a RAM and was right.
- **Rule**: an array of registers is written an element at a time, whole; `ramstyle = "logic"`; cleared by reset. After a
  build, the log is read for `uninferred` on our own arrays.
- **Kit 16**: that. Status word 19 begins 0xB (kit 15: 0xA). The bench as kit 15's: 0 pictures and 0 of 104,180 sound frames
  differ. V42 plays the effects with kit 16 only; with kit 15 they are silent.
- The rest of the video: 30 FPS, run-length, until the pad's Y at 0:50 chose P1 (plain pictures, 35,840 words): 17-20 FPS from
  there. `E` 36 -> 50 in four and a half minutes, the second number 0: 50 pictures read again, none shown wrong; it stands
  still in the race and counts at the race's start and end. (Kit 14's run of 22 Nov: 0/0, in the race.) A setting kept:
  `KEPT: ON THE SD CARD AT THE ED MENU` on the console; the reading back is not in the video.
- **Built by the owner, 29 Dec 13:45**: 10,948 LEs (71 %), every slack positive (the tightest 0.154 ns), 247,224 bytes, md5
  `17b6fce05a48c62ed7c9ae0c2d492bd8`. Quartus no longer names our arrays as RAMs, and its report has the four addresses as 21
  bits each, whole. **Not on the console yet.**

## Kit 16 / V42 on the console (29 Dec 14:55, the owner's video, 121 s): the effects are right

The owner: "Sounds good to me". Against the cart's own bytes: SIGNAL1 at 10.19 and 11.23 s (correlation 0.74, 0.69), SIGNAL2 at
12.27 (0.82), the checkpoint chime at 92.4-93.6 (0.51); the addresses without their upper bits, kit 15's fault: 0.05 at most. The
beeps and the coin were not asked for in this run.
- The picture: 3,165 pictures looked through for one that differs from both its neighbours where those agree: only scenery at
  speed and the road's bumps. 28-30 a second through stage 1.
- The stone arches of stage 2: 12-20 a second for 13 s, the car stopped and starting again inside them. In ares (everdrive
  timing), V38 and V42 with the same buttons: 16-26 and 20-26 a second there, the same moments. Not new; kit 14's run (V26)
  went through at speed: 25-27, one second at 14.
- Not in the video: the settings read back after switching off.
