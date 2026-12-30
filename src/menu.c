/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE

#include "menu.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "font.h"
#include "platform.h"

enum {
    LINE = 16,
    LEFT = 40,
    WIDTH = MENU_WIDTH - 2 * LEFT,
    TITLE = 22,
    FIRST = 32, /* Of the first line from the top. */
    MAX_ITEMS = 12,
    MAX_CHOICES = 8,
};

/* 0xAABBGGRR */
static const uint32_t panel_color = 0xd8281810, title_color = 0xff1c1c9c, cursor_color = 0xff804c2c,
                      white = 0xffffffff, text_color = 0xffdcd0c8, value_color = 0xffc8b4a8,
                      hint_color = 0xffa08878, bright_color = 0xff70e0ff;

typedef struct {
    const char *text;
    size_t offset;
    int count;
    struct {
        int value;
        const char *text;
    } choices[MAX_CHOICES];
} Choice;

#define FIELD(name) offsetof(Settings, name)

static const Choice view_choice = { "3D view", FIELD(opengl), 2, { { 0, "original" }, { 1, "OpenGL" } } };
static const Choice motion_choice = { "Motion", FIELD(smooth), 2,
                                      { { 0, "15 pictures per second" }, { 1, "smooth" } } };
static const Choice wide_choice = { "Widescreen", FIELD(wide), 2,
                                    { { 0, "off, always 4:3" }, { 1, "3D fills the window" } } };
static const Choice window_cockpit_choice = { "Cockpit", FIELD(cockpit), 2,
                                              { { 0, "original picture" }, { 1, "3D" } } };
static const Choice screen_choice = { "Full screen", FIELD(fullscreen), 2, { { 0, "off" }, { 1, "on" } } };
static const Choice cockpit_choice = { "Headset: cockpit", FIELD(vr_cockpit), 2,
                                       { { 0, "original, flat" }, { 1, "3D" } } };
static const Choice mirror_choice = { "Headset: mirrors", FIELD(vr_mirrors), 2,
                                      { { 0, "curved, wide view" }, { 1, "flat, real size" } } };
static const Choice distance_choice = { "Headset: distance of text", FIELD(vr_text), 5,
                                        { { 50, "50 cm" }, { 75, "75 cm" }, { 100, "1 m" },
                                          { 150, "1.5 m" }, { 250, "2.5 m" } } };
static const Choice volume_choice = { "Volume", FIELD(volume), 6,
                                      { { 0, "off" }, { 20, "20%" }, { 40, "40%" }, { 60, "60%" },
                                        { 80, "80%" }, { 100, "100%" } } };
static const Choice trigger_choice = { "Triggers", FIELD(swap_triggers), 2,
                                       { { 0, "left brakes, right throttle" },
                                         { 1, "left throttle, right brakes" } } };
static const Choice steering_choice = { "Stick steering", FIELD(steering), 7,
                                        { { 40, "40%" }, { 60, "60%" }, { 80, "80%" }, { 100, "100%" },
                                          { 125, "125%" }, { 150, "150%" }, { 200, "200%" } } };

typedef struct {
    char text[48];
    const Choice *choice;
    const char *value; /* Without a choice. */
    int page;          /* To open, or -1. */
    int slot;
    bool close;
    MenuAction action;
} Item;

typedef struct {
    const char *title;
    Item items[MAX_ITEMS];
    int count;
} Page;

static Item *add(Page *page, const char *text)
{
    Item *item = &page->items[page->count++];
    *item = (Item){ .page = -1 };
    snprintf(item->text, sizeof item->text, "%s", text);
    return item;
}

static void add_choice(Page *page, const Choice *choice)
{
    add(page, choice->text)->choice = choice;
}

static void add_slots(const Menu *m, Page *page)
{
    for (int i = 0; i < SLOT_COUNT; ++i) {
        char when[32] = "empty", text[48];
        time_t seconds = (time_t)m->slots[i].time;
        struct tm local;
        if (m->used[i] && !seconds)
            snprintf(when, sizeof when, "other version");
        else if (m->used[i] && localtime_r(&seconds, &local))
            strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &local);
        snprintf(text, sizeof text, "%2d  %s", i + 1, when);
        add(page, text)->slot = i + 1;
    }
}

