/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_MESH_H
#define PAPYRUS_MESH_H

#include <stdbool.h>
#include <stdint.h>

/* The whole track, read from the game's display lists once. OpenGL keeps the
   vertices, and each view only chooses and sorts what it shows with the
   game's own BSP trees. */

struct SceneCapture;

typedef struct {
    float x, y, z, u, v;
    float across, up; /* Corners of a picture that faces the camera, in texels. */
    uint8_t color, layer; /* The renderer sets the latter, see LayerPlace. */
    uint8_t unused, textured; /* 255 if it is. */
} MeshVertex;

typedef enum {
    MESH_NOTHING,
    MESH_POLYGON,
    MESH_LIST,
    MESH_PLANE,
    MESH_DETAIL, /* The links are versions with the least distance of each. */
    MESH_SPOT,   /* Where the game puts cars and other objects. */
} MeshKind;

typedef struct {
    MeshKind kind;
    int texture;        /* Or -1. */
    int first, count;   /* Indices of a polygon. */
    int spot;           /* From 1 on. */
    int places, place_count; /* All spots in it. */
    double plane[4];    /* The front is where x, y, z, 1 give 0 or more. Or a point. */
    int front, front_count; /* Links to nodes. All, if there is no plane. */
    int back, back_count;
    double center[3], radius; /* A sphere around it. The radius is negative if it is empty. */
} MeshNode;

typedef struct {
    int node;
    int32_t distance;
} MeshLink;

typedef struct Mesh {
    uint32_t id; /* Differs between all meshes. */
    uint64_t hash;
    MeshVertex *vertices;
    uint32_t *indices;
    MeshNode *nodes;
    MeshLink *links;
    uint32_t *spots; /* Addresses of their operations. */
    int *places;     /* Lists of spots. */
    struct MeshRoot *roots;
    int vertex_count, index_count, node_count, link_count, spot_count, place_count, root_count;
    int vertex_space, index_space, node_space, link_space, spot_space, place_space;
} Mesh;

/* Reads the display lists at the addresses. NULL if there is something in
   them that a mesh cannot have. */
Mesh *mesh_create(struct SceneCapture *c, const uint32_t *lists, int count);
void mesh_free(Mesh *mesh);
/* The node of a list or a part of one, 0 if it is empty, or -1. */
int mesh_find(const Mesh *mesh, uint32_t address);

#endif
