/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#ifndef INDY_INPUT_H
#define INDY_INPUT_H

#include <stdbool.h>
#include <stdint.h>

#include <SDL3/SDL.h>

enum { KEY_QUEUE = 256 };

/* The emulated keyboard, mouse and analog joystick. */
typedef struct {
    uint8_t keys[KEY_QUEUE]; /* Scan code bytes for port 60h. */
    unsigned key_head, key_tail;
    uint8_t key_data;

    int mouse_x, mouse_y; /* Mode 13h mouse coordinates, 640x200. */
    float motion_x, motion_y;
    unsigned mouse_buttons;
} Input;

/* Queues the make or break code of a key. */
void input_key(Input *input, SDL_Scancode key, bool down);
bool input_key_pending(const Input *input);
/* Moves the next scan code byte to port 60h. */
void input_key_next(Input *input);

#endif
