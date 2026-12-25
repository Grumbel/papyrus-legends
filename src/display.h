/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#ifndef INDY_DISPLAY_H
#define INDY_DISPLAY_H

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
    bool still; /* Without motion between the game's frames. */
    /* The picture for the virtual screen in the headset. */
    unsigned screen_texture, screen_buffer, sample_buffer, sample_storage;
} Display;

/* Without OpenGL the program still runs. Fails if VR was asked for and is
   not available. */
bool display_open(Display *d, VrMode vr);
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
