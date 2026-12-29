/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_GAME_H
#define PAPYRUS_GAME_H

#include "machine.h"

/* Places in the program, which differ between the games. game.c has their
   addresses. See docs/REVERSE_ENGINEERING.md. */
typedef enum {
    /* Code. */
    GAME_CONTROLS,            /* Reads all control devices. */
    GAME_CONTROLS_READ,       /* In it, before the driving aids. */
    GAME_FLIPPED,             /* End of the copy to the screen. */
    GAME_FLIPPED_SVGA,
    GAME_COPY_SVGA,           /* Loops that svga.c replaces. */
    GAME_COPY_TRANSPARENT,

    /* Drawing routines, which take a description at ESI. */
    GAME_DRAW_FLAT,
    GAME_DRAW_TEXTURED,
    GAME_DRAW_SPRITE,
    GAME_DRAW_COLORED_SPRITE,

    GAME_DRAW_LIST,           /* Draws the display list in EAX, always one of the track. */
    GAME_OPERATIONS,          /* The routines for the operations of display lists. */

    /* Drawing routines of the engine that has objects instead of display
       lists. They take a canvas and vertices in registers. */
    GAME_DRAW_POLYGON,
    GAME_DRAW_LINE,
    GAME_DRAW_FACING,         /* Pictures that always face the camera. */
    GAME_DISPLAY,             /* Leads to the back buffer. */
    GAME_FREE_MATRIX,         /* The record that the next push takes. */

    GAME_CAR_BEHIND,          /* Jump that leaves out cars behind the driver. */
    GAME_MIRROR_CAR,          /* Draws one in the mirrors of the dashboard. */
    GAME_VIEW_HEADING,
    GAME_SET_VIEW,
    GAME_PUSH_CAMERA,
    GAME_PUSH_OBJECT,
    GAME_PUSHED,              /* End of both, the matrix is ready. */
    GAME_DETAIL,              /* Works out the distance that decides on a version of a model. */
    /* The track, see track.c. */
    GAME_TRACK_CHOOSE,        /* Compares the view's angle to it with 45 degrees. */
    GAME_TRACK_RECORDS,       /* Operand with the space for parts to draw. */
    GAME_TRACK_ADD_AHEAD,     /* Takes a part in EAX. */
    GAME_TRACK_ADD_BEHIND,
    GAME_TRACK_CURRENT,       /* Adds the section that the camera is in. */
    GAME_TRACK_AHEAD,         /* Draws what was added ahead, */
    GAME_TRACK_BEHIND,        /* behind, */
    GAME_TRACK_NEAR,          /* and next to the camera. */
    /* The cars, see opponents.c. */
    GAME_CARS_CHOOSE,         /* Chooses those to draw. */
    GAME_CARS_AHEAD,          /* How many it takes at most, */
    GAME_CARS_BEHIND,
    GAME_CARS_CHOSEN,         /* and where it puts them, if that has to move. */
    GAME_OBJECT_RETURN,       /* The display list pushes an object. */
    GAME_WHEELS,              /* The driver's view draws the front wheels. */
    GAME_WHEELS_CHOSEN,       /* In it: [esp] is the right one, [esp+4] the left one. If
                                 the car has no wheels in view: a place in that view. */
    GAME_WHEELS_END,

    /* Drawing state. */
    GAME_REMAP,               /* 256 color replacements. */
    GAME_VIEW_LEFT,           /* Limits of the 3D view in pixels. */
    GAME_VIEW_TOP,
    GAME_VIEW_RIGHT,
    GAME_VIEW_BOTTOM,
    GAME_VIEW_SCALE,          /* Of sprites, 16.16. */
    GAME_VIEW_SIZE,           /* The scale is for 320 pixels and this is the real number. */
    GAME_VIEW,                /* Its record. */
    GAME_MATRIX_RECORD,
    GAME_MATRIX,              /* Nine 16.16 numbers. */
    GAME_MATRIX_POSITION,
    GAME_TEXTURE,
    GAME_COLOR,
    GAME_BACK_BUFFER,
    GAME_TEXTURED_DETAIL,

    GAME_TRACK,               /* Leads to the sections. */
    GAME_TRACK_VERSIONS,      /* Of 17 sections around the car. */

    /* The player's car. Pointers to pointers to display lists. */
    GAME_CAR_MODEL,           /* Or see model_offset. */
    GAME_WHEEL_REAR_RIGHT,    /* Operations that place the wheels. */
    GAME_WHEEL_REAR_LEFT,
    GAME_WHEEL_FRONT_RIGHT,
    GAME_WHEEL_FRONT_LEFT,
    GAME_WHEEL_SPIN,          /* Or see spin_offset. */
    GAME_WHEEL_LIFT_LEFT,
    GAME_WHEEL_LIFT_RIGHT,
    GAME_WHEEL_STEER,
    GAME_DRIVER,              /* Pointer to the player's record. */

    /* Control settings: device, then key or direction. */
    GAME_STEER_DEVICE,
    GAME_THROTTLE_DEVICE,
    /* Set when the setting above is a key or button. */
    GAME_STEER_DIGITAL,
    GAME_THROTTLE_DIGITAL,
    GAME_BRAKE_LEVEL,

    GAME_SHIFT_UP,            /* -1 with automatic shifting. */
    GAME_SHIFT_DOWN,
    GAME_BOOST,               /* 1 to 9. */
    GAME_MOUSE_X,             /* The game's own cursor in 640x480. */
    GAME_MOUSE_Y,
    GAME_PAUSED,              /* A byte. */
    GAME_SPEED,               /* Tenths of a mile per hour. Or see speed_offset. */
    GAME_ADDRESS_COUNT,
} GameAddress;

