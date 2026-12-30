# OutRun_MD+FX V42 - player's readme

OutRun for the Sega 32X, played from the Mega EverDrive PRO's SD card. No Sega CD needed.

## What you need

A Sega Genesis / Mega Drive, a 32X and a **Mega EverDrive PRO**. Only that cart: its FPGA draws the picture and plays
the start signals and beeps.

## Setup

1. Copy this folder, `OutRun`, to the root of the SD card.
2. Start `OutRun_MD+FX_v42.32X` from the EverDrive's menu.

Keep all the files together, and don't rename them: the `.32X`, `.cue` and `.bin` must have the same name, or there is
no music.

## What is in the folder

| | |
|---|---|
| `OutRun_MD+FX_v42.32X` | the game |
| `OutRun_MD+FX_v42.cue`, `.bin` | the music |
| `mega-pro.rbf` | the graphics and sound core for the cart's FPGA |

## Controls

| | |
|---|---|
| B | accelerate |
| A | brake |
| C | change gear |
| Mode | change the view (6-button pad) |
| Start | start a race; **hold it during a race for the options window** |

The X, Y and Z buttons show and change test displays. You don't need them to play.

## The options window

Hold Start for half a second during a race. Up / Down pick, Left / Right change, A or Start do it, B goes back.

- **Restart**, **Level** (start at any of the 15 stages), **Time Trial**, **Continuous** (all 15 stages in one drive)
- **Two Players** over a link cable, see below
- **Music**: Magical Sound Shower, Passing Breeze, Splash Wave, Last Wave, Vivacious, or off
- **Time** and **Traffic**: easy to hardest; infinite time and no traffic too
- **Gear** and **Buttons**: how the gears work, and which button does what
- Course, car colour, steering, tyres, turbo and more

## Scores and settings

They are saved on the cart. **To put them on the SD card, press reset and go back to the EverDrive's menu before you
switch off.** The saves go by the game's file name: a new version, or a renamed file, starts with none.

## Two players

New, and not tried with a real cable yet. You need two consoles with a 32X and a Mega EverDrive PRO each, this folder on both SD cards, and a
Genesis system link cable from controller port 2 to port 2. Your pad stays in port 1.

1. Start a race on both, then hold Start for the options window.
2. Set **Two Players** to Player 1 on one console and Player 2 on the other, and press A.
3. When both say the other console is ready, player 1 picks the stage and presses A.

Reaching the goal beats running out of time. If both reach it, the shorter time wins. If neither does, the one who got
further wins. The cars can drive through each other. B switches the link off.

## Credits

Built on **Cannonball** by Chris White and the Cannonball team (https://github.com/djyt/cannonball): free to share, **not
for sale**. OutRun is SEGA's (1986). The 32X version is by MicroNut99.
