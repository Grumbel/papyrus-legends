/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "stockcar.h"

#include <math.h>

#include <SDL3/SDL.h>

#include "game.h"
#include "solid.h"

/* The games have the inside of the car only as a flat picture. Each place
   in it is a direction from the driver's eye. With the distance of the
   dashboard, this gives the place of everything else: the braces and the
   edges of the windscreen agree with a windscreen that is as steep as that
   of a real car. */

typedef struct {
    /* The view: tangent at the edge, first row, number of rows, tangents of
       half its height and of its center. */
    double across, top, rows, half, center;
    PanelArea area;
    double far_row, edge_row; /* The top of the dashboard, from the windscreen to the driver. */
    double panel_x;           /* Distance of the instruments in metres. */
    double header;            /* Height of the padded bar above the windscreen. */
    int corner_count;
    struct {
        double x, y;
    } corners[6]; /* The instruments in the picture. */
    Paint dash, dash_top, pad, metal;
} StockCar;

static const StockCar cars[] = {
    {
        .across = 0.8098, .top = 32, .rows = 96, .half = 0.2910, .center = 0.0849,
        .area = { 30, 127, 290, 73 },
        .far_row = 129, .edge_row = 143, .panel_x = 0.62, .header = 0.224,
        .corner_count = 5,
        .corners = { { 42.5, 143 }, { 320, 143 }, { 320, 199.5 }, { 36, 199.5 }, { 38.5, 172 } },
        .dash = { 0.80, 0.80, 0.81, 0.1 }, .dash_top = { 0.86, 0.86, 0.86, 0.1 },
        .pad = { 0.11, 0.12, 0.22, 0.12 }, .metal = { 0.16, 0.16, 0.19, 0.25 },
    },
    {
        .across = 0.8391, .top = 40.9, .rows = 78.75, .half = 0.2478, .center = 0.0743,
        .area = { 20, 121, 300, 79 },
        .far_row = 122.5, .edge_row = 133, .panel_x = 0.68, .header = 0.200,
        .corner_count = 5,
        .corners = { { 36.5, 133 }, { 320, 133 }, { 320, 199.5 }, { 23, 199.5 }, { 23, 179 } },
        .dash = { 0.20, 0.20, 0.20, 0.1 }, .dash_top = { 0.58, 0.58, 0.58, 0.2 },
        .pad = { 0.19, 0.19, 0.19, 0.15 }, .metal = { 0.17, 0.17, 0.17, 0.3 },
    },
};

/* Metres. The driver sits on the left. */
static const double left_side = 0.47, right_side = -1.19, middle = -0.36, sill = -0.12, floor_z = -0.80,
                    glass_x = 0.97, header_x = 0.50, roof_z = 0.27, rear_x = -0.95;

static const Paint skin = { 0.30, 0.30, 0.32, 0.05 }, ground = { 0.14, 0.14, 0.15, 0 },
                   cloth = { 0.13, 0.13, 0.15, 0 }, hood = { 0.24, 0.24, 0.26, 0.1 },
                   chrome = { 0.62, 0.62, 0.64, 0.6 }, knob = { 0.12, 0.12, 0.12, 0.8 },
                   mirror_frame = { 0.10, 0.10, 0.11, 0.1 };

static const StockCar *car(void)
{
    return &cars[game->panel];
}

/* Tangents of the direction of a place in the picture. */
static double left_of(double x)
{
    return -(x - 160) / 160 * car()->across;
}

static double above(double y)
{
    const StockCar *s = car();
    return (1 - 2 * (y - s->top) / s->rows) * s->half + s->center;
}

/* The top of the dashboard is level. */
static double dash_z(void)
{
    return above(car()->edge_row) * car()->panel_x;
}

static double shade(Point p)
{
    /* Light comes in through the windscreen and the windows. */
    double level = 0.85 + (p.z + 0.12) * 1.1;
    if (p.x > car()->panel_x && p.z < dash_z() - 0.01)
        level -= 0.4;
    return SDL_clamp(level, 0.15, 1.0);
}

PanelArea stockcar_panel_area(void)
{
    return car()->area;
}

Mirror stockcar_mirror(void)
{
    const double center[3] = { 0.50, middle, 0.149 }, behind[3] = { -1, 0, -0.03 };
    return cockpit_aim_mirror(center, behind, 0.225, 0.030);
}

bool stockcar_text_place(double x, double y)
{
    const bool mirror = x >= 209 && y >= 33 && y < 59;
    return x >= 62 && y < car()->far_row - 10 && !mirror;
}

static void add_panel_corner(Cockpit *c, Point p, double x, double y)
{
    const PanelArea *area = &car()->area;
    CockpitVertex v = solid_vertex(p, 0xffffffff);
    v.u = (float)((x - area->x) / area->width);
    v.v = (float)((y - area->y) / area->height);
    if (c->panel_count < PANEL_CORNERS)
        c->panel[c->panel_count++] = v;
}

