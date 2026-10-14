# OutRun for Sega CD + 32X (Cannonball CD32X)

OutRun on the **Sega CD32X** with the 4 MB RAM cart, built on Chris White's **Cannonball**
OutRun engine (https://github.com/djyt/cannonball). Same stack as OpenLara CD32X: the game runs
from the RAM cart, the Sega CD loads data and plays the music.

> **No game data is included.** You need your own OutRun **Revision B** arcade ROMs (the
> files listed in `cannonball/roms/roms.txt`). The build converts them for the 32X.
> Music: your own WAV files of the OutRun soundtrack (CD audio tracks).

**Status: M1 – the game logic runs on the 32X (no picture or sound yet).**

M1 on the console (Sega CD + 32X + RAM cart): OUTRUN.PAK loads, attract mode drives itself at
30 ticks a second, and one game tick takes about 17–20 ms of the master SH2 (one 30 fps frame is
33.3 ms).

## Build and test (M1)
Needs the same toolchain as OpenLara CD32X (`/opt/toolchains/sega`, or `GENDEV`), Python 3 with PIL.

1. Unzip your OutRun Revision B ROMs into `outrun/` (or pass the folder: `bash build.sh <folder>`).
2. `bash build.sh` – converts the ROMs to `OUTRUN.PAK` (CRCs checked), builds the SH2 program,
   the CD loader and the Sub-CPU program, and checks the disc.
3. Burn `subcpu/CDROMPlayer.iso` and boot it with the 32X and the RAM cart.

What you should see: the boot splash, then *LOADING OUTRUN.PAK* with a percentage (2.4 MB,
about 80 CD chunks), then the status screen. The game starts in attract mode (the car drives
itself: SPEED and ROAD change). START starts a game: STATE goes 7 (music select), 10, 12
(racing). B accelerates, A brakes, C changes gear.
**LOGIC MS** is the important number: the SH2 time for one game tick (average and worst over
a second). Green = under 33.3 ms (fits a 30 fps frame), red = over. TICKS/S should read 30.

Red screen = the pack could not be loaded or is not valid (the code is shown).

PC check without the console (no picture): `bash port/build_host.sh && ./cb_host OUTRUN.PAK`.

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
| M2 | Picture: road, tiles, sprites drawn into the 32X frame buffer | what it looks like, frames per second |
| M3 | Drawing split over both SH2s | speed |
| M4 | Sound: CD music (Magical Sound Shower etc.), PCM effects | – |
| M5 | Pad, menus, high scores saved in the cart | a playable disc |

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
