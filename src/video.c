/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "video.h"

#include <stdlib.h>

#include "app_icon.h"
#include "gl.h"
#include "startup_report.h"

static const char vertex_source[] =
    "#version 330 core\n"
    "out vec2 uv;\n"
    "void main() {\n"
    "    vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1);\n"
    "    uv = vec2(p.x, 1.0 - p.y);\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char fragment_source[] =
    "#version 330 core\n"
    "in vec2 uv;\n"
    "out vec4 color;\n"
    "uniform sampler2D frame;\n"
    "void main() { color = texture(frame, uv); }\n";

static GLuint compile(GLenum type, const char *source)
{
    GLuint shader = glCreateShader(type);
#ifdef PAPYRUS_GLES
    /* The shaders are valid in both languages after the first line. */
    const char *parts[2] = { "#version 300 es\nprecision highp float;\nprecision highp sampler2DArray;\n", strchr(source, '\n') + 1 };
    glShaderSource(shader, 2, parts, NULL);
#else
    glShaderSource(shader, 1, &source, NULL);
#endif
    glCompileShader(shader);
    GLint ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Shader: %s", log);
    }
    return shader;
}

unsigned video_program(const char *vertex, const char *fragment)
{
    GLuint program = glCreateProgram();
    GLuint shaders[2] = { compile(GL_VERTEX_SHADER, vertex), compile(GL_FRAGMENT_SHADER, fragment) };
    for (int i = 0; i < 2; ++i) {
        glAttachShader(program, shaders[i]);
        glDeleteShader(shaders[i]);
    }
    glLinkProgram(program);
    GLint ok;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Program: %s", log);
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

bool video_open(Video *v, const char *title, bool wide, int samples)
{
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
#ifdef PAPYRUS_GLES
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    /* A web page would show through the picture. */
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, samples > 0);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, samples);
    v->window = SDL_CreateWindow(title, wide ? 1280 : 960, 720,
                                 SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (v->window)
        v->context = SDL_GL_CreateContext(v->window);
    if (!v->context && samples) {
        /* Not every display has multisampling. */
        SDL_DestroyWindow(v->window);
        return video_open(v, title, wide, 0);
    }
    if (!v->context) {
        SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "OpenGL: %s", SDL_GetError());
        return false;
    }
    app_icon_set(v->window);
#ifndef __EMSCRIPTEN__ /* The browser sets the pace. */
    SDL_GL_SetSwapInterval(1);
#endif
    report_video(v->window);
    if (!gl_load())
        return false;
    v->program = video_program(vertex_source, fragment_source);
    if (!v->program)
        return false;
    glGenVertexArrays(1, &v->vertex_array);
    glGenTextures(1, &v->texture);
    glBindTexture(GL_TEXTURE_2D, v->texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return true;
}

void video_close(Video *v)
{
    if (v->context)
        SDL_GL_DestroyContext(v->context);
    if (v->window)
        SDL_DestroyWindow(v->window);
}

void video_palette(Video *v, const uint8_t dac[768])
{
    for (int i = 0; i < 256; ++i) {
        uint32_t color = 0xff000000;
        for (int c = 0; c < 3; ++c) {
            uint32_t value = dac[3 * i + c] & 63;
            color |= (value << 2 | value >> 4) << (8 * c);
        }
        v->colors[i] = color;
    }
}

void video_viewport(const Video *v, int *x, int *y, int *width, int *height)
{
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(v->window, &w, &h);
    *width = SDL_min(w, h * 4 / 3);
    *height = SDL_min(h, w * 3 / 4);
    *x = (w - *width) / 2;
    *y = (h - *height) / 2;
}

void video_begin(Video *v)
{
    int x, y, width, height;
    video_viewport(v, &x, &y, &width, &height);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
#ifndef PAPYRUS_GLES /* Always on. */
    glEnable(GL_MULTISAMPLE);
#endif
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glViewport(x, y, width, height);
}

unsigned video_upload(Video *v, const Picture *picture, int key)
{
    static uint32_t pixels[PICTURE_PIXELS];
    static uint8_t shown[PICTURE_PIXELS];
    static uint32_t colors[256];
    static int shown_key;
    int width = picture->width, height = picture->height;
    bool fresh = width != v->width || height != v->height;
    int first = 0, last = height;
    /* Most of a picture is often the same as before. */
    if (!fresh && key == shown_key && !memcmp(colors, v->colors, sizeof colors)) {
        size_t row = (size_t)width;
        while (first < last && !memcmp(shown + row * (size_t)first, picture->pixels + row * (size_t)first, row))
            ++first;
        while (first < last && !memcmp(shown + row * (size_t)(last - 1),
                                       picture->pixels + row * (size_t)(last - 1), row))
            --last;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, v->texture);
    if (first == last)
        return v->texture;
    for (int i = first * width; i < last * width; ++i)
        pixels[i] = picture->pixels[i] == key ? 0 : v->colors[picture->pixels[i]];
    if (fresh)
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    else
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, first, width, last - first, GL_RGBA, GL_UNSIGNED_BYTE,
                        pixels + first * width);
    memcpy(shown + first * width, picture->pixels + first * width, (size_t)((last - first) * width));
    memcpy(colors, v->colors, sizeof colors);
    shown_key = key;
    v->width = width;
    v->height = height;
    return v->texture;
}

static void draw_texture(Video *v)
{
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(v->program);
    glBindVertexArray(v->vertex_array);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void video_draw(Video *v, const Picture *picture, int key)
{
    video_upload(v, picture, key);
    draw_texture(v);
}

unsigned video_upload_overlay(Video *v, const uint32_t *pixels, int width, int height)
{
    if (!v->overlay)
        glGenTextures(1, &v->overlay);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, v->overlay);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return v->overlay;
}

void video_draw_overlay(Video *v)
{
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, v->overlay);
    draw_texture(v);
}

void video_end(Video *v)
{
    SDL_GL_SwapWindow(v->window);
}

SDL_Surface *video_read(const Video *v, const Picture *picture, bool wide)
{
    int left = 0, top = 0, width = picture->width, height = picture->height;
    if (v->program)
        video_viewport(v, &left, &top, &width, &height);
    if (v->program && wide) {
        width += 2 * left;
        left = 0;
    }
    SDL_Surface *surface = SDL_CreateSurface(width, height, SDL_PIXELFORMAT_XBGR8888);
    if (!surface)
        return NULL;
    if (v->program) {
        glPixelStorei(GL_PACK_ROW_LENGTH, surface->pitch / 4);
        glReadPixels(left, top, width, height, GL_RGBA, GL_UNSIGNED_BYTE, surface->pixels);
        glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        SDL_FlipSurface(surface, SDL_FLIP_VERTICAL);
    }
    for (int y = 0; y < picture->height && !v->program; ++y) {
        uint32_t *row = (uint32_t *)((uint8_t *)surface->pixels + y * surface->pitch);
        for (int x = 0; x < width; ++x)
            row[x] = v->colors[picture->pixels[y * width + x]];
    }
    return surface;
}

bool video_save(const Video *v, const Picture *picture, bool wide, const char *path)
{
    SDL_Surface *surface = video_read(v, picture, wide);
    if (!surface)
        return false;
    bool ok = SDL_SaveBMP(surface, path);
    SDL_DestroySurface(surface);
    return ok;
}