static Point on_panel(double x, double y)
{
    double distance = car()->panel_x;
    return (Point){ distance, left_of(x) * distance, above(y) * distance };
}

static Point on_top(double x, double y)
{
    double distance = dash_z() / above(y);
    return (Point){ distance, left_of(x) * distance, dash_z() };
}

/* The live picture on the front and the top of the dashboard. The
   information boxes of the games cover some of both. */
static void build_panel(Cockpit *c)
{
    enum { STEPS = 12 };
    const StockCar *s = car();
    for (int i = 2; i < s->corner_count; ++i) {
        const int corners[3] = { 0, i - 1, i };
        for (int k = 0; k < 3; ++k) {
            double x = s->corners[corners[k]].x, y = s->corners[corners[k]].y;
            add_panel_corner(c, on_panel(x, y), x, y);
        }
    }
    const double left = s->corners[0].x + 1, far_left = 60, right = 320;
    double step = (s->edge_row - s->far_row) / STEPS;
    for (int i = 0; i < STEPS; ++i) {
        double y0 = s->far_row + i * step, y1 = y0 + step;
        double x0 = far_left + (left - far_left) * i / STEPS, x1 = far_left + (left - far_left) * (i + 1) / STEPS;
        const double corners[6][2] = { { x0, y0 }, { right, y0 }, { right, y1 }, { x0, y0 }, { right, y1 }, { x1, y1 } };
        for (int k = 0; k < 6; ++k)
            add_panel_corner(c, on_top(corners[k][0], corners[k][1]), corners[k][0], corners[k][1]);
    }
}

static void build_dash(Cockpit *c)
{
    const StockCar *s = car();
    const double z = dash_z(), x = s->panel_x, low = above(199.5) * x, right = right_side;
    const double end = left_of(320) * x, top_x = z / above(s->far_row);
    const Paint top = s->dash_top;
    /* The part in front of the passenger's side, with its screws. */
    solid_quad(c, (Point){ x, end, z }, (Point){ x, right, z }, (Point){ x, right, low }, (Point){ x, end, low },
               s->dash, shade);
    solid_quad(c, (Point){ x, end, z }, (Point){ x, right, z }, (Point){ top_x, right, z },
               (Point){ top_x, left_of(320) * top_x, z }, top, NULL);
    for (int i = 0; i < 6; ++i) {
        Point at = { x - 0.001, end - 0.03 - 0.12 * (i / 2), i & 1 ? low + 0.02 : z - 0.02 };
        solid_disc(c, at, (Point){ -1, 0, 0 }, 0.006, chrome);
    }
    solid_rod(c, (Point){ x, end, z }, (Point){ x, end, low }, 0.004, s->metal);
    solid_rod(c, (Point){ x, end, z }, (Point){ top_x, left_of(320) * top_x, z }, 0.004, s->metal);
    /* On to the windscreen, and what is left of the picture on the driver's side. */
    solid_quad(c, (Point){ top_x, left_side, z - 0.001 }, (Point){ top_x, right, z - 0.001 },
               (Point){ glass_x, right, z - 0.001 }, (Point){ glass_x, left_side, z - 0.001 }, s->metal, NULL);
    solid_quad(c, (Point){ x, left_side, z - 0.002 }, (Point){ x, 0, z - 0.002 }, (Point){ top_x, 0, z - 0.002 },
               (Point){ top_x, left_side, z - 0.002 }, s->metal, shade);
    solid_quad(c, (Point){ x + 0.002, left_side, z - 0.002 }, (Point){ x + 0.002, 0.2, z - 0.002 },
               (Point){ x + 0.002, 0.2, low }, (Point){ x + 0.002, left_side, low }, s->metal, shade);
    solid_quad(c, (Point){ x, left_side, low }, (Point){ x, right, low }, (Point){ glass_x, right, low },
               (Point){ glass_x, left_side, low }, ground, shade);
}

/* A padded tube with round ends. */
static void tube(Cockpit *c, const Point *points, int count, double radius, Paint paint)
{
    for (int i = 0; i < count; ++i) {
        solid_sphere(c, points[i], radius, paint);
        if (i)
            solid_rod(c, points[i - 1], points[i], radius, paint);
    }
}

/* Both sides of the car. */
static void tubes(Cockpit *c, const Point *points, int count, double radius, Paint paint)
{
    Point other[8];
    tube(c, points, count, radius, paint);
    for (int i = 0; i < count; ++i) {
        other[i] = points[i];
        other[i].y = 2 * middle - points[i].y;
    }
    tube(c, other, count, radius, paint);
}

