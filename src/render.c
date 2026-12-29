/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "render.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "gl.h"

#include "game.h"

enum {
    BUFFER_VERTICES = 1 << 16,
};

struct RenderVertex {
    float x, y, w, u, v;
    uint32_t color; /* An alpha of 0 means without the texture. */
};

struct RenderBatch {
    int first, count;
    unsigned texture; /* Or 0 if nothing in it has one. */
    bool hole; /* Infinitely far, so that everything drawn later is in front. */
};

static const char vertex_source[] =
    "#version 330 core\n"
    "layout(location = 0) in vec3 position;\n"
    "layout(location = 1) in vec2 coordinates;\n"
    "layout(location = 2) in vec4 tint;\n"
    "out vec2 uv;\n"
    "out vec4 shade;\n"
    "uniform float near;\n"
    "uniform vec4 area;\n"
    "void main() {\n"
    "    uv = coordinates;\n"
    "    shade = tint;\n"
    /* Without near there is neither clipping nor depth. */
    "    float depth = near > 0.0 ? position.z - 2.0 * near : 0.0;\n"
    "    gl_Position = vec4(position.xy * area.xy + position.z * area.zw, depth, position.z);\n"
    "}\n";

static const char fragment_source[] =
    "#version 330 core\n"
    "in vec2 uv;\n"
    "in vec4 shade;\n"
    "out vec4 color;\n"
    "uniform sampler2D image;\n"
    "void main() { color = mix(vec4(1.0), texture(image, uv), shade.a) * vec4(shade.rgb, 1.0); }\n";

bool render_open(Renderer *r)
{
    r->program = video_program(vertex_source, fragment_source);
    if (!r->program)
        return false;
    r->near_location = glGetUniformLocation(r->program, "near");
    r->area_location = glGetUniformLocation(r->program, "area");
    render_area(r, NULL);
    glGenVertexArrays(1, &r->vertex_array);
    glBindVertexArray(r->vertex_array);
    glGenBuffers(1, &r->vertex_buffer);
    glBindBuffer(GL_ARRAY_BUFFER, r->vertex_buffer);
    GLsizei stride = sizeof(struct RenderVertex);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(struct RenderVertex, u));
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
                          (void *)offsetof(struct RenderVertex, color));
    for (unsigned i = 0; i < 3; ++i)
        glEnableVertexAttribArray(i);
    glGenTextures(1, &r->white);
    glBindTexture(GL_TEXTURE_2D, r->white);
    const uint32_t white = 0xffffffff;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    return true;
}

void render_area(Renderer *r, const float area[4])
{
    static const float all[4] = { 1, 1, 0, 0 };
    memcpy(r->area, area ? area : all, sizeof r->area);
}

void render_close(Renderer *r)
{
    SDL_free(r->cameras);
    SDL_free(r->bases);
    SDL_free(r->matches);
    SDL_free(r->vertices);
    SDL_free(r->batches);
}

static void *reserve(void *data, int count, int *space, size_t size)
{
    if (count <= *space)
        return data;
    int larger = SDL_max(count, 2 * *space);
    void *grown = SDL_realloc(data, (size_t)larger * size);
    if (!grown)
        abort();
    *space = larger;
    return grown;
}

/* Motion between two frames */

enum {
    MAX_MOTION = 1000000,   /* Per frame. A race car moves 130000. */
    LONGEST_FRAME = 150000000,
    BACKDROP_CAMERA = 1000, /* The backdrop's camera is 200 from its center. */
};

static Transform relative(const Scene *s, int index)
{
    const SceneMatrix *m = &s->matrices[index];
    Transform parent = transform_inverse(m->parent >= 0 ? &s->matrices[m->parent].to_camera : &m->base);
    return transform_multiply(&parent, &m->to_camera);
}

static double distance(const double a[3], const double b[3])
{
    return sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) +
                (a[2] - b[2]) * (a[2] - b[2]));
}

/* A camera's position is that of the world around it, so the point to
   compare is the eye. */
static void location(const Transform *t, bool camera, double out[3])
{
    Transform eye;
    if (camera) {
        eye = transform_inverse(t);
        t = &eye;
    }
    memcpy(out, t->position, sizeof t->position);
}

