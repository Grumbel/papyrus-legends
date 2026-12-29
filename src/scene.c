/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "car.h"
#include "game.h"
#include "mesh.h"
#include "opponents.h"
#include "track.h"

enum {
    PORT_FLAT = 0xe0,
    PORT_TEXTURED,
    PORT_SPRITE,
    PORT_COLORED_SPRITE,
    PORT_POLYGON,
    PORT_LINE,
    PORT_FACING,
    /* The track, see enable_mesh. */
    PORT_PIECE = 0xe8,
    PORT_PIECE_END,
    PORT_SPOT,
    SLOT_COUNT = 4096,
};

/* Remembers which copy belongs to a picture in guest memory. */
struct TextureSlot {
    uint32_t address, frame;
    int texture;
    uint64_t source;  /* Hash of what the texture was made of, */
    uint32_t checked; /* the frame when that was the case, */
    bool changes;     /* and whether it was another one before. */
};

/* Each routine draws one primitive described at ESI and returns. */
static const struct {
    GameAddress place;
    uint8_t original[3], replacement[3]; /* out port,al; ret */
} patches[] = {
    { GAME_DRAW_FLAT, { 0x55, 0xe8, 0x3c }, { 0xe6, PORT_FLAT, 0xc3 } },
    { GAME_DRAW_TEXTURED, { 0x55, 0xa1, 0 }, { 0xe6, PORT_TEXTURED, 0xc3 } },
    { GAME_DRAW_SPRITE, { 0xad, 0x56, 0xe8 }, { 0xe6, PORT_SPRITE, 0xc3 } },
    { GAME_DRAW_COLORED_SPRITE, { 0xad, 0x56, 0xe8 }, { 0xe6, PORT_COLORED_SPRITE, 0xc3 } },
};

/* The engine with objects also draws pictures that are not on the screen,
   like the car in the garage. Its routines ask whether to go on. */
static const struct {
    GameAddress place;
    uint8_t port, size, original[6];
    uint8_t arguments; /* Bytes that it takes from the stack. */
} detours[] = {
    { GAME_DRAW_POLYGON, PORT_POLYGON, 6, { 0x56, 0x57, 0x55, 0x83, 0xec, 0x28 }, 8 },
    { GAME_DRAW_LINE, PORT_LINE, 5, { 0x56, 0x57, 0x55, 0x89, 0xe5 }, 0 },
    { GAME_DRAW_FACING, PORT_FACING, 6, { 0x56, 0x57, 0x55, 0x83, 0xec, 0x0c }, 4 },
};

enum { DETOUR_ADDRESS = PATCH_ADDRESS + 0x80, DETOUR_SIZE = 32 };

static void patch_bytes(size_t index, bool replacement, uint8_t out[3])
{
    memcpy(out, replacement ? patches[index].replacement : patches[index].original, 3);
    /* It starts by reading this address. */
    if (!replacement && patches[index].place == GAME_DRAW_TEXTURED)
        out[2] = (uint8_t)game_at(GAME_VIEW_RIGHT);
}

/* Transforms */

Transform transform_multiply(const Transform *a, const Transform *b)
{
    Transform r;
    for (int i = 0; i < 3; ++i) {
        const double *row = a->rotation + 3 * i;
        for (int j = 0; j < 3; ++j)
            r.rotation[3 * i + j] = row[0] * b->rotation[j] + row[1] * b->rotation[3 + j] +
                                    row[2] * b->rotation[6 + j];
        r.position[i] = row[0] * b->position[0] + row[1] * b->position[1] +
                        row[2] * b->position[2] + a->position[i];
    }
    return r;
}

Transform transform_inverse(const Transform *t)
{
    const double *m = t->rotation;
    Transform r;
    double c0 = m[4] * m[8] - m[5] * m[7], c1 = m[5] * m[6] - m[3] * m[8],
           c2 = m[3] * m[7] - m[4] * m[6];
    double determinant = m[0] * c0 + m[1] * c1 + m[2] * c2;
    double s = determinant != 0 ? 1 / determinant : 0;
    r.rotation[0] = c0 * s;
    r.rotation[1] = (m[2] * m[7] - m[1] * m[8]) * s;
    r.rotation[2] = (m[1] * m[5] - m[2] * m[4]) * s;
    r.rotation[3] = c1 * s;
    r.rotation[4] = (m[0] * m[8] - m[2] * m[6]) * s;
    r.rotation[5] = (m[2] * m[3] - m[0] * m[5]) * s;
    r.rotation[6] = c2 * s;
    r.rotation[7] = (m[1] * m[6] - m[0] * m[7]) * s;
    r.rotation[8] = (m[0] * m[4] - m[1] * m[3]) * s;
    for (int i = 0; i < 3; ++i)
        r.position[i] = -(r.rotation[3 * i] * t->position[0] + r.rotation[3 * i + 1] * t->position[1] +
                          r.rotation[3 * i + 2] * t->position[2]);
    return r;
}

/* Angles use all 32 bits for a full turn. */
Transform transform_pose(double x, double y, double z, uint32_t yaw, uint32_t pitch, uint32_t roll)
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

/* Reads 16.16 rotation and integer position at runtime addresses. */
static Transform load_transform(const Machine *m, uint32_t rotation, uint32_t position)
{
    Transform t;
    for (int i = 0; i < 9; ++i)
        t.rotation[i] = (int32_t)load32(m, rotation + 4 * (uint32_t)i) / 65536.0;
    for (int i = 0; i < 3; ++i)
        t.position[i] = position ? (int32_t)load32(m, position + 4 * (uint32_t)i) : 0;
    return t;
}

/* Scene storage */

static void *grow(void *data, int count, int *space, size_t size)
{
    if (count < *space)
        return data;
    int larger = *space ? 2 * *space : 1024;
    void *grown = SDL_realloc(data, (size_t)larger * size);
    if (!grown)
        abort();
    *space = larger;
    return grown;
}

static void add_vertex(Scene *s, float x, float y, float z, float u, float v)
{
    s->vertices = grow(s->vertices, s->vertex_count, &s->vertex_space, sizeof *s->vertices);
    s->vertices[s->vertex_count++] = (SceneVertex){ x, y, z, u, v };
}

static int add_matrix(Scene *s, SceneMatrix matrix)
{
    s->matrices = grow(s->matrices, s->matrix_count, &s->matrix_space, sizeof *s->matrices);
    s->matrices[s->matrix_count] = matrix;
    return s->matrix_count++;
}

static void add_car_item(Scene *s, SceneItem item)
{
    s->car_items = grow(s->car_items, s->car_item_count, &s->car_item_space, sizeof *s->car_items);
    s->car_items[s->car_item_count++] = item;
}

static int add_node(Scene *s, SceneNode node)
{
    s->nodes = grow(s->nodes, s->node_count, &s->node_space, sizeof *s->nodes);
    s->nodes[s->node_count] = node;
    return s->node_count++;
}

static void add_link(Scene *s, int node)
{
    s->links = grow(s->links, s->link_count, &s->link_space, sizeof *s->links);
    s->links[s->link_count++] = node;
}

