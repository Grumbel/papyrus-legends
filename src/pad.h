/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_PAD_H
#define PAPYRUS_PAD_H

#include "input.h"
#include "machine.h"

/* What the game is doing decides what the buttons mean. */
typedef enum { PAD_MENU, PAD_PIT, PAD_DRIVING } PadMode;

/* A gamepad with analog steering and pedals. The other buttons press keys.
   The keyboard keeps working next to it. */
typedef struct {
    SDL_Gamepad *gamepad;
    SDL_JoystickID only; /* Ignore all others, for scripts, unless 0. */
    PadMode mode;
    float steer, throttle, brake;  /* -1 to 1 and 0 to 1. */
    bool steer_owner, pedal_owner; /* The pad was used after the keyboard. */
    bool swap_triggers;
    float sensitivity;             /* Of steering. */
    bool reverse, shift_up, shift_down;
    int boost_step;
    int box; /* The information box that was opened last. */

    /* The key each button holds down, with typematic repeat in menus. */
    SDL_Scancode held[SDL_GAMEPAD_BUTTON_COUNT + 4];
    uint64_t repeat[SDL_GAMEPAD_BUTTON_COUNT + 4];
} Pad;

void pad_close(Pad *pad);
/* Lets go of all keys. */
void pad_release(Pad *pad, Input *input);
/* Looks at the stick and triggers after events were missed. */
void pad_refresh(Pad *pad);
void pad_event(Pad *pad, Input *input, const SDL_Event *event, uint64_t now);
/* Repeats held menu keys. */
void pad_update(Pad *pad, Input *input, uint64_t now);

/* Call at GAME_CONTROLS and GAME_CONTROLS_READ. */
void pad_controls_begin(Machine *m);
void pad_controls_apply(Pad *pad, Machine *m, Input *input);

#endif
