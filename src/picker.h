/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_PICKER_H
#define PAPYRUS_PICKER_H

#include <stdbool.h>

/* For starts without a game on the command line. */

/* The program in a directory, whatever the case of its name, or NULL.
   SDL_free it. */
char *picker_program(const char *directory);

/* Looks for games in the current directory, next to this program and in the
   folders below. A single one is taken at once, several are shown in a
   window. Without any, says so there and in the terminal. Returns the
   directory, which SDL_free frees, or NULL. high tells whether the player
   wants 640x480. */
char *picker_choose(bool *high, bool fullscreen);

#endif