static void clear_view(Scene *s)
{
    s->segment_count = s->item_count = s->vertex_count = s->matrix_count = 0;
    s->car_item_count = s->node_count = s->link_count = 0;
    s->car = -1;
    s->driver = false;
    s->track_ahead = s->track_behind = s->track_near = 0;
    s->mesh = NULL;
}

static void copy_view(Scene *to, const Scene *from)
{
    clear_view(to);
    to->driver = from->driver;
    to->car = from->car;
    to->track_ahead = from->track_ahead;
    to->track_behind = from->track_behind;
    to->track_near = from->track_near;
    to->along = from->along;
    to->mesh = from->mesh;
    to->segment_count = from->segment_count;
    memcpy(to->segments, from->segments, (size_t)from->segment_count * sizeof *to->segments);
    for (int i = 0; i < from->vertex_count; ++i) {
        const SceneVertex *v = &from->vertices[i];
        add_vertex(to, v->x, v->y, v->z, v->u, v->v);
    }
    for (int i = 0; i < from->matrix_count; ++i)
        add_matrix(to, from->matrices[i]);
    for (int i = 0; i < from->item_count; ++i) {
        to->items = grow(to->items, to->item_count, &to->item_space, sizeof *to->items);
        to->items[to->item_count++] = from->items[i];
    }
    for (int i = 0; i < from->car_item_count; ++i)
        add_car_item(to, from->car_items[i]);
    for (int i = 0; i < from->node_count; ++i)
        add_node(to, from->nodes[i]);
    for (int i = 0; i < from->link_count; ++i)
        add_link(to, from->links[i]);
}

/* Textures */

static uint64_t hash_bytes(const uint8_t *data, size_t size, uint64_t hash)
{
    uint64_t word;
    for (; size >= 8; size -= 8, data += 8) {
        memcpy(&word, data, 8);
        hash = (hash ^ word) * 0x9e3779b97f4a7c15u;
        hash ^= hash >> 29;
    }
    for (; size; --size)
        hash = (hash ^ *data++) * 0x100000001b3u;
    return hash;
}

/* That of a picture, or one that this frame does not use yet. */
static struct TextureSlot *find_slot(SceneCapture *c, uint32_t key)
{
    uint32_t at = key * 2654435761u >> 20;
    struct TextureSlot *unused = NULL, *slot = NULL;
    for (uint32_t i = 0; i < 16; ++i) {
        slot = &c->slots[(at + i) % SLOT_COUNT];
        if (slot->address == key)
            return slot;
        if (!unused && slot->frame != c->frame)
            unused = slot;
    }
    return unused ? unused : slot;
}

/* Whether the texture is still right without a look at the picture. Reading
   all of them in each frame takes long, and few ever change. */
static bool is_recent(const SceneCapture *c, const struct TextureSlot *slot, uint32_t key)
{
    return slot->address == key && slot->texture >= 0 && slot->source && !slot->changes &&
           slot->checked > c->files_frame && c->frame - slot->checked < 8 + (key >> 5 & 7);
}

/* Whether the texture was made of the same. */
static bool is_same(const SceneCapture *c, struct TextureSlot *slot, uint32_t key, uint64_t source)
{
    bool same = slot->address == key, equal = same && slot->source == source && slot->texture >= 0;
    slot->changes = same && (slot->changes || (!equal && slot->checked > c->files_frame));
    slot->source = source;
    slot->checked = c->frame;
    return equal;
}

/* Takes ownership of the pixels. */
static int store_texture(SceneCapture *c, int width, int height, bool transparent, bool repeat_u,
                         bool repeat_v, uint8_t *pixels)
{
    uint64_t hash = hash_bytes(pixels, (size_t)(width * height), (uint64_t)width << 3 | repeat_v << 2 | repeat_u << 1 | transparent);
    for (int i = 0; i < c->texture_count; ++i) {
        const Texture *t = c->textures[i];
        if (t->hash == hash && t->width == width && t->height == height) {
            SDL_free(pixels);
            return i;
        }
    }
    Texture *t = c->texture_count < MAX_TEXTURES ? SDL_malloc(sizeof *t) : NULL;
    if (!t) {
        SDL_free(pixels);
        return -1;
    }
    *t = (Texture){ width, height, transparent, repeat_u, repeat_v, hash, pixels };
    c->textures[c->texture_count] = t;
    return c->texture_count++;
}

static bool readable(uint32_t address, uint64_t size)
{
    return address + size <= MEMORY_SIZE;
}

/* The first level of a mip map: runtime threshold, stride, height, number
   of levels, average color, then two masks and a pointer per level. The
   game wraps u by its mask, but not v. */
static int load_mip(SceneCapture *c, uint32_t address, bool repeat, struct TextureSlot *slot)
{
    const Machine *m = c->machine;
    if (!readable(address, 32))
        return -1;
    uint32_t width = load32(m, address + 4), height = load32(m, address + 8);
    uint32_t pixels = load32(m, address + 28);
    if (!width || !height || width > 1024 || height > 4096 ||
        !readable(pixels, (uint64_t)width * height))
        return -1;
    if (slot && is_same(c, slot, address << 1 | repeat,
                        hash_bytes(m->memory + pixels, (size_t)width * height, (uint64_t)width << 32 | height)))
        return slot->texture;
    uint8_t *copy = SDL_malloc((size_t)width * height);
    if (!copy)
        return -1;
    memcpy(copy, m->memory + pixels, (size_t)width * height);
    return store_texture(c, (int)width, (int)height, false, repeat, false, copy);
}

/* Horizontal runs of one color: row, first and last column, color. The
   runs are sorted by row and the picture's center is at 128, 128. */
static int load_sprite(SceneCapture *c, uint32_t address, bool colored)
{
    const Machine *m = c->machine;
    if (!readable(address, 12))
        return -1;
    int bottom = m->memory[address + 1];
    uint32_t run = load32(m, address + 8);
    uint8_t *pixels = SDL_malloc(SPRITE_SIZE * SPRITE_SIZE);
    if (!pixels)
        return -1;
    memset(pixels, game->key_color, SPRITE_SIZE * SPRITE_SIZE);
    for (int last = 0; readable(run, 4); run += 4) {
        const uint8_t *r = m->memory + run;
        if (r[0] < last || r[0] >= bottom)
            break;
        last = r[0];
        uint8_t color = colored ? m->memory[game_at(GAME_REMAP) + r[3]] : r[3];
        for (int x = r[1]; x <= r[2]; ++x)
            pixels[r[0] * SPRITE_SIZE + x] = color;
    }
    return store_texture(c, SPRITE_SIZE, SPRITE_SIZE, true, false, false, pixels);
}

/* Looks at the picture again once per frame because the game loads others
   to the same place. Recolored sprites are always looked at. */
