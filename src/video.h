/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#ifndef INDY_VIDEO_H
#define INDY_VIDEO_H

#include <stdbool.h>
#include <stdint.h>

#include <SDL3/SDL.h>

enum { VGA_WIDTH = 320, VGA_HEIGHT = 200, VGA_PIXELS = VGA_WIDTH * VGA_HEIGHT };

/* Shows the 320x200 indexed frame with OpenGL 3.3 at a 4:3 aspect. */
typedef struct {
    SDL_Window *window;
    SDL_GLContext context;
    unsigned program, vertex_array, texture;
    uint32_t colors[256]; /* 0xAABBGGRR */
    unsigned overlay; /* Texture. */
} Video;

/* Without a GL context the program still runs, for unattended tests. */
bool video_open(Video *video, int samples);
void video_close(Video *video);

/* Converts the 6-bit DAC. */
void video_palette(Video *video, const uint8_t dac[768]);
/* Clears the window and sets the viewport. */
void video_begin(Video *video);
/* Uploads indices with the current palette. The color key becomes
   transparent unless it is negative. Returns the texture. */
unsigned video_upload(Video *video, const uint8_t *indices, int key);
/* Draws indices, leaving out the color key unless it is negative. */
void video_draw(Video *video, const uint8_t *indices, int key);
/* Uploads premultiplied 0xAABBGGRR pixels for a picture over the frame.
   Returns the texture. */
unsigned video_upload_overlay(Video *video, const uint32_t *pixels, int width, int height);
/* Draws the last one uploaded. */
void video_draw_overlay(Video *video);
void video_end(Video *video);
/* The 4:3 area of the window, in window pixels. */
void video_viewport(const Video *video, int *x, int *y, int *width, int *height);

/* The window's 4:3 area, or the plain frame without OpenGL. Call it before
   video_end. The caller destroys the surface. */
SDL_Surface *video_read(const Video *video, const uint8_t *indices);
/* Saves the frame as a BMP file. Call it before video_end. */
bool video_save(const Video *video, const uint8_t *indices, const char *path);
/* Compiles and links, or prints the log and returns 0. */
unsigned video_program(const char *vertex, const char *fragment);

#endif
