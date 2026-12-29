/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_STOCKCAR_H
#define PAPYRUS_STOCKCAR_H

#include "cockpit.h"

/* The inside of the cars in the NASCAR games, for cockpit.c. */
PanelArea stockcar_panel_area(void);
Mirror stockcar_mirror(void);
/* Makes the triangles of an empty cockpit. */
void stockcar_build(Cockpit *c);
/* Whether a place in the picture, in 1/320 and 1/200 of its size, can have
   text over the windscreen. */
bool stockcar_text_place(double x, double y);

#endif