static void wall(Cockpit *c, Point a, Point b, Point d, Point e, Paint paint)
{
    solid_quad(c, a, b, d, e, paint, shade);
    a.y = 2 * middle - a.y;
    b.y = 2 * middle - b.y;
    d.y = 2 * middle - d.y;
    e.y = 2 * middle - e.y;
    solid_quad(c, a, b, d, e, paint, shade);
}

static void build_body(Cockpit *c)
{
    const StockCar *s = car();
    const double l = left_side, r = right_side, z = dash_z(), in = l - 0.05, out = r + 0.05;
    const double glass_top = s->header - 0.01;

    /* Doors, floor, and the walls to the engine and the tank. */
    wall(c, (Point){ glass_x, l, z }, (Point){ rear_x, l, sill }, (Point){ rear_x, l, floor_z },
         (Point){ glass_x, l, floor_z }, skin);
    wall(c, (Point){ glass_x, l, z }, (Point){ 0.72, l, z }, (Point){ 0.60, l, sill }, (Point){ 0.72, l, sill },
         s->metal);
    solid_quad(c, (Point){ glass_x, l, floor_z }, (Point){ glass_x, r, floor_z }, (Point){ rear_x, r, floor_z },
               (Point){ rear_x, l, floor_z }, ground, shade);
    solid_quad(c, (Point){ glass_x, l, z }, (Point){ glass_x, r, z }, (Point){ glass_x, r, floor_z },
               (Point){ glass_x, l, floor_z }, ground, shade);
    solid_quad(c, (Point){ rear_x, l, sill }, (Point){ rear_x, r, sill }, (Point){ rear_x, r, floor_z },
               (Point){ rear_x, l, floor_z }, ground, shade);
    solid_quad(c, (Point){ rear_x, l, sill }, (Point){ rear_x, r, sill }, (Point){ -1.7, r, sill - 0.05 },
               (Point){ -1.7, l, sill - 0.05 }, skin, NULL);
    /* The hood is too low to see from the seat, like in the picture. */
    solid_quad(c, (Point){ glass_x, l, z - 0.02 }, (Point){ glass_x, r, z - 0.02 }, (Point){ 2.2, r, z * 2.5 },
               (Point){ 2.2, l, z * 2.5 }, hood, NULL);

    /* The roof and the posts beside the windscreen and the rear window. */
    solid_quad(c, (Point){ header_x, in, glass_top }, (Point){ header_x, out, glass_top }, (Point){ 0.2, out, roof_z },
               (Point){ 0.2, in, roof_z }, s->pad, shade);
    solid_quad(c, (Point){ 0.2, in, roof_z }, (Point){ 0.2, out, roof_z }, (Point){ -0.6, out, roof_z },
               (Point){ -0.6, in, roof_z }, s->pad, shade);
    wall(c, (Point){ glass_x, l, z }, (Point){ glass_x - 0.06, l, z }, (Point){ header_x - 0.05, in, glass_top },
         (Point){ header_x, in, glass_top }, s->metal);
    wall(c, (Point){ -0.45, in, roof_z }, (Point){ -0.6, in, roof_z }, (Point){ -1.5, l, sill },
         (Point){ -0.75, l, sill }, skin);
}

static void build_cage(Cockpit *c)
{
    const StockCar *s = car();
    const double z = dash_z(), side = 0.335, top = s->header;
    /* From the floor behind the dashboard along the windscreen, over the
       window and down. */
    const Point front[] = {
        { 0.78, 0.43, floor_z }, { 0.75, 0.415, -0.20 }, { 0.565, side, 0.02 }, { 0.51, side - 0.01, top - 0.03 },
        { 0.44, side - 0.01, top + 0.005 }, { -0.42, side, roof_z - 0.02 }, { -0.47, 0.38, floor_z },
    };
    tubes(c, front, SDL_arraysize(front), 0.040, s->pad);
    /* Bands around the padding. */
    for (int i = 0; i < 2; ++i) {
        Point a = point_along(front[1 + i], point_add(front[2 + i], point_scale(front[1 + i], -1)), i ? 0.08 : 0.60);
        Point b = point_along(a, point_unit(point_add(front[2 + i], point_scale(front[1 + i], -1))), 0.012);
        solid_rod(c, a, b, 0.0425, s->metal);
    }
    const double end = left_side - 0.05;
    const Point header[] = { { header_x, end, top }, { header_x, 2 * middle - end, top } };
    tube(c, header, 2, 0.035, s->pad);
    const Point hoop[] = { { -0.42, side, roof_z - 0.02 }, { -0.42, 2 * middle - side, roof_z - 0.02 } };
    tube(c, hoop, 2, 0.03, s->pad);
    const Point cross_bar[] = { { -0.42, side, roof_z - 0.02 }, { -0.47, 2 * middle - 0.38, floor_z } };
    tube(c, cross_bar, 2, 0.025, s->metal);

    /* The bars in the doors. */
    const Point high[] = { { 0.585, 0.385, -0.03 }, { 0.0, 0.395, -0.31 }, { -0.46, 0.39, -0.33 } };
    const Point low[] = { { 0.62, 0.385, -0.52 }, { 0.0, 0.40, -0.52 }, { -0.46, 0.39, -0.52 } };
    tubes(c, high, SDL_arraysize(high), 0.036, s->pad);
    tubes(c, low, SDL_arraysize(low), 0.025, s->metal);

    /* Three braces behind the windscreen. */
    for (int i = -1; i <= 1; ++i) {
        double y = middle + 0.19 * i;
        solid_rod(c, (Point){ glass_x - 0.01, y, z }, (Point){ header_x + 0.02, y, top - 0.02 }, 0.0085, s->metal);
    }
}