static void make_page(const Menu *m, MenuPage which, Page *page)
{
    *page = (Page){ 0 };
    switch (which) {
    case PAGE_MAIN:
        page->title = "MENU";
        add(page, "Continue")->close = true;
        add(page, "Load state")->page = PAGE_LOAD;
        add(page, "Save state")->page = PAGE_SAVE;
        add(page, "Graphics")->page = PAGE_GRAPHICS;
        add(page, "Sound")->page = PAGE_SOUND;
        add(page, "Controls")->page = PAGE_CONTROLS;
        add(page, "Quit")->action = MENU_QUIT;
        break;
    case PAGE_LOAD:
    case PAGE_SAVE:
        page->title = which == PAGE_LOAD ? "LOAD STATE" : "SAVE STATE";
        add_slots(m, page);
        break;
    case PAGE_GRAPHICS:
        page->title = "GRAPHICS";
        if (m->opengl) {
            add_choice(page, &view_choice);
            add_choice(page, &motion_choice);
            if (!m->vr) {
                add_choice(page, &wide_choice);
                add_choice(page, &window_cockpit_choice);
            }
        }
        add_choice(page, &screen_choice);
        if (m->vr) {
            add_choice(page, &cockpit_choice);
            add_choice(page, &mirror_choice);
            add_choice(page, &distance_choice);
            add(page, "Headset: recenter (Ctrl+R)")->action = MENU_RECENTER;
        }
        break;
    case PAGE_SOUND:
        page->title = "SOUND";
        add_choice(page, &volume_choice);
        break;
    case PAGE_CONTROLS:
        page->title = "CONTROLS";
        add_choice(page, &trigger_choice);
        add_choice(page, &steering_choice);
        add(page, "Gamepad")->value = m->gamepad;
        break;
    }
}

static int *setting(const Menu *m, const Choice *choice)
{
    return (int *)((char *)m->settings + choice->offset);
}

static int choice_index(const Menu *m, const Choice *choice)
{
    int best = 0;
    for (int i = 0; i < choice->count; ++i)
        if (choice->choices[i].value <= *setting(m, choice))
            best = i;
    return best;
}

void menu_slot_path(const Menu *m, int slot, char *path, size_t size)
{
    snprintf(path, size, "%s/slot-%d.state", m->directory, slot);
}

static void push(Menu *m, MenuPage page)
{
    if (m->depth == MENU_DEPTH)
        return;
    int at = 0;
    if (page == PAGE_LOAD || page == PAGE_SAVE) {
        at = m->slot ? m->slot - 1 : 0;
        for (int i = 0; i < SLOT_COUNT; ++i) {
            char path[4096];
            menu_slot_path(m, i + 1, path, sizeof path);
            m->used[i] = state_read_info(path, &m->slots[i]);
        }
    }
    m->replace = 0;
    m->stack[m->depth].page = page;
    m->stack[m->depth++].at = at;
}

void menu_open(Menu *m)
{
    m->depth = 0;
    m->busy = false;
    m->message[0] = '\0';
    push(m, PAGE_MAIN);
}

void menu_done(Menu *m, const char *error)
{
    m->busy = false;
    if (error)
        snprintf(m->message, sizeof m->message, "%s", error);
    else
        m->depth = 0;
}

static MenuAction select_slot(Menu *m, MenuPage page, int slot)
{
    if (page == PAGE_LOAD && !m->used[slot - 1]) {
        snprintf(m->message, sizeof m->message, "This slot is empty.");
        return MENU_NOTHING;
    }
    if (page == PAGE_SAVE && m->used[slot - 1] && m->replace != slot) {
        m->replace = slot;
        snprintf(m->message, sizeof m->message, "Slot %d is in use. Select again to replace it.", slot);
        return MENU_NOTHING;
    }
    m->slot = slot;
    m->busy = true;
    snprintf(m->message, sizeof m->message, "%s", page == PAGE_SAVE ? "Saving..." : "Loading...");
    return page == PAGE_SAVE ? MENU_SAVE : MENU_LOAD;
}

MenuAction menu_key(Menu *m, MenuKey key)
{
    if (!m->depth || m->busy)
        return MENU_NOTHING;
    MenuPage which = m->stack[m->depth - 1].page;
    int *at = &m->stack[m->depth - 1].at;
    Page page;
    make_page(m, which, &page);
    m->message[0] = '\0';
    switch (key) {
    case MENU_UP:
    case MENU_DOWN:
        *at = (*at + (key == MENU_UP ? page.count - 1 : 1)) % page.count;
        m->replace = 0;
        return MENU_NOTHING;
    case MENU_BACK:
        --m->depth;
        return MENU_NOTHING;
    default:
        break;
    }
    const Item *item = &page.items[*at];
    if (item->choice) {
        int count = item->choice->count, step = key == MENU_LEFT ? count - 1 : 1;
        *setting(m, item->choice) =
            item->choice->choices[(choice_index(m, item->choice) + step) % count].value;
        return MENU_CHANGED;
    }
    if (key != MENU_SELECT)
        return MENU_NOTHING;
    if (item->close)
        m->depth = 0;
    else if (item->page >= 0)
        push(m, (MenuPage)item->page);
    else if (item->slot)
        return select_slot(m, which, item->slot);
    return item->action;
}

