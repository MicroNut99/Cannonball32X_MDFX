# Two players over the link cable (V39, 29 Dec 2026)

Two consoles, each with a 32X, a Mega EverDrive PRO and this game, joined by a Genesis **system link cable** between
their controller ports 2. **Tested in ares only (two emulated consoles and an emulated cable): not yet on hardware.**

## The cable
D0-D3 (pins 1-4) straight through, each side's TR (pin 9) to the other's TH (pin 7), ground (pin 8). It is the "system
link cable" of D32XR, whose DOOM plays over it; the signals are taken from Chilly Willy's `init_link`, `read_link` and
`write_link` in D32XR's `src-md/crt0.s`. D32XR's other cable (the 4800 baud serial mode of the port) is not supported.

## How it is played
START held in a race -> TWO PLAYERS: PLAYER 1 or PLAYER 2 -> A. The waiting screen shows whether the other console
answers; player 1 picks the stage and starts. Only with MD+ (the build without the Sega CD): the disc boot's Sub-CPU
listener has no such command, and the window says so.

## Not lockstep
D32XR's DOOM sends the pads and runs the same game twice. Cannonball's engine has one car and one camera, so here each
console runs its own game and sends its car: place in the race, position across the road, speed, the sprite it shows,
colour. The other car is drawn from that (`port/link.cpp`). So: the traffic differs between the consoles, there is no
collision between the two cars, and a lost packet does no harm (the car goes on at its speed until the next).

- **Depth:** the engine moves its scenery by z / 64 for each fine step of the road (ROM table 0x28000), 3.38 steps to a
  road unit: z = 509 * 2^(-d / 13.11). The other car follows the same curve, so it keeps its place beside the scenery.
- **Size:** the Ferrari's sprite has one size and the hardware zoom stops at a quarter. Nearer than that it is the
  other player's own sprite, crashes included; farther, the traffic's open two-seater in the Ferrari's colours (five
  palettes added to `engine/data/sprite_pals.hpp`).
- **Start:** both wait at the last red light for each other (3 s at most).
- **Settings:** player 1's time, traffic, course and car handling hold on both consoles for the race; player 2's own
  come back afterwards. Two cars of the same colour: player 2's changes.
- **Result:** the goal beats running out of time; two finishers, the shorter time; none, the longer way.

## The 68000's part (`tools/merge_nocd.py`, command 106)
16 bytes each way in one go, player 1's console always first, so the two never drive the data lines together. A nibble
goes with each change of the sender's TR and is answered by a change of the receiver's. No interrupts; every wait ends
after 0.7 ms. The SH2 hands over and collects 8 words with two short commands; the 68000 works the cable between them.

## Measured (ares, `ARES_32X_TIMING=everdrive`)
| | V38's code | V39, one player | V39, two players |
|---|---|---|---|
| logic of a tick at the start line | 26.0 ms, 30 FPS | 23.0 ms, 30 FPS | 24.7-25.1 ms, 30 FPS |

The first two-player build took 27.1 ms there and fell to 15 FPS; the per-sprite routines were moved to SDRAM for it
(`engine/ospritesfast.cpp`). With the link off the PC build's pictures and log are V38's: 100 pictures, 6,000 ticks.
Packets broken off once both consoles were on: 0 of about 5,900. The cable pulled in a race: LINK LOST, the race goes on.

## Tests
- `port/build_host.sh`, then `./cb_link OUTRUN.PAK <ticks> <folder>`: two copies of the game on the PC, the arcade's demo
  driver at both wheels, packets dropped on demand.
- ares_android's branch `linkcable`: `ARES_LINK=<file>:1` and `:2` join two ares processes at port 2.
