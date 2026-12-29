# Reverse-engineering notes

All addresses are linked addresses in `INDYCAR.EXE` 1.05 (742377 bytes),
except in the last chapters, which are about the other games.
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
camera are captured too, which VR needs. Wide windows use what is beside the
original's view in the same way.

Pixels that the 3D view would have covered hold palette index 3, which the
game's pictures do not use. The host puts the 3D view there, below the 2D
picture. To interpolate, it matches the transforms of two frames by their
records and shows the motion from the previous to the current one. Each car
has a record of its own, but all cars share those of the wheels, so a wheel
only matches within the same car.

Cameras beside the track zoom by changing the first number of the base matrix,
down to 0.0138, so that interpolates as well. The camera's x axis is scaled by
it and has only about 900 steps then, while y and z stay exact. The
interpolated direction of the view therefore comes from y and z.

A texture repeats along u, as the mask of its level says, and ends along v.
Only polygons with u outside of the picture get a repeating copy, so that the
others keep clean edges.

### Detail

Operation 13 compares the larger of |x|, |y| and |z| plus a quarter of the
others with the limits of its versions. They suit 320x200: a wheel in IndyCar
Racing II has 16 corners up to 113750 units (5.8 m), 8 up to 280000 (14 m) and
then 4. With OpenGL the code at `GAME_DETAIL` divides the distance by 16.

### The track

A track consists of sections of 40 to 60 m on average. Each has 38h bytes:

| Offset | Data |
| --- | --- |
| +8h | Four parts with the best version |
| +18h | Two parts with the next one |
| +20h | One part with the last one |
| +28h | Start of the section along the track |
| +2Ch | Starts of the second to fourth part |

The eight last sections are repeated before the first and the other way
round. The table of sections by position, in steps of 40000h, starts at +Ch
of the data that 93D4Ch leads to.

43288h draws the track from the car. It compares the angle between the view
and the track with 45 and 135 degrees (`cmp` at 432E0h), and adds the parts
ahead (42540h), behind (42728h) or both to two lists. Ahead there are three
sections of the last version, two of the next one and three of the best one,
then the current section. So the road behind the car is missing when looking
ahead, and the 3D mirrors had nothing to show. 42E5Ch draws the lists from far
to near. 42FB4h is the same for cameras beside the track, with the versions of
17 sections in a table at 6BDF4h.

With OpenGL, `track.c` replaces the comparison with a jump to code at F9000h,
which adds parts from a list of the host: up to 24 sections on each side,
eight of them in the best version. Where the track comes back towards the car
the order along it is wrong, so sections beyond the game's eight end there.
The space for the notes on each part (493084h) is only enough for 60, so it
moves to F9400h. The host remembers where the lists begin. The game draws what
is ahead first and then what is behind; the renderer swaps them for an eye
that looks ahead.

#### The track as a mesh

The display lists of a track never change while racing, and have at most some
20000 vertices. `mesh.c` reads them once, after the game has read files. The
game draws the pieces of the track through a routine of its own (3FD94h,
77CD4h in IndyCar Racing II, 17F84h in NASCAR Racing), which nothing else
uses. The host notes the address of the piece and replaces its list with one
that only has the operations 12, where the game draws cars and other objects.
What it draws there belongs to that spot. The renderer walks the BSP trees for
each eye, leaves out what is not in view, and draws the objects at their
spots, so the order is that of the game and needs no depth buffer.
NASCAR Racing 2 has no display lists and is captured as before.

### The other cars

For each frame the games copy the cars next to the camera into a list, going
through the field in both directions until they have enough or one is too far
away. 5C120h then adds them, sorted by distance, to the objects (at most 200)
that the sections of the track draw.

| | IndyCar | IndyCar II | NASCAR | NASCAR 2 |
| --- | --- | --- | --- | --- |
| Chooses the cars | 2E9F4h | 49AB4h | 49AE4h | 52E38h |
| Most ahead, 6 | 649E0h | AD55Ch | 9CD14h | E2B91h |
| Most behind, 3 | 649E4h | AD560h | 9CD18h | E2B95h |
| Largest distance, 7704C0h (396 m) | 397DDh, 3C560h | 4C64Ah | 540F9h | 54DB9h |
| The list and its space | 7B75Ch, 33 | D3F58h, 40 | EEFDCh, 40 | 12130Ch, 40 |

The first game has no option for these numbers. The next two copy theirs from
the options (AC651h and A135Dh) when a session starts, and NASCAR Racing 2 uses
the options themselves.

With OpenGL, `opponents.c` points the instructions to numbers of the host and
raises the distance. The lists have space for the whole field. Only NASCAR
Racing 2 can take a car twice, as it allows for cars up to 6 m on the wrong
side, so its list moves to FA800h.

### The player's car

The driver's view leaves the player's car out of the list of cars and only
draws its front wheels (38CC8h), at 17200, +-17497, -8500 from the eyes. In
the car's model they are at 32284, +-17497, -2253, so the eyes are at 15084,
0, 6247. 83B28h points to the player's model. 5C5A8h draws any car: it writes
position, steering and rotation into the model and picks wheels for the speed.

For the 3D cockpit, the host reads the model's display list itself at the time of the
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
only draws a small picture in the mirrors (38EFCh). With OpenGL, for VR and wide
windows, the jump becomes a call to code at F8800h that does this and then goes on to draw the car.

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

The program's own interpreter (`src/interpreter.c`) is the default. It has the
subset of Unicorn's functions that this program uses, keeps the FPU's numbers
in 64 instead of 80 bits, and calls block hooks every 128 blocks only.

