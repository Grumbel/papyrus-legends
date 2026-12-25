# Reverse-engineering notes

All addresses are linked addresses in `INDYCAR.EXE` 1.05 (742377 bytes),
except in the last chapter, which is about IndyCar Racing II.
The host loads the image 400000h higher, so add 400000h for the runtime
address.

## Executable

`INDYCAR.EXE` is a DOS/4G program built with Watcom C. The LE image
starts at file offset 27BDCh, behind a second MZ header at 25D24h. The
data pages are relative to that second MZ header.

| Object | Address | Contents |
| --- | --- | --- |
| 1 | 10000h–5F799h | Code |
| 2 | 60000h–E2B80h | Data, zero-initialized memory and stack |

The program takes selector 40h (BIOS data area) for granted. The sound
drivers (`A32*.DLL`) are LX modules that the Miles AIL/32 loader inside
the game relocates itself.

## Routines

| Address | Purpose |
| --- | --- |
| 10363h | AIL timer interrupt |
| 126F0h | Times 1000 joystick port reads |
| 128C0h | Reads the joystick axes from port 201h |
| 13BECh | Serial port interrupt |
| 1932Ch | Keyboard interrupt, scan codes in 77FD8h |
| 53D40h | Open file, always for reading and writing |
| 53DC2h | Read file |
| 54290h | Set VGA palette |
| 542B0h | Set video mode |

## Controls

`132BCh` reads all devices once per physics step and `26B85h` uses the
result. At `139DAh`, before automatic braking and shifting, throttle is in
ESI, brake in ECX and reverse in EDI (0 to 400h), and steering at
`[ESP+10h]` (-400h to 400h). The host adds the gamepad there.

| Address | Contents |
| --- | --- |
| 63348h | Seven control settings of three words: device, two keys or directions |
| 634D4h, 634D8h, 634E0h | Steering, throttle and brake are digital |
| 773BCh, 773C0h | Shift up and down, -1 with automatic shifting |
| 773C4h–773D0h | Reverse, brake, throttle and steering for the physics |
| 64874h | Turbo boost, 1 to 9 |
| 6B8C0h | Paused |
| 90EE8h | Speed in tenths of a mile per hour |
| 3CB19h | Dispatcher of the hotkeys on the track |

## Frame rate

The game draws one frame per simulation tick, 15 per second at most. After
a frame `1A9D0h` spins until the timer sets 6325Ch. The time it spends
there, compared to a calibration at startup, controls the automatic
detail.

## 3D views

Models and tracks are display lists. The interpreter at 3FDACh reads an
operation and calls its routine from the table at 6BC40h:

| Operation | Routine | Meaning |
| --- | --- | --- |
| 1 | 3FDB4h | Flat polygon |
| 2 | 3FDC8h | Textured polygon |
| 3 | 3FE44h | Sprite |
| 4 | 3FE08h | Set the texture |
| 5 | 3FE34h | Skip if facing away |
| 6-10 | 3FFB8h, 3FFD0h, 40008h, 4004Ch, 40090h | BSP nodes |
| 11 | 400BCh | List |
| 12 | 40134h | Objects in a range of the track |
| 13 | 400D8h | Choose the detail by distance |
| 14 | 40144h | Replace colors |
| 15 | 40188h | Object with its own transform |
| 16 | 3FDAAh | Jump |
| 18 | 401ADh | Sprite with replaced colors |

There is no depth buffer: BSP trees and lists put everything in order from
back to front. The camera's axes are x forward, y left and z up, with about
500 units per inch. A vertex has 20 bytes: a cache pointer, x, y and z as
32-bit integers, and u and v as 16-bit integers.

| Address | Data |
| --- | --- |
| BC790h | Rotation of the current transform, 3x3 in 16.16 |
| BC7B4h | Its position |
| BC78Ch | Its record. +40h points to the parent |
| BC7C0h | Camera position |
| 9CA04h | Pointer to the view: x, y (+4), width (+8), height (+Ch), sprite scale (+1Ch), base matrix (+20h) |

Sky, ground and horizon are an octagonal box around the camera, 10000 units
in radius and 1100 high.

### Drawing with OpenGL

The game's own data stays the source: the interpreter runs as before, but
the routines that fill polygons (55A94h, 57754h) and draw sprites (3FE44h,
401ADh) are replaced by an `out` and a return. The host copies the vertices
with their transform, before clipping and projection, and draws them in the
same order without a depth buffer. This keeps the game's sorting and works
for all models and tracks without converting them. Polygons behind the
camera are captured too, which VR needs.

Pixels that the 3D view would have covered hold palette index 3, which the
game's pictures do not use. The host puts the 3D view there, below the 2D
picture. To interpolate, it matches the transforms of two frames by their
records and shows the motion from the previous to the current one.

### The player's car