static int find_texture(SceneCapture *c, uint32_t address, bool sprite, bool colored, bool repeat)
{
    uint32_t key = address << 1 | repeat;
    struct TextureSlot *slot = NULL;
    if (!colored) {
        slot = find_slot(c, key);
        if (slot->address == key && (slot->frame == c->frame || (!sprite && is_recent(c, slot, key)))) {
            slot->frame = c->frame;
            return slot->texture;
        }
    }
    int texture = sprite ? load_sprite(c, address, colored) : load_mip(c, address, repeat, slot);
    if (slot) {
        slot->address = key;
        slot->frame = c->frame;
        slot->texture = texture;
        if (sprite)
            slot->source = 0;
    }
    return texture;
}

int scene_add_picture(SceneCapture *c, uint32_t address, bool sprite, bool repeat)
{
    return find_texture(c, address, sprite, false, repeat);
}

/* Capturing */

/* The view tells segments apart. */
static void start_segment(SceneCapture *c, uint32_t view, uint32_t buffer, int left, int top, int right,
                          int bottom)
{
    const Machine *m = c->machine;
    Scene *s = c->writing;
    if (c->segment_open && view == c->segment_view)
        return;
    /* The engine with objects goes back and forth between the view and the
       mirrors for each car. */
    for (int i = 0; i < s->segment_count && game_has(GAME_DRAW_POLYGON); ++i)
        if (c->segment_views[i] == view) {
            c->segment = i;
            c->segment_view = view;
            return;
        }
    if (s->segment_count == MAX_SEGMENTS)
        return;
    c->segment = s->segment_count;
    c->segment_views[c->segment] = view;
    SceneSegment *segment = &s->segments[s->segment_count++];
    /* Views are as large as the back buffer or smaller. */
    int width = c->width, height = c->height;
    segment->x = SDL_clamp(left, 0, width);
    segment->y = SDL_clamp(top, 0, height);
    segment->width = SDL_clamp(right, segment->x, width) - segment->x;
    segment->height = SDL_clamp(bottom, segment->y, height) - segment->y;
    segment->first = s->item_count;
    segment->count = 0;

    segment->background.width = width;
    segment->background.height = height;
    if (readable(buffer, (uint64_t)(width * height))) {
        uint8_t *pixels = m->memory + buffer;
        memcpy(segment->background.pixels, pixels, (size_t)(width * height));
        for (int y = 0; y < segment->height; ++y)
            memset(pixels + (segment->y + y) * width + segment->x, game->key_color, (size_t)segment->width);
    }
    c->segment_open = true;
    c->segment_view = view;
}

static void open_segment(SceneCapture *c)
{
    const Machine *m = c->machine;
    start_segment(c, game32(m, GAME_VIEW), game32(m, GAME_BACK_BUFFER), (int)game32(m, GAME_VIEW_LEFT),
                  (int)game32(m, GAME_VIEW_TOP), (int)game32(m, GAME_VIEW_RIGHT) + 1,
                  (int)game32(m, GAME_VIEW_BOTTOM) + 1);
}

/* The view's own matrix scales the axes. Its other elements shift the center. */
Transform scene_view_base(const Machine *m)
{
    uint32_t base = load32(m, game32(m, GAME_VIEW) + 0x20);
    return base >= IMAGE_DELTA ? load_transform(m, base, 0) : (Transform){ 0 };
}

/* Remembers what a record holds. */
static void set_record(SceneCapture *c, uint32_t record, uint32_t key, int matrix)
{
    int slot = 0;
    while (slot < c->record_count && c->records[slot].record != record)
        ++slot;
    if (slot == (int)SDL_arraysize(c->records))
        slot = 0;
    else if (slot == c->record_count)
        ++c->record_count;
    c->records[slot].record = record;
    c->records[slot].key = key;
    c->records[slot].matrix = matrix;
}

static int record_matrix(SceneCapture *c, uint32_t record, uint32_t key, int parent)
{
    const Machine *m = c->machine;
    SceneMatrix matrix = {
        .to_camera = load_transform(m, game_at(GAME_MATRIX), game_at(GAME_MATRIX_POSITION)),
        .parent = parent,
        .key = key,
    };
    matrix.base = scene_view_base(m);
    int index = add_matrix(c->writing, matrix);
    set_record(c, record, key, index);
    return index;
}

static int find_record(const SceneCapture *c, uint32_t record)
{
    for (int i = 0; i < c->record_count; ++i)
        if (c->records[i].record == record)
            return c->records[i].matrix;
    return -1;
}

void scene_push(SceneCapture *c, uint32_t address)
{
    const Machine *m = c->machine;
    if (!c->active)
        return;
    uint32_t esp;
    if (address == game_at(GAME_PUSHED)) {
        uint32_t record = game32(m, GAME_MATRIX_RECORD);
        /* A camera starts over from the view, whose matrix has no entry. */
        int parent = c->next_key & 1 ? -1 : find_record(c, load32(m, record + 0x40));
        record_matrix(c, record, c->next_key, parent);
        return;
    }
    uc_reg_read(m->uc, UC_X86_REG_ESP, &esp);
    uint32_t caller = load32(m, esp);
    if (game_has(GAME_DRAW_POLYGON)) {
        /* The matrix is read from the record when something uses it. */
        uint32_t node = caller, camera = address == game_at(GAME_PUSH_CAMERA);
        if (caller == game_at(GAME_OBJECT_RETURN))
            uc_reg_read(m->uc, UC_X86_REG_ESI, &node);
        set_record(c, game32(m, GAME_FREE_MATRIX), node << 1 | camera, -1);
        return;
    }
    c->wheel = caller >= game_at(GAME_WHEELS) && caller < game_at(GAME_WHEELS_END);
    if (address == game_at(GAME_PUSH_CAMERA))
        c->next_key = caller << 1 | 1;
    else /* The display list operation has pushed its own address. */
        c->next_key = (caller == game_at(GAME_OBJECT_RETURN) ? load32(m, esp + 4) : caller) << 1;
}

void scene_driver(SceneCapture *c)
{
    const Machine *m = c->machine;
    if (!c->active)
        return;
    uint32_t esp;
    uc_reg_read(m->uc, UC_X86_REG_ESP, &esp);
    c->writing->driver = true;
    if (game_has(GAME_WHEELS) && c->writing->car < 0)
        car_capture(c, load32(m, esp + 4), load32(m, esp));
}

void scene_view_changed(SceneCapture *c)
{
    c->record_count = 0;
}

static SceneItem *new_item(SceneCapture *c, int matrix)
{
    Scene *s = c->writing;
    s->items = grow(s->items, s->item_count, &s->item_space, sizeof *s->items);
    SceneItem *item = &s->items[s->item_count++];
    ++s->segments[c->segment].count;
    *item = (SceneItem){
        .first = s->vertex_count, .matrix = matrix, .segment = c->segment, .texture = -1, .wheel = c->wheel,
        .spot = c->spot,
    };
    return item;
}

static SceneItem *add_item(SceneCapture *c)
{
    open_segment(c);
    if (!c->writing->segment_count)
        return NULL;
    uint32_t record = game32(c->machine, GAME_MATRIX_RECORD);
    int matrix = find_record(c, record);
    if (matrix < 0)
        matrix = record_matrix(c, record, 1, -1);
    return new_item(c, matrix);
}

