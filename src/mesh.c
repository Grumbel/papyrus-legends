/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "mesh.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "game.h"
#include "scene.h"

enum {
    MAX_DEPTH = 100,
    MAX_NODES = 200000,
    MAX_LINKS = 1024, /* Of one list. */
    MAX_CORNERS = 64,
    MAX_PLACES = 1 << 14,
    ROOT_SLOTS = 1 << 16,
    MEMO_SLOTS = 1 << 18,
};

/* Open addressing. An address of 0 is free. */
struct MeshRoot {
    uint32_t address;
    int node;
};

/* A list is only read once for each texture and place. */
typedef struct {
    uint32_t address, texture;
    int place, node;
} Memo;

typedef struct {
    SceneCapture *capture;
    const Machine *machine;
    Mesh *mesh;
    Memo *memo;
    Transform *places; /* Of objects. The first one is the track. */
    int place_count;
    bool failed;
} Reader;

static uint32_t read32(const Reader *r, uint32_t address)
{
    return address <= MEMORY_SIZE - 4 ? load32(r->machine, address) : 0;
}

static int32_t signed32(const Reader *r, uint32_t address)
{
    return (int32_t)read32(r, address);
}

/* Makes space for more elements and returns the first of them. */
static void *extend(void **data, int *count, int *space, int more, size_t size)
{
    if (*count + more > *space) {
        *space = SDL_max(2 * *space, *count + more + 1024);
        *data = SDL_realloc(*data, (size_t)*space * size);
        if (!*data)
            abort();
    }
    void *added = (char *)*data + (size_t)*count * size;
    *count += more;
    return added;
}