enum {
    GAME_FULL_CONTROL = 0x400, /* Full lock, throttle or brake. */
    GAME_UNITS_PER_INCH = 500,
};

typedef struct {
    const char *title;
    const char *directory; /* Of the user's files. */
    uint8_t key_color; /* Marks 3D on the screen. No picture over it has this color. */
    /* Linked addresses. 0 if this game has no such place. */
    uint32_t address[GAME_ADDRESS_COUNT];
    struct {
        uint32_t address;
        uint8_t bytes[8];
    } marks[3]; /* Code that tells the releases apart. */
    uint32_t steer_slot; /* From ESP at GAME_CONTROLS_READ. */
    bool brake_in_esi;   /* There, and the throttle in ECX. Or the other way round. */
    /* What the player's record has, if there is no address for it. */
    uint32_t model_offset; /* Pointer to a pointer to the operation that places the model. */
    uint32_t spin_offset;
    uint32_t speed_offset; /* Distance in 1/15 s. */
    struct {
        uint32_t offset, left, right; /* All bits are set if a wheel is gone. */
    } lost_rear;
    /* Pointers to the wheels by speed and detail. The last rear one is for
       a front wheel that is not in the list. */
    struct {
        uint32_t front, rear;
    } wheels[7];
    uint32_t track_records; /* What is at GAME_TRACK_RECORDS. */
    uint32_t cars_choose_size;  /* Of the code at GAME_CARS_CHOOSE. */
    uint32_t cars_distance[2];  /* Operands with the largest distance of a car. */
    int behind_skip; /* Length of the jump at GAME_CAR_BEHIND. */
    bool boost_steps; /* Keys for more and less boost, instead of one for each level. */
    int info_boxes; /* On F1 and the next keys. The cursor keys change settings in them. */
    /* Rows of the driver's view, of 200, that the car's picture leaves free. */
    int text_height;
    int panel; /* Which of the dashboards in cockpit.c or stockcar.c. */
    bool stock_car; /* A car with a roof, whose model is not read. */
} Game;

/* The game that runs, or NULL if it is another release. */
extern const Game *game;

/* Looks at the program in memory and sets game. */
void game_find(const Machine *m);

/* Runtime address. */
static inline uint32_t game_at(GameAddress place)
{
    return game->address[place] + IMAGE_DELTA;
}

static inline bool game_has(GameAddress place)
{
    return game->address[place] != 0;
}

static inline uint32_t game32(const Machine *m, GameAddress place)
{
    return load32(m, game_at(place));
}

bool game_paused(const Machine *m);
/* Whether this program can draw the 3D views. */
bool game_has_3d(void);
/* Tenths of a mile per hour. */
int game_speed(const Machine *m);

static inline void game_set32(Machine *m, GameAddress place, uint32_t value)
{
    store32(m, game_at(place), value);
}

#endif
