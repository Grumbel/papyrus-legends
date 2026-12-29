/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_CAR_H
#define PAPYRUS_CAR_H

#include "scene.h"

/* Adds the player's car to the scene, seen from the driver's seat. Takes
   the display lists of the front wheels, which show their condition. */
void car_capture(SceneCapture *c, uint32_t left, uint32_t right);

#endif
