/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "opponents.h"

#include <string.h>

#include "game.h"

enum {
    /* Two numbers of the host, which replace the game's limits. */
    LIMITS_ADDRESS = PATCH_ADDRESS + 0x7f0,
    /* Space for the chosen cars, after what track.c uses. */
    CARS_ADDRESS = PATCH_ADDRESS + 0x2000,
    ALL_CARS = 1000,
    GAME_DISTANCE = 0x7704c0,
    ANY_DISTANCE = 0x7fffffff,
};

/* Changes an operand, unless it is neither of both. */
static void replace(Machine *m, uint32_t at, uint32_t original, uint32_t replacement, bool enable)
{
    if (load32(m, at) != (enable ? original : replacement))
        return;
    store32(m, at, enable ? replacement : original);
    uc_ctl_remove_cache(m->uc, at, at + 4);
}

/* Redirects all operands in the code that chooses the cars. */
static void redirect(Machine *m, uint32_t original, uint32_t replacement, bool enable)
{
    uint32_t start = game_at(GAME_CARS_CHOOSE);
    for (uint32_t i = 0; i + 4 <= game->cars_choose_size; ++i)
        replace(m, start + i, original, replacement, enable);
}

void opponents_enable(Machine *m, bool enable)
{
    if (!game_has(GAME_CARS_CHOOSE))
        return;
    store32(m, LIMITS_ADDRESS, ALL_CARS);
    store32(m, LIMITS_ADDRESS + 4, ALL_CARS);
    redirect(m, game_at(GAME_CARS_AHEAD), LIMITS_ADDRESS, enable);
    redirect(m, game_at(GAME_CARS_BEHIND), LIMITS_ADDRESS + 4, enable);
    if (game_has(GAME_CARS_CHOSEN))
        redirect(m, game_at(GAME_CARS_CHOSEN), CARS_ADDRESS, enable);
    for (size_t i = 0; i < sizeof game->cars_distance / sizeof *game->cars_distance; ++i)
        if (game->cars_distance[i])
            replace(m, game->cars_distance[i] + IMAGE_DELTA, GAME_DISTANCE, ANY_DISTANCE, enable);
}