static void normalize(double *v)
{
    double length = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (int i = 0; i < 3 && length > 0; ++i)
        v[i] /= length;
}

/* A cut to another view, a reset car. */
static bool is_cut(const Transform *a, const Transform *b, bool camera)
{
    double from[3], to[3];
    location(a, camera, from);
    location(b, camera, to);
    double turn = 0; /* The trace of the relative rotation. */
    for (int i = 0; i < 9; ++i)
        turn += a->rotation[i] * b->rotation[i];
    return distance(from, to) > MAX_MOTION || turn < 1.5;
}

static bool is_zoom_cut(const Transform *a, const Transform *b)
{
    for (int i = 0; i < 9; i += 4)
        if (a->rotation[i] > 1.5 * b->rotation[i] || b->rotation[i] > 1.5 * a->rotation[i])
            return true;
    return false;
}

static Transform blend(const Transform *a, const Transform *b, bool camera, double amount)
{
    double from[3], to[3], place[3];
    location(a, camera, from);
    location(b, camera, to);

    Transform r;
    for (int i = 0; i < 9; ++i)
        r.rotation[i] = a->rotation[i] + (b->rotation[i] - a->rotation[i]) * amount;
    /* Start with y and z. A long lens makes the game's x so short that its
       fixed-point numbers are too coarse to aim the camera with. */
    double *x = r.rotation, *y = x + 3, *z = x + 6;
    normalize(y);
    double along = y[0] * z[0] + y[1] * z[1] + y[2] * z[2];
    for (int i = 0; i < 3; ++i)
        z[i] -= along * y[i];
    normalize(z);
    x[0] = y[1] * z[2] - y[2] * z[1];
    x[1] = y[2] * z[0] - y[0] * z[2];
    x[2] = y[0] * z[1] - y[1] * z[0];

    for (int i = 0; i < 3; ++i)
        place[i] = from[i] + (to[i] - from[i]) * amount;
    for (int i = 0; i < 3; ++i)
        r.position[i] = camera ? -(r.rotation[3 * i] * place[0] + r.rotation[3 * i + 1] * place[1] +
                                   r.rotation[3 * i + 2] * place[2])
                               : place[i];
    return r;
}

/* The matrix of the same object in the previous scene, or -1. The wheels of
   all cars have the same keys and places, so they need the match of their car. */
static int find_match(const Scene *previous, const SceneMatrix *m, const Transform *pose, int parent)
{
    bool camera = m->key & 1;
    double here[3], best = INFINITY;
    int match = -1;
    location(pose, camera, here);
    for (int j = 0; j < previous->matrix_count; ++j) {
        const SceneMatrix *p = &previous->matrices[j];
        if (p->key != m->key || p->parent != parent)
            continue;
        double there[3];
        Transform candidate = relative(previous, j);
        location(&candidate, camera, there);
        double d = distance(here, there);
        if (d < best) {
            best = d;
            match = j;
        }
    }
    return match;
}

/* The backdrop's camera never moves, so only the other cameras of the same
   view tell that there was a cut. The driver's front wheels also belong to
   the view, but they turn too far between two frames to tell anything. */
static bool view_was_cut(const Scene *previous, const Scene *current, const Transform *base)
{
    for (int i = 0; i < current->matrix_count; ++i) {
        const SceneMatrix *m = &current->matrices[i];
        if (m->parent >= 0 || !(m->key & 1) ||
            memcmp(m->base.rotation, base->rotation, sizeof base->rotation))
            continue;
        Transform pose = relative(current, i);
        int j = find_match(previous, m, &pose, -1);
        if (j < 0)
            continue;
        Transform before = relative(previous, j);
        if (is_cut(&before, &pose, true) || is_zoom_cut(&previous->matrices[j].base, base))
            return true;
    }
    return false;
}

