/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "svga.h"

#include <stdio.h>

enum { WINDOW = 0xa0000, MODE = 0x101 };

static void mode_information(Machine *m, uint32_t at)
{
    if (at > MEMORY_SIZE - 256)
        return;
    memset(m->memory + at, 0, 256);
    store16(m, at, 0x1b);              /* Supported graphics mode with color. */
    m->memory[at + 2] = 7;             /* Window A can be read and written. */
    store16(m, at + 4, 64);            /* Granularity and size in KiB. */
    store16(m, at + 6, 64);
    store16(m, at + 8, WINDOW >> 4);
    store16(m, at + 0x10, SVGA_WIDTH); /* Bytes per line. */
    store16(m, at + 0x12, SVGA_WIDTH);
    store16(m, at + 0x14, SVGA_HEIGHT);
    m->memory[at + 0x16] = 8;          /* Size of characters. */
    m->memory[at + 0x17] = 16;
    m->memory[at + 0x18] = 1;          /* Planes. */
    m->memory[at + 0x19] = 8;          /* Bits per pixel. */
    m->memory[at + 0x1a] = 1;
    m->memory[at + 0x1b] = 4;          /* Packed pixels. */
}

/* Version 1.2 of the standard, which has no linear frame buffer. */
static void card_information(Machine *m, uint32_t at)
{
    static const char name[] = "papyrus-legends";
    enum { MODES = 0x100, NAME = 0x110 }; /* In the reserved part. */
    if (at > 0xffff0 || at & 15)
        return;
    uint32_t segment = at >> 4;
    memset(m->memory + at, 0, 512);
    memcpy(m->memory + at, "VESA", 4);
    store16(m, at + 4, 0x0102);
    store32(m, at + 6, segment << 16 | NAME);
    store32(m, at + 0x0e, segment << 16 | MODES);
    store16(m, at + 0x12, SVGA_BANKS); /* Memory in units of 64 KiB. */
    store16(m, at + MODES, MODE);
    store16(m, at + MODES + 2, 0xffff);
    memcpy(m->memory + at + NAME, name, sizeof name);
}

static void select_bank(Svga *s, Machine *m, unsigned bank)
{
    if (bank == s->bank)
        return;
    memcpy(s->memory + s->bank * SVGA_BANK, m->memory + WINDOW, SVGA_BANK);
    memcpy(m->memory + WINDOW, s->memory + bank * SVGA_BANK, SVGA_BANK);
    s->bank = bank;
}

void svga_interrupt(Svga *s, Machine *m, Registers *r)
{
    unsigned function = r->eax & 0xff, mode = r->ebx & 0xffff;
    bool ok = false;
    if (m->trace)
        fprintf(stderr, "vesa %04x bx=%04x cx=%04x dx=%04x\n", r->eax & 0xffff, r->ebx & 0xffff,
                r->ecx & 0xffff, r->edx & 0xffff);
    switch (function) {
    case 0:
        ok = true;
        card_information(m, selector_base(m, r->es) + r->edi);
        break;
    case 1:
        ok = (r->ecx & 0x1ff) == MODE;
        if (ok)
            mode_information(m, selector_base(m, r->es) + r->edi);
        break;
    case 2:
        ok = (mode & 0x41ff) == MODE; /* There is no linear frame buffer. */
        if (ok) {
            s->active = true;
            s->bank = 0;
            if (!(mode & 0x8000)) {
                memset(s->memory, 0, sizeof s->memory);
                memset(m->memory + WINDOW, 0, SVGA_BANK);
            }
        }
        break;
    case 3:
        ok = true;
        r->ebx = (r->ebx & 0xffff0000) | (s->active ? MODE : m->memory[0x449]);
        break;
    case 5:
        ok = s->active && !(r->ebx & 0xff) && (r->edx & 0xffff) < SVGA_BANKS;
        if (ok && !(r->ebx & 0xff00))
            select_bank(s, m, r->edx & 0xffff);
        else if (ok)
            r->edx = (r->edx & 0xffff0000) | s->bank;
        break;
    }
    r->eax = (r->eax & 0xffff0000) | (ok ? 0x004f : 0x014f);
}

void svga_leave(Svga *s)
{
    s->active = false;
    s->bank = 0;
}

const uint8_t *svga_screen(Svga *s, const Machine *m)
{
    memcpy(s->memory + s->bank * SVGA_BANK, m->memory + WINDOW, SVGA_BANK);
    return s->memory;
}

void svga_state(Svga *s, State *state)
{
    STATE_IO(state, s->active);
    STATE_IO(state, s->bank);
    STATE_IO(state, s->memory);
}
