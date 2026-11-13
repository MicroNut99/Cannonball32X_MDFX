# edcd – OutRun CD32X on the Mega EverDrive PRO (EDCD-1, 11 Nov 2026)

The game started from the EverDrive (it stays in the 32X's cartridge slot) with the disc in the Sega CD. The
launcher is **packed**: `OUTRUN.PAK` (2.5 MB, made from your ROMs) is inside it, so the EverDrive brings it from the
SD card into its memory at every start and nothing big is read from the CD.

```bash
cd /mnt/s/KoboPort/sega-toolchain-12.1/sega/CannonballCD32X
bash edcd/build_edcd.sh                          # ROMs from ./outrun, the BootCamp from ../CD32X-BootCamp
NAME=OR_CD32X_EDCD14_V2 bash edcd/build_edcd.sh  # the next build: a new disc name. The launcher is also written as
                                                 # disc/EDCD_OUTRUN.32X: put that one on the SD card, the EverDrive keeps
                                                 # the save per launcher name (MEGA/gamedata/EDCD_OUTRUN/bram.srm)
```

| makes (disc/) | |
|---|---|
| `<NAME>.cue` + `.bin` | the disc: burn it (about 230 MB with the music: data + 5 CD audio tracks; 5 MB without) |
| `EDCD_<NAME>.32X` | the launcher, 14 MB (`MB=4`: 4 MB): copy it to the SD card |
| `<NAME>.md5` | the three md5s |

Start the launcher from the EverDrive's menu with the disc in the Sega CD. The first screen says
`CHECKING OUTRUN.PAK FROM THE SD CARD` and whether the debug core answered; the game follows.

## Music and effects (M4, 11 Nov 2026)

- **Music:** put your recordings in `Music/` (named `01. …` to `05. …`: Magical Sound Shower, Passing Breeze,
  Splash Wave, Last Wave, Vivacious). `tools/or_music.py` (ffmpeg) makes `music/Track02-06.wav`, which go on the disc
  as CD audio tracks 2-6. The game's own music commands pick the track (`CB_MUSIC`): the music-select screen
  previews it, the race plays it, Last Wave at the high score; FM_RESET stops it. Vivacious (track 6) is on the disc,
  but nothing in the arcade game asks for it. No music in the attract mode (as Cannonball).
- **Effects:** the arcade's own, rendered on the PC by Cannonball's sound code from your ROMs (`tools/sfx_render`:
  the Z80 sound program with its YM2151 and Sega PCM chips), packed by `tools/or_sfx.py` into `SFX01.BIN` for the
  Sega CD's PCM chip (64 KB): Get Ready, Checkpoint, Congratulations, the start signals, the checkpoint ding, two
  crashes, the rebound, two beeps, coin. Loaded with CMD 53 at the start (status `4B3n`: n effects), each played
  with the next pad request. **Not there:** the engine, tyre slip, crowd, safety zone and waves (looped or
  pitch-bent: the stack can neither stop a sample nor bend its pitch). The recording `06. Sound Effects.mp3` is not
  used: the voices in it match the rendered ones, but which of its other sounds is which can't be told reliably,
  and the rendered set is the game's exact one.
- Needs `ffmpeg` and `g++` for the build; without them the disc is silent and the game the same.
- ares: the music follows the select screen (checked against the tracks: right track, right place) and the
  effects play at the start of a race. The balance of PCM effects against CD audio on a console is not measured.

## The options window and the attract music (M5, V3, 11 Nov 2026)

- **START held half a second in a race** opens the options window (Metal Slug CD32X's pause menu, the same layout and
  keys): the game stops under it; UP / DOWN pick, LEFT / RIGHT change, A or START does it, B goes back. A button held
  when it opens (B, the accelerator) counts only once it is let go.

  | | |
  |---|---|
  | RESUME | back to the race |
  | MUSIC | a CD player: Magical Sound Shower, Passing Breeze, Splash Wave, Last Wave, Vivacious, off - at once |
  | ATTRACT | the title and demo's track (Magical Sound Shower at first; off) |
  | TIME | the arcade's DIP: easy / normal / hard / hardest from the next stage; infinite at once |
  | TRAFFIC | the arcade's DIP: easy / normal / hard / hardest from the next stage; none at once |
  | GEAR | manual (C changes low / high) or automatic |

  Not kept after a power-off. Posted to the debug core: `4B50` open, `4B51` closed. The half second is real time
  (30 vblanks), not game ticks (at 6 FPS a tick can be 9 vblanks apart).
- ares (V3, the ordbg model): opened at the start line and in the race with B held; B closed it; RESUME with B
  held drove on; MUSIC switched the CD track at once; TIME, ATTRACT and GEAR changed. Not yet on a console.
- **Music in the attract mode**: the arcade's attract mode sends no music, so the game plays the ATTRACT track (CD
  track 2) whenever it is in the title, demo drive, best outrunners or logo, and the race's own choice from the
  music-select screen on.
