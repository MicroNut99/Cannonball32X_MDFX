# Making the OutRun boot disc: what worked, what didn't

Lessons from bringing up Cannonball (OutRun) on Sega CD + 32X + 4 MB RAM cart.

## The rule
**The boot stack is not ours to change.** It is OpenLara CD32X's, and it works:

| Part | Files | What it does |
|---|---|---|
| Boot block | toolchain `US_BOOT.BIN` | BIOS loads the Sub-CPU program |
| Sub-CPU + 68000 | `subcpu/` (`APP.BIN`, `hw_md.s` listener) | CD, cart copies, pads |
| CD loader | `sh2/` (`CDLOADER.BIN`) | copies the game into the cart, starts the SH2s |
| Game start-up | `port/32x/crt0.s`, `port/32x/src-md/` | OpenLara's, byte for byte |

The game is just the file the loader copies (`OPENLARA.32X`). It runs last.

## Do
- Copy every start-up file **unchanged** from the working OpenLara folder. That includes
  the game's own `crt0.s` and `src-md/` (with `m68k.bin`).
- Only use the **switches that already exist** (for example `KOBO_DIAG_TEXT`, `KOBO_BOOT_TEXT`).
- Use the **file names and numbers** the Sub-CPU program already knows. OutRun's data goes on
  the disc as `TITLE.PKD` (file 200 → cart 0x080000). The program keeps the name `OPENLARA.32X`.
- Let `build.sh` **check** the result: `APP.BIN` and `CDLOADER.BIN` must be identical to
  `../OpenLaraCD32X/subcpu/cd/`.
- Bring a new game up in steps: logic with a text status screen first (M1), the picture
  second (M2), speed third (M3).
- Check everything possible on the **PC first** (`port/build_host.sh`): the same engine and
  drawing code, run from the same `OUTRUN.PAK`.
- Burn the **`.cue`** that `build.sh` writes.
- Read all of the docs repo (https://github.com/MicroNut99/docs) before touching the boot path.

## Don't
- **Don't edit the game's `crt0.s`**: no removed `m68k.bin`, no new header text, no moved
  sections. The first OutRun discs did this and stopped at a **black screen after the SEGA
  logo**. The same disc with OpenLara's `crt0.s` restored booted.
- Don't add a new file number to the Sub-CPU program when an existing one will do.
- Don't add new diagnostic switches to the loader or the Sub-CPU.
- Don't turn the Genesis text on over the game. The green and white text has priority over
  the 32X picture and covers the game's own status screen. Use the game's own 32X status
  lines instead.
- Don't defend a change by checking only part of the stack. Compare **every** start-up file
  against the working project.
- Don't assume a build was tested: check the folder's `git log` and the file dates first.

## Quick check before burning
1. `bash build.sh` ends with "CD loader identical to OpenLara's" and "Sub-CPU program
   identical to OpenLara's".
2. `subcpu/cd/` holds `APP.BIN`, `CDLOADER.BIN`, `IMAGE.RAW`, `OPENLARA.32X`, `TITLE.PKD`.
3. **Run `subcpu/CDROMPlayer.cue` in Fusion** (Sega CD + 32X). It must get past the SEGA logo
   to the boot splash. Fusion has no RAM cart, so it stops there; that is expected. A black
   screen after the SEGA logo in Fusion: don't burn.
4. Burn `subcpu/CDROMPlayer.cue`.

On the console: SEGA logo → boot splash → *LOADING OUTRUN.PAK* with a percentage → the game.
