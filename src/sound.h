/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_SOUND_H
#define PAPYRUS_SOUND_H

#include <stdbool.h>
#include <stdint.h>

#include "state.h"

/* A Sound Blaster Pro at 220h (IRQ 7, DMA 1) and its OPL chip, which also
   answers at 388h. Both are placed on one timeline of 48 kHz samples that
   the audio device follows a few milliseconds behind the guest. */
typedef struct Sound Sound;

Sound *sound_open(uint8_t *memory, uint32_t memory_size, bool muted);
void sound_close(Sound *sound);

/* Silence while the guest is stopped. */
void sound_pause(Sound *sound, bool paused);
void sound_volume(Sound *sound, int percent);
void sound_state(Sound *sound, State *state);

bool sound_owns_port(unsigned port);
unsigned sound_read(Sound *sound, unsigned port, uint64_t now);
void sound_write(Sound *sound, unsigned port, uint8_t value, uint64_t now);

/* Moves DMA data up to now, in nanoseconds of guest time. Returns true
   when the card raises its interrupt. */
bool sound_update(Sound *sound, uint64_t now);

#endif
