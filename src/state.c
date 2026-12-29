/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE

#include "state.h"

#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <zlib.h>

/* Increase the version when the variables or the program's patches change. */
enum { VERSION = 3, OLDEST_VERSION = 2 };

static const char magic[8] = "INDYSAV";

typedef struct {
    char magic[8];
    uint32_t version, program;
    uint32_t size, packed_size; /* Of the variables. */
    uint32_t checksum, reserved;
    StateInfo info;
} Header;

void state_io(State *s, void *data, size_t size)
{
    if (s->data && size <= s->size - s->at) {
        if (s->loading)
            memcpy(data, s->data + s->at, size);
        else
            memcpy(s->data + s->at, data, size);
    }
    s->at += size;
}

uint32_t state_checksum(const void *data, size_t size)
{
    return (uint32_t)crc32_z(0, data, size);
}

const char *state_write(const char *path, uint32_t program, const StateInfo *info, const State *state)
{
    uLongf packed_size = compressBound(state->size);
    uint8_t *packed = malloc(packed_size);
    Header *header = calloc(1, sizeof *header);
    char *temporary = NULL;
    const char *error = "Not enough memory";
    if (!packed || !header || asprintf(&temporary, "%s.tmp", path) < 0) {
        temporary = NULL;
        goto done;
    }
    /* Most of the memory is empty, so the fastest level is good enough. */
    if (compress2(packed, &packed_size, state->data, state->size, Z_BEST_SPEED) != Z_OK)
        goto done;
    memcpy(header->magic, magic, sizeof magic);
    header->version = VERSION;
    header->program = program;
    header->size = (uint32_t)state->size;
    header->packed_size = (uint32_t)packed_size;
    header->checksum = state_checksum(state->data, state->size);
    header->info = *info;

    error = "Cannot write the save state";
    FILE *file = fopen(temporary, "wb");
    if (!file)
        goto done;
    bool ok = fwrite(header, sizeof *header, 1, file) == 1 &&
              fwrite(packed, 1, packed_size, file) == packed_size && !fflush(file) &&
              !fsync(fileno(file));
    ok = !fclose(file) && ok && !rename(temporary, path);
    if (ok)
        error = NULL;
    else
        unlink(temporary);
done:
    free(temporary);
    free(header);
    free(packed);
    return error;
}

static bool read_header(FILE *file, Header *header)
{
    return fread(header, sizeof *header, 1, file) == 1 &&
           !memcmp(header->magic, magic, sizeof magic) && header->version >= OLDEST_VERSION && header->version <= VERSION;
}

const char *state_read(const char *path, uint32_t program, size_t size, State *state)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return "Cannot read the save state";
    Header *header = malloc(sizeof *header);
    uint8_t *packed = NULL;
    const char *error = "The save state is from another version";
    *state = (State){ .size = size, .loading = true };
    if (!header || !read_header(file, header))
        goto done;
    error = "The save state belongs to another executable";
    if (header->program != program)
        goto done;
    error = "The save state is damaged";
    if (header->size != size || header->packed_size > compressBound(size))
        goto done;
    packed = malloc(header->packed_size);
    state->data = malloc(size);
    uLongf unpacked = size;
    if (packed && state->data && fread(packed, 1, header->packed_size, file) == header->packed_size &&
        uncompress(state->data, &unpacked, packed, header->packed_size) == Z_OK && unpacked == size &&
        state_checksum(state->data, size) == header->checksum)
        error = NULL;
done:
    if (error) {
        free(state->data);
        state->data = NULL;
    }
    free(packed);
    free(header);
    fclose(file);
    return error;
}

bool state_read_info(const char *path, StateInfo *info)
{
    FILE *file = fopen(path, "rb");
    Header *header = malloc(sizeof *header);
    *info = (StateInfo){ 0 };
    if (file && header && read_header(file, header))
        *info = header->info;
    free(header);
    if (file)
        fclose(file);
    return file != NULL;
}