void render_pose(Renderer *r, const Scene *previous, const Scene *current, uint64_t time)
{
    int count = current->matrix_count;
    r->cameras = reserve(r->cameras, count, &r->camera_space, sizeof *r->cameras);
    r->bases = reserve(r->bases, count, &r->base_space, sizeof *r->bases);
    r->matches = reserve(r->matches, count, &r->match_space, sizeof *r->matches);

    double amount = 1;
    if (previous && previous->segment_count && current->time > previous->time &&
        current->time - previous->time < LONGEST_FRAME && time >= current->time)
        amount = SDL_min((double)(time - current->time) / (double)(current->time - previous->time), 1.0);

    for (int i = 0; i < count; ++i) {
        const SceneMatrix *m = &current->matrices[i];
        Transform pose = relative(current, i);
        bool camera = m->key & 1;
        r->bases[i] = m->base;
        int parent = m->parent >= 0 ? r->matches[m->parent] : -1;
        int j = amount < 1 && (m->parent < 0 || parent >= 0) ? find_match(previous, m, &pose, parent) : -1;
        r->matches[i] = j;
        if (j >= 0) {
            Transform before = relative(previous, j);
            const Transform *base = &previous->matrices[j].base;
            bool view_cut = m->parent < 0 && view_was_cut(previous, current, &m->base);
            if (!view_cut && ((camera && m->parent < 0) || !is_cut(&before, &pose, camera)))
                pose = blend(&before, &pose, camera, amount);
            for (int k = 0; k < 9 && !view_cut && m->parent < 0; ++k)
                r->bases[i].rotation[k] = base->rotation[k] +
                                          (m->base.rotation[k] - base->rotation[k]) * amount;
        }
        r->cameras[i] = m->parent >= 0 ? transform_multiply(&r->cameras[m->parent], &pose) : pose;
    }
}

/* Drawing */

static unsigned get_texture(Renderer *r, const SceneCapture *c, int index)
{
    if (index < 0)
        return 0;
    if (r->textures[index] && r->palettes[index] == r->palette)
        return r->textures[index];
    const Texture *t = c->textures[index];
    size_t size = (size_t)t->width * (size_t)t->height;
    uint32_t *pixels = SDL_malloc(size * sizeof *pixels);
    if (!pixels)
        return r->white;
    for (size_t i = 0; i < size; ++i)
        pixels[i] = t->transparent && t->pixels[i] == game->key_color ? 0 : r->colors[t->pixels[i]];
    bool fresh = !r->textures[index];
    if (fresh)
        glGenTextures(1, &r->textures[index]);
    glBindTexture(GL_TEXTURE_2D, r->textures[index]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t->width, t->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glGenerateMipmap(GL_TEXTURE_2D);
    if (fresh) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, t->repeat_u ? GL_REPEAT : GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, t->repeat_v ? GL_REPEAT : GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        if (SDL_GL_ExtensionSupported("GL_EXT_texture_filter_anisotropic"))
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 8);
    }
    r->palettes[index] = r->palette;
    SDL_free(pixels);
    return r->textures[index];
}

static void set_palette(Renderer *r, const uint32_t colors[256])
{
    if (r->palette && !memcmp(r->colors, colors, sizeof r->colors))
        return;
    memcpy(r->colors, colors, sizeof r->colors);
    r->palette = 14695981039346656037u;
    for (int i = 0; i < 256; ++i)
        r->palette = (r->palette ^ colors[i]) * 1099511628211u;
}

/* The projection has the game's axes: depth, left, up. */
static struct RenderVertex project(const Transform *view, double x, double y, double z)
{
    const double *m = view->rotation, *p = view->position;
    struct RenderVertex v = { .color = 0xffffffff };
    v.w = (float)(m[0] * x + m[1] * y + m[2] * z + p[0]);
    v.x = (float)-(m[3] * x + m[4] * y + m[5] * z + p[1]);
    v.y = (float)(m[6] * x + m[7] * y + m[8] * z + p[2]);
    return v;
}

