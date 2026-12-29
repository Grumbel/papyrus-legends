/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_SOLID_H
#define PAPYRUS_SOLID_H

#include "cockpit.h"

/* Shapes that the 3D cockpits are made of. They are lit once, by a light
   that is fixed to the car. */

typedef struct {
    double x, y, z;
} Point;

typedef struct {
    double red, green, blue, gloss;
} Paint;

/* How much light gets to a place inside the car, from 0 to 1. */
typedef double (*SolidShadow)(Point p);

Point point_add(Point a, Point b);
Point point_scale(Point a, double s);
/* a + b * s */
Point point_along(Point a, Point b, double s);
double point_dot(Point a, Point b);
Point point_cross(Point a, Point b);
Point point_unit(Point a);
/* On the other side of the car. */
Point point_mirrored(Point p);

uint32_t solid_light(Point p, Point normal, Paint paint, double depth);
CockpitVertex solid_vertex(Point p, uint32_t color);
void solid_triangle(Cockpit *c, CockpitVertex a, CockpitVertex b, CockpitVertex d);
/* A flat surface that the driver sees. The shadow may be NULL. */
void solid_quad(Cockpit *c, Point a, Point b, Point d, Point e, Paint paint, SolidShadow shadow);
void solid_sphere(Cockpit *c, Point center, double radius, Paint paint);
void solid_rod(Cockpit *c, Point from, Point to, double radius, Paint paint);
void solid_disc(Cockpit *c, Point center, Point normal, double radius, Paint paint);

#endif
