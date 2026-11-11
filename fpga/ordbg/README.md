# fpga/ordbg – OutRun CD32X's debug core for the Mega EverDrive PRO

A `mega-pro.rbf` that is krikzz's SSF mapper (the one the CD32X stack runs on, **unchanged**) plus a **recorder**.
It never touches a memory: it watches the cart bus and keeps what happened, for two readers:

- **the game**, on the 32X's screen: press **X** (6-button pad) in the game for the panel;
- **the PC over USB** (`usb/or_usb.bat`, krikzz's `edlink`): even when the console is hung or the screen is black.

Without the file (or on a plain EverDrive, or a RAM cart) the game runs the same and its panel says
`FPGA CORE: NONE`.

## Build it, use it

1. On the PC with Quartus: double-click `quartus\build_ordbg.bat`. It writes `disc\mega-pro.rbf` (and its fit and
   timing summaries; **no slack may be negative**).
2. Either copy `mega-pro.rbf` next to `EDCD_OR_CD32X_EDCD14_V1.32X` on the SD card and start the launcher with the
   disc in the Sega CD, or run `usb/or_usb.sh` on Linux (`mono edlink.exe`; `usb\or_usb.bat` on Windows): it sends
   the launcher and the core over USB, waits, reads the core and prints the report (`or_dump.py`).
3. Read again any time with `./or_usb.sh read` (the game keeps running: the MCU reads the core's own bytes).

## What it records

| | |
|---|---|
| uptime, the key, resets | ms since the core was loaded; time since the game's key; the menu's resets and the console's |
| the mapper | the eight banks as the console set them, CTRL0's last word, the W bit, how many register writes |
| the bus | console reads and writes (counts), the last write's address and data, reads per window, the longest gap between accesses |
| frames | the game marks every picture: count, the last / shortest / longest picture time, time since the last |
| stalls | no picture for 2 s: the trail freezes (so a read after a hang shows the accesses **at** the hang); the next picture runs it again and counts the stall |
| posts | every state code the game shows in COMM12 (4B00 … 4B10, 4B21 the pack from the SD card, 4B2x why not, 4BEx errors), with its frame and time: the last 32 |
| values | 16 words the game sets once a second: FPS, logic / draw ms, the drawing stages, the slave, the pad, the state |
| the trail | the last 128 cart accesses outside the window: read/write, window, the address in the EverDrive's 16 MB, the 50 MHz clock |

## How it is built (the rules of ares_android's README-FPGA-FINDINGS, section 2)

- `mapper/map_ordbg.sv`: krikzz's `map_ssf.sv` instantiated as it is (the `.bat` copies his file in), its outputs
  taken over only for the window and `pi_di` (the MCU's bytes, which map_ssf does not use). The banks and W are
  shadowed from the same register writes.
- **Off until a key**: three reads of cart `0x3E9000 + 2k`, k = 0x123, 0x456, 0x789. Until then every console
  output is map_ssf's. A console reset turns it off again.
- **Answered from the pins**: the window's word comes from the address pins through a multiplexer (the registers)
  or a block RAM addressed by them (the rings) – no state machine between.
- **Commands are reads** (the SH2 cannot write the cart); an access is taken once its address was steady two clocks,
  and a new address with /OE still low is a new access (the 32X holds /OE low across back-to-back reads).
- The window is cart `0x3E0000-0x3EFFFF`, which the game never reads for data (`tools/or_sdpack.py` leaves it zero).

| file | |
|---|---|
| `rtl/ordbg_core.sv` | the recorder (the definition: registers, rings, commands) |
| `mapper/map_ordbg.sv`, `mapper/hub.sv` | krikzz's map_ssf + the recorder; krikzz's hub with map_ordbg in map_ssf's place |
| `quartus/` | krikzz's map_ssf project with these files; `build_ordbg.bat` |
| `sim/` | Verilator: the recorder through the console's pins (`make run`: 8 seeds, the console taking its data 40, 60 and 80 ns into a read) |
| `usb/or_usb.sh` (Linux, mono) / `usb/or_usb.bat` (Windows), `usb/or_dump.py` | start over USB and read the core; the report |
| `ares/ordbg-model.patch` | the model for ares_android (`git apply`; on top of `ad6131d`) |
| `../../port/32x/ordbg.h` | the game's side (the key, posts, frames, values, the panel's reads) |
| `LICENSE-krikzz-mega-ed-pub.txt` | krikzz's MIT licence; the files here are MIT too |

## Checked so far (11 Nov 2026)

- **Verilator** (`sim/`, `make run`): 24 runs (8 seeds × the console sampling at 40, 60 and 80 ns), 68 checks each,
  all pass: off before the key, the key with other reads between its steps, IDs, 40 posts and the ring, 16 values,
  frame times, the trail (128 entries, banks applied, writes, back-to-back reads with /OE held), the MCU's bytes
  equal to the console's, the stall freeze and its count, clear, the reset.
- The whole mapper (krikzz's `structs.sv`, `map_ssf.sv` + these) lints in Verilator.
- **ares** (`ares/ordbg-model.patch` on ares_android `ad6131d`, `git apply` it - not pushed to ares_android: the
  same registers and commands as a C++ model, chosen by `mega-pro.rbf.ares` = `ordbg` beside the rbf): the game finds the core, posts its codes, marks its frames, the X panel reads it.
  ares answers at once and its time is the VDP's lines: it says nothing about the bus.
- **Quartus** (owner's PC, 25.1 Lite): 4,889 LEs (32 %), the rings in M9K, every slack positive; rbf md5 `40ce7fb9…`.
- **Console, run1** (Mega EverDrive PRO, USB from Linux, V2 launcher from `sd:`): the core answered the game and the
  MCU (`ORDB`, status A009); the pack from the SD card, CRC right, 12 effects loaded, the game loop at 22 s, then
  95 s of attract mode with no stall: 548 frames, 6 FPS (114-436 ms a picture; draw 118 ms, logic 18 ms; sprites
  43 ms and tiles 32 ms the biggest stages). The live poll read nothing: edlink's `memrd --file -` does not write to
  stdout (it printed its banner, `EF BB BF`): the script now reads into a file.
