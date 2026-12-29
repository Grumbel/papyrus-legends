/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_VIDEO_H
#define PAPYRUS_VIDEO_H

#include <stdbool.h>
#include <stdint.h>

#include <SDL3/SDL.h>

enum {
    VGA_WIDTH = 320,
    VGA_HEIGHT = 200,
    PICTURE_PIXELS = 640 * 480, /* Of the largest mode. */
};

/* A frame of 320x200 or 640x480 color indices. */
typedef struct {
    int width, height;
    uint8_t pixels[PICTURE_PIXELS];
} Picture;

/* Shows indexed frames with OpenGL 3.3 at a 4:3 aspect. 3D views can be
   wider, see display.c. */
typedef struct {
    SDL_Window *window;
    SDL_GLContext context;
    unsigned program, vertex_array, texture;
    int width, height; /* Of the texture. */
    uint32_t colors[256]; /* 0xAABBGGRR */
    unsigned overlay; /* Texture. */
} Video;

/* Without a GL context the program still runs, for unattended tests. */
bool video_open(Video *video, const char *title, bool wide, int samples);
void video_close(Video *video);

/* Converts the 6-bit DAC. */
void video_palette(Video *video, const uint8_t dac[768]);
/* Clears the window and sets the viewport. */
void video_begin(Video *video);
/* Uploads a frame with the current palette. The color key becomes
   transparent unless it is negative. Returns the texture. */
unsigned video_upload(Video *video, const Picture *picture, int key);
/* Draws a frame, leaving out the color key unless it is negative. */
void video_draw(Video *video, const Picture *picture, int key);
/* Uploads premultiplied 0xAABBGGRR pixels for a picture over the frame.
   Returns the texture. */
unsigned video_upload_overlay(Video *video, const uint32_t *pixels, int width, int height);
/* Draws the last one uploaded. */
void video_draw_overlay(Video *video);
void video_end(Video *video);
/* The 4:3 area of the window, in window pixels. */
void video_viewport(const Video *video, int *x, int *y, int *width, int *height);

/* The window's 4:3 area, with the sides if wide is set, or the plain frame
   without OpenGL. Call it before video_end. The caller destroys the surface. */
SDL_Surface *video_read(const Video *video, const Picture *picture, bool wide);
/* Saves the frame as a BMP file. Call it before video_end. */
bool video_save(const Video *video, const Picture *picture, bool wide, const char *path);
/* Compiles and links, or prints the log and returns 0. */
unsigned video_program(const char *vertex, const char *fragment);

#endif
