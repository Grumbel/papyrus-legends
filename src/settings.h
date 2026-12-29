/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_SETTINGS_H
#define PAPYRUS_SETTINGS_H

#include <stdbool.h>

/* Settings of this program, not of the game. Changed in the menu. */
typedef struct {
    int opengl;        /* Draw the 3D views with OpenGL. */
    int smooth;        /* Motion between the game's frames. */
    int wide;          /* 3D views fill windows that are wider than 4:3. */
    int cockpit;       /* 3D instead of the flat picture, in the window. */
    int fullscreen;
    int volume;        /* Percent. */
    int swap_triggers;
    int steering;      /* Of the stick, percent. */
    int vr_cockpit;    /* The same in the headset. */
    int vr_mirrors;    /* 0: curved glass, 1: flat glass. */
    int vr_text;       /* Distance of text in centimetres. */
} Settings;

void settings_default(Settings *s);
/* Keeps the values that the file does not have. */
void settings_load(Settings *s, const char *path);
bool settings_save(const Settings *s, const char *path);

#endif
