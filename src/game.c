/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "game.h"

#include <stddef.h>

const Game *game;

static const Game games[] = {
    { /* INDYCAR.EXE 1.05, 742377 bytes. */
        .title = "IndyCar Racing",
        .directory = "indycar-racing",
        .address = {
            [GAME_CONTROLS] = 0x132bc,
            [GAME_CONTROLS_READ] = 0x139da,
            [GAME_FLIPPED] = 0x5c005,
            [GAME_DRAW_FLAT] = 0x55a94,
            [GAME_DRAW_TEXTURED] = 0x57754,
            [GAME_DRAW_SPRITE] = 0x3fe44,
            [GAME_DRAW_COLORED_SPRITE] = 0x401ad,
            [GAME_CAR_BEHIND] = 0x5c606,
            [GAME_MIRROR_CAR] = 0x38efc,
            [GAME_VIEW_HEADING] = 0xdfabc,
            [GAME_SET_VIEW] = 0x544d4,
            [GAME_PUSH_CAMERA] = 0x54ee3,
            [GAME_PUSH_OBJECT] = 0x54f7f,
            [GAME_PUSHED] = 0x550da,
            [GAME_OBJECT_RETURN] = 0x4019f,
            [GAME_WHEELS] = 0x38cc8,
            [GAME_WHEELS_CHOSEN] = 0x38de1,
            [GAME_WHEELS_END] = 0x38e7c,
            [GAME_REMAP] = 0x6bc8c,
            [GAME_VIEW_LEFT] = 0x9c9ec,
            [GAME_VIEW_TOP] = 0x9c9f0,
            [GAME_VIEW_RIGHT] = 0x9c9f4,
            [GAME_VIEW_BOTTOM] = 0x9c9f8,
            [GAME_VIEW_SCALE] = 0x9c9fc,
            [GAME_VIEW] = 0x9ca04,
            [GAME_MATRIX_RECORD] = 0xbc78c,
            [GAME_MATRIX] = 0xbc790,
            [GAME_MATRIX_POSITION] = 0xbc7b4,
            [GAME_TEXTURE] = 0xbc7f0,
            [GAME_COLOR] = 0xbc814,
            [GAME_BACK_BUFFER] = 0xbe12c,
            [GAME_TEXTURED_DETAIL] = 0x74c20,
            [GAME_CAR_MODEL] = 0x83b28,
            [GAME_WHEEL_REAR_RIGHT] = 0xdfafc,
            [GAME_WHEEL_REAR_LEFT] = 0xdfb00,
            [GAME_WHEEL_FRONT_RIGHT] = 0xdfb3c,
            [GAME_WHEEL_FRONT_LEFT] = 0xdfb40,
            [GAME_WHEEL_SPIN] = 0x7bda0,
            [GAME_WHEEL_LIFT_LEFT] = 0x90fd0,
            [GAME_WHEEL_LIFT_RIGHT] = 0x90fd4,
            [GAME_WHEEL_STEER] = 0x90fd8,
            [GAME_DRIVER] = 0x7bd80,
            [GAME_STEER_DEVICE] = 0x63348,
            [GAME_THROTTLE_DEVICE] = 0x63354,
            [GAME_STEER_DIGITAL] = 0x634d4,
            [GAME_THROTTLE_DIGITAL] = 0x634d8,
            [GAME_BRAKE_LEVEL] = 0x63534,
            [GAME_SHIFT_UP] = 0x773bc,
            [GAME_SHIFT_DOWN] = 0x773c0,
            [GAME_BOOST] = 0x64874,
            [GAME_PAUSED] = 0x6b8c0,
            [GAME_SPEED] = 0x90ee8,
        },
        .marks = {
            { 0x132bc, { 0x53, 0x51, 0x52, 0x56, 0x57, 0x55, 0x83, 0xec } },
            { 0x139da, { 0x31, 0xed, 0x8b, 0x1d, 0x94, 0x33, 0x46, 0x00 } },
            { 0x5c004, { 0x58, 0x5d, 0xc3, 0x66, 0xba, 0xda, 0x03, 0xec } },
        },
        .steer_slot = 0x10,
        .lost_rear = { 0x9b, 0x20, 0x08 },
        .wheels = {
            { 0xdfb4c, 0xdfb48 }, { 0xdfb24, 0xdfb30 }, { 0xdfb28, 0xdfb34 }, { 0, 0xdfb38 },
        },
        .text_height = 117,
    },
    { /* INDYCAR.EXE 1.0.1, 1142371 bytes. */
        .title = "IndyCar Racing II",
        .directory = "indycar-racing-2",
        .address = {
            [GAME_CONTROLS] = 0x2e6cc,
            [GAME_CONTROLS_READ] = 0x2eea7,
            [GAME_FLIPPED] = 0x7481e,
            [GAME_FLIPPED_SVGA] = 0x7489c,
            [GAME_DRAW_FLAT] = 0x87260,
            [GAME_DRAW_TEXTURED] = 0x863e0,
            [GAME_DRAW_SPRITE] = 0x77d84,
            [GAME_DRAW_COLORED_SPRITE] = 0x78105,
            [GAME_CAR_BEHIND] = 0x39d88,
            [GAME_SET_VIEW] = 0x74dec,
            [GAME_PUSH_CAMERA] = 0x7e683,
            [GAME_PUSH_OBJECT] = 0x7e71f,
            [GAME_PUSHED] = 0x7e87a,
            [GAME_OBJECT_RETURN] = 0x780f7,
            [GAME_WHEELS] = 0x385dc,
            [GAME_WHEELS_CHOSEN] = 0x386c6,
            [GAME_WHEELS_END] = 0x387bc,
            [GAME_REMAP] = 0xb1958,
            [GAME_VIEW_LEFT] = 0xe0d2c,
            [GAME_VIEW_TOP] = 0xe0d28,
            [GAME_VIEW_RIGHT] = 0xe0d08,
            [GAME_VIEW_BOTTOM] = 0xe0d04,
            [GAME_VIEW_SCALE] = 0xe0d0c,
            [GAME_VIEW_SIZE] = 0xb1814,
            [GAME_VIEW] = 0xe0d1c,
            [GAME_MATRIX_RECORD] = 0x1106f8,
            [GAME_MATRIX] = 0x1106fc,
            [GAME_MATRIX_POSITION] = 0x110720,
            [GAME_TEXTURE] = 0xe0d38,
            [GAME_COLOR] = 0xe0b20,
            [GAME_BACK_BUFFER] = 0xe0b40,
            [GAME_TEXTURED_DETAIL] = 0xb1854,
            [GAME_WHEEL_REAR_RIGHT] = 0xcb7e4,
            [GAME_WHEEL_REAR_LEFT] = 0xcb7d8,
            [GAME_WHEEL_FRONT_RIGHT] = 0xcb7d0,
            [GAME_WHEEL_FRONT_LEFT] = 0xcb7cc,
            [GAME_WHEEL_LIFT_LEFT] = 0xcb800,
            [GAME_WHEEL_LIFT_RIGHT] = 0xcb808,
            [GAME_WHEEL_STEER] = 0xcb804,
            [GAME_DRIVER] = 0xdaa04,
            [GAME_STEER_DEVICE] = 0xab8b0,
            [GAME_THROTTLE_DEVICE] = 0xab8bc,
            [GAME_STEER_DIGITAL] = 0xabcf4,
            [GAME_THROTTLE_DIGITAL] = 0xabcf8,
            [GAME_SHIFT_UP] = 0xc82c0,
            [GAME_SHIFT_DOWN] = 0xc82c4,
            [GAME_BOOST] = 0xa8840,
            [GAME_PAUSED] = 0xabeb0,
        },
        .marks = {
            { 0x2e6cc, { 0x53, 0x51, 0x52, 0x56, 0x57, 0x55, 0x83, 0xec } },
            { 0x2eea7, { 0x31, 0xed, 0x89, 0x2d, 0xfc, 0xbc, 0x4a, 0x00 } },
            { 0x74896, { 0x5f, 0x5e, 0x5a, 0x59, 0x5b, 0x58, 0x5d, 0xc3 } },
        },
        .steer_slot = 0x28,
        .model_offset = 0x54,
        .spin_offset = 0x44,
        .speed_offset = 0xe0,
        .lost_rear = { 0xc4, 0x30, 0xc0 },
        .wheels = {
            { 0xc5a84, 0xc5a94 }, { 0xc5aa0, 0xc5ab4 }, { 0xc5a88, 0xc5a98 },
            { 0xc5a7c, 0xc5aa8 }, { 0xc5a80, 0xc5ab0 }, { 0xc5aa4, 0xc5a9c }, { 0, 0xc5a98 },
        },
        .boost_steps = true,
        .text_height = 98,
        .panel = 1,
    },
};

void game_find(const Machine *m)
{
    game = NULL;
    for (size_t i = 0; i < sizeof games / sizeof *games; ++i) {
        bool same = true;
        for (size_t k = 0; k < sizeof games->marks / sizeof *games->marks; ++k)
            same = same && !memcmp(m->memory + IMAGE_DELTA + games[i].marks[k].address,
                                   games[i].marks[k].bytes, 8);
        if (same)
            game = &games[i];
    }
}

bool game_paused(const Machine *m)
{
    return m->memory[game_at(GAME_PAUSED)];
}

int game_speed(const Machine *m)
{
    if (game_has(GAME_SPEED))
        return (int)game32(m, GAME_SPEED);
    uint32_t driver = game32(m, GAME_DRIVER);
    if (driver > MEMORY_SIZE - 0x200)
        return 0;
    /* A mile per hour is 17.6 inches per second. */
    return (int)((int32_t)load32(m, driver + game->speed_offset) * 150.0 / (17.6 * GAME_UNITS_PER_INCH));
}
