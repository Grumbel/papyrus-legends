/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_TRACK_H
#define PAPYRUS_TRACK_H

#include "machine.h"

/* The games divide a track into sections, each in three versions, and draw
   the eight ahead of the car, or behind it when it looks that way. Patched,
   they draw more of them on both sides, and the best version of most. */

enum {
    PORT_TRACK = 0xe7,
    MAX_TRACK_PARTS = 7 * 2000,
};

void track_enable(Machine *m, bool enable);

/* Call at the output to PORT_TRACK. Lists the parts to draw, and returns
   whether the view is along the track instead of against it. */
bool track_choose(Machine *m);

/* The display lists of all sections in all versions, for games that have
   them. Returns their number. */
int track_parts(Machine *m, uint32_t *out);

#endif
