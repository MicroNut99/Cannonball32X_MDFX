# OutRun for Sega CD + 32X (Cannonball CD32X)

OutRun on the **Sega CD32X** with the 4 MB RAM cart, built on Chris White's **Cannonball**
OutRun engine (https://github.com/djyt/cannonball). Same stack as OpenLara CD32X: the game runs
from the RAM cart, the Sega CD loads data and plays the music.

> **No game data is included.** You need your own OutRun **Revision B** arcade ROMs (the
> files listed in `cannonball/roms/roms.txt`). The build converts them for the 32X.
> Music: your own WAV files of the OutRun soundtrack (CD audio tracks).

**Status: M0 – project set up. Nothing runs yet.**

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
- `cannonball/` – upstream Cannonball source, unchanged (commit `27493eb`, Jan 2022).
  Changes for the 32X will be marked `CD32X`.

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
