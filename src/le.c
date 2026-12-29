/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "le.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const uint8_t *data;
    size_t size;
    bool failed;
} Reader;

static uint32_t get(Reader *in, size_t offset, int bytes)
{
    if (offset > in->size || in->size - offset < (size_t)bytes) {
        in->failed = true;
        return 0;
    }
    uint32_t value = 0;
    for (int i = 0; i < bytes; ++i)
        value |= (uint32_t)in->data[offset + i] << (8 * i);
    return value;
}

static void put(uint8_t *out, uint32_t value, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        out[i] = (uint8_t)(value >> (8 * i));
}

/* Find the MZ image whose new-header pointer leads to an LE signature. */
static bool find_header(Reader *in, size_t *mz, size_t *le)
{
    for (size_t offset = 0; offset + 0x40 <= in->size; ++offset) {
        if (in->data[offset] != 'M' || in->data[offset + 1] != 'Z')
            continue;
        size_t header = offset + get(in, offset + 0x3c, 4);
        if (header + 0xb0 <= in->size && !memcmp(in->data + header, "LE\0\0", 4)) {
            *mz = offset;
            *le = header;
            return true;
        }
    }
    return false;
}

static bool add_fixup(LeImage *image, uint32_t address)
{
    size_t count = image->fixup_count;
    if (!(count & (count - 1)) || !count) {
        uint32_t *grown = realloc(image->fixups, (count ? 2 * count : 1) * sizeof *grown);
        if (!grown)
            return false;
        image->fixups = grown;
    }
    image->fixups[image->fixup_count++] = address;
    return true;
}

enum { MAX_OBJECTS = 8 };

typedef struct {
    uint32_t size, base, first_page, pages;
} Object;

bool le_load(const uint8_t *file, size_t size, uint8_t *memory, size_t memory_size,
             uint32_t delta, uint16_t data_selector, LeImage *image)
{
    Reader in = { .data = file, .size = size };
    *image = (LeImage){0};
    size_t mz, le;
    if (!find_header(&in, &mz, &le)) {
        fprintf(stderr, "papyrus-legends: no DOS/4G LE program in the executable\n");
        return false;
    }

    uint32_t page_count = get(&in, le + 0x14, 4);
    uint32_t page_size = get(&in, le + 0x28, 4);
    uint32_t last_page = get(&in, le + 0x2c, 4);
    size_t object_table = le + get(&in, le + 0x40, 4);
    uint32_t object_count = get(&in, le + 0x44, 4);
    size_t page_table = le + get(&in, le + 0x48, 4);
    size_t fixup_pages = le + get(&in, le + 0x68, 4);
    size_t fixup_records = le + get(&in, le + 0x6c, 4);
    size_t data_pages = mz + get(&in, le + 0x80, 4);
    if (in.failed || !object_count || object_count > MAX_OBJECTS || page_size != 4096)
        goto invalid;

    Object objects[MAX_OBJECTS];
    for (uint32_t i = 0; i < object_count; ++i) {
        size_t entry = object_table + 24 * i;
        Object *object = &objects[i];
        object->size = get(&in, entry, 4);
        object->base = get(&in, entry + 4, 4) + delta;
        object->first_page = get(&in, entry + 12, 4);
        object->pages = get(&in, entry + 16, 4);
        uint64_t end = (uint64_t)object->base + (object->pages * (uint64_t)page_size > object->size
                                                     ? object->pages * (uint64_t)page_size
                                                     : object->size);
        if (in.failed || end > memory_size || !object->first_page ||
            object->first_page - 1 + (uint64_t)object->pages > page_count)
            goto invalid;
        if (end > image->end)
            image->end = (uint32_t)end;

        for (uint32_t page = 0; page < object->pages; ++page) {
            size_t map = page_table + 4 * (size_t)(object->first_page - 1 + page);
            uint32_t number = get(&in, map, 1) << 16 | get(&in, map + 1, 1) << 8 | get(&in, map + 2, 1);
            uint32_t length = number == page_count ? last_page : page_size;
            size_t source = data_pages + (size_t)(number - 1) * page_size;
            if (in.failed || !number || length > page_size || source > size || size - source < length)
                goto invalid;
            memcpy(memory + object->base + page * page_size, file + source, length);
        }
    }

    for (uint32_t i = 0; i < object_count; ++i) {
        for (uint32_t page = 0; page < objects[i].pages; ++page) {
            uint32_t address = objects[i].base + page * page_size;
            size_t index = fixup_pages + 4 * (size_t)(objects[i].first_page - 1 + page);
            size_t at = fixup_records + get(&in, index, 4);
            size_t end = fixup_records + get(&in, index + 4, 4);
            while (at < end && !in.failed) {
                uint32_t source_type = get(&in, at, 1), flags = get(&in, at + 1, 1);
                at += 2;
                bool list = source_type & 0x20;
                uint32_t count = 1, first = 0;
                if (list) {
                    count = get(&in, at, 1);
                    at += 1;
                } else {
                    first = get(&in, at, 2);
                    at += 2;
                }
                int width = flags & 0x40 ? 2 : 1;
                uint32_t target = get(&in, at, width);
                at += width;
                if ((flags & 3) || !target || target > object_count)
                    goto invalid;
                source_type &= 15;
                uint32_t value = data_selector;
                if (source_type != 2) {
                    width = flags & 0x10 ? 4 : 2;
                    value = objects[target - 1].base + get(&in, at, width);
                    at += width;
                }
                if (source_type != 2 && source_type != 7)
                    goto invalid;
                for (uint32_t k = 0; k < count; ++k) {
                    int32_t where = (int16_t)(list ? get(&in, at + 2 * k, 2) : first);
                    int bytes = source_type == 2 ? 2 : 4;
                    /* Fixups that cross a page are listed in both pages. */
                    if ((int64_t)address + where < 0 || (int64_t)address + where + bytes > (int64_t)memory_size)
                        goto invalid;
                    put(memory + address + where, value, bytes);
                    if (bytes == 4 && !add_fixup(image, (uint32_t)((int64_t)address + where)))
                        goto invalid;
                }
                if (list)
                    at += 2 * count;
            }
        }
    }

    uint32_t entry_object = get(&in, le + 0x18, 4), stack_object = get(&in, le + 0x20, 4);
    if (!entry_object || entry_object > object_count || !stack_object || stack_object > object_count)
        goto invalid;
    image->entry = objects[entry_object - 1].base + get(&in, le + 0x1c, 4);
    image->stack = objects[stack_object - 1].base + get(&in, le + 0x24, 4);
    image->code_start = objects[entry_object - 1].base;
    image->code_end = image->code_start + objects[entry_object - 1].size;
    if (!in.failed)
        return true;

invalid:
    fprintf(stderr, "papyrus-legends: the LE program is damaged or uses unsupported features\n");
    return false;
}