#define EXTEND(mesh, name, names, more) \
    extend((void **)&(mesh)->names, &(mesh)->name##_count, &(mesh)->name##_space, more, sizeof *(mesh)->names)

static int add_node(Reader *r, MeshNode node)
{
    Mesh *m = r->mesh;
    *(MeshNode *)EXTEND(m, node, nodes, 1) = node;
    return m->node_count - 1;
}

/* A sphere around those that are there already and another one. */
static void include(MeshNode *node, const MeshNode *part)
{
    if (part->radius < 0)
        return;
    double delta[3], distance = 0;
    for (int i = 0; i < 3; ++i) {
        delta[i] = part->center[i] - node->center[i];
        distance += delta[i] * delta[i];
    }
    distance = sqrt(distance);
    if (node->radius < 0 || distance + node->radius <= part->radius) {
        memcpy(node->center, part->center, sizeof node->center);
        node->radius = part->radius;
    } else if (distance + part->radius > node->radius) {
        double radius = (distance + node->radius + part->radius) / 2;
        for (int i = 0; i < 3; ++i)
            node->center[i] += delta[i] * (radius - node->radius) / distance;
        node->radius = radius;
    }
}

/* Links that lead to something. */
static int add_links(Reader *r, MeshNode *node, const MeshLink *links, int count, int *first)
{
    Mesh *m = r->mesh;
    *first = m->link_count;
    for (int i = 0; i < count; ++i) {
        const MeshNode *part = &m->nodes[links[i].node];
        if (part->kind == MESH_NOTHING && node->kind != MESH_DETAIL)
            continue;
        include(node, part);
        *(MeshLink *)EXTEND(m, link, links, 1) = links[i];
    }
    return m->link_count - *first;
}

/* Collects the spots of all parts. */
static void add_places(Reader *r, MeshNode *node)
{
    Mesh *m = r->mesh;
    int start = m->place_count;
    for (int side = 0; side < 2; ++side) {
        int first = side ? node->back : node->front, count = side ? node->back_count : node->front_count;
        for (int i = 0; i < count; ++i) {
            const MeshNode *part = &m->nodes[m->links[first + i].node];
            for (int k = 0; k < part->place_count; ++k) {
                int spot = m->places[part->places + k], at = start;
                while (at < m->place_count && m->places[at] != spot)
                    ++at;
                if (at == m->place_count)
                    *(int *)EXTEND(m, place, places, 1) = spot;
            }
        }
    }
    node->places = start;
    node->place_count = m->place_count - start;
}

static int read_list(Reader *r, uint32_t address, uint32_t texture, uint8_t average, int place, int depth);

static void place_point(const Transform *t, const double in[3], double out[3])
{
    for (int i = 0; i < 3; ++i)
        out[i] = t->rotation[3 * i] * in[0] + t->rotation[3 * i + 1] * in[1] +
                 t->rotation[3 * i + 2] * in[2] + t->position[i];
}

static void read_point(const Reader *r, uint32_t address, int place, double out[3])
{
    double in[3];
    for (uint32_t i = 0; i < 3; ++i)
        in[i] = signed32(r, address + 4 + 4 * i);
    place_point(&r->places[place], in, out);
}

/* Fans of triangles, and the sphere around all vertices from the first one on. */
static int add_polygon(Reader *r, int first, int count, int texture, double margin)
{
    Mesh *m = r->mesh;
    MeshNode node = { .kind = MESH_POLYGON, .texture = texture, .first = m->index_count, .count = 3 * (count - 2) };
    uint32_t *index = EXTEND(m, index, indices, node.count);
    const MeshVertex *v = &m->vertices[first];
    for (int i = 2; i < count; ++i) {
        *index++ = (uint32_t)first;
        *index++ = (uint32_t)(first + i - 1);
        *index++ = (uint32_t)(first + i);
    }
    for (int i = 0; i < count; ++i) {
        node.center[0] += v[i].x / (double)count;
        node.center[1] += v[i].y / (double)count;
        node.center[2] += v[i].z / (double)count;
    }
    for (int i = 0; i < count; ++i) {
        double dx = v[i].x - node.center[0], dy = v[i].y - node.center[1], dz = v[i].z - node.center[2];
        node.radius = fmax(node.radius, sqrt(dx * dx + dy * dy + dz * dz));
    }
    node.radius += margin;
    return add_node(r, node);
}

static int read_polygon(Reader *r, uint32_t operation, uint32_t at, uint32_t picture, uint8_t average, int place)
{
    bool textured = false;
    if (operation == 2) {
        textured = picture && read32(r, at) & game32(r->machine, GAME_TEXTURED_DETAIL);
        at += 4;
    }
    uint32_t color = read32(r, at), count = read32(r, at + 4) + 1; /* The first vertex is not counted. */
    if (count < 3 || count > MAX_CORNERS) {
        r->failed = true;
        return 0;
    }
    uint8_t shade = color == UINT32_MAX ? average : r->machine->memory[game_at(GAME_REMAP) + (color & 255)];
    int texture = -1, places[MAX_CORNERS][2];
    float width = 1, height = 1;
    bool repeat = false;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t vertex = read32(r, at + 8 + 4 * i), corner = read32(r, vertex + 16);
        places[i][0] = (int16_t)corner;
        places[i][1] = (int16_t)(corner >> 16);
        repeat |= textured && (places[i][0] < 0 || places[i][0] > signed32(r, picture + 4));
    }
    if (textured) {
        texture = scene_add_picture(r->capture, picture, false, repeat);
        if (texture < 0) {
            r->failed = true;
            return 0;
        }
        width = (float)r->capture->textures[texture]->width;
        height = (float)r->capture->textures[texture]->height;
    }
    int first = r->mesh->vertex_count;
    MeshVertex *v = EXTEND(r->mesh, vertex, vertices, (int)count);
    for (uint32_t i = 0; i < count; ++i) {
        double p[3];
        read_point(r, read32(r, at + 8 + 4 * i), place, p);
        v[i] = (MeshVertex){ .x = (float)p[0], .y = (float)p[1], .z = (float)p[2], .color = shade };
        if (textured) {
            v[i].u = ((float)places[i][0] + 0.5f) / width;
            v[i].v = ((float)places[i][1] + 0.5f) / height;
            v[i].textured = 255;
        }
    }
    return add_polygon(r, first, (int)count, texture, 0);
}

/* The center, the size of a texel in the world and the picture. */
static int read_sprite(Reader *r, uint32_t at, int place)
{
    static const int corners[4][2] = { { 1, 1 }, { -1, 1 }, { -1, -1 }, { 1, -1 } }; /* Left and up. */
    int texture = scene_add_picture(r->capture, read32(r, at + 8), true, false);
    double p[3], size = signed32(r, at + 4);
    if (texture < 0) {
        r->failed = true;
        return 0;
    }
    read_point(r, read32(r, at), place, p);
    int first = r->mesh->vertex_count;
    MeshVertex *v = EXTEND(r->mesh, vertex, vertices, 4);
    for (int i = 0; i < 4; ++i)
        v[i] = (MeshVertex){
            .x = (float)p[0], .y = (float)p[1], .z = (float)p[2],
            .u = i == 1 || i == 2, .v = i >= 2,
            .across = (float)(corners[i][0] * size), .up = (float)(corners[i][1] * fabs(size)),
            .textured = 255,
        };
    return add_polygon(r, first, 4, texture, fabs(size) * SPRITE_SIZE);
}

