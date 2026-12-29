/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_SCENE_H
#define PAPYRUS_SCENE_H

#include <SDL3/SDL.h>

#include "machine.h"
#include "video.h"

/* The game draws its 3D views from display lists of polygons and scaled
   sprites in painter's order. Capturing replaces the software drawing of
   these with a description of the frame that OpenGL can draw at any
   resolution, from any eye position and between two game frames. */

enum {
    MAX_SEGMENTS = 4,
    MAX_TEXTURES = 4096,
    SPRITE_SIZE = 256,
    SCENE_CAR_KEY = 2, /* Of the player's car and its wheels. */
};

/* Copies of the game's pictures. An entry never changes once it is in use. */
typedef struct {
    int width, height;
    bool transparent; /* The key color is not drawn. */
    bool repeat_u, repeat_v; /* Or the edges continue. */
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
    int segment;
    int texture; /* Or -1 for a flat color. */
    uint8_t color;
    bool sprite;
    int piece; /* A node of the mesh, or 0. Its only vertex has the scale of sprites. */
    int spot;  /* Of the mesh, where this is drawn, or 0. */
    bool wheel; /* Of the player, if the car is not drawn. */
    bool opening; /* The black cover of the player's cockpit. */
} SceneItem;

/* A tree that gives the parts of the player's car in painter's order. The
   links of one side are drawn, depending on where the eye is. */
typedef struct {
    int item; /* Of the car's items, or -1. */
    int matrix;
    double plane[4]; /* The front is where x, y, z, 1 give 0 or more. */
    int front, front_count; /* Links to nodes. */
    int back, back_count;
} SceneNode;

/* A part of the screen that shows 3D. */
typedef struct {
    int x, y, width, height;
    int first, count; /* Items. Those of other segments can be between them. */
    Picture background;
} SceneSegment;

typedef struct {
    uint64_t time;
    Picture screen;
    uint8_t dac[768];
    bool driver; /* The view from the driver's seat. */

    int segment_count, item_count, vertex_count, matrix_count;
    int item_space, vertex_space, matrix_space;
    SceneSegment segments[MAX_SEGMENTS];
    SceneItem *items;
    SceneVertex *vertices;
    SceneMatrix *matrices;

    /* The track ahead of the camera, behind it and near it start at these
       items, or 0. Along is whether the camera looks ahead. */
    int track_ahead, track_behind, track_near;
    bool along;

    const struct Mesh *mesh; /* Of the track, or NULL. */

    int car; /* Node or -1. */
    int car_item_count, node_count, link_count;
    int car_item_space, node_space, link_space;
    SceneItem *car_items;
    SceneNode *nodes;
    int *links;
} Scene;

typedef struct SceneCapture {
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
    uint32_t frame, files_frame; /* That of the last files that the game read. */
    int width, height; /* Of the last picture and the back buffer. */

    /* The matrix that each of the game's matrix records holds. */
    struct {
        uint32_t record, key;
        int matrix; /* Or -1 until something is drawn with it. */
    } records[32];
    int record_count;
    uint32_t next_key;
    bool wheel;
    bool segment_open;
    bool along; /* The view goes along the track. */
    uint32_t segment_view;
    int segment;
    uint32_t segment_views[MAX_SEGMENTS];

    /* The track. */
    struct Mesh *mesh, *meshes[8];
    bool mesh_known; /* It is that of the current track. */
    uint32_t mesh_detail;
    int piece, spot; /* What the game draws now. */
} SceneCapture;

bool scene_open(SceneCapture *c, Machine *m);
void scene_close(SceneCapture *c);

/* Emulator side. */
void scene_enable(SceneCapture *c, bool enable);
/* The game has read a file, so it can have another track. */
void scene_files_read(SceneCapture *c);
/* After guest memory was replaced. */
void scene_reload(SceneCapture *c);
/* Return whether the port belongs to the patches. */
bool scene_port(SceneCapture *c, unsigned port);
bool scene_port_in(SceneCapture *c, unsigned port, uint32_t *value);
/* Call at the start of GAME_PUSH_CAMERA and GAME_PUSH_OBJECT and at GAME_PUSHED,
   with the runtime address. */
void scene_push(SceneCapture *c, uint32_t address);
/* Call at GAME_TRACK_AHEAD, GAME_TRACK_BEHIND and GAME_TRACK_NEAR. */
void scene_track(SceneCapture *c, uint32_t address);
/* Call at GAME_WHEELS_CHOSEN. */
void scene_driver(SceneCapture *c);
void scene_view_changed(SceneCapture *c);
/* The screen is complete, or was changed without a flip. */
void scene_publish(SceneCapture *c, int width, int height, const uint8_t *screen,
                   const uint8_t dac[768], uint64_t time, bool flip);

/* For car.c. These return the index of the new entry. */
int scene_add_matrix(SceneCapture *c, const SceneMatrix *matrix);
int scene_add_node(SceneCapture *c, const SceneNode *node);
void scene_add_link(SceneCapture *c, int node);
int scene_add_car_polygon(SceneCapture *c, uint32_t address, int matrix, uint32_t texture, uint8_t color);
Transform scene_view_base(const Machine *m);
/* For mesh.c. Copies a picture and returns its texture or -1. */
int scene_add_picture(SceneCapture *c, uint32_t address, bool sprite, bool repeat);

/* Renderer side. Moves to the newest scene. c->previous may be NULL. */
bool scene_take(SceneCapture *c);

Transform transform_multiply(const Transform *a, const Transform *b);
Transform transform_inverse(const Transform *t);
/* That of the display lists for objects. Angles use all 32 bits for a full turn. */
Transform transform_pose(double x, double y, double z, uint32_t yaw, uint32_t pitch, uint32_t roll);

#endif
