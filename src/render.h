/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#ifndef INDY_RENDER_H
#define INDY_RENDER_H

#include "scene.h"

/* Draws captured scenes with OpenGL. */
typedef struct {
    unsigned program, vertex_array, vertex_buffer, white;
    unsigned textures[MAX_TEXTURES];
    uint64_t palettes[MAX_TEXTURES]; /* The colors that each texture was made with. */
    uint32_t colors[256];
    uint64_t palette;

    /* The scene at the time of the current picture: transforms to the
       camera without the zoom of the view. */
    Transform *cameras;
    int camera_space;
    struct RenderVertex *vertices;
    int vertex_count, vertex_space;
    struct RenderBatch *batches;
    int batch_count, batch_space;
} Renderer;

bool render_open(Renderer *r);
void render_close(Renderer *r);

/* Moves the camera and all objects to the given time. The game draws 15
   frames per second, so this shows the motion from the previous scene to
   the current one during the time until the next one. */
void render_pose(Renderer *r, const Scene *previous, const Scene *current, uint64_t time);

/* Draws one 3D view into the current viewport. The eye replaces the zoom of
   the view if it is not NULL. */
void render_segment(Renderer *r, const SceneCapture *c, const Scene *scene,
                    const SceneSegment *segment, const uint32_t colors[256], const Transform *eye);

/* Draws the player's car around the eye. */
void render_car(Renderer *r, const SceneCapture *c, const Scene *scene, const uint32_t colors[256],
                const Transform *eye);

/* Draws a texture on an upright rectangle in front of the camera. Positions
   are forward, left and up in the game's units. */
void render_picture(Renderer *r, unsigned texture, bool bottom_up, double distance, double left,
                    double top, double right, double bottom, const Transform *eye);

#endif
