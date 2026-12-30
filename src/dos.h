/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_DOS_H
#define PAPYRUS_DOS_H

#include <dirent.h>

#include "machine.h"
#include "state.h"

enum { DOS_HANDLES = 40, DOS_PATH = 128, DOS_MATCHES = 1024 };

typedef struct {
    char name[13];
    uint8_t attributes;
    uint16_t time, date;
    uint32_t size;
} DosEntry;

typedef struct {
    /* The game directory is read-only. Settings go to config and all
       other written files to state. Reads prefer the user's copy. */
    const char *assets, *config, *state;
    int handles[DOS_HANDLES]; /* -1 is free, -2 is a device. */
    /* The game opens its data files for writing but only reads them. A
       file moves to the user's directory at the first write. */
    bool unwritten[DOS_HANDLES];
    char paths[DOS_HANDLES][DOS_PATH]; /* Of open files. */
    char directory[DOS_PATH]; /* Current directory, no leading separator. */
    uint32_t transfer_area;
    DosEntry *matches;
    int match_count, match_next;
    uint32_t reads; /* How often the game has read from files. */
} Dos;

bool dos_init(Dos *dos, const char *assets, const char *config, const char *state);
void dos_close(Dos *dos);

/* INT 21h. Clears or sets the carry flag in r->flags. */
void dos_interrupt(Dos *dos, Machine *m, Registers *r);

/* The files themselves are not part of a state. Loading fails, without any
   change, if one that was open does not exist any more. */
bool dos_state(Dos *dos, State *state);

/* Creates the directory of the title in platform_user_base, with "" or
   "/name" of a directory inside as kind. The caller frees the path. */
char *dos_user_directory(bool config, const char *title, const char *kind);
bool dos_make_directories(char *path);

#endif