static void add_game_vertex(SceneCapture *c, uint32_t address)
{
    const Machine *m = c->machine;
    if (!readable(address, 20))
        return;
    add_vertex(c->writing, (float)(int32_t)load32(m, address + 4), (float)(int32_t)load32(m, address + 8),
               (float)(int32_t)load32(m, address + 12), (int16_t)load16(m, address + 16),
               (int16_t)load16(m, address + 18));
}

static void add_polygon(SceneCapture *c, uint32_t address)
{
    const Machine *m = c->machine;
    uint32_t count = load32(m, address) + 1; /* The first vertex is not counted. */
    if (count > 64 || !readable(address, 4 * count + 4))
        return;
    for (uint32_t i = 0; i < count; ++i)
        add_game_vertex(c, load32(m, address + 4 + 4 * i));
}

/* The texture for the vertices from the given one on. */
static int find_mip(SceneCapture *c, uint32_t address, int first)
{
    const Scene *s = c->writing;
    float width = readable(address, 8) ? (float)load32(c->machine, address + 4) : 0;
    bool repeat = false;
    for (int i = first; i < s->vertex_count; ++i)
        repeat |= s->vertices[i].u < 0 || s->vertices[i].u > width;
    return find_texture(c, address, false, false, repeat);
}

int scene_add_matrix(SceneCapture *c, const SceneMatrix *matrix)
{
    return add_matrix(c->writing, *matrix);
}

int scene_add_node(SceneCapture *c, const SceneNode *node)
{
    return add_node(c->writing, *node);
}

void scene_add_link(SceneCapture *c, int node)
{
    add_link(c->writing, node);
}

/* The car's model has a black polygon instead of the cockpit's inside. */
static bool is_opening(const Scene *s, const SceneItem *item)
{
    static const int rear_x = 8185, rear_z = 3399, front_x = 20178, front_z = 4999;
    if (item->texture >= 0 || item->count != 4)
        return false;
    for (int i = 0; i < 4; ++i) {
        const SceneVertex *v = &s->vertices[item->first + i];
        if (!(v->x == rear_x && v->z == rear_z) &&
            !(v->x == front_x && v->z == front_z))
            return false;
    }
    return true;
}

int scene_add_car_polygon(SceneCapture *c, uint32_t address, int matrix, uint32_t texture, uint8_t color)
{
    Scene *s = c->writing;
    SceneItem item = { .first = s->vertex_count, .matrix = matrix, .texture = -1, .color = color };
    if (!readable(address, 12))
        return -1;
    add_polygon(c, address);
    item.count = s->vertex_count - item.first;
    if (texture)
        item.texture = find_mip(c, texture, item.first);
    item.opening = is_opening(s, &item);
    add_car_item(s, item);
    return s->car_item_count - 1;
}

/* The size of the texels of sprites, which changes with the view. */
static double sprite_scale(const Machine *m)
{
    double scale = (int32_t)game32(m, GAME_VIEW_SCALE) / 65536.0;
    return game_has(GAME_VIEW_SIZE) ? scale * game32(m, GAME_VIEW_SIZE) / 320.0 : scale;
}

/* The track as a mesh */

enum {
    PIECE_ADDRESS = PATCH_ADDRESS + 0x100,
    SPOT_ADDRESS = PIECE_ADDRESS + 0x20,
    SPOTS_ADDRESS = PIECE_ADDRESS + 0x40,
    MAX_SPOTS = 256,
    OPERATION_LIST = 11,
    OPERATION_OBJECTS = 12,
};

/* Scenes that are still shown may need the mesh of another track. */
static void keep_mesh(SceneCapture *c, Mesh *mesh)
{
    SDL_LockMutex(c->lock);
    for (size_t i = 0; i < SDL_arraysize(c->meshes); ++i) {
        bool used = false;
        for (size_t k = 0; k < SDL_arraysize(c->scenes); ++k)
            used |= &c->scenes[k] != c->writing && c->scenes[k].mesh == c->meshes[i];
        if (c->meshes[i] && used)
            continue;
        mesh_free(c->meshes[i]);
        c->meshes[i] = mesh;
        mesh = NULL;
    }
    SDL_UnlockMutex(c->lock);
}

/* Reads the track again if it can be another one. That is only possible if
   the game has read files. */
static void update_mesh(SceneCapture *c)
{
    uint32_t lists[MAX_TRACK_PARTS];
    if (c->mesh_known && c->mesh_detail == game32(c->machine, GAME_TEXTURED_DETAIL))
        return;
    c->mesh_known = true;
    c->mesh_detail = game32(c->machine, GAME_TEXTURED_DETAIL);
    int count = track_parts(c->machine, lists);
    Mesh *mesh = count ? mesh_create(c, lists, count) : NULL;
    if (mesh && c->mesh && mesh->hash == c->mesh->hash) {
        mesh_free(mesh);
        return;
    }
    c->mesh = mesh;
    if (getenv("PAPYRUS_STATS"))
        fprintf(stderr, "stats: track with %d lists, %d vertices, %d spots\n", count, mesh ? mesh->vertex_count : 0,
                mesh ? mesh->spot_count - 1 : 0);
    if (mesh)
        keep_mesh(c, mesh);
}

/* The game is about to draw a part of the track, with its display list in
   EAX. The mesh has it already, so the game only gets a list of the spots
   where it can find cars and other objects. */
static void add_piece(SceneCapture *c)
{
    const Machine *m = c->machine;
    uint32_t address;
    uc_reg_read(m->uc, UC_X86_REG_EAX, &address);
    if (!c->writing->mesh) {
        update_mesh(c);
        c->writing->mesh = c->mesh;
    }
    const Mesh *mesh = c->writing->mesh;
    int piece = mesh ? mesh_find(mesh, address) : -1;
    if (piece < 0 || mesh->nodes[piece].place_count > MAX_SPOTS)
        return; /* The game draws it. */
    const MeshNode *node = &mesh->nodes[piece];
    if (piece) {
        SceneItem *item = add_item(c);
        if (!item)
            return;
        item->piece = piece;
        item->count = 1;
        add_vertex(c->writing, (float)sprite_scale(m), 0, 0, 0, 0);
    }
    store32(c->machine, SPOTS_ADDRESS, OPERATION_LIST);
    store32(c->machine, SPOTS_ADDRESS + 4, (uint32_t)node->place_count);
    for (int i = 0; i < node->place_count; ++i)
        store32(c->machine, SPOTS_ADDRESS + 8 + 4 * (uint32_t)i, mesh->spots[mesh->places[node->places + i]]);
    c->piece = piece;
    address = SPOTS_ADDRESS;
    uc_reg_write(m->uc, UC_X86_REG_EAX, &address);
}