static void add_triangles(Renderer *r, unsigned texture, const struct RenderVertex *v, int count)
{
    int added = 3 * (count - 2);
    struct RenderBatch *batch = r->batch_count ? &r->batches[r->batch_count - 1] : NULL;
    /* What has no texture goes with its neighbours, as each batch costs time. */
    if (batch && !batch->texture)
        batch->texture = texture;
    if (!batch || (texture && batch->texture != texture) || batch->hole != r->hole) {
        r->batches = reserve(r->batches, r->batch_count + 1, &r->batch_space, sizeof *r->batches);
        batch = &r->batches[r->batch_count++];
        *batch = (struct RenderBatch){ r->vertex_count, 0, texture, r->hole };
    }
    r->vertices = reserve(r->vertices, r->vertex_count + added, &r->vertex_space, sizeof *r->vertices);
    int first = r->vertex_count;
    for (int i = 2; i < count; ++i) {
        r->vertices[r->vertex_count++] = v[0];
        r->vertices[r->vertex_count++] = v[i - 1];
        r->vertices[r->vertex_count++] = v[i];
    }
    for (int i = first; !texture && i < r->vertex_count; ++i)
        r->vertices[i].color &= 0xffffff;
    batch->count += added;
}

/* The game draws polygons with two corners as lines of one pixel. */
static void add_line(Renderer *r, const SceneSegment *segment, const struct RenderVertex *ends)
{
    const struct RenderVertex *a = &ends[0], *b = &ends[1];
    if (a->w <= 0 || b->w <= 0)
        return;
    float dx = (b->x / b->w - a->x / a->w) * (float)segment->width;
    float dy = (b->y / b->w - a->y / a->w) * (float)segment->height;
    float length = SDL_sqrtf(dx * dx + dy * dy);
    if (length <= 0)
        return;
    float nx = -dy / length / (float)segment->width, ny = dx / length / (float)segment->height;
    struct RenderVertex quad[4] = { *a, *b, *b, *a };
    for (int i = 0; i < 4; ++i) {
        float side = i < 2 ? quad[i].w : -quad[i].w;
        quad[i].x += nx * side;
        quad[i].y += ny * side;
    }
    add_triangles(r, 0, quad, 4);
}

/* Sky, ground and horizon are a box around the camera, 20 inches in radius
   and 2 high. A moving head would leave it, so it has to be infinitely far. */
static bool is_backdrop(const Transform *camera)
{
    const double *p = camera->position;
    return p[0] * p[0] + p[1] * p[1] + p[2] * p[2] < BACKDROP_CAMERA * BACKDROP_CAMERA;
}

static void add_item(Renderer *r, const SceneCapture *c, const Scene *scene,
                     const SceneSegment *segment, const SceneItem *item, const Transform *eye)
{
    const SceneVertex *in = &scene->vertices[item->first];
    const Transform *camera = &r->cameras[item->matrix];
    int root = item->matrix;
    while (scene->matrices[root].parent >= 0)
        root = scene->matrices[root].parent;
    const Transform *base = &r->bases[root];
    Transform far_eye;
    if (!eye) {
        eye = base;
    } else if (is_backdrop(&r->cameras[root])) {
        far_eye = *eye;
        SDL_zeroa(far_eye.position);
        eye = &far_eye;
    }

    if (item->sprite) {
        if (item->count < 2 || item->texture < 0)
            return;
        double at[3];
        for (int i = 0; i < 3; ++i)
            at[i] = camera->rotation[3 * i] * in->x + camera->rotation[3 * i + 1] * in->y +
                    camera->rotation[3 * i + 2] * in->z + camera->position[i];
        /* Pictures always face the camera. A negative scale mirrors them. */
        double scale = in[1].x * SPRITE_SIZE;
        double left = scale / segment->width / base->rotation[4];
        double up = SDL_fabs(scale) / segment->height / base->rotation[8];
        struct RenderVertex quad[4] = {
            project(eye, at[0], at[1] + left, at[2] + up),
            project(eye, at[0], at[1] - left, at[2] + up),
            project(eye, at[0], at[1] - left, at[2] - up),
            project(eye, at[0], at[1] + left, at[2] - up),
        };
        quad[1].u = quad[2].u = quad[2].v = quad[3].v = 1;
        add_triangles(r, get_texture(r, c, item->texture), quad, 4);
        return;
    }

    struct RenderVertex out[64];
    const Transform view = transform_multiply(eye, camera);
    const Texture *texture = item->texture >= 0 ? c->textures[item->texture] : NULL;
    if (item->count < 2 || item->count > (int)SDL_arraysize(out))
        return;
    for (int i = 0; i < item->count; ++i) {
        out[i] = project(&view, in[i].x, in[i].y, in[i].z);
        if (texture) {
            out[i].u = (in[i].u + 0.5f) / (float)texture->width;
            out[i].v = (in[i].v + 0.5f) / (float)texture->height;
        } else {
            out[i].color = r->colors[item->color];
        }
    }
    if (item->count == 2)
        add_line(r, segment, out);
    else
        add_triangles(r, get_texture(r, c, item->texture), out, item->count);
}

