/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#ifndef INDY_COCKPIT_H
#define INDY_COCKPIT_H

#include <stdbool.h>
#include <stdint.h>

/* The inside of the player's car, which the game only has as a flat
   picture. Positions are in metres from the driver's eye: x forward, y
   left, z up. The car's own model gives the size of the opening. */

typedef struct {
    float position[3];
    float u, v; /* In the texture. */
    uint32_t color; /* 0xAABBGGRR */
} CockpitVertex;

/* The panel's part of the 320x200 picture. */
enum { PANEL_X = 68, PANEL_Y = 120, PANEL_WIDTH = 184, PANEL_HEIGHT = 80 };
/* The picture has text for the driver above this line. */
enum { TEXT_HEIGHT = 117 };
enum { MIRROR_CORNERS = 24 };

typedef struct {
    /* Triangles with flat colors. */
    CockpitVertex *solid;
    int solid_count, solid_space;
    /* And with the picture of the panel. */
    CockpitVertex panel[48];
    int panel_count;
    int levers[3], shifting; /* What the solid part was made for. */
} Cockpit;

/* A mirror's glass: center, unit vectors to its left, up and out of the
   glass as the driver sees it, and half its size. */
typedef struct {
    double center[3], left[3], up[3], normal[3];
    double half_width, half_height;
} Mirror;

/* Moves the levers to where the picture has them. */
void cockpit_update(Cockpit *c, const uint8_t *screen, const uint32_t colors[256]);
void cockpit_close(Cockpit *c);
/* 0 is on the left. */
Mirror cockpit_mirror(int side);
/* A fan of triangles for the glass. The texture's first row is at the bottom. */
void cockpit_glass(const Mirror *mirror, CockpitVertex corners[MIRROR_CORNERS]);

#endif
