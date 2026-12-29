/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_INTERPRETER_H
#define PAPYRUS_INTERPRETER_H

/* The inside of the interpreter, which jit.c shares. */

#include "cpu.h"

#include <stdbool.h>

enum { EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI };
enum { ES, CS, SS, DS, FS, GS };
enum { FLAG_C = 1, FLAG_P = 4, FLAG_A = 0x10, FLAG_Z = 0x40, FLAG_S = 0x80, FLAG_D = 0x400, FLAG_O = 0x800 };
enum { MAX_CODE_HOOKS = 64, FILTER_SIZE = 4096 };

typedef struct {
    double value;
    /* Programs copy 64-bit integers through the FPU, which needs all bits. */
    int64_t integer;
    bool exact;
} Real;

struct uc_struct {
    uint32_t r[8];
    uint32_t base[6];
    /* Flags are kept as the last result, sign-extended, and carries. Bit 31
       of the carries is CF and bit 30 is CF ^ OF. Bit 3 is AF. Bit 0 inverts
       SF and bits 8 to 15 change the byte whose parity is PF. */
    uint32_t result, carries;
    uint32_t other_flags; /* The rest, in place. */
    int blocks;           /* Until the next call of the block hook. */
    uint8_t *memory;
    uint32_t size;
    uint32_t eip;
    uint16_t selector[6];
    bool small; /* A 16-bit code segment. */
    bool stop;
    uc_err error;
    uint32_t gdt;

    Real st[8];
    unsigned top;
    uint8_t empty; /* A bit for each physical register. */
    uint16_t control, status;

    void (*on_interrupt)(uc_engine *, uint32_t, void *);
    uint32_t (*on_in)(uc_engine *, uint32_t, int, void *);
    void (*on_out)(uc_engine *, uint32_t, int, uint32_t, void *);
    uc_cb_hookcode_t on_block;
    bool (*on_invalid)(uc_engine *, uc_mem_type, uint64_t, int, int64_t, void *);
    void *interrupt_user, *in_user, *out_user, *block_user, *invalid_user;
    struct {
        uint32_t address;
        uc_cb_hookcode_t callback;
        void *user;
    } hooks[MAX_CODE_HOOKS];
    int hook_count;
    uint8_t filter[FILTER_SIZE]; /* By the low bits of the address. */

#ifdef PAPYRUS_JIT
    struct Jit *jit;
    uint8_t *code_map;       /* See jit.h. */
    bool segments_changed;   /* Since the last look. */
#endif
};

typedef struct uc_struct Cpu;

#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define INLINE static inline __attribute__((always_inline))
#define COLD static __attribute__((noinline, cold))

/* Runs one instruction, with its hooks. */
void interpret_one(Cpu *c);
/* An access outside of the memory: reports it and stops. */
void interpret_invalid(Cpu *c, uc_mem_type type, uint32_t address, int size, uint32_t value);

#endif
