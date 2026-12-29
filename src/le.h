/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_LE_H
#define PAPYRUS_LE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The DOS/4G executable is an MZ stub with a second MZ image that holds
   the 32-bit LE program. */
typedef struct {
    uint32_t entry;
    uint32_t stack;
    uint32_t end; /* First free address after the last object. */
    uint32_t code_start, code_end;
    uint32_t *fixups; /* Addresses of all 32-bit fixups, owned by the caller. */
    size_t fixup_count;
} LeImage;

/* Copies all objects to memory at their linked address plus delta and
   applies the fixups. Selector fixups get data_selector. */
bool le_load(const uint8_t *file, size_t size, uint8_t *memory, size_t memory_size,
             uint32_t delta, uint16_t data_selector, LeImage *image);

#endif
