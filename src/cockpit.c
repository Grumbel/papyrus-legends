/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "cockpit.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "game.h"

typedef struct {
    double x, y, z;
} Point;

typedef struct {
    double red, green, blue, gloss;
} Paint;

static const Paint wall = { 0.27, 0.24, 0.28, 0.1 }, floor_paint = { 0.13, 0.13, 0.14, 0 },
                   seat = { 0.16, 0.17, 0.22, 0 }, frame = { 0.2, 0.18, 0.21, 0.1 },
                   console_paint = { 0.24, 0.24, 0.26, 0.1 },
                   rim = { 0.86, 0.86, 0.88, 0.3 }, metal = { 0.62, 0.62, 0.64, 0.6 },
                   black_knob = { 0.17, 0.17, 0.18, 0.9 }, white_knob = { 0.88, 0.88, 0.9, 0.5 },
                   grip = { 0.4, 0.4, 0.41, 0.1 }, grip_end = { 0.12, 0.12, 0.12, 0 },
                   housing = { 0.9, 0.9, 0.92, 0.4 }, edge = { 0.1, 0.1, 0.11, 0.2 };

static const Point light = { -0.33, 0.42, 0.845 };

static Point add(Point a, Point b)
{
    return (Point){ a.x + b.x, a.y + b.y, a.z + b.z };
}

static Point scale(Point a, double s)
{
    return (Point){ a.x * s, a.y * s, a.z * s };
}

static Point along(Point a, Point b, double s)
{
    return add(a, scale(b, s));
}

