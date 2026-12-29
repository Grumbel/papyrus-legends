<!-- SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Papyrus Legends for the R36S (ArkOS) and other PortMaster handhelds

Runs the DOS versions of IndyCar Racing, IndyCar Racing II, NASCAR Racing and
NASCAR Racing 2. The 3D views are drawn with OpenGL ES 3.0. The program is
native aarch64 and linked against the userland of ArkOS (Ubuntu 19.10). SDL3
comes in `libs/`, because ArkOS does not have it.

The games are not included. Copy the folder of each installed game into
`papyrus-legends/games/`. With several games the program asks which one to play.

## Install

Copy `Papyrus Legends.sh` and the `papyrus-legends/` folder to `/roms/ports/`,
or put the zip into `ports/PortMaster/autoinstall/` and start PortMaster once.
Then copy the games into `/roms/ports/papyrus-legends/games/`.

## Controls

| Button | In menus | On the track |
|---|---|---|
| Left stick | move the selection | steer |
| Right, left trigger | | throttle, brake |
| Right, left shoulder | | shift up, down |
| D-pad | move the selection | boost and brake bias, or settings in the boxes of the NASCAR games |
| A | select | Enter |
| B | back | pause |
| X | Space | reverse, while held |
| Y | | next display |
| Start | back | race menu |
| Select | menu of this program | menu of this program |
| Select+Start | quit | quit |

The menu of this program has save states and settings. If a game is too slow,
set the cockpit to "original picture" or the 3D view to "original" there, and
lower the details in the game's own options.

IndyCar Racing asks for a word from its manual, which needs a keyboard. A USB
keyboard works. Save states can skip it afterwards.

Saves and settings stay in `papyrus-legends/conf/`.

Licensed under GPL-3.0-or-later.
Source: https://github.com/papyrus-legends/papyrus-legends
