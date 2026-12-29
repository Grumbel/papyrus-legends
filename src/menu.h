/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_MENU_H
#define PAPYRUS_MENU_H

#include "settings.h"
#include "state.h"

/* The menu of this program, over the picture of the game. */

enum { MENU_WIDTH = 480, MENU_HEIGHT = 360, MENU_DEPTH = 4, MENU_LINES = 16, SLOT_COUNT = 10 };

typedef enum { MENU_UP, MENU_DOWN, MENU_LEFT, MENU_RIGHT, MENU_SELECT, MENU_BACK } MenuKey;

/* What the program has to do after a key. */
typedef enum {
    MENU_NOTHING,
    MENU_SAVE, /* menu->slot, then call menu_done. */
    MENU_LOAD,
    MENU_CHANGED, /* The settings. */
    MENU_RECENTER,
    MENU_QUIT,
} MenuAction;

typedef enum { PAGE_MAIN, PAGE_LOAD, PAGE_SAVE, PAGE_GRAPHICS, PAGE_SOUND, PAGE_CONTROLS } MenuPage;

typedef struct {
    Settings *settings;
    char *directory; /* Of the save states. */
    bool vr, opengl;
    char gamepad[48];

    struct {
        MenuPage page;
        int at;
    } stack[MENU_DEPTH];
    int depth; /* 0 while the menu is closed. */
    int slot;  /* The last one used, from 1. */
    int replace;
    bool busy; /* Saves or loads. */
    char message[96];
    bool used[SLOT_COUNT];
    StateInfo slots[SLOT_COUNT];
    uint32_t pixels[MENU_WIDTH * MENU_HEIGHT]; /* 0xAABBGGRR, premultiplied. */
} Menu;

void menu_open(Menu *menu);
MenuAction menu_key(Menu *menu, MenuKey key);
/* Closes the menu, or shows the error. */
void menu_done(Menu *menu, const char *error);
void menu_draw(Menu *menu);
/* Draws a page of plain lines with the cursor at one of them. With a count
   of -1 the lines are a message that ends with NULL. */
void menu_draw_list(Menu *menu, const char *title, const char *const *lines, int count, int at,
                    const char *hint);
void menu_slot_path(const Menu *menu, int slot, char *path, size_t size);

#endif
