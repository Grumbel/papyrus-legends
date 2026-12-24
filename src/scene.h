/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#ifndef INDY_SCENE_H
#define INDY_SCENE_H

#include <SDL3/SDL.h>

#include "machine.h"
#include "video.h"

/* The game draws its 3D views from display lists of polygons and scaled
   sprites in painter's order. Capturing replaces the software drawing of
   these with a description of the frame that OpenGL can draw at any
   resolution, from any eye position and between two game frames. */

enum {
    KEY_COLOR = 3, /* No picture of the game uses it. Marks 3D on the screen. */
    MAX_SEGMENTS = 4,
    MAX_TEXTURES = 4096,
    SPRITE_SIZE = 256,
};

/* Copies of the game's pictures. An entry never changes once it is in use. */
typedef struct {
    int width, height;
    bool transparent; /* KEY_COLOR is not drawn. */
    uint64_t hash;
    uint8_t *pixels;
} Texture;

/* Column vectors: camera = rotation * p + position, where camera x points
   forward, y left and z up. The rotation contains the zoom of the view. */
typedef struct {
    double rotation[9], position[3];
} Transform;

typedef struct {
    Transform to_camera;
    Transform base; /* Zoom of the view, if there is no parent. */
    int parent;     /* Index of an earlier transform or -1. */
    uint32_t key;   /* The same object has the same key in the next frame. */
} SceneMatrix;

typedef struct {
    float x, y, z, u, v;
} SceneVertex;

typedef struct {
    int first, count; /* Vertices. A sprite has its center and its scale. */
    int matrix;
    int texture; /* Or -1 for a flat color. */
    uint8_t color;
    bool sprite;
} SceneItem;

/* A part of the screen that shows 3D. */
typedef struct {
    int x, y, width, height;
    int first, count; /* Items. */
    uint8_t background[VGA_PIXELS];
} SceneSegment;

typedef struct {
    uint64_t time;
    uint8_t screen[VGA_PIXELS];
    uint8_t dac[768];
    bool driver; /* The view from the driver's seat. */

    int segment_count, item_count, vertex_count, matrix_count;
    int item_space, vertex_space, matrix_space;
    SceneSegment segments[MAX_SEGMENTS];
    SceneItem *items;
    SceneVertex *vertices;
    SceneMatrix *matrices;
} Scene;

typedef struct {
    Machine *machine;
    bool active; /* The game is patched. */
    bool wanted;

    /* The emulator writes one scene while the renderer shows two others. */
    SDL_Mutex *lock;
    Scene scenes[5];
    Scene *writing, *published, *current, *previous;

    Texture *textures[MAX_TEXTURES];
    int texture_count;
    struct TextureSlot *slots;
    uint32_t frame;

    /* The matrix that each of the game's matrix records holds. */
    struct {
        uint32_t record;
        int matrix;
    } records[32];
    int record_count;
    uint32_t next_key;
    bool segment_open;
    uint32_t segment_view;
} SceneCapture;

bool scene_open(SceneCapture *c, Machine *m);
void scene_close(SceneCapture *c);

/* Emulator side. */
void scene_enable(SceneCapture *c, bool enable);
/* Returns whether the port belongs to the patches. */
bool scene_port(SceneCapture *c, unsigned port);
/* Call at the start of GAME_PUSH_CAMERA and GAME_PUSH_OBJECT and at GAME_PUSHED. */
void scene_push(SceneCapture *c, uint32_t address);
void scene_view_changed(SceneCapture *c);
/* The screen is complete, or was changed without a flip. */
void scene_publish(SceneCapture *c, const uint8_t *screen, const uint8_t dac[768], uint64_t time,
                   bool flip);

/* Renderer side. Moves to the newest scene. c->previous may be NULL. */
bool scene_take(SceneCapture *c);

Transform transform_multiply(const Transform *a, const Transform *b);
Transform transform_inverse(const Transform *t);

#endif
