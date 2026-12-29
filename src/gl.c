/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef __EMSCRIPTEN__

#define GL_LOADER
#include "gl.h"

#include <SDL3/SDL.h>

#define GL_DEFINE(name) __typeof__(name) *papyrus_##name;
GL_FUNCTIONS(GL_DEFINE)

bool gl_load(void)
{
    const char *missing = NULL;
#define GL_GET(name) \
    papyrus_##name = (__typeof__(papyrus_##name))SDL_GL_GetProcAddress(#name); \
    if (!papyrus_##name) \
        missing = #name;
    GL_FUNCTIONS(GL_GET)
    if (missing)
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "OpenGL has no %s", missing);
    return !missing;
}

#endif
