/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_JIT_H
#define PAPYRUS_JIT_H

/* Translates the game's code to that of 64-bit ARM. The interpreter runs what
   is rare, such as the FPU, ports and interrupts. */

#include "interpreter.h"

/* The code map has a byte for each piece of memory of this size, which is not
   0 if there are translations of code in it. */
enum { JIT_MAP_SHIFT = 6 };

/* Returns false if it cannot be used. The memory has to come from
   platform_allocate, as accesses are not checked. */
bool jit_open(Cpu *c);
void jit_close(Cpu *c);
/* Runs from c->eip until something stops the CPU. */
void jit_run(Cpu *c);
/* The program has written into a marked piece of memory. */
void jit_written(Cpu *c, uint32_t address, uint32_t size);
/* The host has changed code or hooks, maybe while translated code runs. */
void jit_changed(Cpu *c, uint64_t begin, uint64_t end);

#endif