/* An operation for a spot starts. */
static void start_spot(SceneCapture *c)
{
    uint32_t esi;
    uc_reg_read(c->machine->uc, UC_X86_REG_ESI, &esi);
    c->spot = 0;
    if (!c->piece)
        return;
    const Mesh *mesh = c->writing->mesh;
    const MeshNode *node = &mesh->nodes[c->piece];
    for (int i = 0; i < node->place_count; ++i)
        if (mesh->spots[mesh->places[node->places + i]] == esi - 4)
            c->spot = mesh->places[node->places + i];
}

static bool mesh_port(SceneCapture *c, unsigned port)
{
    if (port == PORT_PIECE)
        add_piece(c);
    else if (port == PORT_SPOT)
        start_spot(c);
    else if (port == PORT_PIECE_END)
        c->piece = c->spot = 0;
    else
        return false;
    return true;
}

/* Only the track is drawn through GAME_DRAW_LIST. It is also the only list
   that has operations for objects. */
static void enable_mesh(SceneCapture *c, bool enable)
{
    static const uint8_t original[5] = { 0x53, 0x51, 0x52, 0x56, 0x57 }; /* Pushes registers. */
    Machine *m = c->machine;
    if (!game_has(GAME_DRAW_LIST))
        return;
    uint8_t code[] = {
        0xe6, PORT_PIECE,             /* out PORT_PIECE,al */
        0xe8, 3, 0, 0, 0,             /* call 10 */
        0xe6, PORT_PIECE_END,         /* out PORT_PIECE_END,al */
        0xc3,                         /* ret */
        0x53, 0x51, 0x52, 0x56, 0x57, /* 10: the original */
        0xe9, 0, 0, 0, 0,             /* jmp GAME_DRAW_LIST + 5 */
    };
    uint8_t spot[] = {
        0xe6, PORT_SPOT,              /* out PORT_SPOT,al */
        0xe9, 0, 0, 0, 0,             /* jmp to the original */
    };
    uint32_t address = game_at(GAME_DRAW_LIST), entry = game_at(GAME_OPERATIONS) + 4 * OPERATION_OBJECTS;
    uint32_t distance = address + 5 - (PIECE_ADDRESS + sizeof code);
    memcpy(code + sizeof code - 4, &distance, 4);
    uint8_t jump[5] = { 0xe9 };
    distance = PIECE_ADDRESS - (address + 5);
    memcpy(jump + 1, &distance, 4);
    if (memcmp(m->memory + address, original, 5) && memcmp(m->memory + address, jump, 5))
        return;
    enable = enable && !getenv("PAPYRUS_NO_MESH");
    if (load32(m, entry) == SPOT_ADDRESS) {
        if (!enable)
            store32(m, entry, load32(m, SPOT_ADDRESS + 3) + SPOT_ADDRESS + sizeof spot);
    } else if (enable) {
        distance = load32(m, entry) - (SPOT_ADDRESS + sizeof spot);
        memcpy(spot + 3, &distance, 4);
        memcpy(m->memory + SPOT_ADDRESS, spot, sizeof spot);
        store32(m, entry, SPOT_ADDRESS);
    }
    memcpy(m->memory + PIECE_ADDRESS, code, sizeof code);
    memcpy(m->memory + address, enable ? jump : original, 5);
    uc_ctl_remove_cache(m->uc, PIECE_ADDRESS, SPOTS_ADDRESS);
    uc_ctl_remove_cache(m->uc, address, address + 5);
}

bool scene_port(SceneCapture *c, unsigned port)
{
    if (mesh_port(c, port))
        return true;
    if (port == PORT_TRACK) {
        c->along = track_choose(c->machine);
        return true;
    }
    if (port < PORT_FLAT || port > PORT_COLORED_SPRITE)
        return false;
    const Machine *m = c->machine;
    uint32_t esi;
    uc_reg_read(m->uc, UC_X86_REG_ESI, &esi);
    SceneItem *item = add_item(c);
    if (!item || !readable(esi, 12))
        return true;
    if (port >= PORT_SPRITE) {
        /* Center, height of a texel in the world, picture. */
        item->sprite = true;
        item->texture = find_texture(c, load32(m, esi + 8), true, port == PORT_COLORED_SPRITE, false);
        add_game_vertex(c, load32(m, esi));
        double scale = (int32_t)load32(m, esi + 4) * sprite_scale(m);
        add_vertex(c->writing, (float)scale, 0, 0, 0, 0);
    } else {
        add_polygon(c, esi);
        if (port == PORT_TEXTURED)
            item->texture = find_mip(c, game32(m, GAME_TEXTURE), item->first);
        else
            item->color = (uint8_t)game32(m, GAME_COLOR);
    }
    item->count = c->writing->vertex_count - item->first;
    return true;
}

/* The engine with objects */

/* The matrix of a record and those it depends on. A record has nine 16.16
   numbers, a position, that of the camera and at 40h its parent, which is
   0 for the one that only has the zoom of the view. */
static int object_matrix(SceneCapture *c, uint32_t record, int depth)
{
    const Machine *m = c->machine;
    if (!readable(record, 0x44) || depth > 16)
        return -1;
    int known = find_record(c, record);
    if (known >= 0)
        return known;
    uint32_t key = 1, parent = load32(m, record + 0x40), root = record;
    for (int i = 0; i < c->record_count; ++i)
        if (c->records[i].record == record)
            key = c->records[i].key;
    SceneMatrix matrix = {
        .to_camera = load_transform(m, record, record + 0x24),
        .parent = -1,
    };
    if (parent && readable(parent, 0x44) && load32(m, parent + 0x40))
        matrix.parent = object_matrix(c, parent, depth + 1);
    /* Only a matrix without a parent can be a camera. */
    matrix.key = matrix.parent < 0 ? key | 1 : key & ~1u;
    for (int i = 0; i < 16 && readable(root, 0x44) && load32(m, root + 0x40); ++i)
        root = load32(m, root + 0x40);
    if (readable(root, 0x44))
        matrix.base = load_transform(m, root, 0);
    int index = add_matrix(c->writing, matrix);
    set_record(c, record, key, index);
    return index;
}

/* The size of a picture is a power of two. It has the logarithms at 4 and
   8 and a canvas at 19h. */
