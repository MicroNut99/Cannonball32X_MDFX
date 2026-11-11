# edcd – OutRun CD32X on the Mega EverDrive PRO (EDCD-1, 11 Nov 2026)

The game started from the EverDrive (it stays in the 32X's cartridge slot) with the disc in the Sega CD. The
launcher is **packed**: `OUTRUN.PAK` (2.5 MB, made from your ROMs) is inside it, so the EverDrive brings it from the
SD card into its memory at every start and nothing big is read from the CD.

```bash
cd /mnt/s/KoboPort/sega-toolchain-12.1/sega/CannonballCD32X
bash edcd/build_edcd.sh                          # ROMs from ./outrun, the BootCamp from ../CD32X-BootCamp
NAME=OR_CD32X_EDCD14_V2 bash edcd/build_edcd.sh  # the next build: a new name (the EverDrive keeps saves per name)
```

| makes (disc/) | |
|---|---|
| `<NAME>.cue` + `.bin` | the disc: burn it (about 5 MB: the data and the kit's short audio track) |
| `EDCD_<NAME>.32X` | the launcher, 14 MB (`MB=4`: 4 MB): copy it to the SD card |
| `<NAME>.md5` | the three md5s |

Start the launcher from the EverDrive's menu with the disc in the Sega CD. The first screen says
`CHECKING OUTRUN.PAK FROM THE SD CARD` and whether the debug core answered; the game follows.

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
