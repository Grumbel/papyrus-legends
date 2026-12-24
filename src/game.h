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
