# OutRun for Sega CD + 32X (Cannonball CD32X)

OutRun on the **Sega CD32X** with the 4 MB RAM cart, built on Chris White's **Cannonball**
OutRun engine (https://github.com/djyt/cannonball). Same stack as OpenLara CD32X: the game runs
from the RAM cart, the Sega CD loads data and plays the music.

> **No game data is included.** You need your own OutRun **Revision B** arcade ROMs (the
> files listed in `cannonball/roms/roms.txt`). The build converts them for the 32X.
> Music: your own WAV files of the OutRun soundtrack (CD audio tracks).

## OutRun 32X MDFX V42 (29 Dec 2026): what it is now
For a 32X with a **Mega EverDrive PRO**, no Sega CD needed: the cart's FPGA draws the picture and plays the start signals, the
checkpoint chime, the beeps and the coin; the music plays from the SD card (MD+); the scores and settings are kept in the
EverDrive's save memory.

- **On the console** (the owner, 29 Dec 2026): stage 1 at 28-30 pictures a second, the start signals and the checkpoint
  chime right, the music, a crash; the stone arches of stage 2 at 12-20 pictures a second while the car is slow in them (V38
  is as slow there in ares). A setting kept in the save memory. Not seen on the console yet: that it is read back after
  switching off, the beeps, the coin, two players.
- **Two players over the link cable** ([docs/LINK_CABLE.md](docs/LINK_CABLE.md)): between two emulated consoles only.
- **To build**: your ROMs in `outrun/`, your music in `Music/`, then `NAME=OR_CD32X_EDCD14_V42 bash edcd/build_edcd.sh`
  ([edcd/README.md](edcd/README.md)); the core (kit 16) with `fpga/orfx/quartus/build_orfx.bat`. On the SD card, in one folder:
  the `.32X`, the `.cue` and `.bin` under the same name, `mega-pro.rbf`.

The rest of this page is older and describes the first version (the Sega CD and the 4 MB RAM cart).

**Status (12 Nov 2026): the game with CD music, the arcade's effects and the options window (M4, M5); on the Mega
EverDrive PRO the cart's FPGA draws the picture ([fpga/orfx](fpga/orfx/README.md): on the console since run 10 -
[what was found](fpga/orfx/FINDINGS.md)); from V12 the high scores and the options window's settings are kept in
the Sega CD's backup RAM (the file `CANNONBALL_`, 64 blocks; the window says whether it worked). Not there yet on
the console: 30 FPS in the race; the kit 12 / 13 cores and the V10-V12 discs are checked in simulation and ares
only.**

M1 on the console (Sega CD + 32X + RAM cart): OUTRUN.PAK loads, attract mode drives itself at
30 ticks a second, and one game tick takes about 17–20 ms of the master SH2 (one 30 fps frame is
33.3 ms).

## The Mega EverDrive PRO build (EDCD-1, 11 Nov 2026)
`bash edcd/build_edcd.sh` makes a disc and a **packed 14 MB launcher** (`EDCD_<NAME>.32X`, OUTRUN.PAK inside it):
see [edcd/README.md](edcd/README.md). The **debug core** for the EverDrive's FPGA (a recorder beside krikzz's SSF
mapper: the game's codes, frame times, banks, the cart bus; on the screen with X and over USB) is in
[fpga/ordbg/](fpga/ordbg/README.md). ares only so far.

## Build and test
Needs the same toolchain as OpenLara CD32X (`/opt/toolchains/sega`, or `GENDEV`), Python 3 with PIL.

1. Unzip your OutRun Revision B ROMs into `outrun/` (or pass the folder: `bash build.sh <folder>`).
2. `bash build.sh` – converts the ROMs to `OUTRUN.PAK` (CRCs checked), builds the SH2 program,
   the CD loader and the Sub-CPU program, and checks the disc.
3. Burn `subcpu/CDROMPlayer.cue` and boot it with the 32X and the RAM cart.

