/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE

#ifdef _WIN32
#include <windows.h>
#endif

#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

uint64_t platform_clock(void)
{
    LARGE_INTEGER count, second;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&second);
    uint64_t whole = (uint64_t)(count.QuadPart / second.QuadPart);
    uint64_t rest = (uint64_t)(count.QuadPart % second.QuadPart);
    return whole * 1000000000 + rest * 1000000000 / (uint64_t)second.QuadPart;
}

void *platform_allocate(size_t size)
{
    return VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}

void platform_free(void *memory, size_t size)
{
    (void)size;
    VirtualFree(memory, 0, MEM_RELEASE);
}

char *platform_user_base(const char *variable, const char *fallback, bool roaming)
{
    (void)variable;
    (void)fallback;
    const char *name = roaming ? "APPDATA" : "LOCALAPPDATA", *base = getenv(name);
    char *path;
    if (!base || !*base) {
        fprintf(stderr, "papyrus-legends: %s is not set\n", name);
        return NULL;
    }
    if (asprintf(&path, "%s/papyrus-legends", base) < 0)
        return NULL;
    platform_slashes(path);
    return path;
}

void platform_slashes(char *path)
{
    for (; *path; ++path)
        if (*path == '\\')
            *path = '/';
}

int platform_rename(const char *from, const char *to)
{
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
}

void *memmem(const void *data, size_t size, const void *part, size_t part_size)
{
    const char *at = data;
    for (; size >= part_size; ++at, --size)
        if (!memcmp(at, part, part_size))
            return (void *)at;
    return NULL;
}

struct tm *localtime_r(const time_t *when, struct tm *out)
{
    return localtime_s(out, when) ? NULL : out;
}

#else

#include <time.h>

uint64_t platform_clock(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000 + (uint64_t)now.tv_nsec;
}

#ifdef __EMSCRIPTEN__

void *platform_allocate(size_t size)
{
    void *memory = aligned_alloc(4096, size);
    return memory ? memset(memory, 0, size) : NULL;
}

void platform_free(void *memory, size_t size)
{
    (void)size;
    free(memory);
}

#else

#include <sys/mman.h>

#ifdef PAPYRUS_JIT
/* Translated code does not check addresses, so nothing else may be within
   their reach. */
static size_t reserved(size_t size)
{
    (void)size;
    return ((size_t)1 << 32) + 65536;
}
#else
static size_t reserved(size_t size)
{
    return size;
}
#endif

void *platform_allocate(size_t size)
{
    void *memory = mmap(NULL, reserved(size), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (memory == MAP_FAILED)
        return NULL;
    if (mprotect(memory, size, PROT_READ | PROT_WRITE)) {
        munmap(memory, reserved(size));
        return NULL;
    }
    return memory;
}

void platform_free(void *memory, size_t size)
{
    munmap(memory, reserved(size));
}

#endif

char *platform_user_base(const char *variable, const char *fallback, bool roaming)
{
    (void)roaming;
    const char *base = getenv(variable);
    if (base && *base == '/') {
        fallback = "";
    } else {
        base = getenv("HOME");
        if (!base || *base != '/') {
            fprintf(stderr, "papyrus-legends: neither %s nor HOME is an absolute path\n", variable);
            return NULL;
        }
    }
    char *path;
    return asprintf(&path, "%s%s", base, fallback) < 0 ? NULL : path;
}

void platform_slashes(char *path)
{
    (void)path;
}

#endif
