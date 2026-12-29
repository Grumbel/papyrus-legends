/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "unpatch.h"

#include <stdlib.h>

typedef struct {
    Machine *m;
    uint32_t shift; /* From an operand to its variable. */
    uint32_t next;  /* Free space for code that does not fit in place. */
} Rewriter;

static void emit(Rewriter *w, const void *bytes, uint32_t size)
{
    memcpy(w->m->memory + w->next, bytes, size);
    w->next += size;
}

static void emit32(Rewriter *w, uint32_t value)
{
    store32(w->m, w->next, value);
    w->next += 4;
}

#define EMIT(w, ...) emit(w, (const uint8_t[]){ __VA_ARGS__ }, sizeof((const uint8_t[]){ __VA_ARGS__ }))

/* Ends the detour that started at begin and replaces size bytes. */
static void detour(Rewriter *w, uint32_t begin, uint32_t at, uint32_t size)
{
    EMIT(w, 0xe9);
    emit32(w, at + size - (w->next + 4));
    uint8_t *code = w->m->memory + at;
    memset(code, 0x90, size);
    code[0] = 0xe9;
    store32(w->m, at + 1, begin - (at + 5));
}

/* Rewrites the instruction whose operand is at t. */
static bool rewrite(Rewriter *w, uint32_t t)
{
    uint8_t *code = w->m->memory + t;
    uint32_t variable = t + w->shift, begin = w->next;

    /* add or sub reg,imm32 */
    if (code[-2] == 0x81 && ((code[-1] & 0xf8) == 0xc0 || (code[-1] & 0xf8) == 0xe8)) {
        uint8_t reg = code[-1] & 7;
        code[-2] = (code[-1] & 0xf8) == 0xc0 ? 0x03 : 0x2b;
        code[-1] = (uint8_t)(0x05 | reg << 3);
        store32(w->m, t, variable);
        return true;
    }
    /* mov ss:[imm32],al followed by inc or dec dword [operand] */
    if (code[-2] == 0x36 && code[-1] == 0xa2 && code[4] == 0xff &&
        (code[5] == 0x05 || code[5] == 0x0d) &&
        load32(w->m, t + 6) == t) {
        EMIT(w, 0x87, 0x1d); /* xchg ebx,[variable] */
        emit32(w, variable);
        /* mov [ebx],al; inc or dec ebx; xchg back */
        EMIT(w, 0x88, 0x03, code[5] == 0x05 ? 0x43 : 0x4b, 0x87, 0x1d);
        emit32(w, variable);
        detour(w, begin, t - 2, 12);
        return true;
    }
    /* add or sub dword [disp32],imm32 */
    if (code[-6] == 0x81 && (code[-5] == 0x05 || code[-5] == 0x2d)) {
        uint32_t target = load32(w->m, t - 4);
        EMIT(w, 0x50, 0xa1); /* push eax; mov eax,[variable] */
        emit32(w, variable);
        EMIT(w, code[-5] == 0x05 ? 0x01 : 0x29, 0x05);
        /* The target is an operand that gets a variable as well. */
        emit32(w, target + w->shift);
        EMIT(w, 0x58);
        detour(w, begin, t - 6, 10);
        return true;
    }
    /* mov eax,[eax*4+disp32] and mov ecx,[ecx*4+disp32] */
    if (code[-3] == 0x8b && ((code[-2] == 0x04 && code[-1] == 0x85) ||
                             (code[-2] == 0x0c && code[-1] == 0x8d))) {
        EMIT(w, 0x53, 0x8b, 0x1d); /* push ebx; mov ebx,[variable] */
        emit32(w, variable);
        /* mov reg,[ebx+reg*4]; pop ebx */
        EMIT(w, 0x8b, code[-2], code[-1] == 0x85 ? 0x83 : 0x8b, 0x5b);
        detour(w, begin, t - 3, 7);
        return true;
    }
    /* add or sub dword [esp+disp8],imm32 */
    int short_form = code[-3] == 0x81 && (code[-2] == 0x04 || code[-2] == 0x2c) && code[-1] == 0x24;
    int long_form = code[-4] == 0x81 && (code[-3] == 0x44 || code[-3] == 0x6c) && code[-2] == 0x24;
    if (short_form || long_form) {
        uint8_t modrm = short_form ? code[-2] : code[-3];
        uint8_t offset = (uint8_t)((short_form ? 0 : code[-1]) + 4);
        bool add = (modrm & 0x38) == 0;
        EMIT(w, 0x50, 0xa1);
        emit32(w, variable);
        EMIT(w, add ? 0x01 : 0x29, 0x44, 0x24, offset, 0x58);
        detour(w, begin, short_form ? t - 3 : t - 4, short_form ? 7 : 8);
        return true;
    }
    return false;
}

/* The polygon edge stepper changes a signed byte:
       mov [operand],bl ... add eax,imm8; add esi,ebp */
static bool rewrite_edge(Rewriter *w, uint32_t t, uint32_t site)
{
    uint8_t *code = w->m->memory + t, *store = w->m->memory + site;
    if (code[-2] != 0x83 || code[-1] != 0xc0 || code[1] != 0x03 || code[2] != 0xf5 ||
        store[-2] != 0x88 || store[-1] != 0x1d)
        return false;
    uint32_t begin = w->next;
    EMIT(w, 0x03, 0x05);
    emit32(w, t + w->shift);
    EMIT(w, 0x03, 0xf5);
    detour(w, begin, t - 2, 5);
    store[-2] = 0x89; /* EBX holds the sign-extended value. */
    store32(w->m, site, t + w->shift);
    return true;
}

int unpatch_code(Machine *m, const LeImage *image, uint32_t *free_memory)
{
    uint32_t start = image->code_start, end = image->code_end, size = end - start;
    uint32_t variables = (*free_memory + 4095) & ~4095u;
    Rewriter w = { .m = m, .shift = variables - start, .next = variables + ((size + 4095) & ~4095u) };
    uint8_t *done = calloc(size, 1);
    if (!done || w.next + 0x10000 > MEMORY_SIZE)
        return 0;
    /* The variables start with the values in the program. */
    memcpy(m->memory + variables, m->memory + start, size);

    int count = 0;
    for (size_t i = 0; i < image->fixup_count; ++i) {
        uint32_t site = image->fixups[i], t = load32(m, site);
        if (site < start || site >= end || t < start + 8 || t >= end - 8)
            continue;
        if (!done[t - start]) {
            done[t - start] = 1;
            if (rewrite(&w, t))
                done[t - start] = 2;
            else if (rewrite_edge(&w, t, site))
                done[t - start] = 3;
            count += done[t - start] > 1;
        }
    }
    /* Redirect the remaining users of each operand. */
    for (size_t i = 0; i < image->fixup_count; ++i) {
        uint32_t site = image->fixups[i], t = load32(m, site);
        if (site >= start && site < end && t >= start && t < end && done[t - start] == 2)
            store32(m, site, t + w.shift);
    }
    free(done);
    *free_memory = w.next;
    return count;
}
