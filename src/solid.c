/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "solid.h"

#include <math.h>
#include <stdlib.h>

#include <SDL3/SDL.h>

static const Point light = { -0.33, 0.42, 0.845 };

Point point_add(Point a, Point b)
{
    return (Point){ a.x + b.x, a.y + b.y, a.z + b.z };
}

Point point_scale(Point a, double s)
{
    return (Point){ a.x * s, a.y * s, a.z * s };
}

Point point_along(Point a, Point b, double s)
{
    return point_add(a, point_scale(b, s));
}

double point_dot(Point a, Point b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Point point_cross(Point a, Point b)
{
    return (Point){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

Point point_unit(Point a)
{
    double length = sqrt(point_dot(a, a));
    return length > 0 ? point_scale(a, 1 / length) : a;
}

static uint32_t pack(double red, double green, double blue)
{
    double c[3] = { red, green, blue };
    uint32_t color = 0xff000000;
    for (int i = 0; i < 3; ++i)
        color |= (uint32_t)(SDL_clamp(c[i], 0.0, 1.0) * 255 + 0.5) << (8 * i);
    return color;
}

/* The light is fixed to the car. The deeper inside, the darker. */
uint32_t solid_light(Point p, Point normal, Paint paint, double depth)
{
    double level = 0.55 + 0.5 * SDL_max(point_dot(normal, light), 0.0);
    Point half = point_unit(point_add(light, point_unit(point_scale(p, -1))));
    double shine = paint.gloss * pow(SDL_max(point_dot(normal, half), 0.0), 40);
    level *= depth;
    return pack(paint.red * level + shine, paint.green * level + shine, paint.blue * level + shine);
}

CockpitVertex solid_vertex(Point p, uint32_t color)
{
    return (CockpitVertex){ { (float)p.x, (float)p.y, (float)p.z }, 0, 0, color };
}

void solid_triangle(Cockpit *c, CockpitVertex a, CockpitVertex b, CockpitVertex d)
{
    if (c->solid_count + 3 > c->solid_space) {
        c->solid_space = c->solid_space ? 2 * c->solid_space : 4096;
        c->solid = SDL_realloc(c->solid, (size_t)c->solid_space * sizeof *c->solid);
        if (!c->solid)
            abort();
    }
    c->solid[c->solid_count++] = a;
    c->solid[c->solid_count++] = b;
    c->solid[c->solid_count++] = d;
}

/* A flat surface that the driver sees. */
void solid_quad(Cockpit *c, Point a, Point b, Point d, Point e, Paint paint, SolidShadow shadow)
{
    Point corners[4] = { a, b, d, e };
    CockpitVertex v[4];
    Point normal = point_unit(point_cross(point_add(d, point_scale(a, -1)), point_add(e, point_scale(b, -1))));
    if (point_dot(normal, a) > 0)
        normal = point_scale(normal, -1);
    for (int i = 0; i < 4; ++i)
        v[i] = solid_vertex(corners[i], solid_light(corners[i], normal, paint, shadow ? shadow(corners[i]) : 1));
    solid_triangle(c, v[0], v[1], v[2]);
    solid_triangle(c, v[0], v[2], v[3]);
}

Point point_mirrored(Point p)
{
    p.y = -p.y;
    return p;
}

void solid_sphere(Cockpit *c, Point center, double radius, Paint paint)
{
    enum { AROUND = 18, UP = 12 };
    CockpitVertex rows[UP + 1][AROUND + 1];
    for (int i = 0; i <= UP; ++i) {
        for (int j = 0; j <= AROUND; ++j) {
            double a = i * SDL_PI_D / UP, b = j * 2 * SDL_PI_D / AROUND;
            Point n = { sin(a) * cos(b), sin(a) * sin(b), cos(a) };
            Point p = point_along(center, n, radius);
            rows[i][j] = solid_vertex(p, solid_light(p, n, paint, 1));
        }
    }
    for (int i = 0; i < UP; ++i) {
        for (int j = 0; j < AROUND; ++j) {
            solid_triangle(c, rows[i][j], rows[i + 1][j], rows[i + 1][j + 1]);
            solid_triangle(c, rows[i][j], rows[i + 1][j + 1], rows[i][j + 1]);
        }
    }
}

/* Two vectors at right angles to a direction and to each other. */
static void sides(Point direction, Point *a, Point *b)
{
    Point up = fabs(direction.z) < 0.9 ? (Point){ 0, 0, 1 } : (Point){ 1, 0, 0 };
    *a = point_unit(point_cross(up, direction));
    *b = point_cross(direction, *a);
}

void solid_rod(Cockpit *c, Point from, Point to, double radius, Paint paint)
{
    enum { AROUND = 14 };
    Point a, b, direction = point_unit(point_add(to, point_scale(from, -1)));
    sides(direction, &a, &b);
    CockpitVertex rows[2][AROUND + 1];
    for (int i = 0; i <= AROUND; ++i) {
        double t = i * 2 * SDL_PI_D / AROUND;
        Point n = point_add(point_scale(a, cos(t)), point_scale(b, sin(t)));
        Point p = point_along(from, n, radius), q = point_along(to, n, radius);
        rows[0][i] = solid_vertex(p, solid_light(p, n, paint, 1));
        rows[1][i] = solid_vertex(q, solid_light(q, n, paint, 1));
    }
    for (int i = 0; i < AROUND; ++i) {
        solid_triangle(c, rows[0][i], rows[1][i], rows[1][i + 1]);
        solid_triangle(c, rows[0][i], rows[1][i + 1], rows[0][i + 1]);
    }
}

void solid_disc(Cockpit *c, Point center, Point normal, double radius, Paint paint)
{
    enum { AROUND = 14 };
    Point a, b;
    sides(normal, &a, &b);
    CockpitVertex middle = solid_vertex(center, solid_light(center, normal, paint, 1)), last = middle;
    for (int i = 0; i <= AROUND; ++i) {
        double t = i * 2 * SDL_PI_D / AROUND;
        Point p = point_along(point_along(center, a, radius * cos(t)), b, radius * sin(t));
        CockpitVertex next = solid_vertex(p, solid_light(p, normal, paint, 1));
        if (i)
            solid_triangle(c, middle, last, next);
        last = next;
    }
}