IndyCar Racing II (10502h) and NASCAR Racing (1016Fh) time `REP` copies
to the screen with the PIT, and divide by the ticks. A copy that takes less
than one tick ends the game with a divide error. That is why the interpreter
does not turn string instructions into `memcpy`, and why `pit_count` in
`main.c` advances between two looks at a clock that stands still.

On 64-bit ARM, `src/jit.c` translates blocks of the games instead.
`PAPYRUS_NO_JIT=1` turns it off. AF is lost at jumps, and a store looks up
whether its 64 bytes have translated code. Pieces that the games change
all the time, such as the operands of the sound driver, stay interpreted.
Addresses are not checked: 4 GiB around the memory are reserved, and a
signal handler reports accesses to the rest.

The sound driver of the later games (A32SBDG.DLL, 183Dh) divides by the
pitch of a sound at +44h. The game sets the bit for it in +30h with
interrupts enabled, and the pitch some instructions later. If the sound card
interrupts in between, `repair_pitch` in `main.c` supplies it.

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

## NASCAR Racing

`NASCAR.EXE` 1.2 has 998751 bytes, its code at 10000h-8291Ah and its data at
90000h-FBCC0h. It was made between the two IndyCar games and has their
engine. Half of the code of IndyCar Racing II is the same, among it the
display list interpreter (`17F9Ch`, table at 96D60h), the matrix and view
records and the control routine (`6F894h`, before the driving aids 6FE9Ah).

- The control routine has the brake in ESI and the throttle in ECX, the
  other way round than the IndyCar games. Steering is at `[ESP+14h]`.
- `55FECh` draws the driver's view and `561C0h` the others.
- The player's record (pointer at F47B0h) has the speed at E0h, like that
  of IndyCar Racing II.
- There is no turbo boost.
- `SOUND.CFG` names the sound cards: words for the device and port of the
  samples, bytes for IRQ and DMA, then device and port of the music. The
  host always answers with its own Sound Blaster 16 and OPL. With a driver
  for another card the game waits for its status bits forever.

### The cockpit

`stockcar.c` has the inside of the car for both NASCAR games. A place in the
picture is a direction from the eyes, by the zoom of the driver's view:

| | NASCAR Racing | NASCAR Racing 2 |
| --- | --- | --- |
| Rows of the 3D view | 32 to 127 of 200 | 98 to 286 of 480 |
| Tangent at the left and right edge | 0.810 | 0.839 |
| Tangents of half the height, and of the center | 0.291, 0.085 | 0.248, 0.074 |

With the instruments 0.62 m and 0.68 m away, the level top of the dashboard
ends at a windscreen with a slope of 39 degrees, on which the three braces
are upright and 0.19 m apart.

The picture around the windscreen never changes and is dark to the right of
the padded pillar, so what is bright there is text. The information boxes
(F1 to F9) cover the right part of the dashboard, from its far edge down.

## NASCAR Racing 2

`NASCAR2.EXE` 1.00(5) has 1364843 bytes, its code at 10000h-CBD4Ah and its
data at D0000h-196570h. The simulation still comes from the older games:
the control routine (`3D818h`, before the driving aids 3DE78h), the player's
record with the speed at E0h and the view record are the same. The menus
and the 3D engine are new and written in C++.

A scene is a tree of objects with virtual functions, no longer a display
list. The routines at its end are what the host replaces:

| Address | Purpose |
| --- | --- |
| 92818h | Polygon. EAX is the renderer, DL 4 with a texture, EBX the number of vertices, ECX an array of pointers to them. On the stack are the texture coordinates, two words each in texels, and the color |
| 92C08h | Line from the vertex at EDX to that at EBX, color in ECX |
| 92B38h | Picture that faces the camera, such as smoke. ECX points to vertices that were transformed before |
| 913ECh, 91618h | Push the matrix of a camera and of an object. ESI is the object if the call comes from 701DDh |
| 91A28h | Transforms a vertex |
| 83E1Ch | Set the view |
| 9BA20h | Copies the back buffer to the screen. The host replaces its loop at 9BA61h |
| 9ABCAh | Copies a picture without its color 0. The host replaces its loop at 9AC4Bh |
| 99A9Ch | Moves the cursor by the motion of the mouse |

- A renderer starts with a pointer to its canvas. A canvas has its kind (a
  byte), width, height, bytes per row and at 11h the pixels. The views are
  canvases inside the back buffer. The garage draws the car into a canvas
  elsewhere, so there the original routines go on.
- The object at `[[134294h]+0Ch]` has the back buffer's canvas at 43Bh.
- The current texture (12F480h) has the logarithms of its size at 4 and 8
  and its canvas at 19h. Bit 0 of the kind makes color 0 transparent.
  Without bit 1 the colors go through the table at `[12F514h]`.
- Matrix records are like those of the older games: nine 16.16 numbers, the
  position at 24h and the parent at 40h. `[17DBF8h]` is the current one and
  `[17DBB0h]` the one for the next push. Vertices have x forward, y left
  and z up at 4, 8 and Ch.
- 821D0h draws a node that chooses between versions of a model. 82054h works
  out its value, 3/4 of the distance (`mov ecx,2` before a shift at 820B5h).
- 450B0h draws the track like in the older games. Its sections are in the
  list at `[FB580h]` and have their seven parts in the same order.
- For each car the game goes back and forth between the view and the mirrors,
  which are other canvases with a camera that looks back.
- 75B3Ch waits for the next tick at 75B4Ah, so there are at most 30 frames in
  a second.
- The host reads each texture again only every 8 to 15 frames, unless it has
  changed before or the game has read a file since.
- Its pictures use color 3, so the host marks 3D with color 213.
- The program asks for VESA information (4F00h) and wants a real-mode
  address. It finds files with functions of real-mode DOS (INT 21h, AH=2Fh,
  4Eh and 4Fh through DPMI function 0300h).