/* Copies the vertices to where buffer_used says. */
static bool fill_buffer(Renderer *r)
{
    size_t size = (size_t)r->vertex_count * sizeof *r->vertices;
#ifdef __EMSCRIPTEN__
    /* Browsers cannot map buffers. */
    r->buffer_used = 0;
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)size, r->vertices, GL_STREAM_DRAW);
#else
    /* Fills a large buffer piece by piece, and then gets a new one. */
    if (r->buffer_used + r->vertex_count > r->buffer_space) {
        r->buffer_space = SDL_max(BUFFER_VERTICES, r->vertex_count);
        r->buffer_used = 0;
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)r->buffer_space * sizeof *r->vertices), NULL,
                     GL_STREAM_DRAW);
    }
    void *place = glMapBufferRange(GL_ARRAY_BUFFER, (GLintptr)((size_t)r->buffer_used * sizeof *r->vertices),
                                   (GLsizeiptr)size, GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT |
                                   GL_MAP_INVALIDATE_RANGE_BIT);
    if (!place)
        return false;
    memcpy(place, r->vertices, size);
    glUnmapBuffer(GL_ARRAY_BUFFER);
#endif
    return true;
}

static void flush(Renderer *r)
{
    if (!r->vertex_count)
        return;
    glActiveTexture(GL_TEXTURE0);
    glUseProgram(r->program);
    glUniform1f(r->near_location, r->near);
    glUniform4fv(r->area_location, 1, r->area);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBindVertexArray(r->vertex_array);
    glBindBuffer(GL_ARRAY_BUFFER, r->vertex_buffer);
    if (!fill_buffer(r))
        return;
    for (int i = 0; i < r->batch_count; ++i) {
        const struct RenderBatch *batch = &r->batches[i];
        if (r->near > 0 && batch->hole != (i > 0 && r->batches[i - 1].hole))
            glUniform1f(r->near_location, batch->hole ? r->near * 1e-6f : r->near);
        glBindTexture(GL_TEXTURE_2D, batch->texture ? batch->texture : r->white);
        glDrawArrays(GL_TRIANGLES, r->buffer_used + batch->first, batch->count);
    }
    r->buffer_used += r->vertex_count;
}

void render_segment(Renderer *r, const SceneCapture *c, const Scene *scene,
                    const SceneSegment *segment, const uint32_t colors[256], const Transform *eye)
{
    set_palette(r, colors);
    glActiveTexture(GL_TEXTURE0);
    r->vertex_count = r->batch_count = 0;
    /* The game draws the track ahead and then behind. Where the two meet,
       what the eye looks at has to be in front of the rest. */
    int ahead = scene->track_ahead, behind = scene->track_behind, near = scene->track_near;
    bool swap = scene->along == (!eye || eye->rotation[0] >= 0) && behind >= ahead && near >= behind;
    for (int i = 0; i < scene->item_count; ++i) {
        int at = i;
        if (swap && i >= ahead && i < near)
            at = i < ahead + near - behind ? i + behind - ahead : i - (near - behind);
        const SceneItem *item = &scene->items[at];
        if (&scene->segments[item->segment] != segment)
            continue;
        /* render_car draws all wheels. */
        if (!eye || !item->wheel || scene->car < 0)
            add_item(r, c, scene, segment, item, eye);
    }
    flush(r);
}

