/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "display.h"

#include <epoxy/gl.h>

#include "game.h"

enum { SCREEN_WIDTH = 1600, SCREEN_HEIGHT = 1200, SAMPLES = 4 };

/* Sizes in the headset, in metres. */
static const double units_per_metre = GAME_UNITS_PER_INCH / 0.0254;
static const double cockpit_distance = 0.75;
static const double screen_distance = 2.5;
static const double screen_width = 2.8;
static const double menu_distance = 1.3;
static const double menu_width = 1.4;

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

bool display_open(Display *d, VrMode vr)
{
    if (vr == VR_HEADSET)
        vr_preload();
    /* The eyes are smoothed on their own and cannot be copied to a
       multisampled window. */
    d->has_renderer = video_open(&d->video, vr == VR_OFF ? SAMPLES : 0) && render_open(&d->renderer);
    if (vr == VR_OFF)
        return true;
    if (!d->has_renderer || !open_screen(d)) {
        SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "VR needs OpenGL 3.3");
        return false;
    }
    d->vr = vr_open("IndyCar Racing", vr == VR_SIMULATED);
    if (!d->vr)
        return false;
    SDL_Log("VR: %s", vr_description(d->vr));
    vr_set_samples(d->vr, vr_sample_mask(d->vr) & SAMPLES);
    /* The headset sets the pace. */
    SDL_GL_SetSwapInterval(0);
    return true;
}

void display_close(Display *d)
{
    vr_close(d->vr);
    render_close(&d->renderer);
    video_close(&d->video);
}

/* The picture that a monitor shows, in a 4:3 area of the bound framebuffer. */
static void draw_flat(Display *d, const SceneCapture *c, int left, int top, int width, int height)
{
    Video *v = &d->video;
    const Scene *scene = c->current;
    glViewport(left, top, width, height);
    if (!d->has_renderer || !scene->segment_count) {
        video_draw(v, scene->screen, -1);
        return;
    }
    for (int i = 0; i < scene->segment_count; ++i) {
        const SceneSegment *segment = &scene->segments[i];
        video_draw(v, segment->background, KEY_COLOR);
        glViewport(left + segment->x * width / VGA_WIDTH,
                   top + (VGA_HEIGHT - segment->y - segment->height) * height / VGA_HEIGHT,
                   segment->width * width / VGA_WIDTH, segment->height * height / VGA_HEIGHT);
        render_segment(&d->renderer, c, scene, segment, v->colors, NULL);
        glViewport(left, top, width, height);
    }
    video_draw(v, scene->screen, KEY_COLOR);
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

/* The dashboard and text at the place where the game's view has them. */
static void draw_cockpit(Display *d, const Scene *scene, const Transform *eye)
{
    const SceneSegment *segment = &scene->segments[0];
    if (!segment->count || !segment->width || !segment->height)
        return;
    int root = scene->items[segment->first].matrix;
    while (scene->matrices[root].parent >= 0)
        root = scene->matrices[root].parent;
    const double *zoom = scene->matrices[root].base.rotation;
    double distance = cockpit_distance * units_per_metre;
    double x0 = -2.0 * segment->x / segment->width - 1;
    double x1 = x0 + 2.0 * VGA_WIDTH / segment->width;
    double y0 = 1 + 2.0 * segment->y / segment->height;
    double y1 = y0 - 2.0 * VGA_HEIGHT / segment->height;
    unsigned texture = video_upload(&d->video, scene->screen, KEY_COLOR);
    render_picture(&d->renderer, texture, false, distance,
                   -(x0 * zoom[0] + zoom[3]) * distance / zoom[4],
                   (y0 * zoom[0] - zoom[6]) * distance / zoom[8],
                   -(x1 * zoom[0] + zoom[3]) * distance / zoom[4],
                   (y1 * zoom[0] - zoom[6]) * distance / zoom[8], eye);
}

static void draw_eyes(Display *d, const SceneCapture *c, const VrEye eyes[2], bool menu)
{
    const Scene *scene = c->current;
    bool seated = scene->driver && scene->segment_count;
    if (!seated) {
        glBindFramebuffer(GL_FRAMEBUFFER, d->sample_buffer);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        draw_flat(d, c, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, d->sample_buffer);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, d->screen_buffer);
        glBlitFramebuffer(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT,
                          GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, d->screen_texture);
        glGenerateMipmap(GL_TEXTURE_2D);
    }
    for (int i = 0; i < 2; ++i) {
        Transform eye = eye_transform(&eyes[i]);
        vr_bind_eye(d->vr, i);
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_MULTISAMPLE);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        if (seated) {
            for (int k = 0; k < scene->segment_count; ++k)
                render_segment(&d->renderer, c, scene, &scene->segments[k], d->video.colors, &eye);
            render_car(&d->renderer, c, scene, d->video.colors, &eye);
            draw_cockpit(d, scene, &eye);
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
            render_pose(&d->renderer, c->previous, scene, d->still ? UINT64_MAX : SDL_GetTicksNS());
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
        int left, top, width, height;
        video_begin(&d->video);
        video_viewport(&d->video, &left, &top, &width, &height);
        draw_flat(d, c, left, top, width, height);
        if (menu)
            video_draw_overlay(&d->video);
    }
    return true;
}

void display_picture(Display *d, const SceneCapture *c,
                     uint32_t pixels[STATE_PICTURE_WIDTH * STATE_PICTURE_HEIGHT])
{
    SDL_Surface *surface = video_read(&d->video, c->current->screen);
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
    return video_save(&d->video, c->current->screen, path);
}

void display_end(Display *d)
{
    if (d->video.program)
        video_end(&d->video);
}
