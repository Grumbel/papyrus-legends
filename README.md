# IndyCar Racing on Linux

An SDL3 host for the DOS release of IndyCar Racing (Papyrus, 1993).
Unicorn runs the original 32-bit code while the host provides the DOS,
DPMI, VGA, keyboard, mouse, joystick, timer, Sound Blaster and OPL
services it needs.

You need the original game. It was developed with version 1.05 of the
CD release, as packaged in `IndyCar-Racing_DOS_EN_eXoDOS-Release.zip`.
Unpack it and pass the directory that holds `INDYCAR.EXE`:

```sh
nix run . -- /path/to/IndyCarR/indycar
nix run . -- --help
```

The game directory is never changed. Settings (`CONTROLS.CFG` and
`CALIB.VAL`) are saved in `$XDG_CONFIG_HOME/indycar-racing`, and all
other files the game writes, such as replays, seasons and car setups, in
`$XDG_STATE_HOME/indycar-racing`.

The game asks for a word from the manual at the start. The manual is
`INDYRAC.PDF` on the CD.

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

`INDY_TRACE=1` logs DOS calls. `INDY_WATCH=ADDRESS,...` logs when
instructions at the given image addresses run and when memory there is
written.