typedef struct {
    Renderer *renderer;
    const SceneCapture *capture;
    const Scene *scene;
    const Transform *eye;
    double seat[3];     /* The eye in the camera's axes. */
    bool open;
    int matrix;
    double position[3]; /* The eye in the axes of the matrix. */
} CarWalk;

static void add_node(CarWalk *w, int index)
{
    const Scene *s = w->scene;
    const SceneNode *node = &s->nodes[index];
    if (node->item >= 0) {
        w->renderer->hole = w->open && s->car_items[node->item].opening;
        add_item(w->renderer, w->capture, s, &s->segments[0], &s->car_items[node->item],
                 w->eye);
        w->renderer->hole = false;
        return;
    }
    if (node->matrix != w->matrix) {
        Transform t = transform_inverse(&w->renderer->cameras[node->matrix]);
        for (int i = 0; i < 3; ++i)
            w->position[i] = t.rotation[3 * i] * w->seat[0] + t.rotation[3 * i + 1] * w->seat[1] +
                             t.rotation[3 * i + 2] * w->seat[2] + t.position[i];
        w->matrix = node->matrix;
    }
    const double *n = node->plane, *p = w->position;
    bool front = n[0] * p[0] + n[1] * p[1] + n[2] * p[2] + n[3] >= 0;
    int first = front ? node->front : node->back, count = front ? node->front_count : node->back_count;
    for (int i = 0; i < count; ++i)
        add_node(w, s->links[first + i]);
}

void render_car(Renderer *r, const SceneCapture *c, const Scene *scene, const uint32_t colors[256],
                const Transform *eye, double near, bool open)
{
    if (scene->car < 0 || !scene->segment_count)
        return;
    set_palette(r, colors);
    r->vertex_count = r->batch_count = 0;
    CarWalk w = { .renderer = r, .capture = c, .scene = scene, .eye = eye, .open = open,
                  .matrix = -1 };
    Transform seat = transform_inverse(eye);
    memcpy(w.seat, seat.position, sizeof w.seat);
    add_node(&w, scene->car);
    /* The parts come in painter's order, so the last one is the closest. */
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    r->near = (float)near;
    flush(r);
    r->near = 0;
    glDisable(GL_DEPTH_TEST);
}

void render_cockpit(Renderer *r, const CockpitVertex *in, int count, bool fan, unsigned texture,
                    double units, double light, const Transform *eye)
{
    uint32_t level = (uint32_t)(SDL_clamp(light, 0.0, 1.0) * 256);
    struct RenderVertex v[4];
    r->vertex_count = r->batch_count = 0;
    for (int i = fan ? 2 : 0; i < count; i += fan ? 1 : 3) {
        const CockpitVertex *corners[3] = { &in[fan ? 0 : i], &in[fan ? i - 1 : i + 1],
                                            &in[fan ? i : i + 2] };
        for (int k = 0; k < 3; ++k) {
            const CockpitVertex *a = corners[k];
            v[k] = project(eye, a->position[0] * units, a->position[1] * units, a->position[2] * units);
            v[k].u = a->u;
            v[k].v = a->v;
            v[k].color = a->color;
            if (level < 256)
                v[k].color = 0xff000000 | ((a->color & 0xff00ff) * level >> 8 & 0xff00ff) |
                             ((a->color & 0xff00) * level >> 8 & 0xff00);
        }
        add_triangles(r, texture, v, 3);
    }
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    r->near = (float)(0.02 * units);
    flush(r);
    r->near = 0;
    glDisable(GL_DEPTH_TEST);
}

void render_picture(Renderer *r, unsigned texture, bool bottom_up, double distance, double left,
                    double top, double right, double bottom, const Transform *eye)
{
    struct RenderVertex quad[4] = {
        project(eye, distance, left, top),
        project(eye, distance, right, top),
        project(eye, distance, right, bottom),
        project(eye, distance, left, bottom),
    };
    quad[1].u = quad[2].u = 1;
    quad[0].v = quad[1].v = bottom_up;
    quad[2].v = quad[3].v = !bottom_up;
    r->vertex_count = r->batch_count = 0;
    add_triangles(r, texture, quad, 4);
    flush(r);
}