The driver's view leaves the player's car out of the list of cars and only
draws its front wheels (38CC8h), at 17200, +-17497, -8500 from the eyes. In
the car's model they are at 32284, +-17497, -2253, so the eyes are at 15084,
0, 6247. 83B28h points to the player's model. 5C5A8h draws any car: it writes
position, steering and rotation into the model and picks wheels for the speed.

For VR, the host reads the model's display list itself at the time of the
wheels, and keeps the BSP tree with its planes. The renderer walks the tree
for each eye, so the order is right wherever the head is. The helmet, the
only sprites of the model, is left out.

A black polygon with corners at 8185, +-4346, 3399 and 20178, +-2522, 4999
closes the cockpit of the model. `cockpit.c` has the inside, made up to fit
this opening. The car's parts fill a depth buffer in their painter's order,
and the polygon clears it, so that the inside is visible through the opening
and hidden by the rest of the car.

The dashboard is the live 2D picture, cut out at x 72 to 246 and y 124 to
198. All text of the driver's view is above y 117. Each of the three columns
at x 78, 84 and 91 has eight lights from y 144, 3 apart, for the front and
rear anti-roll bar and the brake bias. The gear lever covers 250, 163 when it
leans, and is upright in other gears.

With 91A4Ch set, which is the driver's view, 5C5A8h compares the direction of
a car with the view's heading. At 90 degrees or more it jumps at 5C606h and
only draws a small picture in the mirrors (38EFCh). For VR the jump becomes a
call to code at F8800h that does this and then goes on to draw the car.

### Files

- `.mip`, textures: from byte 4, threshold, stride, height, number of
  levels and average color, then for each level the masks for u and v and
  the pointer to its pixels.
- `.pmp`, sprites: runs of one color as row, first column, last column and
  color, in a 256x256 space with its center at 128, 128.
- `.3do`, models: size, names of textures and sprites, display list.

## Self-modifying code

The texture mappers at 58434h-5BC40h, the polygon edge stepper at 5675Ch
and the ground spans at 31957h-326xxh store step sizes into the operands
of their own instructions. Unicorn translates such code again after every
store, which took 90% of the time and made the game drop its textures.
`unpatch.c` turns these operands into variables when loading the program.
It finds them through the fixup table: a fixup in the code that points to
an instruction's immediate operand.

## Unicorn

Unicorn 2.1.4 loses the zero flag when `LOOPE` ends because ECX reached
zero. The joystick loop at 128F6h relies on it. The host places a code
hook on the instruction at 12918h, which makes Unicorn store the flags.

Leaving `uc_emu_start` costs about 10 µs, so the host stops the CPU only
to deliver an interrupt.

## IndyCar Racing II

`INDYCAR.EXE` 1.0.1 has 1142371 bytes and prints 1.0.0. Its code is at
10000h-998CEh and its data at A0000h-1162D0h. It is the same engine: display
lists, vertices, matrix records, views, the control routine and even the
shape of the cars are the same, only at other addresses. `game.c` has both
tables.

| Address | Purpose |
| --- | --- |
| 2E6CCh, 2EEA7h | Read the controls, and before the driving aids. Steering is at `[ESP+28h]` |
| 77CECh, B190Ch | Display list interpreter and its table |
| 87260h, 863E0h | Fill flat and textured polygons |
| 77D84h, 78105h | Draw sprites |
| 74DECh | Set the view |
| 747E0h, 74820h | Copy the picture to the screen in VGA and SVGA |
| 74C23h, 74CFBh | Set the VESA mode, select its bank |
| 385DCh | Front wheels in the driver's view |
| 39D10h | Draws a car. The jump at 39D88h leaves out cars behind the driver |
| 107C0h | Chooses a wheel by speed and detail |
| 13ED0h | Sets the boost, which is at A8840h |
| 77B78h | Was a key pressed? EDX is its scan code, 60h higher or so for cursor keys |

| Address | Data |
| --- | --- |
| DAA04h | Pointer to the player's record |
| +44h, +54h | Rotation of the wheels, pointer to the pointer to the model |
| +C4h | Two bits for each wheel, both set if it is gone |
| +E0h | Speed in units per 1/15 s |
| ABEB0h | Paused, a byte |
| AB8B0h | Control settings |
| B177Ch | Video mode |
| B1814h | Larger side of the view, by which sprites are scaled |

Differences that matter to the host:

- `-h` uses VESA mode 101h, 640x480, through a bank of 64 KiB at A0000h. The
  game calls the BIOS with DPMI function 0300h.
- The sound drivers (`HMIDRV.386`) run in segments with a base of their own,
  and play stereo with the command C4h of the Sound Blaster 16.
- The driver's view has the front wheels at 22500, +-17497, -7000 (-7700 in
  SVGA) from the eyes, closer than in the first game. For VR the eyes stay
  where they were in the first game: from the position of these wheels, they
  would be too low for the 3D cockpit.
- The mirrors draw cars on their own, so the jump at 39D88h can just go.
- The dashboard is at other places in VGA and SVGA, see `cockpit.c`.
