# AGENTS.md

An SDL3 host that runs the DOS version of IndyCar Racing on Linux
through Unicorn. README.md describes its use, and
docs/REVERSE_ENGINEERING.md the original executable.

- The game data is `../IndyCar-Racing_DOS_EN_eXoDOS-Release.zip`. Unpack
  it outside the repository and never commit any of it.
- Build with `nix build`. `nix develop` has the libraries and Python with
  Capstone and Unicorn for analysis.
- Test with `--script` (see README.md) and look at the screenshots.
- C17, no warnings with `-Wall -Wextra`. Every source file starts with
  `/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */`.

## Source files

- `main.c`: options, the emulation loop, interrupt controller, timer,
  VGA ports and scripts.
- `machine.c`: CPU setup, descriptors, memory allocation and DPMI.
- `le.c`: executable loader.
- `unpatch.c`: rewrites the game's self-modifying code for speed.
- `dos.c`: INT 21h and the overlay of user files over the game directory.
- `sound.c`: Sound Blaster and OPL on one sample timeline.
- `input.c`: keyboard scan codes.
- `pad.c`: gamepad driving and button bindings.
- `game.h`: addresses inside the game.
- `video.c`: OpenGL presentation.