static double dot(Point a, Point b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static Point cross(Point a, Point b)
{
    return (Point){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

static Point unit(Point a)
{
    double length = sqrt(dot(a, a));
    return length > 0 ? scale(a, 1 / length) : a;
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
static uint32_t lit(Point p, Point normal, Paint paint, double depth)
{
    double level = 0.55 + 0.5 * SDL_max(dot(normal, light), 0.0);
    Point half = unit(add(light, unit(scale(p, -1))));
    double shine = paint.gloss * pow(SDL_max(dot(normal, half), 0.0), 40);
    level *= depth;
    return pack(paint.red * level + shine, paint.green * level + shine, paint.blue * level + shine);
}

static CockpitVertex vertex(Point p, uint32_t color)
{
    return (CockpitVertex){ { (float)p.x, (float)p.y, (float)p.z }, 0, 0, color };
}

static void triangle(Cockpit *c, CockpitVertex a, CockpitVertex b, CockpitVertex d)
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

static double shadow(Point p)
{
    double level = 1 + (p.z + 0.1) * 1.7 - SDL_max(p.x - 0.3, 0.0) * 1.6;
    return SDL_clamp(level, 0.12, 1.0);
}

/* A flat surface that the driver sees. */
static void quad(Cockpit *c, Point a, Point b, Point d, Point e, Paint paint, bool inside)
{
    Point corners[4] = { a, b, d, e };
    CockpitVertex v[4];
    Point normal = unit(cross(add(d, scale(a, -1)), add(e, scale(b, -1))));
    if (dot(normal, a) > 0)
        normal = scale(normal, -1);
    for (int i = 0; i < 4; ++i)
        v[i] = vertex(corners[i], lit(corners[i], normal, paint, inside ? shadow(corners[i]) : 1));
    triangle(c, v[0], v[1], v[2]);
    triangle(c, v[0], v[2], v[3]);
}

static Point mirrored(Point p)
{
    p.y = -p.y;
    return p;
}

static void sphere(Cockpit *c, Point center, double radius, Paint paint)
{
    enum { AROUND = 18, UP = 12 };
    CockpitVertex rows[UP + 1][AROUND + 1];
    for (int i = 0; i <= UP; ++i) {
        for (int j = 0; j <= AROUND; ++j) {
            double a = i * SDL_PI_D / UP, b = j * 2 * SDL_PI_D / AROUND;
            Point n = { sin(a) * cos(b), sin(a) * sin(b), cos(a) };
            Point p = along(center, n, radius);
            rows[i][j] = vertex(p, lit(p, n, paint, 1));
        }
    }
    for (int i = 0; i < UP; ++i) {
        for (int j = 0; j < AROUND; ++j) {
            triangle(c, rows[i][j], rows[i + 1][j], rows[i + 1][j + 1]);
            triangle(c, rows[i][j], rows[i + 1][j + 1], rows[i][j + 1]);
        }
    }
}

/* Two vectors at right angles to a direction and to each other. */
static void sides(Point direction, Point *a, Point *b)
{
    Point up = fabs(direction.z) < 0.9 ? (Point){ 0, 0, 1 } : (Point){ 1, 0, 0 };
    *a = unit(cross(up, direction));
    *b = cross(direction, *a);
}

static void rod(Cockpit *c, Point from, Point to, double radius, Paint paint)
{
    enum { AROUND = 14 };
    Point a, b, direction = unit(add(to, scale(from, -1)));
    sides(direction, &a, &b);
    CockpitVertex rows[2][AROUND + 1];
    for (int i = 0; i <= AROUND; ++i) {
        double t = i * 2 * SDL_PI_D / AROUND;
        Point n = add(scale(a, cos(t)), scale(b, sin(t)));
        Point p = along(from, n, radius), q = along(to, n, radius);
        rows[0][i] = vertex(p, lit(p, n, paint, 1));
        rows[1][i] = vertex(q, lit(q, n, paint, 1));
    }
    for (int i = 0; i < AROUND; ++i) {
        triangle(c, rows[0][i], rows[1][i], rows[1][i + 1]);
        triangle(c, rows[0][i], rows[1][i + 1], rows[0][i + 1]);
    }
}

static void disc(Cockpit *c, Point center, Point normal, double radius, Paint paint)
{
    enum { AROUND = 14 };
    Point a, b;
    sides(normal, &a, &b);
    CockpitVertex middle = vertex(center, lit(center, normal, paint, 1)), last = middle;
    for (int i = 0; i <= AROUND; ++i) {
        double t = i * 2 * SDL_PI_D / AROUND;
        Point p = along(along(center, a, radius * cos(t)), b, radius * sin(t));
        CockpitVertex next = vertex(p, lit(p, normal, paint, 1));
        if (i)
            triangle(c, middle, last, next);
        last = next;
    }
}

/* The space below the opening */

/* The left half at several distances, just inside the skin of the car's
   model: edge of the opening or the cowl, side, lower side, floor. */
static const Point sections[][4] = {
    { { -0.350, 0.220, -0.142 }, { -0.35, 0.225, -0.28 }, { -0.35, 0.22, -0.40 }, { -0.35, 0.18, -0.48 } },
    { { 0.259, 0.128, -0.064 }, { 0.26, 0.198, -0.165 }, { 0.26, 0.198, -0.38 }, { 0.26, 0.16, -0.48 } },
    { { 0.43, 0.082, -0.12 }, { 0.43, 0.176, -0.22 }, { 0.43, 0.176, -0.40 }, { 0.43, 0.145, -0.49 } },
    { { 0.60, 0.070, -0.18 }, { 0.60, 0.155, -0.27 }, { 0.60, 0.155, -0.42 }, { 0.60, 0.13, -0.50 } },
    { { 1.10, 0.035, -0.37 }, { 1.10, 0.085, -0.42 }, { 1.10, 0.085, -0.50 }, { 1.10, 0.07, -0.54 } },
};

static void build_tub(Cockpit *c)
{
    enum { SECTIONS = SDL_arraysize(sections) };
    for (int i = 0; i + 1 < SECTIONS; ++i) {
        const Point *a = sections[i], *b = sections[i + 1];
        for (int k = 0; k < 3; ++k) {
            quad(c, a[k], b[k], b[k + 1], a[k + 1], wall, true);
            quad(c, mirrored(a[k]), mirrored(b[k]), mirrored(b[k + 1]), mirrored(a[k + 1]), wall, true);
        }
        quad(c, a[3], b[3], mirrored(b[3]), mirrored(a[3]), floor_paint, true);
        if (i)
            quad(c, a[0], b[0], mirrored(b[0]), mirrored(a[0]), floor_paint, true);
    }
    for (int end = 0; end < SECTIONS; end += SECTIONS - 1) {
        const Point *a = sections[end];
        for (int k = 0; k < 3; ++k)
            quad(c, a[k], mirrored(a[k]), mirrored(a[k + 1]), a[k + 1], floor_paint, true);
    }
    Point top = { -0.31, 0.19, -0.15 }, low = { -0.10, 0.17, -0.44 }, front = { 0.18, 0.16, -0.40 };
    quad(c, top, mirrored(top), mirrored(low), low, seat, true);
    quad(c, low, mirrored(low), mirrored(front), front, seat, true);

    static const Point edges[] = {
        { 0.262, 0.095, -0.0605 }, { 0.260, 0.118, -0.0615 }, { 0.250, 0.130, -0.0635 },
        { 0.225, 0.139, -0.067 }, { -0.33, 0.220, -0.138 }, { -0.35, 0.205, -0.141 },
    };
    const int last = SDL_arraysize(edges) - 1;
    const double radius = 0.0045;
    for (int i = 0; i <= last; ++i) {
        for (int side = 0; side < 2; ++side) {
            Point a = side ? mirrored(edges[i]) : edges[i];
            sphere(c, a, radius, rim);
            if (i < last)
                rod(c, a, side ? mirrored(edges[i + 1]) : edges[i + 1], radius, rim);
        }
    }
    rod(c, edges[0], mirrored(edges[0]), radius, rim);
    rod(c, edges[last], mirrored(edges[last]), radius, rim);
}

/* The panel */

static const Point panel_center = { 0.33, 0, -0.165 };

/* Coordinates in the picture are for 320x200 pixels, also in SVGA. */
typedef struct {
    float x, y;
} Spot;

enum { MAX_CORNERS = 12 };

/* Parts of the picture that become surfaces of their own. */
typedef struct {
    double height; /* How far it stands out. */
    int count;
    Spot corners[MAX_CORNERS];
} Part;

typedef struct {
    PanelArea area;
    double pixel; /* Width in metres. */
    Part parts[3];
} Panel;

static const Panel panels[] = {
    { /* The wide part, and the narrow one that has the levels of the
         anti-roll bars and the brakes. */
        .area = { 68, 120, 184, 80 },
        .pixel = 0.00149,
        .parts = {
            { 0, 7, { { 100, 137 }, { 135, 124.5f }, { 233, 124.5f }, { 246.5f, 131.5f }, { 246.5f, 193 },
                      { 245, 194.5f }, { 100, 194.5f } } },
            { 0.005, 8, { { 72.5f, 134 }, { 74.5f, 132.5f }, { 99, 132.5f }, { 101, 134 }, { 98, 197 },
                          { 97, 198.5f }, { 74, 198.5f }, { 72.5f, 197 } } },
        },
    },
    { /* The display, the gear and the knob for the boost. */
        .area = { 50, 110, 212, 90 },
        .pixel = 0.00136,
        .parts = {
            { 0, 6, { { 86, 144 }, { 113.5f, 112 }, { 207.5f, 112 }, { 235, 144 }, { 235, 195 }, { 86, 195 } } },
            { 0.003, 4, { { 237.5f, 163 }, { 260, 163 }, { 260, 199.5f }, { 237.5f, 199.5f } } },
            { 0.006, 12, { { 83.2f, 180.5f }, { 81.3f, 186.3f }, { 76.2f, 190.6f }, { 69.2f, 192.2f },
                           { 62.2f, 190.6f }, { 57.1f, 186.3f }, { 55.2f, 180.5f }, { 57.1f, 174.7f },
                           { 62.2f, 170.4f }, { 69.2f, 168.8f }, { 76.2f, 170.4f }, { 81.3f, 174.7f } } },
        },
    },
    { /* The same in SVGA. */
        .area = { 50, 110, 212, 90 },
        .pixel = 0.00136,
        .parts = {
            { 0, 6, { { 84.5f, 146.5f }, { 113, 118.5f }, { 207, 118.5f }, { 235.5f, 146.5f }, { 235.5f, 188 },
                      { 84.5f, 188 } } },
            { 0.003, 4, { { 237.5f, 160.5f }, { 259.5f, 160.5f }, { 259.5f, 191 }, { 237.5f, 191 } } },
            { 0.006, 12, { { 82.2f, 177.5f }, { 80.4f, 183 }, { 75.3f, 187 }, { 68.4f, 188.4f },
                           { 61.5f, 187 }, { 56.4f, 183 }, { 54.6f, 177.5f }, { 56.4f, 172 },
                           { 61.5f, 168 }, { 68.4f, 166.6f }, { 75.3f, 168 }, { 80.4f, 172 } } },
        },
    },
};

static const Panel *find_panel(int height)
{
    return &panels[game->panel + (game->panel && height > VGA_HEIGHT)];
}

PanelArea cockpit_panel_area(void)
{
    return panels[game->panel].area;
}

/* A position on the panel, moved to the driver by height. It is tilted to
   face the driver. */
static Point panel_point(double pixel, Spot at, double height)
{
    const double tilt = 15 * SDL_PI_D / 180;
    const Point up = { sin(tilt), 0, cos(tilt) }, out = { -cos(tilt), 0, sin(tilt) };
    Point p = along(along(panel_center, up, (159 - at.y) * 1.2 * pixel), out, height);
    p.y -= (at.x - 159.5) * pixel;
    return p;
}

static void build_part(Cockpit *c, const Panel *panel, const Part *part)
{
    int count = part->count;
    double pixel = panel->pixel;
    for (int i = 0; i < count; ++i) {
        Spot a = part->corners[i], b = part->corners[(i + 1) % count];
        quad(c, panel_point(pixel, a, part->height), panel_point(pixel, b, part->height),
             panel_point(pixel, b, -0.03), panel_point(pixel, a, -0.03), frame, true);
    }
    for (int i = 2; i < count; ++i) {
        const int corners[3] = { 0, i - 1, i };
        for (int k = 0; k < 3 && c->panel_count < (int)SDL_arraysize(c->panel); ++k) {
            Spot at = part->corners[corners[k]];
            CockpitVertex v = vertex(panel_point(pixel, at, part->height), 0xffffffff);
            v.u = (at.x - panel->area.x) / panel->area.width;
            v.v = (at.y - panel->area.y) / panel->area.height;
            c->panel[c->panel_count++] = v;
        }
    }
}

/* Levers */

static Point lean(Point base, double forward, double left, double length)
{
    Point direction = { sin(forward), sin(left), 1 };
    return along(base, unit(direction), length);
}

/* A box that stands on the floor. */
static void console(Cockpit *c, double x0, double x1, double y0, double y1, double z)
{
    const double low = -0.485;
    const Point top[4] = { { x0, y0, z }, { x1, y0, z }, { x1, y1, z }, { x0, y1, z } };
    quad(c, top[0], top[1], top[2], top[3], console_paint, true);
    for (int i = 0; i < 4; ++i) {
        Point a = top[i], b = top[(i + 1) % 4], d = b, e = a;
        d.z = e.z = low;
        quad(c, a, b, d, e, console_paint, true);
    }
}

static void build_levers(Cockpit *c)
{
    static const double places[3] = { 0.183, 0.161, 0.137 };
    console(c, 0.23, 0.34, 0.12, 0.197, -0.325);
    for (int i = 0; i < 3; ++i) {
        Point base = { 0.285, places[i], -0.33 };
        /* The highest light is the lever's front end. */
        double forward = (3.5 - c->levers[i]) * 7 * SDL_PI_D / 180;
        Point knob = lean(base, forward, 0, i == 1 ? 0.105 : 0.115);
        rod(c, base, knob, 0.003, metal);
        sphere(c, knob, 0.0105, i < 2 ? black_knob : white_knob);
    }

    Point base = { 0.30, -0.172, -0.36 };
    double left = c->shifting ? 0 : 11 * SDL_PI_D / 180, forward = c->shifting ? -0.12 : 0.04;
    Point low = lean(base, forward, left, 0.075), high = lean(base, forward, left, 0.158);
    Point normal = unit(add(high, scale(low, -1)));
    console(c, 0.25, 0.35, -0.197, -0.145, -0.345);
    rod(c, base, low, 0.006, metal);
    rod(c, low, high, 0.0155, grip);
    disc(c, high, normal, 0.0155, grip);
    disc(c, along(high, normal, 0.0005), normal, 0.011, grip_end);
}

/* Mirrors */

static Point point(const double p[3])
{
    return (Point){ p[0], p[1], p[2] };
}

static void set(double out[3], Point p)
{
    out[0] = p.x;
    out[1] = p.y;
    out[2] = p.z;
}

Mirror cockpit_mirror(int side)
{
    double sign = side ? -1 : 1;
    Point center = { 0.44, 0.34 * sign, -0.105 };
    /* Half way between the driver and what the middle shows. */
    Point behind = unit((Point){ -1, 0.2 * sign, -0.02 });
    Point normal = unit(add(unit(scale(center, -1)), behind));
    Point left = unit(cross((Point){ 0, 0, 1 }, scale(normal, -1)));
    Mirror m = { .half_width = 0.075, .half_height = 0.031 };
    set(m.center, center);
    set(m.normal, normal);
    set(m.left, left);
    set(m.up, cross(scale(normal, -1), left));
    return m;
}

/* A rounded rectangle. */
static void mirror_corner(int index, double *x, double *y)
{
    double t = (index + 0.5) * 2 * SDL_PI_D / MIRROR_CORNERS;
    double a = cos(t), b = sin(t);
    *x = copysign(pow(fabs(a), 0.45), a);
    *y = copysign(pow(fabs(b), 0.45), b);
}

static Point mirror_point(const Mirror *m, double x, double y, double height)
{
    Point p = along(point(m->center), point(m->left), x);
    return along(along(p, point(m->up), y), point(m->normal), height);
}

void cockpit_glass(const Mirror *m, CockpitVertex corners[MIRROR_CORNERS])
{
    for (int i = 0; i < MIRROR_CORNERS; ++i) {
        double x, y;
        mirror_corner(i, &x, &y);
        corners[i] = vertex(mirror_point(m, x * m->half_width, y * m->half_height, 0), 0xffffffff);
        corners[i].u = (float)(1 - x) / 2;
        corners[i].v = (float)(1 + y) / 2;
    }
}

static void build_mirror(Cockpit *c, int side)
{
    /* Rings from the front edge of the housing to its nose. */
    static const double rings[][2] = {
        { 1, 0.004 }, { 1.02, -0.012 }, { 0.93, -0.034 }, { 0.72, -0.054 }, { 0.4, -0.066 }, { 0, -0.07 },
    };
    enum { RINGS = SDL_arraysize(rings) };
    const double border = 0.007;
    Mirror m = cockpit_mirror(side);
    CockpitVertex rows[RINGS][MIRROR_CORNERS];
    Point normal = point(m.normal), middle = along(point(m.center), normal, -0.03);
    for (int i = 0; i < MIRROR_CORNERS; ++i) {
        double x, y;
        mirror_corner(i, &x, &y);
        for (int k = 0; k < RINGS; ++k) {
            Point p = mirror_point(&m, x * (m.half_width + border) * rings[k][0],
                                   y * (m.half_height + border) * rings[k][0], rings[k][1]);
            /* Good enough for a smooth body: away from its middle. */
            Point away = add(p, scale(middle, -1));
            away = add(away, scale(point(m.left), -0.6 * dot(away, point(m.left))));
            rows[k][i] = vertex(p, lit(p, unit(away), housing, 1));
        }
    }
    for (int i = 0; i < MIRROR_CORNERS; ++i) {
        int next = (i + 1) % MIRROR_CORNERS;
        for (int k = 0; k + 1 < RINGS; ++k) {
            triangle(c, rows[k][i], rows[k + 1][i], rows[k + 1][next]);
            triangle(c, rows[k][i], rows[k + 1][next], rows[k][next]);
        }
        /* From the edge of the housing in to the glass. */
        double x0, y0, x1, y1;
        mirror_corner(i, &x0, &y0);
        mirror_corner(next, &x1, &y1);
        double w = m.half_width, h = m.half_height;
        quad(c, mirror_point(&m, x0 * (w + border), y0 * (h + border), 0.004),
             mirror_point(&m, x1 * (w + border), y1 * (h + border), 0.004),
             mirror_point(&m, x1 * w, y1 * h, 0), mirror_point(&m, x0 * w, y0 * h, 0), edge, false);
    }
    double sign = side ? -1 : 1;
    Point foot = { 0.40, 0.175 * sign, -0.19 };
    rod(c, foot, mirror_point(&m, side ? 0.03 : -0.03, -0.02, -0.03), 0.006, edge);
}

static int brightness(uint32_t color)
{
    return (int)(color & 0xff) + (int)(color >> 8 & 0xff) + (int)(color >> 16 & 0xff);
}

static int spot_brightness(const Picture *screen, const uint32_t colors[256], double x, double y)
{
    int column = (int)(x * screen->width / VGA_WIDTH), row = (int)(y * screen->height / VGA_HEIGHT);
    return brightness(colors[screen->pixels[row * screen->width + column]]);
}

/* The levels of the front and rear anti-roll bar and the brake bias. */
static void read_levels(const Picture *screen, const uint32_t colors[256], int levers[3])
{
    /* Columns of eight lights, one of which is on. */
    static const int columns[3] = { 78, 84, 91 };
    /* Or bars of eight parts, in VGA and SVGA. */
    static const double rows[2][3] = { { 136.5, 142.5, 148.5 }, { 140.3, 143.2, 146.1 } };
    for (int i = 0; i < 3; ++i) {
        int best = -1, dark = 0;
        levers[i] = 3;
        for (int k = 0; k < 8; ++k) {
            if (game->panel) {
                double y = rows[screen->height > VGA_HEIGHT][i];
                dark += spot_brightness(screen, colors, 198 + 2 * k, y) < 200;
                continue;
            }
            int level = spot_brightness(screen, colors, columns[i], 144 + 3 * k);
            if (level > best) {
                best = level;
                levers[i] = k;
            }
        }
        if (game->panel)
            levers[i] = SDL_clamp(8 - dark, 0, 7);
    }
}

void cockpit_update(Cockpit *c, const Picture *screen, const uint32_t colors[256])
{
    int levers[3], height = screen->height;
    read_levels(screen, colors, levers);
    /* The picture's gear lever is upright or leans to this place. */
    int shifting = !game->panel && spot_brightness(screen, colors, 250, 163) < 150;
    if (c->solid && shifting == c->shifting && height == c->height && !memcmp(levers, c->levers, sizeof levers))
        return;
    memcpy(c->levers, levers, sizeof levers);
    c->shifting = shifting;
    c->height = height;
    c->solid_count = c->panel_count = 0;
    build_tub(c);
    const Panel *panel = find_panel(height);
    for (int i = 0; i < (int)SDL_arraysize(panel->parts) && panel->parts[i].count; ++i)
        build_part(c, panel, &panel->parts[i]);
    build_levers(c);
    build_mirror(c, 0);
    build_mirror(c, 1);
}

void cockpit_close(Cockpit *c)
{
    SDL_free(c->solid);
}
