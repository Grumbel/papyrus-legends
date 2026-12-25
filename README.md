# IndyCar Racing on Linux

An SDL3 host for the DOS releases of IndyCar Racing (Papyrus, 1993) and
IndyCar Racing II (1995).
Unicorn runs the original 32-bit code while the host provides the DOS,
DPMI, VGA, VESA, keyboard, mouse, joystick, timer, Sound Blaster and OPL
services it needs.

You need the original games. The first was developed with version 1.05 of
the CD release, as packaged in `IndyCar-Racing_DOS_EN_eXoDOS-Release.zip`,
and the second with version 1.0.1. Other releases may run, but without
OpenGL, VR and analog driving.
Unpack it and pass the directory that holds `INDYCAR.EXE`:

```sh
nix run . -- /path/to/IndyCarR/indycar
nix run . -- /path/to/IndyCR2/ICR2 -h
nix run . -- --help
```

`-h` after the directory is an option of the second game: 640x480 instead
of 320x200.

The host draws the 3D views itself with OpenGL 3.3, at the window's
resolution and with motion between the game's 15 frames per second.
The menu (F12) or `--software` switches to the original's own drawing.
Menus, the dashboard and sparks keep the pixels of the original.

The game directory is never changed. Settings (`CONTROLS.CFG`,
`CALIB.VAL` and `GAMEOPTS.CFG`) are saved in
`$XDG_CONFIG_HOME/indycar-racing`, and all other files the game writes,
such as replays, seasons and car setups, in
`$XDG_STATE_HOME/indycar-racing`. The second game has its own directories,
`indycar-racing-2`.

F12 opens a menu with save states and settings, see
[Controls](docs/CONTROLS.md). Save states are in `savestates` in the state
directory. They work anywhere, also in the middle of a race, and only with
the same `INDYCAR.EXE`. They do not contain the files that the game wrote:
loading one keeps later seasons and setups. The settings of the menu are
in `port.settings` in the configuration directory.

The first game asks for a word from the manual at the start. The manual is
`INDYRAC.PDF` on the CD.

## VR

`--vr` shows the game in a headset through OpenXR. Start SteamVR, Monado
or WiVRn first. From the driver's seat you can look around in all
directions; everything else, such as menus and replays, is on a screen in
front of you. F11 or the menu recenters the view.

Your car is around you, drawn from the model that the game's replays use.
That model has no interior, so this program adds one: the instrument panel
shows the live picture of the original's, the levers follow its settings
and gear changes, and the mirrors reflect what is behind you, with the
cars there. Text and messages float above the cockpit. The menu can switch
to flat mirror glass, which shows a narrower view in its real size, or to
the original's flat picture of the cockpit.

See [Controls](docs/CONTROLS.md) and the
[reverse-engineering notes](docs/REVERSE_ENGINEERING.md).

## Not supported

- Two-player races over a modem or null-modem cable.
- Roland MT-32 music. Choose the Sound Blaster drivers, which are the
  default.

## Testing

`--script FILE` presses keys at set times and saves screenshots, so the
game can be tested without a display:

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
the left eye. `INDY_VR_LOOK=YAW,PITCH,RIGHT,UP,BACK` moves that headset, in
degrees and metres.

`INDY_TRACE=1` logs DOS calls. `INDY_WATCH=ADDRESS,...` logs when
instructions at the given image addresses run and when memory there is
written.
