/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_DISPLAY_H
#define PAPYRUS_DISPLAY_H

#include "cockpit.h"
#include "menu.h"
#include "render.h"
#include "scene.h"
#include "video.h"
#include "vr.h"

typedef enum { VR_OFF, VR_HEADSET, VR_SIMULATED } VrMode;

/* Shows scenes in the window and in a headset. */
typedef struct {
    Video video;
    Renderer renderer;
    bool has_renderer;
    Vr *vr;
    const Settings *settings;
    /* The picture for the virtual screen in the headset. */
    unsigned screen_texture, screen_buffer, sample_buffer, sample_storage;

    /* The 3D cockpit. */
    bool has_cockpit;
    Cockpit cockpit;
    double light; /* Dark while the game fades. */
    unsigned panel_texture, mirror_textures[2], mirror_buffers[2];
    uint8_t panel[PANEL_PIXELS]; /* What the texture shows. */
    uint32_t panel_colors[256];
    int panel_width, panel_zoom;
    int mirror_divide[2]; /* Of the size of the textures. */
    bool small;           /* The window, so less detail is enough. */
    unsigned pictures;
    bool drawing; /* The last picture is not shown yet. */
    struct __GLsync *fence; /* After it. */
    uint64_t cockpit_time; /* Of the scene that the cockpit was prepared for. */
    bool cockpit_small;
    uint64_t text_time; /* The same for the text. */
    bool has_text;
} Display;

/* Without OpenGL the program still runs. Fails if VR was asked for and is
   not available. */
bool display_open(Display *d, const char *title, VrMode vr, const Settings *settings);
/* Goes on in the window. */
void display_end_vr(Display *d);
void display_close(Display *d);

/* Waits for the headset, if there is one, takes the newest scene and draws
   it. Returns false if there is nothing to show yet. The menu may be NULL. */
bool display_draw(Display *d, SceneCapture *capture, Menu *menu);
/* A small copy of the picture. Call it like display_save. */
void display_picture(Display *d, const SceneCapture *capture,
                     uint32_t pixels[STATE_PICTURE_WIDTH * STATE_PICTURE_HEIGHT]);
/* Saves the window's picture. Call it between display_draw and display_end. */
bool display_save(Display *d, const SceneCapture *capture, const char *path);
void display_end(Display *d);

#endif
