/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_PLATFORM_H
#define PAPYRUS_PLATFORM_H

/* What Windows and WebAssembly lack. Paths have slashes everywhere, and
   are UTF-8 also on Windows, where papyrus-legends.manifest asks for it. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Zeroed pages, or NULL. */
void *platform_allocate(size_t size);
void platform_free(void *memory, size_t size);

/* Nanoseconds that never go back. */
uint64_t platform_clock(void);

/* The base for the user's files, which the caller frees, or NULL after a
   message: $variable or $HOME/fallback, and on Windows the folder of
   application data, the local one if the files do not roam. */
char *platform_user_base(const char *variable, const char *fallback, bool roaming);

/* In place. */
void platform_slashes(char *path);

#ifdef _WIN32

#include <direct.h>
#include <io.h>
#include <sys/types.h>
#include <time.h>

/* Every file that the program opens this way is binary. */
#define O_CLOEXEC _O_BINARY
#define mkdir(path, mode) _mkdir(path)
#define fsync(file) _commit(file)
#define rename(from, to) platform_rename(from, to)

int platform_rename(const char *from, const char *to); /* Replaces files, like POSIX. */
void *memmem(const void *data, size_t size, const void *part, size_t part_size);
struct tm *localtime_r(const time_t *when, struct tm *out);

#endif

#endif
