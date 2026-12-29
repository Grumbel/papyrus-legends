/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_LAYERS_H
#define PAPYRUS_LAYERS_H

#include "scene.h"

/* The game's textures as layers of a few texture arrays in OpenGL, so that
   one call draws polygons with many textures. */

typedef struct {
    unsigned array; /* In OpenGL, or 0 if the texture has no layer yet. */
    uint8_t layer;
    float width, height; /* The part of the layer with the texture. */
} LayerPlace;

typedef struct {
    struct {
        unsigned array; /* 0 until something needs it. */
        int *textures;   /* What each layer has, or -1. */
        unsigned *used; /* The view that used it last, */
        bool *kept;     /* or it has to stay. */
    } arrays[5];
    LayerPlace places[MAX_TEXTURES];
    uint64_t palettes[MAX_TEXTURES]; /* The colors that each was made with, or 0. */
    unsigned view;
    uint32_t *pixels;
} Layers;

bool layers_open(Layers *l);
void layers_close(Layers *l);
/* Call before each view. A place stays valid until the next one. */
void layers_start(Layers *l);
/* Finds a place for a texture and fills it. The palette is a hash of the colors. */
const LayerPlace *layers_use(Layers *l, const Texture *texture, int index, const uint32_t colors[256],
                             uint64_t palette);
/* Finds a place that stays until layers_release. Those of polygons go together. */
const LayerPlace *layers_keep(Layers *l, const Texture *texture, int index);
void layers_release(Layers *l);

#endif