static int find_canvas_texture(SceneCapture *c, uint32_t picture, bool repeat)
{
    const Machine *m = c->machine;
    if (!readable(picture, 0x30))
        return -1;
    uint32_t width = 1u << (load32(m, picture + 4) & 15), height = 1u << (load32(m, picture + 8) & 15);
    uint32_t canvas = picture + 0x19, stride = load32(m, canvas + 9), pixels = load32(m, canvas + 0x11);
    /* The kind of canvas: 1 if color 0 is transparent, 2 if the colors do
       not go through a table. */
    uint8_t kind = m->memory[canvas];
    uint32_t remap = kind & 2 ? 0 : game32(m, GAME_REMAP);
    if (width > 1024 || height > 1024 || stride > 4096 || !readable(remap, 256) ||
        !readable(pixels, (uint64_t)stride * height))
        return -1;
    uint32_t address = (picture + remap * 31) << 1 | repeat;
    struct TextureSlot *slot = find_slot(c, address);
    if (slot->address == address && (slot->frame == c->frame || is_recent(c, slot, address))) {
        slot->frame = c->frame;
        return slot->texture;
    }
    /* Nearly all are the same as in the last frame. */
    uint64_t source = hash_bytes(m->memory + remap, remap ? 256 : 0, (uint64_t)width << 32 | height << 2 | (kind & 3));
    if (stride == width)
        source = hash_bytes(m->memory + pixels, (size_t)width * height, source);
    for (uint32_t y = 0; y < height && stride != width; ++y)
        source = hash_bytes(m->memory + pixels + y * stride, width, source);
    if (is_same(c, slot, address, source)) {
        slot->frame = c->frame;
        return slot->texture;
    }
    uint8_t *copy = SDL_malloc((size_t)width * height);
    if (!copy)
        return -1;
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x) {
            uint8_t color = m->memory[pixels + y * stride + x];
            if (kind & 1 && !color)
                copy[y * width + x] = game->key_color;
            else
                copy[y * width + x] = remap ? m->memory[remap + color] : color;
        }
    slot->address = address;
    slot->frame = c->frame;
    slot->texture = store_texture(c, (int)width, (int)height, kind & 1, repeat, repeat, copy);
    return slot->texture;
}

/* Finds the place of a canvas on the screen. */
static bool open_canvas(SceneCapture *c, uint32_t canvas)
{
    const Machine *m = c->machine;
    uint32_t display = game32(m, GAME_DISPLAY);
    if (!readable(display, 0x10) || !readable(canvas, 0x15))
        return false;
    display = load32(m, display + 0xc);
    uint32_t back = readable(display, 0x43f) ? load32(m, display + 0x43b) : UINT32_MAX;
    if (!readable(back, 0x15))
        return false;
    uint32_t buffer = load32(m, back + 0x11), stride = load32(m, back + 9);
    uint32_t pixels = load32(m, canvas + 0x11), offset = pixels - buffer;
    if ((int)stride != c->width || load32(m, canvas + 9) != stride ||
        offset >= stride * (uint32_t)c->height)
        return false;
    int x = (int)(offset % stride), y = (int)(offset / stride);
    /* The mirrors and the view ahead have the same view record. */
    start_segment(c, pixels, buffer, x, y, x + (int)load32(m, canvas + 1), y + (int)load32(m, canvas + 5));
    return c->writing->segment_count > 0;
}

static void add_object_vertex(SceneCapture *c, uint32_t vertex, double u, double v)
{
    const Machine *m = c->machine;
    if (readable(vertex, 16))
        add_vertex(c->writing, (float)(int32_t)load32(m, vertex + 4), (float)(int32_t)load32(m, vertex + 8),
                   (float)(int32_t)load32(m, vertex + 12), (float)u, (float)v);
}

/* A point of the camera's space in that of an object. */
static void add_camera_vertex(SceneCapture *c, const Transform *from_camera, const double p[3], double u,
                              double v)
{
    double out[3];
    for (int i = 0; i < 3; ++i) {
        const double *row = from_camera->rotation + 3 * i;
        out[i] = row[0] * p[0] + row[1] * p[1] + row[2] * p[2] + from_camera->position[i];
    }
    add_vertex(c->writing, (float)out[0], (float)out[1], (float)out[2], (float)u, (float)v);
}

/* A line is as wide as a pixel. */
static void add_line(SceneCapture *c, const Transform *to_camera, uint32_t from, uint32_t to)
{
    const Machine *m = c->machine;
    const SceneSegment *segment = &c->writing->segments[c->segment];
    double ends[2][3];
    if (!readable(from, 16) || !readable(to, 16))
        return;
    for (int k = 0; k < 2; ++k)
        for (int i = 0; i < 3; ++i) {
            const double *row = to_camera->rotation + 3 * i;
            ends[k][i] = to_camera->position[i];
            for (int j = 0; j < 3; ++j)
                ends[k][i] += row[j] * (int32_t)load32(m, (k ? to : from) + 4 + 4 * (uint32_t)j);
        }
    double depth[2] = { SDL_max(ends[0][0], 1), SDL_max(ends[1][0], 1) };
    double across = (ends[1][1] / depth[1] - ends[0][1] / depth[0]) * segment->width;
    double up = (ends[1][2] / depth[1] - ends[0][2] / depth[0]) * segment->height;
    double length = sqrt(across * across + up * up);
    if (!(length > 0))
        return;
    Transform from_camera = transform_inverse(to_camera);
    for (int i = 0; i < 4; ++i) {
        int k = i == 1 || i == 2;
        double side = i < 2 ? 1 : -1;
        double p[3] = { ends[k][0], ends[k][1] - side * up / length * depth[k] / segment->width,
                        ends[k][2] + side * across / length * depth[k] / segment->height };
        add_camera_vertex(c, &from_camera, p, 0, 0);
    }
}

bool scene_port_in(SceneCapture *c, unsigned port, uint32_t *value)
{
    if (port < PORT_POLYGON || port > PORT_FACING)
        return false;
    const Machine *m = c->machine;
    uint32_t canvas, count, flags, vertices, esp;
    uc_reg_read(m->uc, UC_X86_REG_EAX, &canvas);
    uc_reg_read(m->uc, UC_X86_REG_EBX, &count);
    uc_reg_read(m->uc, UC_X86_REG_ECX, &vertices);
    uc_reg_read(m->uc, UC_X86_REG_EDX, &flags);
    uc_reg_read(m->uc, UC_X86_REG_ESP, &esp);
    *value = 0;
    if (!readable(canvas, 4) || !open_canvas(c, load32(m, canvas)))
        return true;
    *value = 1;
    int matrix = object_matrix(c, game32(m, GAME_MATRIX_RECORD), 0);
    if (matrix < 0)
        return true;
    Transform to_camera = c->writing->matrices[matrix].to_camera;
    SceneItem *item = new_item(c, matrix);
    /* On the stack are EAX, the return address and the arguments. */
    if (port == PORT_LINE) {
        item->color = (uint8_t)vertices;
        add_line(c, &to_camera, flags, count);
        item->count = c->writing->vertex_count - item->first;
        return true;
    }
    item->color = m->memory[esp + (port == PORT_POLYGON ? 12 : 8)];
    if (count > 64)
        return true;
    uint32_t places = load32(m, esp + 8), picture = game32(m, GAME_TEXTURE);
    bool textured = flags & 4 && readable(picture, 12) && readable(places, 4 * count);
    if (textured) {
        bool repeat = false;
        for (uint32_t i = 0; i < count && port == PORT_POLYGON; ++i)
            repeat |= load16(m, places + 4 * i) > 1u << (load32(m, picture + 4) & 15) ||
                      load16(m, places + 4 * i + 2) > 1u << (load32(m, picture + 8) & 15);
        item->texture = find_canvas_texture(c, picture, repeat);
    }
    if (port == PORT_POLYGON) {
        for (uint32_t i = 0; i < count && readable(vertices, 4 * count); ++i)
            add_object_vertex(c, load32(m, vertices + 4 * i), textured ? load16(m, places + 4 * i) : 0,
                              textured ? load16(m, places + 4 * i + 2) : 0);
    } else if (item->texture >= 0) {
        /* These are already in the camera's space, with 16.16 coordinates
           of which 1 is the size of the picture. */
        const Texture *t = c->textures[item->texture];
        Transform from_camera = transform_inverse(&to_camera);
        for (uint32_t i = 0; i < count && readable(vertices, 0x30 * count); ++i) {
            uint32_t v = vertices + 0x30 * i;
            double p[3] = { (int32_t)load32(m, v + 0x14), (int32_t)load32(m, v + 4), (int32_t)load32(m, v + 8) };
            add_camera_vertex(c, &from_camera, p, (int32_t)load32(m, v + 0x18) / 65536.0 * t->width,
                              (int32_t)load32(m, v + 0x1c) / 65536.0 * t->height);
        }
    }
    item->count = c->writing->vertex_count - item->first;
    return true;
}

