/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "render.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "gl.h"

#include "game.h"
#include "mesh.h"

enum {
    BUFFER_VERTICES = 1 << 16,
    BUFFER_INDICES = 1 << 18,
};

struct RenderVertex {
    float x, y, w, u, v;
    uint32_t color; /* An alpha of 0 means without the texture. */
    uint32_t layer; /* See LayerPlace. */
};

struct RenderBatch {
    int first, count;
    int view; /* Of indices of the mesh, or -1 for other vertices. */
    unsigned texture; /* An array, or 0 if nothing in it has one. */
    bool hole; /* Infinitely far, so that everything drawn later is in front. */
};

/* How a view shows the mesh. */
struct RenderView {
    int matrix;
    float rows[3][4];   /* To the axes of project, the depth last. */
    float spread[2][4]; /* What a texel of a sprite to the left and up adds. */
    double camera[3];   /* In the track's axes. */
    double sides[5][4]; /* The view is where all of these planes give 0 or more. */
    Transform game_view; /* As the game sees it, to choose the detail. */
};

/* How a view shows an object. */
struct RenderObject {
    unsigned view;          /* Which one this is for. */
    bool hidden;
    const Transform *base;  /* The game's zoom. */
    Transform eye;
    float rows[3][4];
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

/* The same for textures in layers. */
static const char layer_source[] =
    "#version 330 core\n"
    "layout(location = 0) in vec3 position;\n"
    "layout(location = 1) in vec2 coordinates;\n"
    "layout(location = 2) in vec4 tint;\n"
    "layout(location = 3) in float layer;\n"
    "out vec3 uv;\n"
    "out vec4 shade;\n"
    "uniform float near;\n"
    "uniform vec4 area;\n"
    "void main() {\n"
    "    uv = vec3(coordinates, layer);\n"
    "    shade = tint;\n"
    "    float depth = near > 0.0 ? position.z - 2.0 * near : 0.0;\n"
    "    gl_Position = vec4(position.xy * area.xy + position.z * area.zw, depth, position.z);\n"
    "}\n";

static const char mesh_source[] =
    "#version 330 core\n"
    "layout(location = 0) in vec3 position;\n"
    "layout(location = 1) in vec2 coordinates;\n"
    "layout(location = 2) in vec2 corner;\n"
    "layout(location = 3) in vec4 kind;\n"
    "out vec3 uv;\n"
    "out vec4 shade;\n"
    "uniform vec4 area;\n"
    "uniform vec4 rows[3];\n"
    "uniform vec4 spread[2];\n"
    "uniform sampler2D palette;\n"
    "void main() {\n"
    "    uv = vec3(coordinates, floor(kind.g * 255.0 + 0.5));\n"
    "    vec4 p = vec4(position, 1.0);\n"
    "    vec3 at = vec3(dot(rows[0], p), dot(rows[1], p), dot(rows[2], p));\n"
    "    at += corner.x * spread[0].xyz + corner.y * spread[1].xyz;\n"
    "    vec4 flat_color = texelFetch(palette, ivec2(int(kind.r * 255.0 + 0.5), 0), 0);\n"
    "    shade = vec4(kind.a > 0.5 ? vec3(1.0) : flat_color.rgb, kind.a);\n"
    "    gl_Position = vec4(at.xy * area.xy + at.z * area.zw, 0.0, at.z);\n"
    "}\n";

static const char solid_source[] =
    "#version 330 core\n"
    "layout(location = 0) in vec3 position;\n"
    "layout(location = 1) in vec4 tint;\n"
    "out vec2 uv;\n"
    "out vec4 shade;\n"
    "uniform float near;\n"
    "uniform float light;\n"
    "uniform vec4 area;\n"
    "uniform vec4 rows[3];\n"
    "void main() {\n"
    "    uv = vec2(0.0);\n"
    "    shade = vec4(tint.rgb * light, 0.0);\n"
    "    vec4 p = vec4(position, 1.0);\n"
    "    vec3 at = vec3(dot(rows[0], p), dot(rows[1], p), dot(rows[2], p));\n"
    "    gl_Position = vec4(at.xy * area.xy + at.z * area.zw, at.z - 2.0 * near, at.z);\n"
    "}\n";

static const char fragment_source[] =
    "#version 330 core\n"
    "in vec2 uv;\n"
    "in vec4 shade;\n"
    "out vec4 color;\n"
    "uniform sampler2D image;\n"
    "void main() { color = mix(vec4(1.0), texture(image, uv), shade.a) * vec4(shade.rgb, 1.0); }\n";

static const char layer_fragment_source[] =
    "#version 330 core\n"
    "in vec3 uv;\n"
    "in vec4 shade;\n"
    "out vec4 color;\n"
    "uniform sampler2DArray image;\n"
    "void main() { color = mix(vec4(1.0), texture(image, uv), shade.a) * vec4(shade.rgb, 1.0); }\n";

static bool open_mesh(Renderer *r)
{
    r->mesh.program = video_program(mesh_source, layer_fragment_source);
    if (!r->mesh.program)
        return false;
    r->mesh.area_location = glGetUniformLocation(r->mesh.program, "area");
    r->mesh.rows_location = glGetUniformLocation(r->mesh.program, "rows");
    r->mesh.spread_location = glGetUniformLocation(r->mesh.program, "spread");
    glUseProgram(r->mesh.program);
    glUniform1i(glGetUniformLocation(r->mesh.program, "palette"), 1);
    glGenVertexArrays(1, &r->mesh.vertex_array);
    glBindVertexArray(r->mesh.vertex_array);
    glGenBuffers(1, &r->mesh.vertex_buffer);
    glBindBuffer(GL_ARRAY_BUFFER, r->mesh.vertex_buffer);
    glGenBuffers(1, &r->mesh.index_buffer);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, r->mesh.index_buffer);
    GLsizei stride = sizeof(MeshVertex);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(MeshVertex, u));
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(MeshVertex, across));
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (void *)offsetof(MeshVertex, color));
    for (unsigned i = 0; i < 4; ++i)
        glEnableVertexAttribArray(i);
    glBindVertexArray(0);
    glGenTextures(1, &r->mesh.palette);
    glBindTexture(GL_TEXTURE_2D, r->mesh.palette);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return true;
}