static void build_mirror(Cockpit *c)
{
    const Mirror m = stockcar_mirror();
    const double w = m.half_width, h = m.half_height, border = 0.004, deep = 0.012;
    const Point center = { m.center[0], m.center[1], m.center[2] }, up = { m.up[0], m.up[1], m.up[2] },
                left = { m.left[0], m.left[1], m.left[2] }, out = { m.normal[0], m.normal[1], m.normal[2] };
    Point corners[4], back[4];
    static const double signs[4][2] = { { 1, 1 }, { -1, 1 }, { -1, -1 }, { 1, -1 } };
    for (int i = 0; i < 4; ++i) {
        Point p = point_along(point_along(center, left, signs[i][0] * w), up, signs[i][1] * h);
        corners[i] = point_along(p, out, border);
        back[i] = point_along(p, out, -deep);
    }
    for (int i = 0; i < 4; ++i) {
        int next = (i + 1) % 4;
        solid_rod(c, corners[i], corners[next], border, mirror_frame);
        solid_quad(c, corners[i], corners[next], back[next], back[i], mirror_frame, NULL);
    }
    solid_quad(c, back[0], back[1], back[2], back[3], mirror_frame, NULL);
    /* It is made of four pieces of glass. */
    for (int i = -1; i <= 1; ++i) {
        Point at = point_along(point_along(center, left, i * w / 2), out, 0.002);
        solid_rod(c, point_along(at, up, h), point_along(at, up, -h), 0.0028, mirror_frame);
    }
    for (int i = -1; i <= 1; i += 2) {
        Point at = point_along(point_along(center, left, i * w * 0.6), up, h);
        solid_rod(c, at, (Point){ at.x, at.y, car()->header }, 0.005, mirror_frame);
    }
}

static void build_seat(Cockpit *c)
{
    const double half = 0.25;
    const Point back[2] = { { -0.24, half, 0.0 }, { -0.12, half, -0.62 } }, front = { 0.28, half, -0.56 };
    solid_quad(c, back[0], point_mirrored(back[0]), point_mirrored(back[1]), back[1], cloth, shade);
    solid_quad(c, back[1], point_mirrored(back[1]), point_mirrored(front), front, cloth, shade);
    for (int side = -1; side <= 1; side += 2) {
        /* Supports for the ribs and the legs. */
        const double y = side * half;
        solid_quad(c, (Point){ -0.22, y, -0.12 }, (Point){ 0.0, y, -0.20 }, (Point){ 0.02, y, -0.42 },
                   (Point){ -0.13, y, -0.62 }, cloth, shade);
        solid_quad(c, (Point){ 0.02, y, -0.42 }, (Point){ 0.28, y, -0.48 }, (Point){ 0.28, y, -0.60 },
                   (Point){ -0.13, y, -0.62 }, cloth, shade);
    }
    const Point base = { 0.36, middle + 0.02, floor_z + 0.12 }, top = { 0.27, middle + 0.05, -0.46 };
    solid_quad(c, (Point){ glass_x, middle + 0.12, floor_z + 0.12 }, (Point){ glass_x, middle - 0.12, floor_z + 0.12 },
               (Point){ rear_x, middle - 0.12, floor_z + 0.12 }, (Point){ rear_x, middle + 0.12, floor_z + 0.12 },
               ground, shade);
    for (int side = -1; side <= 1; side += 2)
        solid_quad(c, (Point){ glass_x, middle + side * 0.12, floor_z + 0.12 },
                   (Point){ rear_x, middle + side * 0.12, floor_z + 0.12 },
                   (Point){ rear_x, middle + side * 0.16, floor_z }, (Point){ glass_x, middle + side * 0.16, floor_z },
                   ground, shade);
    solid_rod(c, base, top, 0.008, chrome);
    solid_sphere(c, top, 0.024, knob);
}

void stockcar_build(Cockpit *c)
{
    c->solid_count = c->panel_count = 0;
    build_body(c);
    build_dash(c);
    build_cage(c);
    build_mirror(c);
    build_seat(c);
    build_panel(c);
}
