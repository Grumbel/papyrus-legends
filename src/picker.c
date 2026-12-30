/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "picker.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <SDL3/SDL.h>

#include "game_data.h"
#include "gl.h"
#include "menu.h"
#include "user_dirs.h"
#include "video.h"

enum { MAX_CHOICES = MENU_LINES, DEPTH = 3, MAX_FOLDERS = 2000 };

typedef struct {
    char *directory;
    char text[64];
    bool high;
} Choice;

typedef struct {
    Choice choices[MAX_CHOICES];
    int count;
    int folders; /* Visited. A large tree must not keep the program busy. */
} Search;

char *picker_program(const char *directory)
{
    static const char *const names[] = { "INDYCAR.EXE", "NASCAR2.EXE", "NASCAR.EXE" };
    char *program = NULL;
    DIR *entries = opendir(directory);
    for (size_t i = 0; entries && i < SDL_arraysize(names) && !program; ++i) {
        rewinddir(entries);
        for (struct dirent *entry; !program && (entry = readdir(entries));)
            if (!strcasecmp(entry->d_name, names[i]))
                SDL_asprintf(&program, "%s/%s", directory, entry->d_name);
    }
    if (entries)
        closedir(entries);
    return program;
}

static bool has_file(const char *directory, const char *name)
{
    DIR *entries = opendir(directory);
    bool found = false;
    for (struct dirent *entry; entries && !found && (entry = readdir(entries));)
        found = !strcasecmp(entry->d_name, name);
    if (entries)
        closedir(entries);
    return found;
}

static void add(Search *s, const char *directory, const char *title, bool high)
{
    if (s->count == MAX_CHOICES)
        return;
    Choice *choice = &s->choices[s->count++];
    choice->directory = SDL_strdup(directory);
    choice->high = high;
    snprintf(choice->text, sizeof choice->text, "%s%s", title, high ? ", 640x480" : "");
}

static void add_game(Search *s, const char *directory, const char *program)
{
    for (int i = 0; i < s->count; ++i)
        if (!strcmp(s->choices[i].directory, directory))
            return;
    const char *name = strrchr(program, '/') + 1;
    struct stat info;
    /* The two programs of the same name differ in size, see README.md. */
    bool second = !strcasecmp(name, "INDYCAR.EXE") && !stat(program, &info) && info.st_size > 900000;
    if (!strcasecmp(name, "NASCAR2.EXE")) {
        add(s, directory, "NASCAR Racing 2", false);
    } else if (!strcasecmp(name, "NASCAR.EXE")) {
        add(s, directory, "NASCAR Racing", false);
        if (has_file(directory, "HCOPY.PCX"))
            add(s, directory, "NASCAR Racing", true);
    } else {
        add(s, directory, second ? "IndyCar Racing II" : "IndyCar Racing", false);
        if (second)
            add(s, directory, "IndyCar Racing II", true);
    }
}

static void search(Search *s, const char *directory, int depth)
{
    if (++s->folders > MAX_FOLDERS)
        return;
    char *program = picker_program(directory);
    if (program) {
        add_game(s, directory, program);
        SDL_free(program);
        return;
    }
    DIR *entries = depth ? opendir(directory) : NULL;
    for (struct dirent *entry; entries && (entry = readdir(entries));) {
        struct stat info;
        char *path;
        if (entry->d_name[0] == '.' || SDL_asprintf(&path, "%s/%s", directory, entry->d_name) < 0)
            continue;
        if (!stat(path, &info) && S_ISDIR(info.st_mode))
            search(s, path, depth - 1);
        SDL_free(path);
    }
    if (entries)
        closedir(entries);
}

static int by_text(const void *a, const void *b)
{
    const Choice *x = a, *y = b;
    int order = strcmp(x->text, y->text);
    return order ? order : strcmp(x->directory, y->directory);
}

