/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#ifndef INDY_GAME_H
#define INDY_GAME_H

#include "machine.h"

/* Linked addresses in INDYCAR.EXE 1.05. See docs/REVERSE_ENGINEERING.md. */
enum {
    /* Code. */
    GAME_CONTROLS = 0x132bc,       /* Reads all control devices. */
    GAME_CONTROLS_READ = 0x139da,  /* In it, before the driving aids. */
    GAME_FLIPPED = 0x5c005,        /* End of the copy to the screen. */

    /* Drawing routines, which take a description at ESI. */
    GAME_DRAW_FLAT = 0x55a94,
    GAME_DRAW_TEXTURED = 0x57754,
    GAME_DRAW_SPRITE = 0x3fe44,
    GAME_DRAW_COLORED_SPRITE = 0x401ad,
    GAME_CAR_BEHIND = 0x5c606,     /* Jump that leaves out cars behind the driver. */
    GAME_MIRROR_CAR = 0x38efc,     /* Draws one in the mirrors of the dashboard. */
    GAME_VIEW_HEADING = 0xdfabc,
    GAME_SET_VIEW = 0x544d4,
    GAME_PUSH_CAMERA = 0x54ee3,
    GAME_PUSH_OBJECT = 0x54f7f,
    GAME_PUSHED = 0x550da,         /* End of both, the matrix is ready. */
    GAME_WHEEL_RETURN = 0x38e19,   /* The driver's view pushes a front wheel. */
    GAME_WHEEL2_RETURN = 0x38e67,  /* And the other one. */
    GAME_OBJECT_RETURN = 0x4019f,  /* The display list pushes an object. */

    /* Drawing state. */
    GAME_REMAP = 0x6bc8c,          /* 256 color replacements. */
    GAME_VIEW_LEFT = 0x9c9ec,      /* Limits of the 3D view in pixels. */
    GAME_VIEW_TOP = 0x9c9f0,
    GAME_VIEW_RIGHT = 0x9c9f4,
    GAME_VIEW_BOTTOM = 0x9c9f8,
    GAME_VIEW_SCALE = 0x9c9fc,     /* Of sprites, 16.16. */
    GAME_VIEW = 0x9ca04,           /* Its record. */
    GAME_MATRIX_RECORD = 0xbc78c,
    GAME_MATRIX = 0xbc790,         /* Nine 16.16 numbers. */
    GAME_MATRIX_POSITION = 0xbc7b4,
    GAME_TEXTURE = 0xbc7f0,
    GAME_COLOR = 0xbc814,
    GAME_BACK_BUFFER = 0xbe12c,

    /* The player's car. Pointers to pointers to display lists. */
    GAME_CAR_MODEL = 0x83b28,
    GAME_WHEEL_REAR_RIGHT = 0xdfafc, /* Operations that place the wheels. */
    GAME_WHEEL_REAR_LEFT = 0xdfb00,
    GAME_WHEEL_FRONT_RIGHT = 0xdfb3c,
    GAME_WHEEL_FRONT_LEFT = 0xdfb40,
    GAME_WHEEL_FRONT_FAST = 0xdfb24, /* Wheels by speed or for low detail. */
    GAME_WHEEL_FRONT_SLOW = 0xdfb28,
    GAME_WHEEL_REAR_FAST = 0xdfb30,
    GAME_WHEEL_REAR_SLOW = 0xdfb34,
    GAME_WHEEL_REAR_STILL = 0xdfb38,
    GAME_WHEEL_REAR_SIMPLE = 0xdfb48,
    GAME_WHEEL_FRONT_SIMPLE = 0xdfb4c,
    GAME_WHEEL_SPIN = 0x7bda0,
    GAME_WHEEL_LIFT_LEFT = 0x90fd0,
    GAME_WHEEL_LIFT_RIGHT = 0x90fd4,
    GAME_WHEEL_STEER = 0x90fd8,
    GAME_DRIVER = 0x7bd80,           /* Pointer to the player's record. */
    GAME_DRIVER_WHEELS = 0x9b,       /* In it, bits for lost wheels. */
    /* Corners of the model's cockpit. */
    GAME_OPENING_REAR_X = 8185,
    GAME_OPENING_REAR_Z = 3399,
    GAME_OPENING_FRONT_X = 20178,
    GAME_OPENING_FRONT_Z = 4999,
    GAME_TEXTURED_DETAIL = 0x74c20,

    /* Control settings: device, then key or direction. */
    GAME_STEER_DEVICE = 0x63348,
    GAME_THROTTLE_DEVICE = 0x63354,
    GAME_BRAKE_DEVICE = 0x63360,
    /* Set when the setting above is a key or button. */
    GAME_STEER_DIGITAL = 0x634d4,
    GAME_THROTTLE_DIGITAL = 0x634d8,
    GAME_BRAKE_DIGITAL = 0x634e0,
    GAME_BRAKE_LEVEL = 0x63534,

    GAME_SHIFT_UP = 0x773bc,       /* -1 with automatic shifting. */
    GAME_SHIFT_DOWN = 0x773c0,
    GAME_BOOST = 0x64874,          /* 1 to 9. */
    GAME_PAUSED = 0x6b8c0,
    GAME_SPEED = 0x90ee8,          /* Tenths of a mile per hour. */
    GAME_FULL_CONTROL = 0x400,     /* Full lock, throttle or brake. */
    GAME_UNITS_PER_INCH = 500,
};

static inline uint32_t game32(const Machine *m, uint32_t address)
{
    return load32(m, address + IMAGE_DELTA);
}

static inline void game_set32(Machine *m, uint32_t address, uint32_t value)
{
    store32(m, address + IMAGE_DELTA, value);
}

/* Checks that the loaded program is the one the addresses are for. */
static inline bool game_known(const Machine *m)
{
    static const struct {
        uint32_t address;
        uint8_t bytes[8];
    } marks[] = {
        { 0x132bc, { 0x53, 0x51, 0x52, 0x56, 0x57, 0x55, 0x83, 0xec } },
        { 0x139da, { 0x31, 0xed, 0x8b, 0x1d, 0x94, 0x33, 0x46, 0x00 } },
        { 0x5c004, { 0x58, 0x5d, 0xc3, 0x66, 0xba, 0xda, 0x03, 0x00 } },
    };
    for (size_t i = 0; i < sizeof marks / sizeof *marks; ++i) {
        if (memcmp(m->memory + IMAGE_DELTA + marks[i].address, marks[i].bytes, 7))
            return false;
    }
    return true;
}

#endif