void scene_track(SceneCapture *c, uint32_t address)
{
    if (!c->active)
        return;
    Scene *s = c->writing;
    if (address == game_at(GAME_TRACK_AHEAD)) {
        s->track_ahead = s->item_count;
        s->track_behind = s->track_near = 0;
        s->along = c->along;
    } else if (address == game_at(GAME_TRACK_BEHIND)) {
        s->track_behind = s->item_count;
    } else {
        s->track_near = s->item_count;
    }
}

/* The bytes at the start of a routine, and the code they lead to. */
static void detour_bytes(size_t index, bool replacement, uint8_t start[6], uint8_t code[DETOUR_SIZE])
{
    uint32_t address = game_at(detours[index].place), size = detours[index].size;
    uint32_t target = DETOUR_ADDRESS + DETOUR_SIZE * (uint32_t)index, distance = target - (address + 5);
    uint8_t arguments = detours[index].arguments;
    const uint8_t ask[] = {
        0x50,                      /* push eax */
        0xe4, detours[index].port, /* in al,port */
        0x84, 0xc0,                /* test al,al */
        0x58,                      /* pop eax */
        0x74, 0x03,                /* je + 3 */
        0xc2, arguments, 0,        /* ret arguments */
    };
    memcpy(start, detours[index].original, 6);
    memcpy(code, ask, sizeof ask);
    memcpy(code + sizeof ask, detours[index].original, size);
    uint32_t end = sizeof ask + size;
    uint32_t back = address + size - (target + end + 5);
    code[end] = 0xe9;
    memcpy(code + end + 1, &back, 4);
    if (replacement) {
        start[0] = 0xe9;
        memcpy(start + 1, &distance, 4);
        start[5] = 0x90;
    }
}

static bool patch_detours(SceneCapture *c, bool enable)
{
    Machine *m = c->machine;
    uint8_t start[6], code[DETOUR_SIZE] = { 0 };
    for (size_t i = 0; i < SDL_arraysize(detours); ++i) {
        detour_bytes(i, !enable, start, code);
        if (memcmp(m->memory + game_at(detours[i].place), start, detours[i].size))
            return false;
    }
    for (size_t i = 0; i < SDL_arraysize(detours); ++i) {
        uint32_t address = game_at(detours[i].place), target = DETOUR_ADDRESS + DETOUR_SIZE * (uint32_t)i;
        detour_bytes(i, enable, start, code);
        memcpy(m->memory + address, start, detours[i].size);
        memcpy(m->memory + target, code, sizeof code);
        uc_ctl_remove_cache(m->uc, address, address + 6);
        uc_ctl_remove_cache(m->uc, target, target + DETOUR_SIZE);
    }
    return true;
}

/* Exchange */

static Scene *free_scene(SceneCapture *c)
{
    for (size_t i = 0; i < SDL_arraysize(c->scenes); ++i) {
        Scene *s = &c->scenes[i];
        if (s != c->writing && s != c->published && s != c->current && s != c->previous)
            return s;
    }
    return NULL;
}

static bool has_key(const Scene *s, const Scene *view)
{
    int width = s->screen.width;
    if (width != view->screen.width || s->screen.height != view->screen.height)
        return false;
    for (int i = 0; i < view->segment_count; ++i) {
        const SceneSegment *g = &view->segments[i];
        for (int y = 0; y < g->height; ++y)
            if (memchr(s->screen.pixels + (g->y + y) * width + g->x, game->key_color, (size_t)g->width))
                return true;
    }
    return false;
}

void scene_publish(SceneCapture *c, int width, int height, const uint8_t *screen,
                   const uint8_t dac[768], uint64_t time, bool flip)
{
    Scene *s = c->writing;
    /* The next frame is being drawn and shows any change soon. */
    if (!flip && s->segment_count)
        return;
    c->width = s->screen.width = width;
    c->height = s->screen.height = height;
    memcpy(s->screen.pixels, screen, (size_t)(width * height));
    memcpy(s->dac, dac, 768);
    s->time = time;

    SDL_LockMutex(c->lock);
    /* The 3D view stays until something has covered it. */
    const Scene *last = c->published ? c->published : c->current;
    if (!s->segment_count && last && has_key(s, last)) {
        copy_view(s, last);
        s->time = last->time;
    }
    c->published = s;
    c->writing = NULL;
    c->writing = free_scene(c);
    SDL_UnlockMutex(c->lock);

    s = c->writing;
    clear_view(s);
    c->segment_open = false;
    c->record_count = 0;
    c->piece = c->spot = 0;
    ++c->frame;
    if (c->wanted != c->active)
        scene_enable(c, c->wanted);
}

bool scene_take(SceneCapture *c)
{
    SDL_LockMutex(c->lock);
    bool fresh = c->published != NULL;
    if (fresh) {
        /* Screen updates between two flips keep the pair for blending. */
        if (!c->current || c->published->time != c->current->time)
            c->previous = c->current;
        c->current = c->published;
        c->published = NULL;
    }
    SDL_UnlockMutex(c->lock);
    return fresh;
}

/* From the driver's seat the game shows cars behind only in the mirrors of
   the dashboard. In VR they are in view, and in a wide window the front of a
   car alongside is, so it has to draw them as well. */