/* Returns the chosen line, or -1. */
static int show(const char *title, const char *const *lines, int count, const char *hint, bool fullscreen)
{
    static Menu menu;
    static Video video;
    int at = 0, chosen = -1, stick = 0;
    SDL_Gamepad *pads[8] = { 0 };
    bool open = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD) &&
                video_open(&video, "Papyrus Legends", false, 0);
    if (!open)
        fprintf(stderr, "papyrus-legends: %s\n", SDL_GetError());
    if (open && fullscreen)
        SDL_SetWindowFullscreen(video.window, true);
    while (open) {
        SDL_Event event;
        int step = 0;
        bool take = false;
        while (SDL_PollEvent(&event)) {
            switch (event.type) {
            case SDL_EVENT_QUIT:
                open = false;
                break;
            case SDL_EVENT_KEY_DOWN:
                switch (event.key.scancode) {
                case SDL_SCANCODE_UP: case SDL_SCANCODE_KP_8: step = -1; break;
                case SDL_SCANCODE_DOWN: case SDL_SCANCODE_KP_2: step = 1; break;
                case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE:
                    take = !event.key.repeat;
                    break;
                case SDL_SCANCODE_ESCAPE: open = false; break;
                default: break;
                }
                break;
            case SDL_EVENT_GAMEPAD_ADDED:
                for (size_t i = 0; i < SDL_arraysize(pads); ++i)
                    if (!pads[i]) {
                        pads[i] = SDL_OpenGamepad(event.gdevice.which);
                        break;
                    }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                switch (event.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_DPAD_UP: step = -1; break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN: step = 1; break;
                case SDL_GAMEPAD_BUTTON_SOUTH: case SDL_GAMEPAD_BUTTON_START: take = true; break;
                case SDL_GAMEPAD_BUTTON_EAST: open = false; break;
                default: break;
                }
                break;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                if (event.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTY)
                    break;
                if (SDL_abs(event.gaxis.value) < 12000) {
                    stick = 0;
                } else if (SDL_abs(event.gaxis.value) > 20000 && !stick) {
                    stick = event.gaxis.value < 0 ? -1 : 1;
                    step = stick;
                }
                break;
            }
            if (step && count)
                at = (at + step + count) % count;
            step = 0;
            if (take) {
                chosen = count ? at : -1;
                open = false;
            }
            take = false;
        }
        video_begin(&video);
        menu_draw_list(&menu, title, lines, count ? count : -1, at, hint);
        video_upload_overlay(&video, menu.pixels, MENU_WIDTH, MENU_HEIGHT);
        video_draw_overlay(&video);
        video_end(&video);
        SDL_Delay(10);
    }
    for (size_t i = 0; i < SDL_arraysize(pads); ++i)
        SDL_CloseGamepad(pads[i]);
    video_close(&video);
    video = (Video){ 0 };
    return chosen;
}

static void forget(Search *s)
{
    while (s->count)
        SDL_free(s->choices[--s->count].directory);
    s->folders = 0;
}

static bool has_game(const char *directory, void *user)
{
    Search *s = user;
    forget(s);
    search(s, directory, DEPTH);
    return s->count;
}

char *picker_choose(bool *high, bool fullscreen)
{
    static Search s;
    const char *base = SDL_GetBasePath();
    search(&s, ".", DEPTH);
    if (base) {
        char *directory = SDL_strdup(base);
        size_t length = strlen(directory);
        while (length > 1 && (directory[length - 1] == '/' || directory[length - 1] == '\\'))
            directory[--length] = '\0';
        /* The same games again would have other paths. */
        if (!s.count)
            search(&s, directory, DEPTH);
        SDL_free(directory);
    }
#ifndef PAPYRUS_GLES /* Handhelds have no dialog for files. The window below says where to put a game. */
    if (!s.count) {
        const GameData wanted = {
            .title = "Papyrus Legends",
            .expected = "Choose the directory of IndyCar Racing, IndyCar Racing II, NASCAR Racing or "
                        "NASCAR Racing 2, or one that has several of them.",
            .variable = "PAPYRUS_LEGENDS_DATA",
            .settings = user_dir(USER_CONFIG),
            .key = "games",
            .several = true,
            .fullscreen = fullscreen,
            .valid = has_game,
            .user = &s,
        };
        char *found = game_data_find(&wanted, NULL, true);
        if (!found)
            return NULL;
        has_game(found, &s);
        SDL_free(found);
    }
#endif
    SDL_qsort(s.choices, (size_t)s.count, sizeof *s.choices, by_text);

    int chosen = 0;
    if (!s.count) {
        static const char *const lines[] = {
            "No game found.", "",
            "Copy the folder of IndyCar Racing, IndyCar",
            "Racing II, NASCAR Racing or NASCAR Racing 2",
            "next to this program, or give its path on",
            "the command line.",
            NULL,
        };
        fprintf(stderr, "papyrus-legends: no INDYCAR.EXE, NASCAR.EXE or NASCAR2.EXE here or next to the program\n");
        chosen = show("PAPYRUS LEGENDS", lines, 0, "Return, Escape: quit", fullscreen);
    } else if (s.count > 1) {
        const char *lines[MAX_CHOICES];
        for (int i = 0; i < s.count; ++i)
            lines[i] = s.choices[i].text;
        chosen = show("PAPYRUS LEGENDS", lines, s.count, "Arrows, Return, Escape", fullscreen);
    }
    char *directory = NULL;
    for (int i = 0; i < s.count; ++i) {
        if (i == chosen) {
            directory = s.choices[i].directory;
            *high = s.choices[i].high;
        } else {
            SDL_free(s.choices[i].directory);
        }
    }
    return directory;
}
