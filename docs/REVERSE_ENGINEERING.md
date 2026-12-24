# Reverse-engineering notes

All addresses are linked addresses in `INDYCAR.EXE` 1.05 (742377 bytes).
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
