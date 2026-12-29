# fpga/orfx – OutRun CD32X's renderer core for the Mega EverDrive PRO

The FPGA draws OutRun's whole picture; the SH2s run the game and copy the finished picture. On the SH2s alone the
game drew at 6 FPS on the console (118 ms of drawing a frame).

| | |
|---|---|
| `model/orfx.h`, `orfx.c` | the definition: the command stream, the cart windows, the picture a line at a time (road, tiles, road, sprites, text, as Cannonball's video.cpp), the 32X palette slots |
| `../../port/orfx/` | the SH2's sender (dirty marks, diffs) and `fx_host`: the PC bench (the model against Cannonball's renderer) |
| `rtl/orfx_core.sv` | the core; `mapper/map_orfx.sv`: krikzz's map_ssf (unchanged) + the debug recorder (fpga/ordbg) + the core |
| `model/orfx_snd.*`, `rtl/orfx_snd.sv`, `mapper/everdrive.sv` | kit 15: the FM effects, and krikzz's file with one line changed so they mix with MD+ |
| `sim/` | Verilator: fx_host's stream through the console's pins, every picture against the model |
| `quartus/build_orfx.bat` | the build on the owner's PC: `disc\mega-pro.rbf` |
| `ares-orfx-model.patch` | the model in ares_android's EverDrive board (`mega-pro.rbf.ares` = `orfx`), with traps and injected faults: the eleven commits of ares_android's `ordbg-model` branch that make it (its pull request 3), in order |
| `tools/blink_video.py` | a close-up video of the TV read pixel by pixel: which game pixels change in a still scene (how run 11's wrong words were found) |
| [FINDINGS.md](FINDINGS.md) | **what was found, the console runs, the traps: read it first** |

## Checked (11 Nov 2026)

- PC: the model equals Cannonball's own renderer, every pixel of 3,600 frames (attract mode and a race).
- ares (V4, the model): 30 FPS in the race (the SH2s drawing: 6-8).
- Verilator (the core): 1,500 frames (attract mode and the race) equal to the model with the console reading the
  picture while it draws, the console taking its data at 60 and 80 ns: 13.7 ms a frame on average, 26 ms at worst.
- Quartus 25.1std Lite: 7,970 LEs (52 %), 324,032 memory bits, every slack positive (worst setup 2.875 ns, hold
  0.114 ns); rbf md5 `603205ec18dc791354b9a33be5928972`.
- **Not yet: the console.**

## Since then (12 Nov 2026) - the console runs are in FINDINGS.md

Run 10: the FPGA draws the game on the console. Run 11: clean but for single words blinking where the two SH2s
take turns on the cart bus, 15 FPS in the race. **Kit 12 / the V9 disc** (not yet on the console): every answer of
the core from a register that changes 80 ns or more after the address, the memories the core's alone, run-length
pictures (a third of the words to copy), the picture's sum checked by the game (`E<n>/<m>` on the status line).
Verilator: every picture, line table and sum equal to the model's with words lost, read twice, strays, the slave
copying and the address moving on 40-100 ns before the data is taken; a picture word is there 200 ns after its
address at the latest (the 32X allows 348). Kit 12's core built: rbf md5 `ce861f950b9a0f8d0575c6fa738555e0`,
9,624 LEs, every slack positive. **The V10 disc**: 10 ms a picture of the game's own time gone (the status rows
drawn only when their text changes, the stream's compare by blocks, two memory swaps by pointer) - 30 FPS through
the race in ares at the console's timing, where V9 fell to 15.

**Kit 13 / the V11 disc** (not yet on the console; the core not yet built): the last two memories nothing checked.
`SUM` (orfx.h) makes the core add up, as it reads them itself, a page of tile RAM in its SRAM (0.3 ms) or the
graphics in its PSRAM (138 ms). V11 compares the graphics' sum with its own of OUTRUN.PAK before the first picture,
and a page of tile RAM every 8th picture (all 16 in 4 s) with the game's copy; a wrong page is sent again. The lower
status row ends in **`K`** while every sum was right and in **`!`** after a wrong one; the upper row then reads
`GFX <the core's>/<the game's> TILE <pages> P<the last> L<sums not made>` every other second. A kit 12 core has no
SUM (status bit 6): V11 then asks for none and shows no mark; a V10 disc runs on kit 13 as on kit 12.

**Run 12 (13 Nov): the V12 disc ran on the console with a kit 10 core** - the old mega-pro.rbf was still on the SD
card (the status rows: `PL35840`, no `K`). From **V13** the upper row says `OLD FPGA CORE ON SD: COPY MEGA-PRO.RBF`
every other second when the core is older than the disc, and the lower row ends in `K`, `!` or `-`. Kit 12 and
kit 13 have still not run on the console. **V14**: the message is `LOADED FPGA CORE IS OLD: KIT 1<n>, WANT 13`;
the kit is also found by asking for a SUM; and a picture from a core without sums is read twice, line by line,
by the game itself (clean on any core, slower on an old one). The stray words of run 12 measured frame by
frame: FINDINGS, "Run 12".
