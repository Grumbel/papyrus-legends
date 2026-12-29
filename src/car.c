/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "car.h"

#include <math.h>

#include "game.h"

/* The driver's view draws only the front wheels. This reads the display
   list of the whole car, the one that replays show, and keeps its BSP tree
   so that the renderer can find the order for any position of the eyes. */

enum {
    MAX_DEPTH = 64,
    MAX_LIST = 64,
    MAX_NODES = 20000,
    /* The driver's eyes in the model: where its front wheels are, less
       where the driver's view of the first game has them. The second one
       has the same model and draws the wheels closer and higher, but there
       the dashboard of cockpit.c would hide the road. */
    SEAT_X = 0x7e1c - 0x4330,
    SEAT_Z = 8500 - 2253,
    WHEEL_Z = 8500,
};

enum { FRONT_LEFT, FRONT_RIGHT, REAR_LEFT, REAR_RIGHT, WHEEL_COUNT };

typedef struct {
    SceneCapture *capture;
    uint8_t remap[256];
    uint32_t texture;
    uint8_t average;
    struct {
        uint32_t address; /* Of its display list operation. */
        uint32_t list;
        Transform pose;
    } wheels[WHEEL_COUNT];
} Walk;

static uint32_t read32(const Walk *w, uint32_t address)
{
    return address <= MEMORY_SIZE - 4 ? load32(w->capture->machine, address) : 0;
}

static int32_t signed32(const Walk *w, uint32_t address)
{
    return (int32_t)read32(w, address);
}

/* Angles use all 32 bits for a full turn. */
static Transform pose(double x, double y, double z, uint32_t yaw, uint32_t pitch, uint32_t roll)
{
    const double unit = 2 * SDL_PI_D / 4294967296.0;
    double cy = cos(yaw * unit), sy = sin(yaw * unit), cp = cos(pitch * unit), sp = sin(pitch * unit),
           cr = cos(roll * unit), sr = sin(roll * unit);
    return (Transform){
        .rotation = { cy * cp, -sp * sr * cy - sy * cr, -sp * cr * cy + sy * sr,
                      sy * cp, -sp * sr * sy + cy * cr, -sp * cr * sy - cy * sr,
                      sp, cp * sr, cp * cr },
        .position = { x, y, z },
    };
}

static int add_part(Walk *w, const Transform *place, int parent)
{
    const Scene *s = w->capture->writing;
    return scene_add_matrix(w->capture, &(SceneMatrix){
        .to_camera = transform_multiply(&s->matrices[parent].to_camera, place),
        .base = s->matrices[parent].base,
        .parent = parent,
        .key = SCENE_CAR_KEY,
    });
}

static int walk(Walk *w, uint32_t address, int matrix, int depth);

static int link_nodes(Walk *w, const int *nodes, int count, int *first)
{
    int used = 0;
    *first = w->capture->writing->link_count;
    for (int i = 0; i < count; ++i) {
        if (nodes[i] < 0)
            continue;
        scene_add_link(w->capture, nodes[i]);
        ++used;
    }
    return used;
}

static int walk_plane(Walk *w, uint32_t operation, uint32_t at, int matrix, int depth)
{
    SceneNode node = { .item = -1, .matrix = matrix };
    for (uint32_t i = 0; i < 3; ++i)
        node.plane[i] = signed32(w, at + 4 * i);
    node.plane[3] = signed32(w, at + 16) * 4294967296.0 + read32(w, at + 12);

    /* Lists before and behind the plane, then those in it that show from
       the front and from the back. */
    static const uint8_t lists[] = { [5] = 1, [6] = 2, [7] = 3, [8] = 3, [9] = 4, [10] = 2 };
    int parts[4] = { -1, -1, -1, -1 };
    for (uint32_t i = 0; i < lists[operation]; ++i)
        parts[i] = walk(w, read32(w, at + 20 + 4 * i), matrix, depth + 1);
    int before = parts[0], behind = parts[1], in_front = parts[2], in_back = parts[3];
    if (operation == 8)
        in_back = in_front;
    if (operation <= 6) {
        node.front_count = link_nodes(w, &before, 1, &node.front);
        node.back_count = link_nodes(w, &behind, 1, &node.back);
    } else {
        node.front_count = link_nodes(w, (int[]){ behind, in_front, before }, 3, &node.front);
        node.back_count = link_nodes(w, (int[]){ before, in_back, behind }, 3, &node.back);
    }
    return scene_add_node(w->capture, &node);
}

static int walk_polygon(Walk *w, uint32_t operation, uint32_t at, int matrix)
{
    bool textured = false;
    if (operation == 2) {
        textured = w->texture && read32(w, at) & game32(w->capture->machine, GAME_TEXTURED_DETAIL);
        at += 4;
    }
    uint32_t color = read32(w, at);
    int item = scene_add_car_polygon(w->capture, at + 4, matrix, textured ? w->texture : 0,
                                     color == UINT32_MAX ? w->average : w->remap[color & 255]);
    if (item < 0)
        return -1;
    return scene_add_node(w->capture, &(SceneNode){ .item = item, .matrix = matrix });
}