static void draw_cars_behind(SceneCapture *c, bool enable)
{
    uint8_t original[6] = { 0x0f, 0x83 }; /* jae */
    /* The later games draw the mirrors after the car, so they can just go on. */
    bool simple = !game_has(GAME_MIRROR_CAR);
    /* The registers and arguments are those of the code that the jump skips. */
    uint8_t code[] = {
        0x73, 0x01,                   /* jae + 1: behind */
        0xc3,                         /* ret */
        0xba, 0x00, 0x00, 0x00, 0x81, /* mov edx,81000000h */
        0x8b, 0x44, 0x24, 0x2c,       /* mov eax,[esp+2ch] */
        0x8b, 0x4c, 0x24, 0x08,       /* mov ecx,[esp+8] */
        0x29, 0xda,                   /* sub edx,ebx */
        0x8b, 0x1d, 0, 0, 0, 0,       /* mov ebx,[GAME_VIEW_HEADING] */
        0x01, 0xc2,                   /* add edx,eax */
        0x8b, 0x44, 0x24, 0x10,       /* mov eax,[esp+10h] */
        0x53,                         /* push ebx */
        0x89, 0xfb,                   /* mov ebx,edi */
        0x8b, 0x00,                   /* mov eax,[eax] */
        0xe8, 0, 0, 0, 0,             /* call GAME_MIRROR_CAR */
        0xc3,                         /* ret */
    };
    Machine *m = c->machine;
    uint32_t address = game_at(GAME_CAR_BEHIND);
    uint32_t heading = game_at(GAME_VIEW_HEADING);
    uint32_t mirror = game_at(GAME_MIRROR_CAR) - (PATCH_ADDRESS + sizeof code - 1);
    uint32_t distance = PATCH_ADDRESS - (address + 5);
    uint8_t call[6] = { 0xe8, 0, 0, 0, 0, 0x90 };
    memcpy(original + 2, &game->behind_skip, 4);
    memcpy(code + 20, &heading, 4);
    memcpy(code + sizeof code - 5, &mirror, 4);
    memcpy(call + 1, &distance, 4);
    if (simple)
        memset(call, 0x90, sizeof call);
    if (memcmp(m->memory + address, original, 6) && memcmp(m->memory + address, call, 6))
        return;
    memcpy(m->memory + PATCH_ADDRESS, code, sizeof code);
    memcpy(m->memory + address, enable ? call : original, 6);
    uc_ctl_remove_cache(m->uc, PATCH_ADDRESS, PATCH_ADDRESS + sizeof code);
    uc_ctl_remove_cache(m->uc, address, address + 6);
}

/* Models have simpler versions for larger distances, made for 320x200
   pixels: a wheel has four corners from 14 metres on. Dividing the distance
   by 16 keeps the better ones for longer. */
static void keep_detail(SceneCapture *c, bool enable)
{
    static const uint8_t lists[2][10] = {
        { 0xc1, 0xf8, 0x02,   /* sar eax,2 */
          0xc1, 0xfe, 0x02,   /* sar esi,2 */
          0x03, 0xc8,         /* add ecx,eax */
          0x03, 0xce },       /* add ecx,esi */
        { 0x8d, 0x0c, 0x88,   /* lea ecx,[eax+ecx*4] */
          0x03, 0xce,         /* add ecx,esi */
          0xc1, 0xe9, 0x06,   /* shr ecx,6 */
          0x66, 0x90 },       /* nop */
    };
    /* The engine with objects multiplies by three and shifts right by CL. */
    static const uint8_t objects[2][5] = {
        { 0xb9, 2, 0, 0, 0 }, /* mov ecx,2 */
        { 0xb9, 6, 0, 0, 0 }, /* mov ecx,6 */
    };
    Machine *m = c->machine;
    bool has_objects = game_has(GAME_DRAW_POLYGON);
    const uint8_t *from = has_objects ? objects[!enable] : lists[!enable];
    const uint8_t *to = has_objects ? objects[enable] : lists[enable];
    size_t size = has_objects ? sizeof objects[0] : sizeof lists[0];
    uint32_t address = game_at(GAME_DETAIL);
    if (memcmp(m->memory + address, from, size))
        return;
    memcpy(m->memory + address, to, size);
    uc_ctl_remove_cache(m->uc, address, address + size);
}

void scene_enable(SceneCapture *c, bool enable)
{
    Machine *m = c->machine;
    uint8_t bytes[3];
    if (game_has(GAME_DRAW_POLYGON)) {
        if (patch_detours(c, enable)) {
            c->active = c->wanted = enable;
            draw_cars_behind(c, enable);
            keep_detail(c, enable);
            track_enable(c->machine, enable);
            opponents_enable(c->machine, enable);
        }
        return;
    }
    for (size_t i = 0; i < SDL_arraysize(patches); ++i) {
        patch_bytes(i, !enable, bytes);
        if (memcmp(m->memory + game_at(patches[i].place), bytes, 3))
            return;
    }
    for (size_t i = 0; i < SDL_arraysize(patches); ++i) {
        uint32_t address = game_at(patches[i].place);
        patch_bytes(i, enable, m->memory + address);
        uc_ctl_remove_cache(m->uc, address, address + 3);
    }
    c->active = c->wanted = enable;
    draw_cars_behind(c, enable);
    keep_detail(c, enable);
    track_enable(c->machine, enable);
    opponents_enable(c->machine, enable);
    enable_mesh(c, enable);
}

void scene_files_read(SceneCapture *c)
{
    c->mesh_known = false;
    c->files_frame = c->frame;
}

void scene_reload(SceneCapture *c)
{
    bool wanted = c->wanted;
    const uint8_t *memory = c->machine->memory;
    if (game_has(GAME_DRAW_POLYGON))
        c->active = memory[game_at(GAME_DRAW_POLYGON)] == 0xe9;
    else
        c->active = !memcmp(memory + game_at(patches[0].place), patches[0].replacement, 3);
    clear_view(c->writing);
    c->segment_open = false;
    c->record_count = 0;
    c->wheel = false;
    scene_files_read(c);
    c->piece = c->spot = 0;
    ++c->frame;
    if (wanted != c->active)
        scene_enable(c, wanted);
    else {
        draw_cars_behind(c, c->active);
        keep_detail(c, c->active);
        track_enable(c->machine, c->active);
        opponents_enable(c->machine, c->active);
        enable_mesh(c, c->active);
    }
}

bool scene_open(SceneCapture *c, Machine *m)
{
    c->machine = m;
    c->lock = SDL_CreateMutex();
    c->slots = SDL_calloc(SLOT_COUNT, sizeof *c->slots);
    for (size_t i = 0; i < SDL_arraysize(c->scenes); ++i)
        c->scenes[i].car = -1;
    c->writing = &c->scenes[0];
    c->frame = 1;
    c->width = VGA_WIDTH;
    c->height = VGA_HEIGHT;
    return c->lock && c->slots;
}

void scene_close(SceneCapture *c)
{
    for (size_t i = 0; i < SDL_arraysize(c->scenes); ++i) {
        SDL_free(c->scenes[i].items);
        SDL_free(c->scenes[i].vertices);
        SDL_free(c->scenes[i].matrices);
        SDL_free(c->scenes[i].car_items);
        SDL_free(c->scenes[i].nodes);
        SDL_free(c->scenes[i].links);
    }
    for (int i = 0; i < c->texture_count; ++i) {
        SDL_free(c->textures[i]->pixels);
        SDL_free(c->textures[i]);
    }
    for (size_t i = 0; i < SDL_arraysize(c->meshes); ++i)
        mesh_free(c->meshes[i]);
    SDL_free(c->slots);
    SDL_DestroyMutex(c->lock);
}
