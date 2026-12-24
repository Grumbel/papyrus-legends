/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#ifndef INDY_DOS_H
#define INDY_DOS_H

#include <dirent.h>

#include "machine.h"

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
    char *unwritten[DOS_HANDLES];
    char directory[DOS_PATH]; /* Current directory, no leading separator. */
    uint32_t transfer_area;
    DosEntry *matches;
    int match_count, match_next;
} Dos;

bool dos_init(Dos *dos, const char *assets, const char *config, const char *state);
void dos_close(Dos *dos);

/* INT 21h. Clears or sets the carry flag in r->flags. */
void dos_interrupt(Dos *dos, Machine *m, Registers *r);

/* Creates $variable/indycar-racing, or $HOME/fallback/indycar-racing.
   The caller frees the path. */
char *dos_user_directory(const char *variable, const char *fallback);

#endif
