/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#ifndef PAPYRUS_COCKPIT_H
#define PAPYRUS_COCKPIT_H

#include <stdbool.h>
#include <stdint.h>

#include "video.h"

/* The inside of the player's car, which the game only has as a flat
   picture. Positions are in metres from the driver's eye: x forward, y
   left, z up. The car's own model gives the size of the opening. */

typedef struct {
    float position[3];
    float u, v; /* In the texture. */
    uint32_t color; /* 0xAABBGGRR */
} CockpitVertex;

/* The dashboard's part of the picture, in units of 1/320 of its width and
   1/200 of its height. */
typedef struct {
    int x, y, width, height;
} PanelArea;

enum {
    PANEL_PIXELS = 640 * 240, /* Large enough for all. */
    MIRROR_CORNERS = 24,
};

typedef struct {
    /* Triangles with flat colors. */
    CockpitVertex *solid;
    int solid_count, solid_space;
    /* And with the picture of the panel. */
    CockpitVertex panel[96];
    int panel_count;
    int levers[3], shifting, height; /* What this was made for. */
} Cockpit;

/* A mirror's glass: center, unit vectors to its left, up and out of the
   glass as the driver sees it, and half its size. */
typedef struct {
    double center[3], left[3], up[3], normal[3];
    double half_width, half_height;
} Mirror;

PanelArea cockpit_panel_area(void);
/* Moves the levers to where the picture has them. */
void cockpit_update(Cockpit *c, const Picture *screen, const uint32_t colors[256]);
void cockpit_close(Cockpit *c);
/* 0 is on the left. */
Mirror cockpit_mirror(int side);
/* A fan of triangles for the glass. The texture's first row is at the bottom. */
void cockpit_glass(const Mirror *mirror, CockpitVertex corners[MIRROR_CORNERS]);

#endif
