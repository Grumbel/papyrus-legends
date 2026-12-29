/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_OPPONENTS_H
#define PAPYRUS_OPPONENTS_H

#include "machine.h"

/* For each frame the games choose the cars next to the camera, at most a few
   ahead and behind and none beyond 400 m. Patched, they take all of them. */
void opponents_enable(Machine *m, bool enable);

#endif