static int read_plane(Reader *r, uint32_t operation, uint32_t at, uint32_t texture, uint8_t average, int place,
                      int depth)
{
    MeshNode node = { .kind = MESH_PLANE, .radius = -1 };
    const Transform *t = &r->places[place];
    double in[3];
    for (uint32_t i = 0; i < 3; ++i)
        in[i] = signed32(r, at + 4 * i);
    node.plane[3] = signed32(r, at + 16) * 4294967296.0 + read32(r, at + 12);
    for (int i = 0; i < 3; ++i) {
        node.plane[i] = t->rotation[3 * i] * in[0] + t->rotation[3 * i + 1] * in[1] + t->rotation[3 * i + 2] * in[2];
        node.plane[3] -= node.plane[i] * t->position[i];
    }
    /* Lists before and behind the plane, then those in it that show from
       the front and from the back. */
    static const uint8_t lists[] = { [5] = 1, [6] = 2, [7] = 3, [8] = 3, [9] = 4, [10] = 2 };
    MeshLink parts[4] = { 0 };
    for (uint32_t i = 0; i < lists[operation]; ++i)
        parts[i].node = read_list(r, read32(r, at + 20 + 4 * i), texture, average, place, depth);
    MeshLink before = parts[0], behind = parts[1], in_front = parts[2], in_back = parts[3];
    if (operation == 8)
        in_back = in_front;
    if (operation <= 6) {
        node.front_count = add_links(r, &node, &before, 1, &node.front);
        node.back_count = add_links(r, &node, &behind, 1, &node.back);
    } else {
        node.front_count = add_links(r, &node, (MeshLink[]){ behind, in_front, before }, 3, &node.front);
        node.back_count = add_links(r, &node, (MeshLink[]){ before, in_back, behind }, 3, &node.back);
    }
    add_places(r, &node);
    return node.front_count || node.back_count ? add_node(r, node) : 0;
}

static int read_operation(Reader *r, uint32_t address, uint32_t texture, uint8_t average, int place, int depth)
{
    uint32_t operation = read32(r, address), at = address + 4;
    MeshLink links[MAX_LINKS];
    MeshNode node = { .kind = MESH_LIST, .radius = -1 };
    int count = 0;
    switch (operation) {
    case 0:
        return 0;
    case 1:
    case 2:
        return read_polygon(r, operation, at, texture, average, place);
    case 3:
        return read_sprite(r, at, place);
    case 4:
        return read_list(r, read32(r, at + 8), read32(r, at), (uint8_t)read32(r, at + 4), place, depth);
    case 5:
    case 6:
    case 7:
    case 8:
    case 9:
    case 10:
        return read_plane(r, operation, at, texture, average, place, depth);
    case 11:
        count = (int)SDL_min(read32(r, at), MAX_LINKS + 1u);
        if (count > MAX_LINKS)
            break;
        for (int i = 0; i < count; ++i)
            links[i] = (MeshLink){ read_list(r, read32(r, at + 4 + 4 * (uint32_t)i), texture, average, place, depth), 0 };
        node.front_count = add_links(r, &node, links, count, &node.front);
        add_places(r, &node);
        return node.front_count ? add_node(r, node) : 0;
    case 12:
        /* What is there would need the place of the object. */
        if (place)
            break;
        *(uint32_t *)EXTEND(r->mesh, spot, spots, 1) = address;
        node.kind = MESH_SPOT;
        node.spot = r->mesh->spot_count - 1;
        node.places = r->mesh->place_count;
        node.place_count = 1;
        *(int *)EXTEND(r->mesh, place, places, 1) = node.spot;
        return add_node(r, node);
    case 13:
        node.kind = MESH_DETAIL;
        read_point(r, read32(r, at), place, node.plane);
        for (at += 4; count < MAX_LINKS; at += 8) {
            int32_t distance = signed32(r, at);
            links[count++] = (MeshLink){ read_list(r, read32(r, at + 4), texture, average, place, depth), distance };
            if (distance <= 0)
                break;
        }
        node.front_count = add_links(r, &node, links, count, &node.front);
        add_places(r, &node);
        return add_node(r, node);
    case 15: {
        if (r->place_count == MAX_PLACES)
            break;
        Transform own = transform_pose(signed32(r, at), signed32(r, at + 4), signed32(r, at + 8), read32(r, at + 12),
                                       read32(r, at + 16), read32(r, at + 20));
        r->places[r->place_count] = transform_multiply(&r->places[place], &own);
        return read_list(r, read32(r, at + 24), texture, average, r->place_count++, depth);
    }
    case 16:
        return read_list(r, read32(r, at), texture, average, place, depth);
    default:
        break;
    }
    r->failed = true;
    return 0;
}

