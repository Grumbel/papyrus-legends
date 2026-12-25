/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "scene.h"

#include <math.h>
#include <stdlib.h>

#include "car.h"
#include "game.h"

enum { PORT_FLAT = 0xe0, PORT_TEXTURED, PORT_SPRITE, PORT_COLORED_SPRITE, SLOT_COUNT = 4096 };

/* Remembers which copy belongs to a picture in guest memory. */
struct TextureSlot {
    uint32_t address, frame;
    int texture;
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
}

static void copy_view(Scene *to, const Scene *from)
{
    clear_view(to);
    to->driver = from->driver;
    to->car = from->car;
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

/* Takes ownership of the pixels. */
static int store_texture(SceneCapture *c, int width, int height, bool transparent, uint8_t *pixels)
{
    uint64_t hash = hash_bytes(pixels, (size_t)(width * height), (uint64_t)width << 1 | transparent);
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
    *t = (Texture){ width, height, transparent, hash, pixels };
    c->textures[c->texture_count] = t;
    return c->texture_count++;
}

static bool readable(uint32_t address, uint64_t size)
{
    return address + size <= MEMORY_SIZE;
}

/* The first level of a mip map: runtime threshold, stride, height, number
   of levels, average color, then two masks and a pointer per level. */
static int load_mip(SceneCapture *c, uint32_t address)
{
    const Machine *m = c->machine;
    if (!readable(address, 32))
        return -1;
    uint32_t width = load32(m, address + 4), height = load32(m, address + 8);
    uint32_t pixels = load32(m, address + 28);
    if (!width || !height || width > 1024 || height > 4096 ||
        !readable(pixels, (uint64_t)width * height))
        return -1;
    uint8_t *copy = SDL_malloc((size_t)width * height);
    if (!copy)
        return -1;
    memcpy(copy, m->memory + pixels, (size_t)width * height);
    return store_texture(c, (int)width, (int)height, false, copy);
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
    memset(pixels, KEY_COLOR, SPRITE_SIZE * SPRITE_SIZE);
    for (int last = 0; readable(run, 4); run += 4) {
        const uint8_t *r = m->memory + run;
        if (r[0] < last || r[0] >= bottom)
            break;
        last = r[0];
        uint8_t color = colored ? m->memory[game_at(GAME_REMAP) + r[3]] : r[3];
        for (int x = r[1]; x <= r[2]; ++x)
            pixels[r[0] * SPRITE_SIZE + x] = color;
    }
    return store_texture(c, SPRITE_SIZE, SPRITE_SIZE, true, pixels);
}

/* Looks at the picture again once per frame because the game loads others
   to the same place. Recolored sprites are always looked at. */
static int find_texture(SceneCapture *c, uint32_t address, bool sprite, bool colored)
{
    struct TextureSlot *slot = NULL;
    if (!colored) {
        uint32_t at = address * 2654435761u >> 20;
        for (int i = 0; i < 16; ++i) {
            slot = &c->slots[(at + (uint32_t)i) % SLOT_COUNT];
            if (slot->address == address && slot->frame == c->frame)
                return slot->texture;
            if (slot->frame != c->frame)
                break;
        }
    }
    int texture = sprite ? load_sprite(c, address, colored) : load_mip(c, address);
    if (slot)
        *slot = (struct TextureSlot){ address, c->frame, texture };
    return texture;
}

/* Capturing */

static void open_segment(SceneCapture *c)
{
    const Machine *m = c->machine;
    Scene *s = c->writing;
    uint32_t view = game32(m, GAME_VIEW);
    if (c->segment_open && view == c->segment_view)
        return;
    if (s->segment_count == MAX_SEGMENTS)
        return;
    SceneSegment *segment = &s->segments[s->segment_count++];
    /* Views are as large as the back buffer or smaller. */
    int right = (int)game32(m, GAME_VIEW_RIGHT) + 1, bottom = (int)game32(m, GAME_VIEW_BOTTOM) + 1;
    int width = c->width, height = c->height;
    segment->x = SDL_clamp((int)game32(m, GAME_VIEW_LEFT), 0, width);
    segment->y = SDL_clamp((int)game32(m, GAME_VIEW_TOP), 0, height);
    segment->width = SDL_clamp(right, segment->x, width) - segment->x;
    segment->height = SDL_clamp(bottom, segment->y, height) - segment->y;
    segment->first = s->item_count;
    segment->count = 0;

    uint32_t buffer = game32(m, GAME_BACK_BUFFER);
    segment->background.width = width;
    segment->background.height = height;
    if (readable(buffer, (uint64_t)(width * height))) {
        uint8_t *pixels = m->memory + buffer;
        memcpy(segment->background.pixels, pixels, (size_t)(width * height));
        for (int y = 0; y < segment->height; ++y)
            memset(pixels + (segment->y + y) * width + segment->x, KEY_COLOR, (size_t)segment->width);
    }
    c->segment_open = true;
    c->segment_view = view;
}

/* The view's own matrix scales the axes. Its other elements shift the center. */
Transform scene_view_base(const Machine *m)
{
    uint32_t base = load32(m, game32(m, GAME_VIEW) + 0x20);
    return base >= IMAGE_DELTA ? load_transform(m, base, 0) : (Transform){ 0 };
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
    int slot = 0;
    while (slot < c->record_count && c->records[slot].record != record)
        ++slot;
    if (slot == (int)SDL_arraysize(c->records))
        slot = 0;
    else if (slot == c->record_count)
        ++c->record_count;
    c->records[slot].record = record;
    c->records[slot].matrix = index;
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
    if (c->want_car && c->writing->car < 0)
        car_capture(c, load32(m, esp + 4), load32(m, esp));
}

void scene_view_changed(SceneCapture *c)
{
    c->record_count = 0;
}

static SceneItem *add_item(SceneCapture *c)
{
    Scene *s = c->writing;
    open_segment(c);
    if (!s->segment_count)
        return NULL;
    uint32_t record = game32(c->machine, GAME_MATRIX_RECORD);
    int matrix = find_record(c, record);
    if (matrix < 0)
        matrix = record_matrix(c, record, 1, -1);
    s->items = grow(s->items, s->item_count, &s->item_space, sizeof *s->items);
    SceneItem *item = &s->items[s->item_count++];
    ++s->segments[s->segment_count - 1].count;
    *item = (SceneItem){ .first = s->vertex_count, .matrix = matrix, .texture = -1, .wheel = c->wheel };
    return item;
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
        item.texture = find_texture(c, texture, false, false);
    item.opening = is_opening(s, &item);
    add_car_item(s, item);
    return s->car_item_count - 1;
}

bool scene_port(SceneCapture *c, unsigned port)
{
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
        item->texture = find_texture(c, load32(m, esi + 8), true, port == PORT_COLORED_SPRITE);
        add_game_vertex(c, load32(m, esi));
        double scale = (int32_t)load32(m, esi + 4) * ((int32_t)game32(m, GAME_VIEW_SCALE) / 65536.0);
        if (game_has(GAME_VIEW_SIZE))
            scale *= game32(m, GAME_VIEW_SIZE) / 320.0;
        add_vertex(c->writing, (float)scale, 0, 0, 0, 0);
    } else {
        add_polygon(c, esi);
        if (port == PORT_TEXTURED)
            item->texture = find_texture(c, game32(m, GAME_TEXTURE), false, false);
        else
            item->color = (uint8_t)game32(m, GAME_COLOR);
    }
    item->count = c->writing->vertex_count - item->first;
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
            if (memchr(s->screen.pixels + (g->y + y) * width + g->x, KEY_COLOR, (size_t)g->width))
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
   the dashboard. For VR it has to draw them as well. */
static void draw_cars_behind(SceneCapture *c, bool enable)
{
    static const uint8_t jumps[2][6] = {
        { 0x0f, 0x83, 0x1b, 0x02, 0x00, 0x00 }, /* jae */
        { 0x0f, 0x83, 0xd2, 0x01, 0x00, 0x00 },
    };
    /* The second game draws the mirrors after the car, so it can just go on. */
    bool simple = !game_has(GAME_MIRROR_CAR);
    const uint8_t *original = jumps[simple];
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

void scene_enable(SceneCapture *c, bool enable)
{
    Machine *m = c->machine;
    uint8_t bytes[3];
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
    draw_cars_behind(c, enable && c->want_car);
}

void scene_reload(SceneCapture *c)
{
    bool wanted = c->wanted;
    uint32_t address = game_at(patches[0].place);
    c->active = !memcmp(c->machine->memory + address, patches[0].replacement, 3);
    clear_view(c->writing);
    c->segment_open = false;
    c->record_count = 0;
    c->wheel = false;
    ++c->frame;
    if (wanted != c->active)
        scene_enable(c, wanted);
    else
        draw_cars_behind(c, c->active && c->want_car);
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
    SDL_free(c->slots);
    SDL_DestroyMutex(c->lock);
}