static bool open_solid(Renderer *r)
{
    r->solid.program = video_program(solid_source, fragment_source);
    if (!r->solid.program)
        return false;
    r->solid.near_location = glGetUniformLocation(r->solid.program, "near");
    r->solid.light_location = glGetUniformLocation(r->solid.program, "light");
    r->solid.area_location = glGetUniformLocation(r->solid.program, "area");
    r->solid.rows_location = glGetUniformLocation(r->solid.program, "rows");
    glGenVertexArrays(1, &r->solid.vertex_array);
    glBindVertexArray(r->solid.vertex_array);
    glGenBuffers(1, &r->solid.vertex_buffer);
    glBindBuffer(GL_ARRAY_BUFFER, r->solid.vertex_buffer);
    glGenBuffers(1, &r->solid.index_buffer);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, r->solid.index_buffer);
    GLsizei stride = sizeof(CockpitVertex);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void *)offsetof(CockpitVertex, position));
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (void *)offsetof(CockpitVertex, color));
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    return true;
}

bool render_open(Renderer *r)
{
    r->program = video_program(vertex_source, fragment_source);
    if (!r->program)
        return false;
    r->near_location = glGetUniformLocation(r->program, "near");
    r->area_location = glGetUniformLocation(r->program, "area");
    r->layer_program = video_program(layer_source, layer_fragment_source);
    if (!r->layer_program || !layers_open(&r->layers))
        return false;
    r->layer_near_location = glGetUniformLocation(r->layer_program, "near");
    r->layer_area_location = glGetUniformLocation(r->layer_program, "area");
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
    glVertexAttribPointer(3, 1, GL_UNSIGNED_INT, GL_FALSE, stride, (void *)offsetof(struct RenderVertex, layer));
    for (unsigned i = 0; i < 4; ++i)
        glEnableVertexAttribArray(i);
    glGenTextures(1, &r->white);
    glBindTexture(GL_TEXTURE_2D, r->white);
    const uint32_t white = 0xffffffff;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glGenTextures(1, &r->white_layer);
    glBindTexture(GL_TEXTURE_2D_ARRAY, r->white_layer);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 1, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    return open_mesh(r) && open_solid(r);
}

void render_area(Renderer *r, const float area[4])
{
    static const float all[4] = { 1, 1, 0, 0 };
    memcpy(r->area, area ? area : all, sizeof r->area);
}

