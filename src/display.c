/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "display.h"

#include "gl.h"

#include "game.h"
#include "stockcar.h"

enum {
    SCREEN_WIDTH = 1600,
    SCREEN_HEIGHT = 1200,
    SAMPLES = 4,
    MIRROR_WIDTH = 1024, /* Smoothed by mipmaps. */
    MIRROR_HEIGHT = 424,
    SMALL_WINDOW = 800, /* Up to this width, everything is made smaller. */
    SMALL_MIRROR = 4,   /* The size is divided by this. */
    PANEL_SCALE = 6,
};

/* Sizes in the headset, in metres. */
static const double units_per_metre = GAME_UNITS_PER_INCH / 0.0254;
static const double cockpit_distance = 0.75;
static const double screen_distance = 2.5;
static const double screen_width = 2.8;
static const double menu_distance = 1.3;
static const double menu_width = 1.4;
/* How much of the eye's distance a curved mirror keeps. */
static const double mirror_curve = 0.36, stock_mirror_curve = 0.5;

static bool open_screen(Display *d)
{
    glGenTextures(1, &d->screen_texture);
    glBindTexture(GL_TEXTURE_2D, d->screen_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SCREEN_WIDTH, SCREEN_HEIGHT, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &d->screen_buffer);
    glBindFramebuffer(GL_FRAMEBUFFER, d->screen_buffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, d->screen_texture, 0);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

    glGenRenderbuffers(1, &d->sample_storage);
    glBindRenderbuffer(GL_RENDERBUFFER, d->sample_storage);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, SAMPLES, GL_RGBA8, SCREEN_WIDTH, SCREEN_HEIGHT);
    glGenFramebuffers(1, &d->sample_buffer);
    glBindFramebuffer(GL_FRAMEBUFFER, d->sample_buffer);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, d->sample_storage);
    ok = ok && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return ok;
}