- `CB_MENU=1` (`build_edcd.sh` sets it; `CB_MENU=0` leaves it out). The default build is still byte-identical
  (md5 `ef1dd2b6…`). The program is on the disc, so this is a new disc (V3); the launcher is V2's, byte for byte.

## What is in the 14 MB file (`tools/or_sdpack.py`)

| cart | |
|---|---|
| `0x000000` | the launcher (the BootCamp's `EDCD.32X`); the CD loader copies the game's program over it from the disc |
| `0x07FFE0` | the mark the game checks: `ORPK`, the pack's length, its CRC-32, ~CRC-32 |
| `0x080000` | `OUTRUN.PAK` (to `0x2F4270`) |
| `0x3E0000` | zero: the debug core's window (`fpga/ordbg`) |
| banks 8-27 | zero, for later (pages 2-6). Banks 28-31 are never in the file (31 is the EverDrive's save bank) |

The game (`port/32x/main_32x.cpp`, `CB_EDCD=1`) checks the mark and the pack's CRC-32 (about 1.5 s) and uses it
in place. If it is not there (an unpacked launcher, a RAM cart) it reads `OUTRUN.PAK` from the CD as before, but
with both SH2s off the cart during each copy: on the EverDrive an SH2 cart read while the 68000 holds RV = 1 is
answered with garbage (the slave parks in SDRAM, the master waits in SDRAM - OpenLara CD32X EDCD's method and
timings). Status codes in COMM12 (and posted to the debug core): `4B21` the pack from the SD card; `4B2A` no mark,
`4B2B` a bad mark, `4B2C` no pack header, `4B2D` a bad CRC (each then reads the CD).

## The boot stack

The EverDrive needs the cartridge-boot listener, which only the CD32X BootCamp's stack has (its docs/12). So this
build uses the BootCamp's stack, **unchanged**: `build_edcd.sh` copies the BootCamp into `build/edcd/bootcamp`,
runs its `check_boot.py`, sets only `game_files.h` there (the file `OUTRUN.PAK` as file 200 at cart 0x080000; the
unused level slot moved to slot 30 so the 2.5 MB pack fits before it; the backup RAM name `CANNONBALL_`), puts the
program in a game folder and runs the BootCamp's own `build.sh` with `EDCD=1`. The program is this repository's,
built with `CB_EDCD=1 CB_ORDBG=1` (both off: the same program as before, byte for byte - checked, md5
`ef1dd2b6…`). `bash build.sh` (the RAM-cart disc on OpenLara CD32X's stack) is not touched.

## Checked so far (11 Nov 2026)

In ares (`ares_android`, EverDrive PRO board, the packed 14 MB launcher, BootCamp `e283d48`): the launcher boots,
the game finds `OUTRUN.PAK` from the SD card (CRC `41F856C6`, the packer's), skips the CD, runs the attract mode;
the X panel shows; with the `ordbg` model (`fpga/ordbg/ares/ordbg-model.patch`) the core answers and records. **Not yet run on a
console.** Same frame rate as before (ares: 6-8 FPS): this build changes where the data comes from, not the drawing.
