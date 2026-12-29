/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_UNPATCH_H
#define PAPYRUS_UNPATCH_H

#include "le.h"
#include "machine.h"

/* The game's span loops store their step sizes into the immediate operands
   of their own instructions. Unicorn would translate them again for every
   span. This turns each such operand into a variable outside the code:

       add ebp,1234h   81 C5 imm32   becomes   add ebp,[var]   03 2D addr32

   and points the instructions that write the operand to the variable.
   Uses guest memory from *free and advances it. Returns the number of
   changed instructions. */
int unpatch_code(Machine *m, const LeImage *image, uint32_t *free);

#endif
