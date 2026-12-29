/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_SVGA_H
#define PAPYRUS_SVGA_H

#include "machine.h"
#include "state.h"

enum { SVGA_WIDTH = 640, SVGA_HEIGHT = 480, SVGA_BANK = 0x10000, SVGA_BANKS = 8 };

/* A VESA card with one mode, 640x480 in 256 colors. The guest sees a bank
   of 64 KiB at A0000h. */
typedef struct {
    bool active;
    unsigned bank;
    uint8_t memory[SVGA_BANKS * SVGA_BANK]; /* All but the visible bank. */
} Svga;

/* INT 10h with AH=4Fh. */
void svga_interrupt(Svga *s, Machine *m, Registers *r);
/* A standard mode replaces the VESA mode. */
void svga_leave(Svga *s);
/* Makes loops of the game that copy pixels faster. Call it again after the
   guest's memory was replaced. */
void svga_patch(Machine *m);
/* The port of these. Returns false for all others. */
bool svga_port(Machine *m, unsigned port);
/* The picture. It stays valid until the guest continues. */
const uint8_t *svga_screen(Svga *s, const Machine *m);
void svga_state(Svga *s, State *state);

#endif