static int read_list(Reader *r, uint32_t address, uint32_t texture, uint8_t average, int place, int depth)
{
    if (r->failed || depth > MAX_DEPTH || r->mesh->node_count > MAX_NODES || !address || address > MEMORY_SIZE - 64) {
        r->failed = true;
        return 0;
    }
    uint32_t slot = (address * 2654435761u ^ texture * 2246822519u ^ (uint32_t)place * 3266489917u) >> 14;
    for (; r->memo[slot].address; slot = (slot + 1) % MEMO_SLOTS) {
        const Memo *m = &r->memo[slot];
        if (m->address == address && m->texture == texture && m->place == place)
            return m->node;
    }
    int node = read_operation(r, address, texture, average, place, depth + 1);
    while (r->memo[slot].address)
        slot = (slot + 1) % MEMO_SLOTS;
    r->memo[slot] = (Memo){ address, texture, place, node };
    return node;
}

/* The game draws parts of lists on their own. */
static void add_roots(Reader *r)
{
    Mesh *m = r->mesh;
    m->roots = SDL_calloc(ROOT_SLOTS, sizeof *m->roots);
    if (!m->roots)
        abort();
    for (int i = 0; i < MEMO_SLOTS && m->root_count < ROOT_SLOTS / 2; ++i) {
        const Memo *memo = &r->memo[i];
        if (!memo->address || memo->texture || memo->place)
            continue;
        uint32_t slot = memo->address * 2654435761u >> 16;
        while (m->roots[slot].address)
            slot = (slot + 1) % ROOT_SLOTS;
        m->roots[slot] = (struct MeshRoot){ memo->address, memo->node };
        ++m->root_count;
    }
}

static uint64_t hash_words(uint64_t hash, const void *data, size_t size)
{
    for (size_t i = 0; i + 4 <= size; i += 4) {
        uint32_t word;
        memcpy(&word, (const char *)data + i, 4);
        hash = (hash ^ word) * 0x100000001b3u;
    }
    return hash;
}

Mesh *mesh_create(SceneCapture *c, const uint32_t *lists, int count)
{
    static uint32_t id;
    Reader r = { .capture = c, .machine = c->machine, .place_count = 1 };
    r.mesh = SDL_calloc(1, sizeof *r.mesh);
    r.memo = SDL_calloc(MEMO_SLOTS, sizeof *r.memo);
    r.places = SDL_malloc(MAX_PLACES * sizeof *r.places);
    if (!r.mesh || !r.memo || !r.places)
        abort();
    r.places[0] = (Transform){ .rotation = { 1, 0, 0, 0, 1, 0, 0, 0, 1 } };
    /* The first entries stand for nothing. */
    add_node(&r, (MeshNode){ .radius = -1 });
    *(uint32_t *)EXTEND(r.mesh, spot, spots, 1) = 0;
    for (int i = 0; i < count; ++i)
        read_list(&r, lists[i], 0, 0, 0, 0);
    add_roots(&r);
    SDL_free(r.memo);
    SDL_free(r.places);
    Mesh *m = r.mesh;
    if (r.failed) {
        mesh_free(m);
        return NULL;
    }
    m->id = ++id;
    m->hash = hash_words(14695981039346656037u, m->vertices, (size_t)m->vertex_count * sizeof *m->vertices);
    m->hash = hash_words(m->hash, m->indices, (size_t)m->index_count * sizeof *m->indices);
    m->hash = hash_words(m->hash, m->spots, (size_t)m->spot_count * sizeof *m->spots);
    m->hash = hash_words(m->hash, m->roots, ROOT_SLOTS * sizeof *m->roots);
    for (int i = 0; i < m->node_count; ++i) {
        m->hash = (m->hash ^ (uint64_t)(m->nodes[i].texture + 1)) * 0x100000001b3u;
        m->hash = hash_words(m->hash, m->nodes[i].plane, sizeof m->nodes[i].plane);
    }
    return m;
}

void mesh_free(Mesh *m)
{
    if (!m)
        return;
    SDL_free(m->vertices);
    SDL_free(m->indices);
    SDL_free(m->nodes);
    SDL_free(m->links);
    SDL_free(m->spots);
    SDL_free(m->places);
    SDL_free(m->roots);
    SDL_free(m);
}

int mesh_find(const Mesh *m, uint32_t address)
{
    uint32_t slot = address * 2654435761u >> 16;
    for (; m->roots[slot].address; slot = (slot + 1) % ROOT_SLOTS)
        if (m->roots[slot].address == address)
            return m->roots[slot].node;
    return -1;
}
