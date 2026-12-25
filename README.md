# Papyrus Legends

Papyrus Legends is an SDL3 host that runs the DOS releases of four games by
Papyrus on Linux: IndyCar Racing (1993), NASCAR Racing (1994), IndyCar
Racing II (1995) and NASCAR Racing 2 (1996).
Unicorn runs the original 32-bit code while the host provides the DOS,
DPMI, VGA, VESA, keyboard, mouse, joystick, timer, Sound Blaster and OPL
services it needs.

You need the original games. These releases are supported:

| Game | Program | Version | Size in bytes |
| --- | --- | --- | --- |
| IndyCar Racing | `INDYCAR.EXE` | 1.05 (CD) | 742377 |
| IndyCar Racing II | `INDYCAR.EXE` | 1.0.1 | 1142371 |
| NASCAR Racing | `NASCAR.EXE` | 1.2 | 998751 |
| NASCAR Racing 2 | `NASCAR2.EXE` | 1.00(5) | 1364843 |

Other releases may run, but without OpenGL, VR and analog driving.
Unpack the game and pass the directory that holds its program:

```sh
nix run . -- /path/to/IndyCarR/indycar
nix run . -- /path/to/IndyCR2/ICR2 -h
nix run . -- /path/to/NASCAR
nix run . -- /path/to/NASCAR2
nix run . -- --help
```

`-h` after the directory is an option of IndyCar Racing II and NASCAR
Racing: 640x480 instead of 320x200. NASCAR Racing ends at once if its files
do not have the pictures for that (`HCOPY.PCX` and others), which not all
installations have. NASCAR Racing 2 always uses 640x480, and its menus need
the mouse.

The host draws the 3D views itself with OpenGL 3.3, at the window's
resolution and with motion between the game's 15 frames per second.
Cars and the track keep their detail further away than in the original, and
the track goes on behind the car for the mirrors.
All cars in the race are drawn wherever the track is, while the originals stop
at six cars ahead, three behind and 400 m. "Opponents Drawn" and similar options
of the later games only matter for the original's own drawing.
The menu (F12) or `--software` switches to the original's own drawing.
Menus, the dashboard and sparks keep the pixels of the original.

In a window that is wider than 4:3, the 3D views fill it and show more of
the world at the sides. Menus stay in a 4:3 area in the middle. "Widescreen" in the menu
turns this off.

From the driver's seat you see a 3D cockpit with working mirrors, whose
dashboard is the live picture of the original's. "Cockpit" in the menu
switches to the original's flat picture, which is always 4:3.

The game directory is never changed. Settings (`CONTROLS.CFG`,
`CALIB.VAL` and `GAMEOPTS.CFG`) are saved in
`$XDG_CONFIG_HOME/indycar-racing`, and all other files the game writes,
such as replays, seasons and car setups, in
`$XDG_STATE_HOME/indycar-racing`. The other games have their own
directories: `indycar-racing-2`, `nascar-racing` and `nascar-racing-2`.

F12 opens a menu with save states and settings, see
[Controls](docs/CONTROLS.md). Save states are in `savestates` in the state
directory. They work anywhere, also in the middle of a race, and only with
the same program. They do not contain the files that the game wrote:
loading one keeps later seasons and setups. The settings of the menu are
in `port.settings` in the configuration directory.

IndyCar Racing asks for a word from the manual at the start. The manual is
`INDYRAC.PDF` on the CD.

## VR

`--vr` shows the game in a headset through OpenXR. Start SteamVR, Monado
or WiVRn first. From the driver's seat you can look around in all
directions; everything else, such as menus and replays, is on a screen in
front of you. F11 or the menu recenters the view.

In the IndyCar games your car is around you, drawn from the model that the game's replays use.
That model has no interior, so this program adds one: the instrument panel
shows the live picture of the original's, the levers follow its settings
and gear changes, and the mirrors reflect what is behind you, with the
cars there. Text and messages float above the cockpit. The menu can switch
to flat mirror glass, which shows a narrower view in its real size, or to
the original's flat picture of the cockpit.

In the NASCAR games you sit in a stock car with a roof, a roll cage and one
wide mirror. It is modelled after their picture of the cockpit. Their
information boxes are on the dashboard, as in the original.

See [Controls](docs/CONTROLS.md) and the
[reverse-engineering notes](docs/REVERSE_ENGINEERING.md).

## Not supported

- Races over a modem, null-modem cable or network.
- The version of NASCAR Racing 2 for Rendition graphics cards
  (`NASREND.EXE`), and its introduction, which is a separate program.
- Roland MT-32 music. Choose the Sound Blaster drivers, which are the
  default.

## Testing

`--script FILE` presses keys at set times and saves screenshots, so the
game can be tested without a display. `mouse X Y` moves the mouse, in a
screen of 640x480, and `click` presses its left button:

```sh
cat > /tmp/test.script <<'EOF'
1.5 key Escape
3.2 key Escape
4.5 shot /tmp/menu.bmp
5 quit
EOF
SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy nix run . -- --script /tmp/test.script GAME_DIRECTORY
```

`--vr-sim` draws for a headset without having one, and the window shows
the left eye. `PAPYRUS_VR_LOOK=YAW,PITCH,RIGHT,UP,BACK` moves that headset, in
degrees and metres.

`PAPYRUS_TRACE=1` logs DOS calls. `PAPYRUS_WATCH=ADDRESS,...` logs when
instructions at the given image addresses run and when memory there is
written.