void render_close(Renderer *r)
{
    layers_close(&r->layers);
    SDL_free(r->cameras);
    SDL_free(r->bases);
    SDL_free(r->matches);
    SDL_free(r->vertices);
    SDL_free(r->batches);
    SDL_free(r->radii);
    SDL_free(r->objects);
    SDL_free(r->mesh.indices);
    SDL_free(r->mesh.views);
    SDL_free(r->mesh.spots);
    SDL_free(r->mesh.next);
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

static void find_radii(Renderer *r, const Scene *scene);

void render_pose(Renderer *r, const Scene *previous, const Scene *current, uint64_t time)
{
    int count = current->matrix_count;
    /* There are several pictures of each scene. */
    if (current != r->scene || current->time != r->scene_time || count != r->scene_matrices)
        find_radii(r, current);
    r->scene = current;
    r->scene_time = current->time;
    r->scene_matrices = count;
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

/* NULL if there is no texture. */
static const LayerPlace *get_texture(Renderer *r, const SceneCapture *c, int index)
{
    return index < 0 ? NULL : layers_use(&r->layers, c->textures[index], index, r->colors, r->palette);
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

/* The batch for something with this texture. */
static struct RenderBatch *get_batch(Renderer *r, int view, unsigned texture)
{
    struct RenderBatch *batch = r->batch_count ? &r->batches[r->batch_count - 1] : NULL;
    if (batch && batch->view == view && batch->hole == r->hole) {
        /* What has no texture goes with its neighbours, as each batch costs time. */
        if (!batch->texture)
            batch->texture = texture;
        if (!texture || batch->texture == texture)
            return batch;
    }
    r->batches = reserve(r->batches, r->batch_count + 1, &r->batch_space, sizeof *r->batches);
    batch = &r->batches[r->batch_count++];
    *batch = (struct RenderBatch){
        .first = view < 0 ? r->vertex_count : r->mesh.index_count, .view = view, .texture = texture, .hole = r->hole,
    };
    return batch;
}

static void add_triangles(Renderer *r, unsigned texture, const struct RenderVertex *v, int count)
{
    int added = 3 * (count - 2);
    get_batch(r, -1, texture)->count += added;
    r->vertices = reserve(r->vertices, r->vertex_count + added, &r->vertex_space, sizeof *r->vertices);
    int first = r->vertex_count;
    for (int i = 2; i < count; ++i) {
        r->vertices[r->vertex_count++] = v[0];
        r->vertices[r->vertex_count++] = v[i - 1];
        r->vertices[r->vertex_count++] = v[i];
    }
    for (int i = first; !texture && i < r->vertex_count; ++i)
        r->vertices[i].color &= 0xffffff;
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

static void dot_row(const Transform *t, int row, double sign, float out[4])
{
    for (int i = 0; i < 3; ++i)
        out[i] = (float)(sign * t->rotation[3 * row + i]);
    out[3] = (float)(sign * t->position[row]);
}

/* Planes that give the distance to the sides of the view and to the camera,
   from ahead and from the inside. */
static void get_sides(const Renderer *r, float rows[3][4], double sides[5][4])
{
    for (int k = 0; k < 5; ++k) {
        double *side = sides[k], length = 0;
        int axis = k / 2;
        for (int i = 0; i < 4; ++i) {
            double depth = rows[2][i];
            side[i] = depth;
            if (k < 4) {
                double place = rows[axis][i] * r->area[axis] + depth * r->area[2 + axis];
                side[i] = k & 1 ? depth - place : depth + place;
            }
        }
        for (int i = 0; i < 3; ++i)
            length += side[i] * side[i];
        length = sqrt(length);
        for (int i = 0; i < 4 && length > 0; ++i)
            side[i] /= length;
    }
}

static void get_rows(const Transform *view, float rows[3][4])
{
    dot_row(view, 1, -1, rows[0]);
    dot_row(view, 2, 1, rows[1]);
    dot_row(view, 0, 1, rows[2]);
}


/* How the view shows what has this matrix. The zoom of the view is the eye
   if it is NULL. Most items have the matrix of the one before. */
static const struct RenderObject *get_object(Renderer *r, const Scene *scene, int matrix, const Transform *eye)
{
    struct RenderObject *o = &r->objects[matrix];
    if (o->view == r->view)
        return o;
    int root = matrix;
    while (scene->matrices[root].parent >= 0)
        root = scene->matrices[root].parent;
    o->view = r->view;
    o->base = &r->bases[root];
    o->eye = eye ? *eye : *o->base;
    if (eye && is_backdrop(&r->cameras[root]))
        SDL_zeroa(o->eye.position);
    Transform view = transform_multiply(&o->eye, &r->cameras[matrix]);
    get_rows(&view, o->rows);
    double sides[5][4];
    get_sides(r, o->rows, sides);
    o->hidden = false;
    for (int k = 0; k < 5; ++k)
        o->hidden |= sides[k][3] < -r->radii[matrix];
    return o;
}

/* The largest distance of a vertex from the origin of its matrix. */
static void find_radii(Renderer *r, const Scene *scene)
{
    r->radii = reserve(r->radii, scene->matrix_count, &r->radius_space, sizeof *r->radii);
    r->objects = reserve(r->objects, scene->matrix_count, &r->object_space, sizeof *r->objects);
    memset(r->objects, 0, (size_t)scene->matrix_count * sizeof *r->objects);
    for (int i = 0; i < scene->matrix_count; ++i)
        r->radii[i] = 0;
    for (int i = 0; i < scene->item_count + scene->car_item_count; ++i) {
        const SceneItem *item = i < scene->item_count ? &scene->items[i] : &scene->car_items[i - scene->item_count];
        float largest = 0;
        if (item->piece)
            continue;
        /* The size of these depends on the view, and lines are as wide as a pixel. */
        if (item->sprite || item->count <= 2)
            r->radii[item->matrix] = INFINITY;
        for (int k = item->first; k < item->first + item->count; ++k) {
            const SceneVertex *v = &scene->vertices[k];
            largest = SDL_max(largest, v->x * v->x + v->y * v->y + v->z * v->z);
        }
        if (largest > r->radii[item->matrix] * r->radii[item->matrix])
            r->radii[item->matrix] = SDL_sqrtf(largest) * 1.001f;
    }
}

static void add_item(Renderer *r, const SceneCapture *c, const Scene *scene,
                     const SceneSegment *segment, const SceneItem *item, const Transform *eye)
{
    const SceneVertex *in = &scene->vertices[item->first];
    const struct RenderObject *object = get_object(r, scene, item->matrix, eye);
    if (object->hidden)
        return;

    if (item->sprite) {
        const Transform *camera = &r->cameras[item->matrix], *base = object->base;
        eye = &object->eye;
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
        const LayerPlace *place = get_texture(r, c, item->texture);
        for (int i = 0; i < 4; ++i) {
            quad[i].u = i == 1 || i == 2 ? place->width : 0;
            quad[i].v = i > 1 ? place->height : 0;
            quad[i].layer = place->layer;
        }
        add_triangles(r, place->array, quad, 4);
        return;
    }

    struct RenderVertex out[64];
    if (item->count < 2 || item->count > (int)SDL_arraysize(out))
        return;
    unsigned outside = 15; /* Sides that all corners are beyond. */
    for (int i = 0; i < item->count; ++i) {
        const float (*m)[4] = object->rows;
        float x = in[i].x, y = in[i].y, z = in[i].z;
        out[i] = (struct RenderVertex){
            .x = m[0][0] * x + m[0][1] * y + m[0][2] * z + m[0][3],
            .y = m[1][0] * x + m[1][1] * y + m[1][2] * z + m[1][3],
            .w = m[2][0] * x + m[2][1] * y + m[2][2] * z + m[2][3],
            .color = 0xffffffff,
        };
        float across = out[i].x * r->area[0] + out[i].w * r->area[2], up = out[i].y * r->area[1] + out[i].w * r->area[3];
        outside &= (across < -out[i].w ? 1u : 0) | (across > out[i].w ? 2u : 0) | (up < -out[i].w ? 4u : 0) |
                   (up > out[i].w ? 8u : 0);
    }
    if (outside && item->count > 2)
        return;
    const LayerPlace *place = get_texture(r, c, item->texture);
    if (place) {
        const Texture *t = c->textures[item->texture];
        float across = place->width / (float)t->width, down = place->height / (float)t->height;
        for (int i = 0; i < item->count; ++i) {
            out[i].u = (in[i].u + 0.5f) * across;
            out[i].v = (in[i].v + 0.5f) * down;
            out[i].layer = place->layer;
        }
    } else {
        for (int i = 0; i < item->count; ++i)
            out[i].color = r->colors[item->color];
    }
    if (item->count == 2)
        add_line(r, segment, out);
    else
        add_triangles(r, place ? place->array : 0, out, item->count);
}

/* The track */

typedef struct {
    Renderer *renderer;
    const SceneCapture *capture;
    const Scene *scene;
    const SceneSegment *segment;
    const Transform *eye; /* Or NULL. */
    int view;
} MeshWalk;

static int find_view(Renderer *r, const SceneSegment *segment, const SceneItem *item, double scale,
                     const Transform *eye)
{
    for (int i = 0; i < r->mesh.view_count; ++i)
        if (r->mesh.views[i].matrix == item->matrix)
            return i;
    r->mesh.views = reserve(r->mesh.views, r->mesh.view_count + 1, &r->mesh.view_space, sizeof *r->mesh.views);
    struct RenderView *v = &r->mesh.views[r->mesh.view_count];
    /* The track has no parent. */
    const Transform *camera = &r->cameras[item->matrix], *base = &r->bases[item->matrix];
    if (!eye)
        eye = base;
    Transform view = transform_multiply(eye, camera), back = transform_inverse(&view);
    v->matrix = item->matrix;
    v->game_view = transform_multiply(base, camera);
    memcpy(v->camera, back.position, sizeof v->camera);
    get_rows(&view, v->rows);
    double left = scale * SPRITE_SIZE / segment->width / base->rotation[4];
    double up = scale * SPRITE_SIZE / segment->height / base->rotation[8];
    for (int i = 0; i < 2; ++i) {
        double size = i ? up : left;
        v->spread[i][0] = (float)(-eye->rotation[4 + i] * size);
        v->spread[i][1] = (float)(eye->rotation[7 + i] * size);
        v->spread[i][2] = (float)(eye->rotation[1 + i] * size);
        v->spread[i][3] = 0;
    }
    get_sides(r, v->rows, v->sides);
    return r->mesh.view_count++;
}

enum { VISIBLE_NOT, VISIBLE_PARTLY, VISIBLE_ALL };

static int visibility(const struct RenderView *v, const MeshNode *node)
{
    int result = VISIBLE_ALL;
    if (node->radius < 0)
        return VISIBLE_NOT;
    for (int k = 0; k < 5; ++k) {
        const double *s = v->sides[k], *c = node->center;
        double inside = s[0] * c[0] + s[1] * c[1] + s[2] * c[2] + s[3];
        if (inside < -node->radius)
            return VISIBLE_NOT;
        if (inside < node->radius)
            result = VISIBLE_PARTLY;
    }
    return result;
}

/* The distance like the code at GAME_DETAIL works it out. */
static double game_distance(const struct RenderView *v, const double p[3])
{
    const Transform *t = &v->game_view;
    double sum = 0, largest = 0;
    for (int i = 0; i < 3; ++i) {
        double x = fabs(t->rotation[3 * i] * p[0] + t->rotation[3 * i + 1] * p[1] + t->rotation[3 * i + 2] * p[2] +
                        t->position[i]);
        sum += x;
        largest = fmax(largest, x);
    }
    return (3 * largest + sum) / 64;
}

static void walk_mesh(const MeshWalk *w, int index, int visible)
{
    Renderer *r = w->renderer;
    const Mesh *mesh = w->scene->mesh;
    const MeshNode *node = &mesh->nodes[index];
    if (visible == VISIBLE_PARTLY)
        visible = visibility(&r->mesh.views[w->view], node);
    /* Objects can be larger than their spot. */
    if (visible == VISIBLE_NOT && !node->place_count)
        return;
    int first = node->front, count = node->front_count;
    switch (node->kind) {
    case MESH_NOTHING:
        return;
    case MESH_POLYGON:
        get_batch(r, w->view, node->texture < 0 ? 0 : get_texture(r, w->capture, node->texture)->array)->count +=
            node->count;
        r->mesh.indices = reserve(r->mesh.indices, r->mesh.index_count + node->count, &r->mesh.index_space,
                                  sizeof *r->mesh.indices);
        memcpy(r->mesh.indices + r->mesh.index_count, mesh->indices + node->first,
               (size_t)node->count * sizeof *mesh->indices);
        r->mesh.index_count += node->count;
        return;
    case MESH_SPOT:
        for (int i = r->mesh.spots[node->spot]; i >= 0; i = r->mesh.next[i])
            add_item(r, w->capture, w->scene, w->segment, &w->scene->items[i], w->eye);
        return;
    case MESH_LIST:
        break;
    case MESH_PLANE: {
        const double *n = node->plane, *p = r->mesh.views[w->view].camera;
        if (n[0] * p[0] + n[1] * p[1] + n[2] * p[2] + n[3] < 0) {
            first = node->back;
            count = node->back_count;
        }
        break;
    }
    case MESH_DETAIL: {
        double distance = game_distance(&r->mesh.views[w->view], node->plane);
        while (count > 1 && mesh->links[first].distance > distance) {
            ++first;
            --count;
        }
        count = SDL_min(count, 1);
        break;
    }
    }
    for (int i = 0; i < count; ++i)
        walk_mesh(w, mesh->links[first + i].node, visible);
}

/* Lists the objects of a segment by their spots. */
static void sort_spots(Renderer *r, const Scene *scene, const SceneSegment *segment)
{
    int count = scene->mesh->spot_count;
    r->mesh.spots = reserve(r->mesh.spots, count, &r->mesh.spot_space, sizeof *r->mesh.spots);
    r->mesh.next = reserve(r->mesh.next, scene->item_count, &r->mesh.next_space, sizeof *r->mesh.next);
    for (int i = 0; i < count; ++i)
        r->mesh.spots[i] = -1;
    for (int i = scene->item_count - 1; i >= 0; --i) {
        const SceneItem *item = &scene->items[i];
        if (!item->spot || &scene->segments[item->segment] != segment)
            continue;
        r->mesh.next[i] = r->mesh.spots[item->spot];
        r->mesh.spots[item->spot] = i;
    }
}

/* Copies data to the end of a buffer, and returns where it is. */
static bool fill_buffer(GLenum target, const void *data, int count, size_t size, int smallest, int *used, int *space)
{
    if (!count)
        return true;
#ifdef __EMSCRIPTEN__
    /* Browsers cannot map buffers. */
    (void)smallest;
    (void)space;
    *used = 0;
    glBufferData(target, (GLsizeiptr)((size_t)count * size), data, GL_STREAM_DRAW);
#else
    /* Fills a large buffer piece by piece, and then gets a new one. */
    if (*used + count > *space) {
        *space = SDL_max(smallest, count);
        *used = 0;
        glBufferData(target, (GLsizeiptr)((size_t)*space * size), NULL, GL_STREAM_DRAW);
    }
    void *place = glMapBufferRange(target, (GLintptr)((size_t)*used * size), (GLsizeiptr)((size_t)count * size),
                                   GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
    if (!place)
        return false;
    memcpy(place, data, (size_t)count * size);
    glUnmapBuffer(target);
#endif
    return true;
}

/* Gives a new mesh to OpenGL. Its textures get places that do not change. */
static void load_mesh(Renderer *r, const SceneCapture *c, const Mesh *mesh)
{
    if (r->mesh.id == mesh->id)
        return;
    size_t size = (size_t)mesh->vertex_count * sizeof *mesh->vertices;
    MeshVertex *vertices = SDL_malloc(size);
    if (!vertices)
        abort();
    memcpy(vertices, mesh->vertices, size);
    layers_release(&r->layers);
    for (int i = 0; i < mesh->node_count; ++i) {
        const MeshNode *node = &mesh->nodes[i];
        if (node->kind != MESH_POLYGON || node->texture < 0)
            continue;
        const LayerPlace *place = layers_keep(&r->layers, c->textures[node->texture], node->texture);
        for (int k = node->first; k < node->first + node->count; ++k) {
            const MeshVertex *in = &mesh->vertices[mesh->indices[k]];
            MeshVertex *out = &vertices[mesh->indices[k]];
            out->u = in->u * place->width;
            out->v = in->v * place->height;
            out->layer = place->layer;
        }
    }
    r->mesh.id = mesh->id;
    glBindBuffer(GL_ARRAY_BUFFER, r->mesh.vertex_buffer);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)size, vertices, GL_STATIC_DRAW);
    SDL_free(vertices);
}

/* Prepares what the views of the mesh have in common. */
static bool bind_mesh(Renderer *r)
{
    glBindVertexArray(r->mesh.vertex_array);
    if (!fill_buffer(GL_ELEMENT_ARRAY_BUFFER, r->mesh.indices, r->mesh.index_count, sizeof *r->mesh.indices,
                     BUFFER_INDICES, &r->mesh.buffer_used, &r->mesh.buffer_space))
        return false;
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, r->mesh.palette);
    if (r->mesh.palette_hash != r->palette) {
        r->mesh.palette_hash = r->palette;
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE, r->colors);
    }
    glActiveTexture(GL_TEXTURE0);
    glUseProgram(r->mesh.program);
    glUniform4fv(r->mesh.area_location, 1, r->area);
    return true;
}

/* Draws the batches, whose textures are arrays with layers if layered. */
static void flush(Renderer *r, bool layered)
{
    const unsigned program = layered ? r->layer_program : r->program;
    const int near_location = layered ? r->layer_near_location : r->near_location;
    const GLenum target = layered ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
    if (!r->batch_count)
        return;
    glActiveTexture(GL_TEXTURE0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    if (r->mesh.index_count && !bind_mesh(r))
        return;
    glUseProgram(program);
    glUniform1f(near_location, r->near);
    glUniform4fv(layered ? r->layer_area_location : r->area_location, 1, r->area);
    glBindVertexArray(r->vertex_array);
    glBindBuffer(GL_ARRAY_BUFFER, r->vertex_buffer);
    if (!fill_buffer(GL_ARRAY_BUFFER, r->vertices, r->vertex_count, sizeof *r->vertices, BUFFER_VERTICES,
                     &r->buffer_used, &r->buffer_space))
        return;
    int view = -1; /* What OpenGL is set to. */
    unsigned bound = 0;
    for (int i = 0; i < r->batch_count; ++i) {
        const struct RenderBatch *batch = &r->batches[i];
        unsigned texture = batch->texture ? batch->texture : layered ? r->white_layer : r->white;
        if (batch->view != view) {
            if (view < 0 || batch->view < 0) {
                glUseProgram(batch->view < 0 ? program : r->mesh.program);
                glBindVertexArray(batch->view < 0 ? r->vertex_array : r->mesh.vertex_array);
            }
            view = batch->view;
            if (view >= 0) {
                glUniform4fv(r->mesh.rows_location, 3, r->mesh.views[view].rows[0]);
                glUniform4fv(r->mesh.spread_location, 2, r->mesh.views[view].spread[0]);
            }
        }
        if (view < 0 && r->near > 0 && batch->hole != (i > 0 && r->batches[i - 1].hole))
            glUniform1f(near_location, batch->hole ? r->near * 1e-6f : r->near);
        if (texture != bound)
            glBindTexture(target, texture);
        bound = texture;
        if (view < 0)
            glDrawArrays(GL_TRIANGLES, r->buffer_used + batch->first, batch->count);
        else
            glDrawElements(GL_TRIANGLES, batch->count, GL_UNSIGNED_INT,
                           (void *)((size_t)(r->mesh.buffer_used + batch->first) * sizeof *r->mesh.indices));
    }
    r->buffer_used += r->vertex_count;
    r->mesh.buffer_used += r->mesh.index_count;
}

static void start(Renderer *r)
{
    r->vertex_count = r->batch_count = r->mesh.index_count = r->mesh.view_count = 0;
    ++r->view;
    layers_start(&r->layers);
}

void render_prepare(Renderer *r, const SceneCapture *c, const Scene *scene,
                    const SceneSegment *segment, const uint32_t colors[256], const Transform *eye)
{
    set_palette(r, colors);
    glActiveTexture(GL_TEXTURE0);
    start(r);
    /* The game draws the track ahead and then behind. Where the two meet,
       what the eye looks at has to be in front of the rest. */
    int ahead = scene->track_ahead, behind = scene->track_behind, near = scene->track_near;
    bool swap = scene->along == (!eye || eye->rotation[0] >= 0) && behind >= ahead && near >= behind;
    if (scene->mesh) {
        load_mesh(r, c, scene->mesh);
        sort_spots(r, scene, segment);
    }
    for (int i = 0; i < scene->item_count; ++i) {
        int at = i;
        if (swap && i >= ahead && i < near)
            at = i < ahead + near - behind ? i + behind - ahead : i - (near - behind);
        const SceneItem *item = &scene->items[at];
        if (&scene->segments[item->segment] != segment)
            continue;
        if (item->piece) {
            MeshWalk w = { r, c, scene, segment, eye, 0 };
            w.view = find_view(r, segment, item, scene->vertices[item->first].x, eye);
            walk_mesh(&w, item->piece, VISIBLE_PARTLY);
            continue;
        }
        if (item->spot)
            continue;
        /* render_car draws all wheels. */
        if (!eye || !item->wheel || scene->car < 0)
            add_item(r, c, scene, segment, item, eye);
    }
}

void render_prepared(Renderer *r)
{
    flush(r, true);
}

void render_segment(Renderer *r, const SceneCapture *c, const Scene *scene,
                    const SceneSegment *segment, const uint32_t colors[256], const Transform *eye)
{
    render_prepare(r, c, scene, segment, colors, eye);
    flush(r, true);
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
    start(r);
    CarWalk w = { .renderer = r, .capture = c, .scene = scene, .eye = eye, .open = open,
                  .matrix = -1 };
    Transform seat = transform_inverse(eye);
    memcpy(w.seat, seat.position, sizeof w.seat);
    add_node(&w, scene->car);
    /* The parts come in painter's order, so the last one is the closest. */
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    r->near = (float)near;
    flush(r, true);
    r->near = 0;
    glDisable(GL_DEPTH_TEST);
}

void render_cockpit(Renderer *r, const CockpitVertex *in, int count, bool fan, unsigned texture,
                    double units, double light, const Transform *eye)
{
    uint32_t level = (uint32_t)(SDL_clamp(light, 0.0, 1.0) * 256);
    struct RenderVertex v[4];
    start(r);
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
    flush(r, false);
    r->near = 0;
    glDisable(GL_DEPTH_TEST);
}

/* Gives the triangles to OpenGL. Neighbours share their corners, so that
   the GPU has less to do. */
static void load_solid(Renderer *r, const CockpitVertex *in, int count)
{
    int size = 1, unique = 0;
    while (size < 2 * count)
        size *= 2;
    CockpitVertex *vertices = SDL_malloc((size_t)count * sizeof *vertices);
    uint32_t *indices = SDL_malloc((size_t)count * sizeof *indices);
    int *table = SDL_calloc((size_t)size, sizeof *table); /* From 1 on. */
    if (!vertices || !indices || !table)
        abort();
    for (int i = 0; i < count; ++i) {
        uint32_t words[4], hash = 2166136261u;
        memcpy(words, in[i].position, 12);
        words[3] = in[i].color;
        for (int k = 0; k < 4; ++k)
            hash = (hash ^ words[k] ^ words[k] >> 15) * 16777619u;
        hash ^= hash >> 16;
        int at = (int)(hash & (uint32_t)(size - 1));
        while (table[at] && memcmp(&vertices[table[at] - 1], &in[i], sizeof *in))
            at = (at + 1) & (size - 1);
        if (!table[at]) {
            vertices[unique] = in[i];
            table[at] = ++unique;
        }
        indices[i] = (uint32_t)table[at] - 1;
    }
    glBindBuffer(GL_ARRAY_BUFFER, r->solid.vertex_buffer);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)unique * sizeof *vertices), vertices, GL_STATIC_DRAW);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)((size_t)count * sizeof *indices), indices, GL_STATIC_DRAW);
    SDL_free(vertices);
    SDL_free(indices);
    SDL_free(table);
}

void render_solid(Renderer *r, const CockpitVertex *vertices, int count, unsigned version, double units,
                  double light, const Transform *eye)
{
    float rows[3][4];
    get_rows(eye, rows);
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k)
            rows[i][k] *= (float)units;
    glUseProgram(r->solid.program);
    glUniform1f(r->solid.near_location, (float)(0.02 * units));
    glUniform1f(r->solid.light_location, (float)SDL_clamp(light, 0.0, 1.0));
    glUniform4fv(r->solid.area_location, 1, r->area);
    glUniform4fv(r->solid.rows_location, 3, rows[0]);
    glBindVertexArray(r->solid.vertex_array);
    if (version != r->solid.version) {
        r->solid.version = version;
        load_solid(r, vertices, count);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, r->white);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_INT, (void *)0);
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
    start(r);
    add_triangles(r, texture, quad, 4);
    flush(r, false);
}