static int walk(Walk *w, uint32_t address, int matrix, int depth)
{
    if (depth > MAX_DEPTH || w->capture->writing->node_count > MAX_NODES)
        return -1;
    uint32_t operation = read32(w, address), at = address + 4;
    switch (operation) {
    case 1:
    case 2:
        return walk_polygon(w, operation, at, matrix);
    case 4: {
        uint32_t texture = w->texture;
        uint8_t average = w->average;
        w->texture = read32(w, at);
        w->average = (uint8_t)read32(w, at + 4);
        int node = walk(w, read32(w, at + 8), matrix, depth + 1);
        w->texture = texture;
        w->average = average;
        return node;
    }
    case 5:
    case 6:
    case 7:
    case 8:
    case 9:
    case 10:
        return walk_plane(w, operation, at, matrix, depth);
    case 11: {
        int nodes[MAX_LIST], count = (int)SDL_min(read32(w, at), MAX_LIST);
        for (int i = 0; i < count; ++i)
            nodes[i] = walk(w, read32(w, at + 4 + 4 * (uint32_t)i), matrix, depth + 1);
        SceneNode node = { .item = -1, .matrix = matrix };
        node.front_count = link_nodes(w, nodes, count, &node.front);
        return scene_add_node(w->capture, &node);
    }
    case 13: { /* A point, then distances and lists. The closest is last. */
        at += 4;
        for (int i = 0; i < MAX_LIST && signed32(w, at) > 0; ++i)
            at += 8;
        return walk(w, read32(w, at + 4), matrix, depth + 1);
    }
    case 14: {
        uint8_t saved[256];
        SDL_memcpy(saved, w->remap, sizeof saved);
        uint32_t count = SDL_min(read32(w, at), 256);
        for (uint32_t i = 0; i < count; ++i)
            w->remap[read32(w, at + 4 + 8 * i) & 255] = (uint8_t)read32(w, at + 8 + 8 * i);
        int node = walk(w, read32(w, at + 4 + 8 * count), matrix, depth + 1);
        SDL_memcpy(w->remap, saved, sizeof saved);
        return node;
    }
    case 15: {
        for (int i = 0; i < WHEEL_COUNT; ++i)
            if (address == w->wheels[i].address)
                return walk(w, w->wheels[i].list, add_part(w, &w->wheels[i].pose, matrix), depth + 1);
        Transform place = pose(signed32(w, at), signed32(w, at + 4), signed32(w, at + 8),
                               read32(w, at + 12), read32(w, at + 16), read32(w, at + 20));
        return walk(w, read32(w, at + 24), add_part(w, &place, matrix), depth + 1);
    }
    case 16:
        return walk(w, read32(w, at), matrix, depth + 1);
    default:
        /* Among others the sprites of the driver's helmet, where the eyes are. */
        return -1;
    }
}

static uint32_t follow(const Walk *w, GameAddress global)
{
    return read32(w, read32(w, game_at(global)));
}

/* Rear wheels are drawn as sharp or blurred as the front wheels. */
static uint32_t rear_wheel(const Walk *w, uint32_t left, uint32_t right)
{
    size_t i = 0;
    for (; game->wheels[i].front; ++i) {
        uint32_t front = read32(w, read32(w, game->wheels[i].front + IMAGE_DELTA));
        if (front && (front == left || front == right))
            break;
    }
    return read32(w, read32(w, game->wheels[i].rear + IMAGE_DELTA));
}

void car_capture(SceneCapture *c, uint32_t left, uint32_t right)
{
    static const GameAddress places[WHEEL_COUNT] = {
        GAME_WHEEL_FRONT_LEFT, GAME_WHEEL_FRONT_RIGHT, GAME_WHEEL_REAR_LEFT, GAME_WHEEL_REAR_RIGHT,
    };
    const Machine *m = c->machine;
    Walk w = { .capture = c };
    SDL_memcpy(w.remap, m->memory + game_at(GAME_REMAP), sizeof w.remap);

    uint32_t driver = game32(m, GAME_DRIVER);
    if (driver > MEMORY_SIZE - 0x200)
        return;
    uint32_t lost = load32(m, driver + game->lost_rear.offset);
    uint32_t steer = game32(m, GAME_WHEEL_STEER);
    uint32_t spin = game_has(GAME_WHEEL_SPIN) ? game32(m, GAME_WHEEL_SPIN)
                                              : load32(m, driver + game->spin_offset);
    uint32_t model;
    if (game_has(GAME_CAR_MODEL))
        model = follow(&w, GAME_CAR_MODEL);
    else /* Without its place on the track. */
        model = read32(&w, read32(&w, load32(m, driver + game->model_offset)) + 28);
    uint32_t rear = rear_wheel(&w, left, right);
    for (int i = 0; i < WHEEL_COUNT; ++i) {
        uint32_t address = follow(&w, places[i]);
        bool front = i < REAR_LEFT, mirrored = i & 1;
        double z = signed32(&w, address + 12);
        if (front)
            z = SEAT_Z - WHEEL_Z - (int32_t)game32(m, i ? GAME_WHEEL_LIFT_RIGHT : GAME_WHEEL_LIFT_LEFT) * 62.5;
        w.wheels[i].address = address;
        w.wheels[i].pose = pose(signed32(&w, address + 4), signed32(&w, address + 8), z,
                                (front ? steer : 0) + (mirrored ? 0x80000000u : 0),
                                mirrored ? 0 - spin : spin, 0);
    }
    w.wheels[FRONT_LEFT].list = left;
    w.wheels[FRONT_RIGHT].list = right;
    w.wheels[REAR_LEFT].list = (lost & game->lost_rear.left) == game->lost_rear.left ? 0 : rear;
    w.wheels[REAR_RIGHT].list = (lost & game->lost_rear.right) == game->lost_rear.right ? 0 : rear;

    SceneMatrix root = { .parent = -1, .key = SCENE_CAR_KEY };
    root.base = scene_view_base(m);
    Transform seat = pose(-SEAT_X, 0, -SEAT_Z, 0, 0, 0);
    root.to_camera = transform_multiply(&root.base, &seat);
    c->writing->car = walk(&w, model, scene_add_matrix(c, &root), 0);
}
