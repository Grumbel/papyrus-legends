/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "layers.h"

#include <string.h>

#include "gl.h"

#include "game.h"

/* Most textures are pictures and parts of cars. Some are long strips. */
static const struct {
    int width, height, count;
    bool repeat_u, repeat_v; /* Or the edges continue. */
} sizes[] = {
    { 256, 256, 96, false, false }, { 256, 256, 64, true, false }, { 256, 256, 64, true, true },
    { 64, 1024, 16, false, false }, { 64, 1024, 16, true, false },
};

enum { LAYER_PIXELS = 256 * 256 };

static unsigned create_array(int width, int height, int count, bool repeat_u, bool repeat_v)
{
    unsigned array;
    glGenTextures(1, &array);
    glBindTexture(GL_TEXTURE_2D_ARRAY, array);
    for (int level = 0; (width | height) >> level; ++level)
        glTexImage3D(GL_TEXTURE_2D_ARRAY, level, GL_RGBA8, SDL_max(width >> level, 1), SDL_max(height >> level, 1),
                     count, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, repeat_u ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, repeat_v ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    if (SDL_GL_ExtensionSupported("GL_EXT_texture_filter_anisotropic"))
        glTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY_EXT, 8);
    return array;
}

bool layers_open(Layers *l)
{
    l->pixels = SDL_malloc(LAYER_PIXELS * sizeof *l->pixels);
    if (!l->pixels)
        return false;
    for (size_t i = 0; i < SDL_arraysize(sizes); ++i) {
        int count = sizes[i].count;
        l->arrays[i].textures = SDL_malloc((size_t)count * sizeof *l->arrays[i].textures);
        l->arrays[i].used = SDL_calloc((size_t)count, sizeof *l->arrays[i].used);
        l->arrays[i].kept = SDL_calloc((size_t)count, sizeof *l->arrays[i].kept);
        if (!l->arrays[i].textures || !l->arrays[i].used || !l->arrays[i].kept)
            return false;
        for (int k = 0; k < count; ++k)
            l->arrays[i].textures[k] = -1;
    }
    return true;
}

void layers_close(Layers *l)
{
    for (size_t i = 0; i < SDL_arraysize(sizes); ++i) {
        SDL_free(l->arrays[i].textures);
        SDL_free(l->arrays[i].used);
        SDL_free(l->arrays[i].kept);
    }
    SDL_free(l->pixels);
}

void layers_start(Layers *l)
{
    ++l->view;
}

/* The array of a place, or -1 if the texture is too large and has its own. */
static int find_array(const Layers *l, const LayerPlace *place)
{
    for (int i = 0; i < (int)SDL_arraysize(sizes); ++i)
        if (place->array == l->arrays[i].array)
            return i;
    return -1;
}

/* A free layer, or that which was not used for the longest time, or -1. */
static int find_layer(const Layers *l, int array)
{
    int best = -1;
    unsigned oldest = 0;
    for (int i = 0; i < sizes[array].count; ++i) {
        if (l->arrays[array].textures[i] < 0)
            return i;
        unsigned age = l->view - l->arrays[array].used[i];
        if (!l->arrays[array].kept[i] && age > oldest) {
            best = i;
            oldest = age;
        }
    }
    return best;
}

static const LayerPlace *find_place(Layers *l, const Texture *t, int index, bool repeat_u)
{
    LayerPlace *place = &l->places[index];
    if (place->array)
        return place;
    l->palettes[index] = 0;
    for (int i = 0; i < (int)SDL_arraysize(sizes); ++i) {
        int width = sizes[i].width, height = sizes[i].height;
        /* What repeats has to fill the layer. */
        if (t->width > width || t->height > height || repeat_u != sizes[i].repeat_u ||
            t->repeat_v != sizes[i].repeat_v || (t->repeat_u && width % t->width) ||
            (t->repeat_v && height % t->height))
            continue;
        int layer = find_layer(l, i);
        if (layer < 0)
            break;
        if (!l->arrays[i].array)
            l->arrays[i].array = create_array(width, height, sizes[i].count, repeat_u, t->repeat_v);
        if (l->arrays[i].textures[layer] >= 0)
            l->places[l->arrays[i].textures[layer]].array = 0;
        l->arrays[i].textures[layer] = index;
        l->arrays[i].used[layer] = l->view;
        *place = (LayerPlace){ l->arrays[i].array, (uint8_t)layer, (float)t->width / (float)width,
                               (float)t->height / (float)height };
        return place;
    }
    *place = (LayerPlace){ create_array(t->width, t->height, 1, t->repeat_u, t->repeat_v), 0, 1, 1 };
    return place;
}

