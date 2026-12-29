/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "track.h"

#include <math.h>
#include <string.h>

#include "game.h"

enum {
    CODE_ADDRESS = PATCH_ADDRESS + 0x800,
    LIST_ADDRESS = CODE_ADDRESS + 0x40,
    /* What the game notes about each part that it draws. Its own space is
       enough for 60. */
    RECORDS_ADDRESS = CODE_ADDRESS + 0x400,
    BEST_PARTS = 4,
    /* Sections on each side. The first ones have their best version with
       four parts, then come those with two parts and one. The game has space
       for 59 parts on a side, of which the current section needs four. */
    BEST_SECTIONS = 8,
    GOOD_SECTIONS = 12,
    ALL_SECTIONS = 24,
    GAME_SECTIONS = 8,
    SECTION_SIZE = 0x38, /* In the display list games. */
    MAX_SECTIONS = MAX_TRACK_PARTS / 7,
    SIDE_PARTS = BEST_PARTS * BEST_SECTIONS + 2 * (GOOD_SECTIONS - BEST_SECTIONS) + ALL_SECTIONS - GOOD_SECTIONS,
    CODE_SIZE = 38,
};

_Static_assert(SIDE_PARTS + BEST_PARTS < 60, "too many parts for the game");
_Static_assert(LIST_ADDRESS + 4 * (2 * SIDE_PARTS + 2) <= RECORDS_ADDRESS, "the list is too long");

static bool has_objects(void)
{
    return game_has(GAME_DRAW_POLYGON);
}

/* Code */

/* Versions of the sections from eight behind to eight ahead of the car, for
   cameras beside the track. */
static const uint8_t versions[2][17] = {
    { 0, 0, 0, 1, 1, 2, 2, 2, 2, 2, 2, 2, 1, 1, 0, 0, 0 },
    { 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1 },
};

static void write_code(Machine *m, uint32_t address, const void *code, uint32_t size)
{
    memcpy(m->memory + address, code, size);
    uc_ctl_remove_cache(m->uc, address, address + size);
}

static void put_distance(uint8_t *code, uint32_t at, GameAddress target)
{
    uint32_t distance = game_at(target) - (CODE_ADDRESS + at + 4);
    memcpy(code + at, &distance, 4);
}

void track_enable(Machine *m, bool enable)
{
    static const uint8_t compare[5] = { 0x3d, 0, 0, 0, 0x20 }; /* cmp eax,20000000h */
    uint8_t code[CODE_SIZE] = {
        0xe6, PORT_TRACK,       /* out PORT_TRACK,al */
        0xbe, 0, 0, 0, 0,       /* mov esi,LIST_ADDRESS */
        0xad,                   /* 7: lodsd */
        0x85, 0xc0,             /* test eax,eax */
        0x74, 0x07,             /* je 19 */
        0xe8, 0, 0, 0, 0,       /* call GAME_TRACK_ADD_AHEAD */
        0xeb, 0xf4,             /* jmp 7 */
        0xad,                   /* 19: lodsd */
        0x85, 0xc0,             /* test eax,eax */
        0x74, 0x07,             /* je 31 */
        0xe8, 0, 0, 0, 0,       /* call GAME_TRACK_ADD_BEHIND */
        0xeb, 0xf4,             /* jmp 19 */
        0x89, 0xda,             /* 31: mov edx,ebx */
        0xe9, 0, 0, 0, 0,       /* jmp GAME_TRACK_CURRENT */
    };
    if (!game_has(GAME_TRACK_CHOOSE))
        return;
    uint32_t choose = game_at(GAME_TRACK_CHOOSE), records = game_at(GAME_TRACK_RECORDS);
    uint32_t list = LIST_ADDRESS, distance = CODE_ADDRESS - (choose + 5);
    uint8_t jump[5] = { 0xe9 };
    memcpy(jump + 1, &distance, 4);
    memcpy(code + 3, &list, 4);
    put_distance(code, 13, GAME_TRACK_ADD_AHEAD);
    put_distance(code, 25, GAME_TRACK_ADD_BEHIND);
    put_distance(code, 34, GAME_TRACK_CURRENT);
    if (memcmp(m->memory + choose, compare, 5) && memcmp(m->memory + choose, jump, 5))
        return;
    write_code(m, CODE_ADDRESS, code, sizeof code);
    write_code(m, choose, enable ? jump : compare, 5);

    /* The operand of an instruction. */
    uint32_t address = enable ? RECORDS_ADDRESS : game->track_records + IMAGE_DELTA;
    write_code(m, records, &address, 4);

    for (int i = 0; i < 17 && game_has(GAME_TRACK_VERSIONS); ++i)
        m->memory[game_at(GAME_TRACK_VERSIONS) + 4 * i] = versions[enable][i];
}

