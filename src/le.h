/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#ifndef INDY_LE_H
#define INDY_LE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The DOS/4G executable is an MZ stub with a second MZ image that holds
   the 32-bit LE program. */
typedef struct {
    uint32_t entry;
    uint32_t stack;
    uint32_t end; /* First free address after the last object. */
} LeImage;

/* Copies all objects to memory at their linked address plus delta and
   applies the fixups. Selector fixups get data_selector. */
bool le_load(const uint8_t *file, size_t size, uint8_t *memory, size_t memory_size,
             uint32_t delta, uint16_t data_selector, LeImage *image);

#endif
