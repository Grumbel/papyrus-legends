/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_RENDER_H
#define PAPYRUS_RENDER_H

#include "cockpit.h"
#include "layers.h"
#include "scene.h"

/* Draws captured scenes with OpenGL. */
typedef struct {
    int near_location, area_location;
    float area[4]; /* See render_area. */
    bool hole; /* What is added now makes room in the depth buffer. */
    float near; /* Clip what is closer, in the game's units, unless it is 0. */
    unsigned program, vertex_array, vertex_buffer, white;
    unsigned layer_program, white_layer;
    int layer_near_location, layer_area_location;
    Layers layers;
    uint32_t colors[256];
    uint64_t palette;

    /* The scene at the time of the current picture: transforms to the
       camera without the zoom of the view. */
    Transform *cameras;
    Transform *bases; /* The zoom of the view at that time, if there is no parent. */
    int *matches; /* The same matrices in the previous scene, or -1. */
    int camera_space, base_space, match_space;
    const Scene *scene; /* What the next ones are for. */
    uint64_t scene_time;
    int scene_matrices;
    float *radii;       /* Of what has each matrix, around its origin. */
    struct RenderObject *objects;
    int radius_space, object_space;
    unsigned view;      /* Counts all views that were drawn. */
    struct RenderVertex *vertices;
    int vertex_count, vertex_space;
    int buffer_used, buffer_space; /* Vertices in the buffer of OpenGL. */

    /* The cockpit without its panel. */
    struct {
        int near_location, light_location, area_location, rows_location;
        unsigned program, vertex_array, vertex_buffer, index_buffer, version;
    } solid;

    /* The track, see mesh.h. */
    struct {
        int area_location, rows_location, spread_location;
        unsigned program, vertex_array, vertex_buffer, index_buffer, palette;
        uint32_t id;           /* Of the mesh in the vertex buffer. */
        uint64_t palette_hash; /* Of the colors in the palette. */
        uint32_t *indices;
        int index_count, index_space;
        int buffer_used, buffer_space; /* Indices in the buffer of OpenGL. */
        struct RenderView *views;
        int view_count, view_space;
        /* The items at each spot. */
        int *spots, *next;
        int spot_space, next_space;
    } mesh;
    struct RenderBatch *batches;
    int batch_count, batch_space;
} Renderer;

bool render_open(Renderer *r);
void render_close(Renderer *r);

/* The part of the viewport that views fill from now on, as the scale and
   then the center in x and y, from -1 to 1. What is outside of a view shows
   in the rest of the viewport. NULL is the whole viewport. */
void render_area(Renderer *r, const float area[4]);

/* Moves the camera and all objects to the given time. The game draws 15
   frames per second, so this shows the motion from the previous scene to
   the current one during the time until the next one. */
void render_pose(Renderer *r, const Scene *previous, const Scene *current, uint64_t time);

/* Draws one 3D view into the current viewport. The eye replaces the zoom of
   the view if it is not NULL. */
void render_segment(Renderer *r, const SceneCapture *c, const Scene *scene,
                    const SceneSegment *segment, const uint32_t colors[256], const Transform *eye);

/* The same in two steps. Nothing else may be drawn between them, but the
   first one draws nothing. */
void render_prepare(Renderer *r, const SceneCapture *c, const Scene *scene,
                    const SceneSegment *segment, const uint32_t colors[256], const Transform *eye);
void render_prepared(Renderer *r);

/* Draws the player's car around the eye, and fills the depth buffer if there
   is one. Leaves out what is closer than near. If it is open, there is room
   for the 3D cockpit in the opening. */
void render_car(Renderer *r, const SceneCapture *c, const Scene *scene, const uint32_t colors[256],
                const Transform *eye, double near, bool open);

/* Draws triangles, or a fan, of the cockpit behind and in front of the car's
   parts. A texture of 0 is none. The light goes from 0 to 1. */
void render_cockpit(Renderer *r, const CockpitVertex *vertices, int count, bool fan, unsigned texture,
                    double units_per_metre, double light, const Transform *eye);

/* The same for triangles that rarely change. OpenGL keeps them until the
   version is another one. */
void render_solid(Renderer *r, const CockpitVertex *vertices, int count, unsigned version, double units_per_metre,
                  double light, const Transform *eye);

/* Draws a texture on an upright rectangle in front of the camera. Positions
   are forward, left and up in the game's units. */
void render_picture(Renderer *r, unsigned texture, bool bottom_up, double distance, double left,
                    double top, double right, double bottom, const Transform *eye);

#endif
