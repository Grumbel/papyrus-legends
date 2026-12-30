# AGENTS.md

Papyrus Legends is an SDL3 host that runs the DOS versions of IndyCar
Racing, IndyCar Racing II, NASCAR Racing and NASCAR Racing 2 with
an x86 interpreter, on Linux, Windows, the R36S and in browsers. README.md describes its use, and
docs/REVERSE_ENGINEERING.md the original executables.

- The game data is `../IndyCar-Racing_DOS_EN_eXoDOS-Release.zip`. Unpack
  it outside the repository and never commit any of it. The second game is
  in `../IndyCR2/ICR2`, the others are in `../NASCAR` and
  `../NASCAR_Racing_2_[Papyrus][1996]`. Test changes with all of them, and
  the second also with `-h`.
- After changes to `src/`, also build `.#site`, which has the Windows, R36S
  and browser builds. Test `src/interpreter.c` with `tests/cpu.sh`, and
  `src/jit.c` with `tests/jit.sh`, which needs a compiler for 64-bit ARM.
- Files of the user, memory and the clock differ between platforms: use
  `platform.h`, and only functions of OpenGL ES 3.0 without a `PAPYRUS_GLES`
  check. Add new OpenGL functions to the list in `gl.h`.
- Build with `nix build`. `nix develop` has the libraries and Python with
  Capstone and Unicorn for analysis.
- Test with `--script` (see README.md) and look at the screenshots.
- C17, no warnings with `-Wall -Wextra`. Every source file starts with
  <!-- REUSE-IgnoreStart -->
  `/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */` and
  `/* SPDX-License-Identifier: GPL-3.0-or-later */`.
  <!-- REUSE-IgnoreEnd -->

## Source files

- `main.c`: options, the emulation loop, interrupt controller, timer,
  VGA ports and scripts. The emulator has its own thread; the main thread
  owns the window and OpenGL.
- `cpu.h`: the functions of `interpreter.c`, the x86 interpreter. They are
  those of Unicorn, with which `tests/cpu.sh` compares it. The program itself
  must not use Unicorn, which is GPL-2.0-only in parts.
- `interpreter.h`: the state of the CPU, for `interpreter.c` and `jit.c`.
- `jit.c`: translates the games to 64-bit ARM (`PAPYRUS_JIT`), which only
  Linux on ARM uses. The interpreter runs what it does not know. After the
  host changes code of the game, call `uc_ctl_remove_cache`.
- `platform.c`: what Windows and WebAssembly lack.
- `gl.c`: loads OpenGL 3.3 or OpenGL ES 3.0.
- `picker.c`: finds and offers games when started without one.
- `machine.c`: CPU setup, descriptors, memory allocation and DPMI.
- `le.c`: executable loader.
- `unpatch.c`: rewrites the game's self-modifying code for speed.
- `dos.c`: INT 21h and the overlay of user files over the game directory.
- `sound.c`: Sound Blaster and OPL on one sample timeline.
- `input.c`: keyboard scan codes.
- `pad.c`: gamepad driving and button bindings.
- `game.c`: addresses inside the games and other differences between them.
- `svga.c`: the VESA mode of the later games, and faster copies of pixels for
  NASCAR Racing 2.
- `scene.c`: captures what the game draws in 3D, and hands scenes to the
  main thread. NASCAR Racing 2 has another 3D engine than the others.
- `track.c`: chooses the sections of the track that the games draw.
- `mesh.c`: reads the track of the display list games once, for OpenGL to keep.
  `scene.c` captures which pieces to draw, and `render.c` sorts them by BSP.
- `opponents.c`: lets the games draw all cars instead of the nearest few.
- `car.c`: reads the model of the player's car for the 3D cockpit.
- `cockpit.c`: the 3D cockpit of the IndyCar games, in metres from the eye.
- `stockcar.c`: that of the NASCAR games.
- `solid.c`: lit shapes that both are made of.
- `render.c`: draws scenes with OpenGL and interpolates motion.
- `layers.c`: the textures of the games in texture arrays, because each change
  of the texture costs time.
- `menu.c`: the menu of this program, drawn into a picture. `font.h` is its
  font.
- `settings.c`: the settings file.
- `state.c`: files of save states. Each module lists its variables in a
  `*_state` function. Increase the version when they change.
- `video.c`: the window and the 2D picture.
- `display.c`: combines 2D and 3D for the window and the headset.
- `vr.c`: OpenXR, and a simulated headset.

## Other files

- `VERSION`: the only place of the version. `CMakeLists.txt` builds all
  platforms, `nix/` has one file for each and `site.nix` for the website.
- `mk/`: what the packages contain besides the program: the launcher for
  PortMaster, the web page around the game and the Windows manifest.
- `website/`: the page and the scripts that assemble the site.