static bool open_cockpit(Display *d)
{
    bool ok = true;
    glGenTextures(2, d->mirror_textures);
    glGenFramebuffers(2, d->mirror_buffers);
    for (int i = 0; i < 2; ++i) {
        glBindTexture(GL_TEXTURE_2D, d->mirror_textures[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, MIRROR_WIDTH, MIRROR_HEIGHT, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, d->mirror_buffers[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               d->mirror_textures[i], 0);
        ok = ok && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glGenTextures(1, &d->panel_texture);
    glBindTexture(GL_TEXTURE_2D, d->panel_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return ok;
}

bool display_open(Display *d, const char *title, VrMode vr, const Settings *settings)
{
    d->settings = settings;
    if (vr == VR_HEADSET)
        vr_preload();
    /* The eyes are smoothed on their own and cannot be copied to a
       multisampled window. */
    d->has_renderer = video_open(&d->video, title, settings->wide && vr == VR_OFF,
                                 vr == VR_OFF ? SAMPLES : 0) && render_open(&d->renderer);
    d->has_cockpit = d->has_renderer && open_cockpit(d);
    if (vr == VR_OFF) {
        /* Tests run without a picture on the dummy driver. */
        const char *driver = SDL_GetCurrentVideoDriver();
        return d->video.context || (driver && !SDL_strcmp(driver, "dummy"));
    }
    if (!d->has_renderer || !open_screen(d) || !d->has_cockpit) {
        SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "VR needs OpenGL 3.3");
        return false;
    }
    d->vr = vr_open(title, vr == VR_SIMULATED);
    if (!d->vr)
        return false;
    SDL_Log("VR: %s", vr_description(d->vr));
    vr_set_samples(d->vr, vr_sample_mask(d->vr) & SAMPLES);
    /* The headset sets the pace. */
    SDL_GL_SetSwapInterval(0);
    return true;
}

void display_end_vr(Display *d)
{
    vr_close(d->vr);
    d->vr = NULL;
    SDL_GL_SetSwapInterval(1);
}

void display_close(Display *d)
{
    vr_close(d->vr);
    render_close(&d->renderer);
    cockpit_close(&d->cockpit);
    video_close(&d->video);
}

/* Lets a view that is as wide as the screen continue over a wider part of
   the framebuffer and the height of the picture. Left is where the picture
   starts in that part. */
static void widen(Display *d, const SceneSegment *segment, const Picture *screen, int left, int width,
                  int full_width)
{
    float middle = ((float)segment->y + (float)segment->height / 2) / (float)screen->height;
    const float area[4] = {
        (float)width / (float)full_width, (float)segment->height / (float)screen->height,
        (2 * (float)left + (float)width) / (float)full_width - 1, 1 - 2 * middle,
    };
    render_area(&d->renderer, area);
}

/* Shows more of the world at the sides. The 2D picture covers what is too
   much in the middle. */
static void draw_wide(Display *d, const SceneCapture *c, const SceneSegment *segment, int left, int top,
                      int width, int height, int full_width)
{
    glViewport(0, top, full_width, height);
    widen(d, segment, &c->current->screen, left, width, full_width);
    render_segment(&d->renderer, c, c->current, segment, d->video.colors, NULL);
    render_area(&d->renderer, NULL);
}

/* The picture that a monitor shows, in a 4:3 area of the bound framebuffer.
   If full_width is larger than the area, 3D views may use all of it. */
static void draw_flat(Display *d, const SceneCapture *c, int left, int top, int width, int height,
                      int full_width)
{
    Video *v = &d->video;
    const Scene *scene = c->current;
    glViewport(left, top, width, height);
    int across = scene->screen.width, down = scene->screen.height;
    if (!d->has_renderer || !scene->segment_count) {
        video_draw(v, &scene->screen, -1);
        return;
    }
    for (int i = 0; i < scene->segment_count; ++i) {
        const SceneSegment *segment = &scene->segments[i];
        video_draw(v, &segment->background, game->key_color);
        if (!i && full_width > width && segment->width == across) {
            draw_wide(d, c, segment, left, top, width, height, full_width);
            glViewport(left, top, width, height);
            continue;
        }
        glViewport(left + segment->x * width / across,
                   top + (down - segment->y - segment->height) * height / down,
                   segment->width * width / across, segment->height * height / down);
        render_segment(&d->renderer, c, scene, segment, v->colors, NULL);
        glViewport(left, top, width, height);
    }
    video_draw(v, &scene->screen, game->key_color);
}

/* Seat positions in the game's axes and units to clip space: depth, left, up. */
static Transform eye_transform(const VrEye *e)
{
    /* Rows of the seat-to-eye rotation, for x right, y up, z backward. */
    const float *r = e->rot;
    Transform t;
    double rows[3][4];
    for (int i = 0; i < 3; ++i) {
        rows[i][0] = -r[6 + i]; /* forward */
        rows[i][1] = -r[i];     /* left */
        rows[i][2] = r[3 + i];  /* up */
        rows[i][3] = -(r[i] * e->pos[0] + r[3 + i] * e->pos[1] + r[6 + i] * e->pos[2]) * units_per_metre;
    }
    double width = e->tan_right - e->tan_left, height = e->tan_up - e->tan_down;
    for (int k = 0; k < 4; ++k) {
        double depth = -rows[2][k];
        double x = (2 * rows[0][k] - (e->tan_right + e->tan_left) * depth) / width;
        double y = (2 * rows[1][k] - (e->tan_up + e->tan_down) * depth) / height;
        double column[3] = { depth, -x, y };
        for (int i = 0; i < 3; ++i)
            *(k < 3 ? &t.rotation[3 * i + k] : &t.position[i]) = column[i];
    }
    return t;
}

/* The zoom of a view, or NULL if it is empty. */
static const Transform *segment_base(const Scene *scene, const SceneSegment *segment)
{
    if (!segment->count || !segment->width || !segment->height)
        return NULL;
    int root = scene->items[segment->first].matrix;
    while (scene->matrices[root].parent >= 0)
        root = scene->matrices[root].parent;
    return &scene->matrices[root].base;
}

/* The dashboard and text in the direction where the game's view has them. */
static void draw_picture(Display *d, const Scene *scene, const Picture *screen, double metres,
                         const Transform *eye)
{
    const SceneSegment *segment = &scene->segments[0];
    const Transform *base = segment_base(scene, segment);
    if (!base)
        return;
    const double *zoom = base->rotation;
    double distance = metres * units_per_metre;
    double x0 = -2.0 * segment->x / segment->width - 1;
    double x1 = x0 + 2.0 * screen->width / segment->width;
    double y0 = 1 + 2.0 * segment->y / segment->height;
    double y1 = y0 - 2.0 * screen->height / segment->height;
    unsigned texture = video_upload(&d->video, screen, game->key_color);
    render_picture(&d->renderer, texture, false, distance,
                   -(x0 * zoom[0] + zoom[3]) * distance / zoom[4],
                   (y0 * zoom[0] - zoom[6]) * distance / zoom[8],
                   -(x1 * zoom[0] + zoom[3]) * distance / zoom[4],
                   (y1 * zoom[0] - zoom[6]) * distance / zoom[8], eye);
}

/* Text over the windscreen of a stock car is brighter than the picture of
   the car there, and has a dark shadow. Returns whether there is any. */
static bool copy_bright(const Picture *screen, const uint32_t colors[256], Picture *out)
{
    int width = screen->width, height = screen->height;
    bool bright[256], found = false;
    for (int i = 0; i < 256; ++i) {
        uint32_t color = colors[i];
        bright[i] = i != game->key_color &&
                    SDL_max(SDL_max(color & 0xff, color >> 8 & 0xff), color >> 16 & 0xff) >= 150;
    }
    for (int y = 2; y < height - 2; ++y) {
        for (int x = 2; x < width - 2; ++x) {
            int at = y * width + x;
            if (!bright[screen->pixels[at]] ||
                !stockcar_text_place((double)x * VGA_WIDTH / width, (double)y * VGA_HEIGHT / height))
                continue;
            found = true;
            for (int v = -2; v <= 2; ++v)
                memcpy(out->pixels + at + v * width - 2, screen->pixels + at + v * width - 2, 5);
        }
    }
    return found;
}

/* The part above the dashboard: text, messages and sparks. */
static void draw_text(Display *d, const Scene *scene, const Transform *eye)
{
    static Picture picture;
    const Picture *screen = &scene->screen;
    /* There are several pictures of each scene. */
    if (scene->time != d->text_time) {
        int width = screen->width, last = game->text_height * screen->height / VGA_HEIGHT * width;
        d->text_time = scene->time;
        d->has_text = !game->stock_car;
        picture.width = width;
        picture.height = screen->height;
        memset(picture.pixels, game->key_color, (size_t)(width * screen->height));
        if (game->stock_car)
            d->has_text = copy_bright(screen, d->video.colors, &picture);
        for (int i = 0; i < last && !game->stock_car; ++i) {
            /* The edge of the windscreen is a line of one pixel. */
            bool line = i >= last - 12 * width && (screen->pixels[i - width] == game->key_color ||
                                                   screen->pixels[i + width] == game->key_color);
            if (!line)
                picture.pixels[i] = screen->pixels[i];
        }
    }
    if (d->has_text)
        draw_picture(d, scene, &picture, d->settings->vr_text / 100.0, eye);
}

static void prepare_cockpit(Display *d, const Scene *scene)
{
    static uint32_t pixels[PANEL_PIXELS * PANEL_SCALE * PANEL_SCALE / 4];
    const uint32_t *colors = d->video.colors;
    /* There are several pictures of each scene. */
    if (scene->time == d->cockpit_time && d->small == d->cockpit_small)
        return;
    d->cockpit_time = scene->time;
    d->cockpit_small = d->small;
    uint32_t brightest = 0;
    for (int i = 0; i < 256; ++i)
        for (int k = 0; k < 24; k += 8)
            brightest = SDL_max(brightest, colors[i] >> k & 0xff);
    d->light = brightest / 255.0;
    cockpit_update(&d->cockpit, &scene->screen, colors);

    /* Pixels of the picture, which is 320x200 or 640x480. */
    const Picture *screen = &scene->screen;
    PanelArea area = cockpit_panel_area();
    int left = area.x * screen->width / VGA_WIDTH, width = area.width * screen->width / VGA_WIDTH;
    int top = area.y * screen->height / VGA_HEIGHT, height = area.height * screen->height / VGA_HEIGHT;
    /* Larger, so that filtering keeps the edges of pixels. */
    int zoom = (d->small ? 2 : PANEL_SCALE) * VGA_WIDTH / screen->width;
    bool resized = width != d->panel_width || zoom != d->panel_zoom;
    bool fresh = resized || memcmp(colors, d->panel_colors, sizeof d->panel_colors);
    d->panel_width = width;
    d->panel_zoom = zoom;
    memcpy(d->panel_colors, colors, sizeof d->panel_colors);
    /* Often only some digits have changed. */
    int first = height, last = 0;
    for (int y = 0; y < height; ++y) {
        const uint8_t *row = screen->pixels + (top + y) * screen->width + left;
        if (!fresh && !memcmp(d->panel + y * width, row, (size_t)width))
            continue;
        memcpy(d->panel + y * width, row, (size_t)width);
        first = SDL_min(first, y);
        last = y + 1;
    }
    if (first >= last)
        return;
    uint32_t *out = pixels;
    for (int y = first; y < last; ++y) {
        const uint32_t *row = out;
        for (int x = 0; x < width; ++x)
            for (int k = 0; k < zoom; ++k)
                *out++ = colors[d->panel[y * width + x]];
        for (int k = 1; k < zoom; ++k, out += width * zoom)
            memcpy(out, row, (size_t)(width * zoom) * sizeof *out);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, d->panel_texture);
    if (resized)
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width * zoom, height * zoom, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    else
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, first * zoom, width * zoom, (last - first) * zoom, GL_RGBA,
                        GL_UNSIGNED_BYTE, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, d->small ? GL_LINEAR : GL_LINEAR_MIPMAP_LINEAR);
    if (!d->small)
        glGenerateMipmap(GL_TEXTURE_2D);
}

/* Draws the world for any eye. The game's own mirrors are other segments with
   cameras of their own, which such an eye must not replace. */
static void draw_world(Display *d, const SceneCapture *c, const Transform *eye)
{
    const Scene *scene = c->current;
    for (int k = 0; k < scene->segment_count; ++k)
        if (scene->segments[k].width == scene->segments[0].width)
            render_segment(&d->renderer, c, scene, &scene->segments[k], d->video.colors, eye);
}

/* The glass as a window for the eye's mirror image behind it. Returns the
   distance from that eye to the glass, or 0 if the glass is not visible. */
static double mirror_transform(const Mirror *m, const Transform *eye, double curve, Transform *out)
{
    Transform seat = transform_inverse(eye);
    double from[3], distance = 0;
    for (int i = 0; i < 3; ++i) {
        from[i] = seat.position[i] - m->center[i] * units_per_metre;
        distance += from[i] * m->normal[i];
    }
    if (distance <= 0)
        return 0;
    /* A curved mirror shows a wider view, like a flat one closer by. */
    for (int i = 0; i < 3; ++i)
        from[i] = (from[i] - 2 * distance * m->normal[i]) * curve;
    distance *= curve;
    const double *axes[2] = { m->left, m->up };
    const double sizes[2] = { m->half_width * units_per_metre, m->half_height * units_per_metre };
    for (int k = 0; k < 3; ++k)
        out->rotation[k] = m->normal[k];
    for (int i = 0; i < 2; ++i) {
        double shift = 0;
        for (int k = 0; k < 3; ++k)
            shift += from[k] * axes[i][k];
        for (int k = 0; k < 3; ++k)
            out->rotation[3 * (i + 1) + k] = (axes[i][k] * distance + shift * m->normal[k]) / sizes[i];
    }
    for (int i = 0; i < 3; ++i) {
        out->position[i] = 0;
        for (int k = 0; k < 3; ++k)
            out->position[i] -= out->rotation[3 * i + k] * (from[k] + m->center[k] * units_per_metre);
    }
    return distance;
}

static void draw_mirror(Display *d, const SceneCapture *c, int side, const Transform *eye)
{
    const Scene *scene = c->current;
    Mirror mirror = cockpit_mirror(side);
    Transform view;
    double curve = d->vr && d->settings->vr_mirrors ? 1 : game->stock_car ? stock_mirror_curve : mirror_curve;
    double near = mirror_transform(&mirror, eye, curve, &view);
    if (near <= 0)
        return;
    int divide = d->small ? SMALL_MIRROR : 1;
    if (divide != d->mirror_divide[side]) {
        d->mirror_divide[side] = divide;
        glBindTexture(GL_TEXTURE_2D, d->mirror_textures[side]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, MIRROR_WIDTH / divide, MIRROR_HEIGHT / divide, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, d->small ? GL_LINEAR : GL_LINEAR_MIPMAP_LINEAR);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, d->mirror_buffers[side]);
    glViewport(0, 0, MIRROR_WIDTH / divide, MIRROR_HEIGHT / divide);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    draw_world(d, c, &view);
    render_car(&d->renderer, c, scene, d->video.colors, &view, near, false);
    if (!d->small) {
        glBindTexture(GL_TEXTURE_2D, d->mirror_textures[side]);
        glGenerateMipmap(GL_TEXTURE_2D);
    }
}

static void draw_cockpit(Display *d, const Transform *eye)
{
    const Cockpit *k = &d->cockpit;
    Renderer *r = &d->renderer;
    render_solid(r, k->solid, k->solid_count, k->version, units_per_metre, d->light, eye);
    render_cockpit(r, k->panel, k->panel_count, false, d->panel_texture, units_per_metre, 1, eye);
    for (int side = 0; side < cockpit_mirror_count(); ++side) {
        Mirror mirror = cockpit_mirror(side);
        CockpitVertex corners[MIRROR_CORNERS];
        Transform view;
        cockpit_glass(&mirror, corners);
        if (mirror_transform(&mirror, eye, 1, &view) > 0)
            render_cockpit(r, corners, MIRROR_CORNERS, true, d->mirror_textures[side], units_per_metre,
                           0.94, eye);
    }
}

/* Whether there is a 3D cockpit for what the game shows. */
static bool can_sit(const Display *d, const Scene *scene)
{
    return d->has_cockpit && scene->driver && scene->segment_count && (scene->car >= 0 || game->stock_car);
}

/* The car around the eye and the text over the world, without the mirrors. */
static void draw_seat(Display *d, const SceneCapture *c, const Transform *eye, bool cockpit)
{
    const Scene *scene = c->current;
    render_car(&d->renderer, c, scene, d->video.colors, eye, 0.02 * units_per_metre, cockpit);
    if (cockpit) {
        draw_cockpit(d, eye);
        draw_text(d, scene, eye);
    } else {
        draw_picture(d, scene, &scene->screen, cockpit_distance, eye);
    }
}

/* Shows a picture that display_end left to the GPU. */
static void show_last(Display *d)
{
    if (d->drawing)
        video_end(&d->video);
    d->drawing = false;
    if (d->fence)
        glDeleteSync(d->fence);
    d->fence = NULL;
}

/* The 3D cockpit in the window, seen like the game's own view. Returns
   false if there is none. */
static bool draw_window_seat(Display *d, const SceneCapture *c)
{
    const Scene *scene = c->current;
    if (!d->settings->cockpit || !can_sit(d, scene))
        return false;
    const SceneSegment *segment = &scene->segments[0];
    const Transform *base = segment_base(scene, segment);
    if (!base || segment->width != scene->screen.width)
        return false;
    int left, top, width, height;
    SDL_GetWindowSizeInPixels(d->video.window, &width, &height);
    d->small = width <= SMALL_WINDOW;
    prepare_cockpit(d, scene);
    /* Slow computers with small screens take turns with the mirrors. */
    ++d->pictures;
    for (int side = 0; side < cockpit_mirror_count(); ++side)
        if (!d->small || cockpit_mirror_count() < 2 || d->pictures % 2 == (unsigned)side ||
            d->mirror_divide[side] != SMALL_MIRROR)
            draw_mirror(d, c, side, base);
    video_viewport(&d->video, &left, &top, &width, &height);
    bool wide = d->settings->wide;
    widen(d, segment, &scene->screen, wide ? left : 0, width, wide ? 2 * left + width : width);
    render_prepare(&d->renderer, c, scene, segment, d->video.colors, base);
    show_last(d);
    video_begin(&d->video);
    glViewport(wide ? 0 : left, top, wide ? 2 * left + width : width, height);
    render_prepared(&d->renderer);
    for (int k = 1; k < scene->segment_count; ++k)
        if (scene->segments[k].width == segment->width)
            render_segment(&d->renderer, c, scene, &scene->segments[k], d->video.colors, base);
    draw_seat(d, c, base, true);
    render_area(&d->renderer, NULL);
    glViewport(left, top, width, height);
    return true;
}

static void draw_eyes(Display *d, const SceneCapture *c, const VrEye eyes[2], bool menu)
{
    const Scene *scene = c->current;
    bool seated = scene->driver && scene->segment_count;
    bool cockpit = d->settings->vr_cockpit && can_sit(d, scene);
    if (cockpit)
        prepare_cockpit(d, scene);
    if (!seated) {
        glBindFramebuffer(GL_FRAMEBUFFER, d->sample_buffer);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        draw_flat(d, c, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, 0);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, d->sample_buffer);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, d->screen_buffer);
        glBlitFramebuffer(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT,
                          GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, d->screen_texture);
        glGenerateMipmap(GL_TEXTURE_2D);
    }
    for (int i = 0; i < 2; ++i) {
        Transform eye = eye_transform(&eyes[i]);
        glDisable(GL_DEPTH_TEST);
        for (int side = 0; side < cockpit_mirror_count() && cockpit; ++side)
            draw_mirror(d, c, side, &eye);
        vr_bind_eye(d->vr, i);
#ifndef PAPYRUS_GLES
        glEnable(GL_MULTISAMPLE);
#endif
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        if (seated) {
            draw_world(d, c, &eye);
            draw_seat(d, c, &eye, cockpit);
        } else {
            double half = screen_width / 2 * units_per_metre, distance = screen_distance * units_per_metre;
            render_picture(&d->renderer, d->screen_texture, true, distance, half, half * 0.75, -half,
                           -half * 0.75, &eye);
        }
        if (menu) {
            double half = menu_width / 2 * units_per_metre;
            render_picture(&d->renderer, d->video.overlay, false, menu_distance * units_per_metre, half,
                           half * 0.75, -half, -half * 0.75, &eye);
        }
        vr_finish_eye(d->vr, i);
    }
    vr_end_frame(d->vr);
}