/* Drawing */

static void fill(Menu *m, int x, int y, int width, int height, uint32_t color)
{
    uint32_t alpha = color >> 24, value = alpha << 24;
    for (int shift = 0; shift < 24; shift += 8)
        value |= ((color >> shift & 0xff) * alpha / 255) << shift;
    for (int j = y; j < y + height; ++j)
        for (int i = x; i < x + width; ++i)
            m->pixels[j * MENU_WIDTH + i] = value;
}

static void print(Menu *m, int x, int y, const char *text, uint32_t color)
{
    for (; *text && x <= MENU_WIDTH - FONT_WIDTH; ++text, x += FONT_WIDTH) {
        int glyph = *text >= 32 && *text < 127 ? *text - 32 : '?' - 32;
        for (int j = 0; j < FONT_HEIGHT; ++j)
            for (int i = 0; i < FONT_WIDTH; ++i)
                if (font_glyphs[glyph * FONT_HEIGHT + j] >> (FONT_WIDTH - 1 - i) & 1)
                    m->pixels[(y + j) * MENU_WIDTH + x + i] = color;
    }
}

void menu_draw(Menu *m)
{
    memset(m->pixels, 0, sizeof m->pixels);
    if (!m->depth)
        return;
    MenuPage which = m->stack[m->depth - 1].page;
    int at = m->stack[m->depth - 1].at;
    Page page;
    make_page(m, which, &page);
    bool slots = which == PAGE_LOAD || which == PAGE_SAVE;
    int height = LINE * (page.count + 5), top = (MENU_HEIGHT - height) / 2;
    int right = LEFT + WIDTH - 10 - (slots ? STATE_PICTURE_WIDTH + 10 : 0);
    fill(m, LEFT, top, WIDTH, height, panel_color);
    fill(m, LEFT, top, WIDTH, TITLE, title_color);
    print(m, LEFT + 10, top + 5, page.title, white);
    for (int i = 0; i < page.count; ++i) {
        const Item *item = &page.items[i];
        int y = top + FIRST + i * LINE;
        if (i == at)
            fill(m, LEFT + 4, y - 2, right - LEFT, LINE, cursor_color);
        print(m, LEFT + 10, y, item->text, i == at ? white : text_color);
        char value[64] = "";
        if (item->choice)
            snprintf(value, sizeof value, "< %s >",
                     item->choice->choices[choice_index(m, item->choice)].text);
        else if (item->value)
            snprintf(value, sizeof value, "%s", item->value);
        print(m, right - (int)strlen(value) * FONT_WIDTH, y, value, i == at ? bright_color : value_color);
    }
    if (slots && m->used[at] && m->slots[at].time) {
        for (int y = 0; y < STATE_PICTURE_HEIGHT; ++y)
            memcpy(m->pixels + (top + FIRST - 2 + y) * MENU_WIDTH + LEFT + WIDTH - 10 - STATE_PICTURE_WIDTH,
                   m->slots[at].picture + y * STATE_PICTURE_WIDTH, STATE_PICTURE_WIDTH * sizeof(uint32_t));
    }
    print(m, LEFT + 10, top + height - 20, *m->message ? m->message : "Arrows, Return, Escape",
          *m->message ? bright_color : hint_color);
}

void menu_draw_list(Menu *m, const char *title, const char *const *lines, int count, int at,
                    const char *hint)
{
    int shown = 0;
    while (count < 0 ? lines[shown] != NULL : shown < count)
        ++shown;
    int height = LINE * (shown + 5), top = (MENU_HEIGHT - height) / 2;
    memset(m->pixels, 0, sizeof m->pixels);
    fill(m, LEFT, top, WIDTH, height, panel_color);
    fill(m, LEFT, top, WIDTH, TITLE, title_color);
    print(m, LEFT + 10, top + 5, title, white);
    for (int i = 0; i < shown; ++i) {
        int y = top + FIRST + i * LINE;
        if (i == at && count > 0)
            fill(m, LEFT + 4, y - 2, WIDTH - 8, LINE, cursor_color);
        print(m, LEFT + 10, y, lines[i], i == at || count < 0 ? white : text_color);
    }
    print(m, LEFT + 10, top + height - 20, hint, hint_color);
}