/* The next level of detail, in place. */
static void halve(uint32_t *pixels, int width, int height)
{
    int right = width > 1, down = height > 1 ? width : 0;
    uint32_t *out = pixels;
    for (int y = 0; y < SDL_max(height / 2, 1); ++y) {
        const uint32_t *in = pixels + (size_t)(2 * y) * (size_t)width;
        for (int x = 0; x < SDL_max(width / 2, 1); ++x, in += 2) {
            uint32_t a = in[0], b = in[right], c = in[down], d = in[down + right];
            uint32_t even = (a & 0xff00ff) + (b & 0xff00ff) + (c & 0xff00ff) + (d & 0xff00ff) + 0x20002;
            uint32_t odd = (a >> 8 & 0xff00ff) + (b >> 8 & 0xff00ff) + (c >> 8 & 0xff00ff) + (d >> 8 & 0xff00ff) +
                           0x20002;
            *out++ = (even >> 2 & 0xff00ff) | (odd >> 2 & 0xff00ff) << 8;
        }
    }
}

static void fill(Layers *l, const Texture *t, const LayerPlace *place, const uint32_t colors[256])
{
    int array = find_array(l, place);
    int width = array < 0 ? t->width : sizes[array].width, height = array < 0 ? t->height : sizes[array].height;
    uint32_t used[256];
    memcpy(used, colors, sizeof used);
    if (t->transparent)
        used[game->key_color] = 0;
    uint32_t *pixels = l->pixels;
    if (width * height > LAYER_PIXELS && !(pixels = SDL_malloc((size_t)(width * height) * sizeof *pixels)))
        return;
    /* Repeats it or continues its edges. */
    for (int y = 0; y < height; ++y) {
        uint32_t *out = pixels + y * width;
        const uint8_t *in = t->pixels + (t->repeat_v ? y % t->height : SDL_min(y, t->height - 1)) * t->width;
        for (int x = 0; x < t->width; ++x)
            out[x] = used[in[x]];
        for (int x = t->width; x < width; ++x)
            out[x] = t->repeat_u ? out[x - t->width] : out[t->width - 1];
    }
    glBindTexture(GL_TEXTURE_2D_ARRAY, place->array);
    for (int level = 0;; ++level) {
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, level, 0, 0, place->layer, width, height, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                        pixels);
        if (width == 1 && height == 1)
            break;
        halve(pixels, width, height);
        width = SDL_max(width / 2, 1);
        height = SDL_max(height / 2, 1);
    }
    if (pixels != l->pixels)
        SDL_free(pixels);
}

const LayerPlace *layers_use(Layers *l, const Texture *t, int index, const uint32_t colors[256], uint64_t palette)
{
    const LayerPlace *place = find_place(l, t, index, t->repeat_u);
    int array = find_array(l, place);
    if (array >= 0)
        l->arrays[array].used[place->layer] = l->view;
    if (l->palettes[index] != palette) {
        l->palettes[index] = palette;
        fill(l, t, place, colors);
    }
    return place;
}

const LayerPlace *layers_keep(Layers *l, const Texture *t, int index)
{
    /* The sides of a polygon's picture may touch far away, but not those of
       a transparent one, where it would show. */
    bool repeat_u = t->repeat_u || !t->transparent;
    LayerPlace *place = &l->places[index];
    int array = place->array ? find_array(l, place) : -1;
    if (array >= 0 && sizes[array].repeat_u != repeat_u) {
        l->arrays[array].textures[place->layer] = -1;
        place->array = 0;
    }
    find_place(l, t, index, repeat_u);
    array = find_array(l, place);
    if (array >= 0)
        l->arrays[array].kept[place->layer] = true;
    return place;
}

void layers_release(Layers *l)
{
    for (size_t i = 0; i < SDL_arraysize(sizes); ++i)
        memset(l->arrays[i].kept, 0, (size_t)sizes[i].count * sizeof *l->arrays[i].kept);
}
