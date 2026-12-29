/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE

#include "settings.h"

#include "platform.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const struct {
    const char *name;
    size_t offset;
    int value, low, high;
} fields[] = {
    { "opengl", offsetof(Settings, opengl), 1, 0, 1 },
    { "smooth", offsetof(Settings, smooth), 1, 0, 1 },
    { "wide", offsetof(Settings, wide), 1, 0, 1 },
    { "cockpit", offsetof(Settings, cockpit), 1, 0, 1 },
    { "fullscreen", offsetof(Settings, fullscreen), 0, 0, 1 },
    { "volume", offsetof(Settings, volume), 100, 0, 100 },
    { "swap_triggers", offsetof(Settings, swap_triggers), 0, 0, 1 },
    { "steering", offsetof(Settings, steering), 100, 25, 200 },
    { "vr_cockpit", offsetof(Settings, vr_cockpit), 1, 0, 1 },
    { "vr_mirrors", offsetof(Settings, vr_mirrors), 0, 0, 1 },
    { "vr_text", offsetof(Settings, vr_text), 100, 50, 300 },
};

enum { FIELD_COUNT = sizeof fields / sizeof *fields };

static int *field(Settings *s, int index)
{
    return (int *)((char *)s + fields[index].offset);
}

void settings_default(Settings *s)
{
    for (int i = 0; i < FIELD_COUNT; ++i)
        *field(s, i) = fields[i].value;
}

void settings_load(Settings *s, const char *path)
{
    FILE *file = fopen(path, "r");
    char line[256], name[64];
    int value;
    while (file && fgets(line, sizeof line, file)) {
        if (sscanf(line, " %63[a-z_] = %d", name, &value) != 2)
            continue;
        for (int i = 0; i < FIELD_COUNT; ++i) {
            if (strcmp(name, fields[i].name))
                continue;
            if (value >= fields[i].low && value <= fields[i].high)
                *field(s, i) = value;
        }
    }
    if (file)
        fclose(file);
}

bool settings_save(const Settings *s, const char *path)
{
    Settings copy = *s;
    char *temporary;
    if (asprintf(&temporary, "%s.tmp", path) < 0)
        return false;
    FILE *file = fopen(temporary, "w");
    bool ok = file != NULL;
    for (int i = 0; ok && i < FIELD_COUNT; ++i)
        ok = fprintf(file, "%s = %d\n", fields[i].name, *field(&copy, i)) > 0;
    if (file)
        ok = !fclose(file) && ok;
    ok = ok && !rename(temporary, path);
    if (!ok)
        unlink(temporary);
    free(temporary);
    return ok;
}