/* Choice of the sections */

typedef struct {
    Machine *machine;
    uint32_t first; /* The first section, or the address of its pointer. */
    int count;
} Track;

static uint32_t read32(Machine *m, uint32_t address)
{
    return address <= MEMORY_SIZE - 4 ? load32(m, address) : 0;
}

static bool open_track(Track *t, Machine *m)
{
    *t = (Track){ .machine = m };
    uint32_t data = game32(m, GAME_TRACK);
    if (has_objects()) {
        /* A list of pointers. The first is to something else. */
        t->count = (int)read32(m, data + 5) - 1;
        t->first = data + 9 + 4;
    } else {
        /* Sections in a row, with copies of the last ones before the first
           one and the other way round. They have their start on the track. */
        t->first = read32(m, read32(m, data) + 12);
        for (uint32_t at = t->first, last = 0; t->count < MAX_SECTIONS; at += SECTION_SIZE, ++t->count) {
            uint32_t start = read32(m, at + 0x28);
            if (t->count && start <= last)
                break;
            last = start;
        }
    }
    return t->count > 0 && t->count < MAX_SECTIONS;
}

/* Parts 0 to 3 are the best version, 4 and 5 the next one and 6 the last. */
static uint32_t get_part(const Track *t, int section, int part)
{
    section = (section % t->count + t->count) % t->count;
    if (has_objects())
        return read32(t->machine, read32(t->machine, t->first + 4 * (uint32_t)section) + 9 + 4 * (uint32_t)part);
    return read32(t->machine, t->first + SECTION_SIZE * (uint32_t)section + 8 + 4 * (uint32_t)part);
}

/* A point on the line at the start of a section, read like the game does it to
   see which side the camera is on. */
static bool get_place(const Track *t, int section, double out[2])
{
    Machine *m = t->machine;
    if (has_objects())
        return false;
    uint32_t node = read32(m, read32(m, get_part(t, section, 6) + 8) + 0x20);
    uint32_t vertex = read32(m, node) == 1 ? read32(m, node + 12) : read32(m, read32(m, node + 12) + 16);
    out[0] = (int32_t)read32(m, vertex + 4);
    out[1] = (int32_t)read32(m, vertex + 8);
    return vertex != 0;
}

/* The order is by the way along the track. That fails if the track comes back
   to the car, so the extra sections end where it stops leading away. */
static int count_sections(const Track *t, int current, int step)
{
    double here[2], place[2], far = 0;
    int half = (t->count - 1) / 2, count = half < GAME_SECTIONS ? half : GAME_SECTIONS;
    if (!get_place(t, current, here))
        return count;
    for (int i = 1; i <= half && i <= ALL_SECTIONS && get_place(t, current + step * i, place); ++i) {
        double distance = hypot(place[0] - here[0], place[1] - here[1]);
        if (i > count) {
            if (distance < far)
                break;
            count = i;
        }
        far = fmax(far, distance);
    }
    return count;
}

/* From far to near. */
static uint32_t list_side(const Track *t, int current, int step, uint32_t at)
{
    for (int i = count_sections(t, current, step); i > 0; --i) {
        int first = i <= BEST_SECTIONS ? 0 : i <= GOOD_SECTIONS ? 4 : 6;
        int parts = i <= BEST_SECTIONS ? BEST_PARTS : i <= GOOD_SECTIONS ? 2 : 1;
        for (int k = 0; k < parts; ++k, at += 4)
            store32(t->machine, at, get_part(t, current + step * i, first + (step > 0 ? parts - 1 - k : k)));
    }
    store32(t->machine, at, 0);
    return at + 4;
}

bool track_choose(Machine *m)
{
    Track track;
    uint32_t angle, current;
    uc_reg_read(m->uc, UC_X86_REG_EAX, &angle); /* Between the view and the track, up to 80000000h. */
    uc_reg_read(m->uc, has_objects() ? UC_X86_REG_EDI : UC_X86_REG_EBX, &current);
    uint32_t at = LIST_ADDRESS;
    if (open_track(&track, m)) {
        if (!has_objects())
            current = (current - track.first) / SECTION_SIZE;
        at = list_side(&track, (int)current, 1, at);
        list_side(&track, (int)current, -1, at);
    } else {
        store32(m, at, 0);
        store32(m, at + 4, 0);
    }
    return angle < 0x40000000;
}

int track_parts(Machine *m, uint32_t *out)
{
    Track track;
    int count = 0;
    if (has_objects() || !open_track(&track, m))
        return 0;
    for (int i = 0; i < track.count; ++i)
        for (int k = 0; k < 7; ++k) {
            uint32_t part = get_part(&track, i, k);
            if (part)
                out[count++] = part;
        }
    return count;
}