bool display_draw(Display *d, SceneCapture *c, Menu *menu)
{
    VrEye eyes[2];
    int state = d->vr ? vr_begin_frame(d->vr, eyes) : VR_IDLE;
    /* After the wait, so that the scene is as new as possible. */
    scene_take(c);
    const Scene *scene = c->current;
    if (scene) {
        video_palette(&d->video, scene->dac);
        if (d->has_renderer && scene->segment_count)
            render_pose(&d->renderer, c->previous, scene, d->settings->smooth ? SDL_GetTicksNS() : UINT64_MAX);
    }
    if (menu && d->video.program && state != VR_SKIP) {
        menu_draw(menu);
        video_upload_overlay(&d->video, menu->pixels, MENU_WIDTH, MENU_HEIGHT);
    }
    if (state == VR_RENDER && scene) {
        draw_eyes(d, c, eyes, menu != NULL);
        int width, height;
        SDL_GetWindowSizeInPixels(d->video.window, &width, &height);
        vr_mirror(d->vr, width, height);
        return true;
    }
    if (state == VR_RENDER)
        vr_end_frame(d->vr);
    if (!scene)
        return false;
    if (state == VR_IDLE && d->video.program) {
        if (!draw_window_seat(d, c)) {
            int left, top, width, height;
            show_last(d);
            video_begin(&d->video);
            video_viewport(&d->video, &left, &top, &width, &height);
            draw_flat(d, c, left, top, width, height, d->settings->wide ? 2 * left + width : 0);
        }
        if (menu)
            video_draw_overlay(&d->video);
    }
    return true;
}

