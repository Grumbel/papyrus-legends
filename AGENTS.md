# AGENTS.md

Papyrus Legends is an SDL3 host that runs the DOS versions of IndyCar
Racing, IndyCar Racing II, NASCAR Racing and NASCAR Racing 2 on Linux
through Unicorn. README.md describes its use, and
docs/REVERSE_ENGINEERING.md the original executables.

- The game data is `../IndyCar-Racing_DOS_EN_eXoDOS-Release.zip`. Unpack
  it outside the repository and never commit any of it. The second game is
  in `../IndyCR2/ICR2`, the others are in `../NASCAR` and
  `../NASCAR_Racing_2_[Papyrus][1996]`. Test changes with all of them, and
  the second also with `-h`.
- Build with `nix build`. `nix develop` has the libraries and Python with
  Capstone and Unicorn for analysis.
- Test with `--script` (see README.md) and look at the screenshots.
- C17, no warnings with `-Wall -Wextra`. Every source file starts with
  `/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */`.

## Source files

- `main.c`: options, the emulation loop, interrupt controller, timer,
  VGA ports and scripts. The emulator has its own thread; the main thread
  owns the window and OpenGL.
- `machine.c`: CPU setup, descriptors, memory allocation and DPMI.
- `le.c`: executable loader.
- `unpatch.c`: rewrites the game's self-modifying code for speed.
- `dos.c`: INT 21h and the overlay of user files over the game directory.
- `sound.c`: Sound Blaster and OPL on one sample timeline.
- `input.c`: keyboard scan codes.
- `pad.c`: gamepad driving and button bindings.
- `game.c`: addresses inside the games and other differences between them.
- `svga.c`: the VESA mode of the later games.
- `scene.c`: captures what the game draws in 3D, and hands scenes to the
  main thread. NASCAR Racing 2 has another 3D engine than the others.
- `track.c`: chooses the sections of the track that the games draw.
- `opponents.c`: lets the games draw all cars instead of the nearest few.
- `car.c`: reads the model of the player's car for the 3D cockpit.
- `cockpit.c`: the 3D cockpit of the IndyCar games, in metres from the eye.
- `stockcar.c`: that of the NASCAR games.
- `solid.c`: lit shapes that both are made of.
- `render.c`: draws scenes with OpenGL and interpolates motion.
- `menu.c`: the menu of this program, drawn into a picture. `font.h` is its
  font.
- `settings.c`: the settings file.
- `state.c`: files of save states. Each module lists its variables in a
  `*_state` function. Increase the version when they change.
- `video.c`: the window and the 2D picture.
- `display.c`: combines 2D and 3D for the window and the headset.
- `vr.c`: OpenXR, and a simulated headset.
