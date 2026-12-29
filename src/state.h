/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_STATE_H
#define PAPYRUS_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Save states. Every part of the machine has one function that lists its
   variables with state_io, which counts, saves or loads them. */
typedef struct {
    uint8_t *data; /* NULL to count. */
    size_t size, at;
    bool loading;
} State;

void state_io(State *state, void *data, size_t size);
#define STATE_IO(state, variable) state_io(state, &(variable), sizeof(variable))

enum { STATE_PICTURE_WIDTH = 160, STATE_PICTURE_HEIGHT = 120 };

/* What a menu shows of a file. */
typedef struct {
    int64_t time; /* Seconds since 1970. */
    uint32_t picture[STATE_PICTURE_WIDTH * STATE_PICTURE_HEIGHT]; /* 0xAABBGGRR */
} StateInfo;

/* These return NULL or the reason why it failed. program is a checksum of
   the executable. A file is replaced only when the new one is complete. */
const char *state_write(const char *path, uint32_t program, const StateInfo *info, const State *state);
/* Needs the size that the state must have, and allocates its data. */
const char *state_read(const char *path, uint32_t program, size_t size, State *state);
/* Returns whether the file exists. The time is 0 if it is not a save state
   of this version. */
bool state_read_info(const char *path, StateInfo *info);

uint32_t state_checksum(const void *data, size_t size);

#endif