void display_picture(Display *d, const SceneCapture *c,
                     uint32_t pixels[STATE_PICTURE_WIDTH * STATE_PICTURE_HEIGHT])
{
    SDL_Surface *surface = video_read(&d->video, &c->current->screen, false);
    memset(pixels, 0, STATE_PICTURE_WIDTH * STATE_PICTURE_HEIGHT * sizeof *pixels);
    for (int i = 0; surface && i < STATE_PICTURE_WIDTH * STATE_PICTURE_HEIGHT; ++i) {
        /* The average of the area. */
        int x = i % STATE_PICTURE_WIDTH, y = i / STATE_PICTURE_WIDTH;
        int left = x * surface->w / STATE_PICTURE_WIDTH, top = y * surface->h / STATE_PICTURE_HEIGHT;
        int right = SDL_max((x + 1) * surface->w / STATE_PICTURE_WIDTH, left + 1);
        int bottom = SDL_max((y + 1) * surface->h / STATE_PICTURE_HEIGHT, top + 1);
        uint32_t sum[3] = { 0 }, count = (uint32_t)((right - left) * (bottom - top));
        for (int v = top; v < bottom && v < surface->h; ++v) {
            const uint8_t *row = (const uint8_t *)surface->pixels + v * surface->pitch;
            for (int u = left; u < right && u < surface->w; ++u)
                for (int k = 0; k < 3; ++k)
                    sum[k] += row[4 * u + k];
        }
        pixels[i] = 0xff000000 | sum[2] / count << 16 | sum[1] / count << 8 | sum[0] / count;
    }
    SDL_DestroySurface(surface);
}

bool display_save(Display *d, const SceneCapture *c, const char *path)
{
    return video_save(&d->video, &c->current->screen, d->settings->wide && !d->vr, path);
}

void display_end(Display *d)
{
    if (!d->video.program)
        return;
    d->drawing = true;
#ifndef __EMSCRIPTEN__
    /* Some drivers wait for the GPU before they show a picture. Slow
       computers prepare the next one in that time. */
    if (d->small && !d->vr) {
        /* Without the fence, that of the R36S would not start yet. */
        d->fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        glFlush();
        return;
    }
#endif
    show_last(d);
}
