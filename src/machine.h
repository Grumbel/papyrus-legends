/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_MACHINE_H
#define PAPYRUS_MACHINE_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "cpu.h"

#include "state.h"

/* The guest sees 32 MiB of flat memory. The program is loaded at its
   linked address plus IMAGE_DELTA, so an address in the notes or a
   disassembly becomes a runtime address by adding 0x400000. */
enum {
    MEMORY_SIZE = 0x2000000,
    IMAGE_DELTA = 0x400000,
    SELECTOR_CODE = 0x08,
    SELECTOR_DATA = 0x10,
    SELECTOR_PSP = 0x18,
    SELECTOR_ENVIRONMENT = 0x20,
    SELECTOR_BIOS = 0x40, /* The sound drivers read the BIOS data area through it. */
    SELECTOR_REAL = 0x48, /* ES of a real-mode interrupt. */
    SELECTOR_FIRST_FREE = 0x50,
    GDT_ADDRESS = 0xf0000,
    GDT_ENTRIES = 1024,
    STUB_ADDRESS = 0xf8000, /* One default handler per vector. */
    STUB_INTERRUPT = 0xfe,
    PATCH_ADDRESS = 0xf8800, /* Code that the game is patched to call. */
    PSP_ADDRESS = 0x2000,
    REAL_TRANSFER_AREA = 0x80, /* For real mode, in the PSP. */
    ENVIRONMENT_ADDRESS = 0x3000,
    DOS_HEAP_START = 0x10000,
    DOS_HEAP_END = 0x9f000,
    CARRY = 1,
    INTERRUPT_FLAG = 0x200,
};

typedef struct {
    uint32_t eax, ebx, ecx, edx, esi, edi, ebp, flags;
    uint16_t ds, es;
} Registers;

typedef struct {
    uint16_t selector;
    uint32_t offset;
} Vector;

typedef struct {
    uint32_t address, size;
} Block;

enum { MAX_BLOCKS = 256 };

typedef struct {
    uc_engine *uc;
    uint8_t *memory;
    bool trace;
    bool exited;
    int exit_code;

    Vector vectors[256];
    uint32_t real_vectors[256];
    int next_selector;

    /* Conventional memory in DOS_HEAP and extended memory after the image. */
    Block blocks[MAX_BLOCKS];
    int block_count;
    uint32_t extended_start;
} Machine;

static inline uint32_t load32(const Machine *m, uint32_t address)
{
    uint32_t value = 0;
    if (address <= MEMORY_SIZE - 4)
        memcpy(&value, m->memory + address, 4);
    return value;
}

static inline uint16_t load16(const Machine *m, uint32_t address)
{
    uint16_t value = 0;
    if (address <= MEMORY_SIZE - 2)
        memcpy(&value, m->memory + address, 2);
    return value;
}

static inline void store32(Machine *m, uint32_t address, uint32_t value)
{
    if (address <= MEMORY_SIZE - 4)
        memcpy(m->memory + address, &value, 4);
}

static inline void store16(Machine *m, uint32_t address, uint16_t value)
{
    if (address <= MEMORY_SIZE - 2)
        memcpy(m->memory + address, &value, 2);
}

/* Creates the CPU, descriptor tables, BIOS data area, PSP and stubs. */
/* The program is the name of the executable without a directory. */
bool machine_init(Machine *m, const char *program, const char *arguments);
void machine_close(Machine *m);
/* Only while the CPU is stopped. */
void machine_state(Machine *m, State *state);

void machine_get_registers(Machine *m, Registers *r);
void machine_set_registers(Machine *m, const Registers *r);

uint32_t selector_base(const Machine *m, uint16_t selector);
uint16_t selector_allocate(Machine *m, uint32_t base, uint32_t limit);
void selector_set(Machine *m, uint16_t selector, uint32_t base, uint32_t limit, bool code);

/* Allocates page-aligned guest memory. Returns 0 if there is no room. */
uint32_t memory_allocate(Machine *m, uint32_t start, uint32_t end, uint32_t size);
bool memory_release(Machine *m, uint32_t address);
bool memory_resize(Machine *m, uint32_t address, uint32_t size, uint32_t end);
uint32_t memory_largest(const Machine *m, uint32_t start, uint32_t end);

/* INT 31h. */
typedef bool (*RealModeInterrupt)(void *user, int vector, Registers *r);
void dpmi_interrupt(Machine *m, Registers *r, RealModeInterrupt real_mode, void *user);

#endif