Boot splash, *LOADING OUTRUN.PAK* with a percentage, then the game: attract mode first, START
starts a race. B accelerates, A brakes, C changes gear, MODE changes the view.
Status lines at the bottom (Z on a 6-button pad hides them):
- **FPS** pictures per second, **LOGIC** ms per game tick, **DRAW** ms per picture,
  **COL** colours in the picture;
- the master SH2's share of the drawing in ms per picture: **PR** prepare (tile lists),
  **BG** road sky lines, **TL** tile layers, **RD** road, **SP** sprites, **TX** text,
  **CP** copy to the frame buffer, **W** waiting for the slave, **B** bands the master drew
  (of 14); **2/1** = both SH2s / master only (Y switches; **S!** = the slave did not answer).

With the FPGA drawing (the Mega EverDrive PRO build) the two rows are `SEND W.FPGA W.COPY E<n>/<m>` over
`FPS LOGIC FPGA P<n> RL<words>` and a last letter: **K** = the core's own memories add up to the game's (kit 13's
core, V11), **!** = one did not (the upper row then names it every other second). Z steps: these rows, the loop's
other parts, none; Y steps the pipe. All of it: [fpga/orfx/FINDINGS.md](fpga/orfx/FINDINGS.md).

Red screen = the pack could not be loaded or is not valid (the code is shown).

PC check without the console: `bash port/build_host.sh && ./cb_host OUTRUN.PAK 3600 <folder>`
plays two minutes, writes a picture every 2 s into the folder and prints the colour count.

### How the picture is made (M2)
- Cannonball draws a frame into a 143 KB buffer; the 32X has 256 KB of RAM in all. Here the
  same drawing code (road, tile layers, sprites, text) runs 16 lines at a time
  (`port/render_cd32x.cpp`), and each band goes straight into the frame buffer.
- 256-colour mode, palette rebuilt every frame: a colour gets a slot when it first appears.
  OutRun frames use 84 colours on average and at most 156 (two minutes of attract and race,
  measured on the PC). The palette is written in the same vertical blank as the buffer swap.
- The game logic keeps 30 ticks a second; while drawing is slower, up to 2 ticks run per picture.
- M2b: the drawing loops run from SDRAM, not the cart, and contain no library calls (the SH2
  shifts only by 1, 2, 8 or 16; GCC made a call per road pixel for the priority test).
- M3b: bands are drawn straight into 8-bit palette slots (no conversion pass). Palette entries
  with the same colour share a slot (at most 203 slots in two minutes of play). The master
  takes bands from the top (slots from 1 up), the slave from the bottom (slots from 253
  down) until they meet, so neither waits. The road is drawn as runs of equal pixels: run
  tables built on the PC (OUTRUN.PAK version 2), at most 15 runs per 512-pixel road row.
  Tile lists check the screen position first. All 60 PC test pictures are identical to M2's.
- M3c: tiles grouped by map row (a band only looks at its rows), only the 43 map columns that
  can be on screen are scanned, sprites drawn as runs (one fill per sprite pixel, not per
  screen pixel), the band clear and road background are one fill per line. Pictures identical.

## Plan

| Processor | Job |
|---|---|
| Master SH2 | Cannonball's game logic (the 68000 code it was translated from), road, the top rows of the sprites |
| Slave SH2 | The bottom rows of the sprites and road (the split-screen drawing from OpenLara) |
| Genesis 68000 | Pads, copies into the RAM cart (`hw_md.s`, as in OpenLara) |
| Sega CD Sub-CPU | Loads the data, plays the music as CD audio, sound effects on the PCM chip |
| RAM cart (4 MB) | Program, converted ROM data (sprites 1 MB, road, tiles, tables) – about 2.5 MB |

### Milestones
| | What | Proves |
|---|---|---|
| M0 | Repo, upstream source, plan | – |
| M1 | Engine compiles for the SH2 and runs with no picture; frame counter on screen | it fits and runs; how much CPU the game logic takes |
| M2 | Picture: road, tiles, sprites drawn into the 32X frame buffer (done: first version) | what it looks like, frames per second |
| M3 | Drawing split over both SH2s (done: first version) | speed |
| M4 | Sound: CD music (Magical Sound Shower etc.), PCM effects (done on the EverDrive build) | – |
| M5 | Pad, menus (done: the options window, music in the attract mode), high scores and settings kept (V12: the Sega CD's backup RAM; V15 on the EverDrive: its battery RAM, which its menu keeps on the SD card as `MEGA/gamedata/EDCD_OUTRUN/bram.srm`) | a playable disc |
| M6 | The EverDrive PRO's FPGA draws the picture (`fpga/orfx`; done: run 10 on the console) | 30 FPS |

### What was found so far (trial compile with the SH2 compiler)
- The engine is small: about 95 KB of code for the game and the video parts.
- Memory is the problem, not code: the road graphics are unpacked into a 256 KB buffer
  (`hwroad.cpp`) – the 32X has 256 KB of fast RAM in total. These tables go into the RAM
  cart instead, converted on the PC at build time.
- The arcade's sound chips (YM2151 FM + Sega PCM) are emulated in software in Cannonball (75 KB
  of tables, a lot of CPU). Not used here: music as CD audio, effects on the Sega CD's PCM chip.
- Colours: OutRun uses a 4096-colour palette. The 32X has a 256-colour mode (fast, needs
  colour mapping) and a 32768-colour mode (exact colours, at most 288 × 224 – fits the frame
  buffer, 16 pixels cut each side). Decided in M2.

See also [docs/BOOT_DISC_LESSONS.md](docs/BOOT_DISC_LESSONS.md): making the boot disc, what to do and what not to do.

## Layout
- `cannonball/` – upstream Cannonball source (commit `27493eb`, Jan 2022). Every change for the
  32X is inside `#ifdef CD32X`: no iostream/std::string, ROM data read straight from the cart
  (tiles, sprites and road converted on the PC), no widescreen files.
- `port/` – the platform layer instead of SDL: settings, pad, the pack (`cb_core.cpp`), video
  memory (`video_cd32x.cpp`), the PC test harness. `port/include/` replaces the SDL/Boost headers.
- `port/32x/` – the SH2 program: start-up (`crt0.s` and `src-md/`, OpenLara's, unchanged), `main_32x.cpp` (load, tick, status
  screen), a small heap for the engine's start-up objects (`heap_32x.cpp`).
- `tools/pack_outrun.py` – ROMs → `OUTRUN.PAK`. Other tools: splash, ROM check.
- `sh2/`, `subcpu/` – OpenLara CD32X's boot disc, byte for byte (boot block, Sub-CPU/68000
  program, CD loader). Only the files on it change: the program is `OPENLARA.32X`, and
  `OUTRUN.PAK` goes on the disc as `TITLE.PKD` (file 200 -> cart 0x080000), names the
  unchanged Sub-CPU program already knows.

### RAM cart
| Cart offset | What |
|---|---|
| 0x000000 | the program (128 KB) |
| 0x080000 | OUTRUN.PAK (2.44 MB): program ROMs, tiles, road, sprites, sound program, samples |
| 0x3F0000 | saves (later) |

### SH2 memory (M1)
Code runs from the cart. SDRAM: 3 KB data + 153 KB bss (tile RAM 64 KB, sprite and road RAM,
engine state, 80 KB heap of which about 75 KB is used) – about 95 KB left for the stacks
and M2's line buffers.

## Licence
Cannonball's licence (`cannonball/docs/license.txt`): free to share, **not for sale or any
commercial use**, and a modified version must come with its complete source – this repository.
OutRun is a trademark of SEGA. This project is not affiliated with SEGA and contains none of
its data.

## Credits
- **Cannonball** – Chris White and the Cannonball team
- **OutRun** – SEGA (1986)
- Sega CD / 32X boot and command framework – from the Kobo Deluxe / OpenLara CD32X projects,
  built on Chilly Willy's Sega CD and 32X examples and toolchain
- 4 MB 32X RAM cart – Victor Luchits, Joseph Fenton, Leo Oliveira, Tiido Priimägi and Eric Witt
- Port – MicroNut99
