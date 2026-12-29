/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_GL_H
#define PAPYRUS_GL_H

/* OpenGL 3.3, or OpenGL ES 3.0 with PAPYRUS_GLES, of which WebGL 2 is a
   version. The functions come from the driver that SDL loaded, so the
   program links to no OpenGL library. */

#include <stdbool.h>

#ifdef __EMSCRIPTEN__

#include <GLES3/gl3.h>

static inline bool gl_load(void)
{
    return true;
}

#else

#define GL_GLEXT_PROTOTYPES /* Only for the types. */
#ifdef PAPYRUS_GLES
#include <GLES3/gl3.h>
#else
#include <SDL3/SDL_opengl.h>
#endif

/* Names that windows.h takes, which SDL's header includes on Windows. */
#undef near
#undef far
#undef OPAQUE
#undef TRANSPARENT

/* Needs a current context. */
bool gl_load(void);

#define GL_FUNCTIONS(X) \
    X(glActiveTexture) \
    X(glAttachShader) \
    X(glBindBuffer) \
    X(glBindFramebuffer) \
    X(glBindRenderbuffer) \
    X(glBindTexture) \
    X(glBindVertexArray) \
    X(glBlendFunc) \
    X(glBlitFramebuffer) \
    X(glBufferData) \
    X(glCheckFramebufferStatus) \
    X(glClear) \
    X(glClearColor) \
    X(glColorMask) \
    X(glCompileShader) \
    X(glCreateProgram) \
    X(glCreateShader) \
    X(glDeleteFramebuffers) \
    X(glDeleteProgram) \
    X(glDeleteRenderbuffers) \
    X(glDeleteShader) \
    X(glDeleteSync) \
    X(glDeleteTextures) \
    X(glDepthFunc) \
    X(glDisable) \
    X(glDrawArrays) \
    X(glDrawElements) \
    X(glEnable) \
    X(glEnableVertexAttribArray) \
    X(glFenceSync) \
    X(glFlush) \
    X(glFramebufferRenderbuffer) \
    X(glFramebufferTexture2D) \
    X(glGenBuffers) \
    X(glGenerateMipmap) \
    X(glGenFramebuffers) \
    X(glGenRenderbuffers) \
    X(glGenTextures) \
    X(glGenVertexArrays) \
    X(glGetError) \
    X(glGetIntegerv) \
    X(glGetProgramInfoLog) \
    X(glGetProgramiv) \
    X(glGetShaderInfoLog) \
    X(glGetShaderiv) \
    X(glGetString) \
    X(glGetUniformLocation) \
    X(glLinkProgram) \
    X(glMapBufferRange) \
    X(glPixelStorei) \
    X(glReadPixels) \
    X(glRenderbufferStorage) \
    X(glRenderbufferStorageMultisample) \
    X(glShaderSource) \
    X(glTexImage2D) \
    X(glTexImage3D) \
    X(glTexParameterf) \
    X(glTexParameteri) \
    X(glTexSubImage2D) \
    X(glTexSubImage3D) \
    X(glUniform1f) \
    X(glUniform1i) \
    X(glUniform4fv) \
    X(glUnmapBuffer) \
    X(glUseProgram) \
    X(glVertexAttribPointer) \
    X(glViewport)

#define GL_DECLARE(name) extern __typeof__(name) *papyrus_##name;
GL_FUNCTIONS(GL_DECLARE)
#undef GL_DECLARE

#ifndef GL_LOADER
#define glActiveTexture papyrus_glActiveTexture
#define glAttachShader papyrus_glAttachShader
#define glBindBuffer papyrus_glBindBuffer
#define glBindFramebuffer papyrus_glBindFramebuffer
#define glBindRenderbuffer papyrus_glBindRenderbuffer
#define glBindTexture papyrus_glBindTexture
#define glBindVertexArray papyrus_glBindVertexArray
#define glBlendFunc papyrus_glBlendFunc
#define glBlitFramebuffer papyrus_glBlitFramebuffer
#define glBufferData papyrus_glBufferData
#define glCheckFramebufferStatus papyrus_glCheckFramebufferStatus
#define glClear papyrus_glClear
#define glClearColor papyrus_glClearColor
#define glColorMask papyrus_glColorMask
#define glCompileShader papyrus_glCompileShader
#define glCreateProgram papyrus_glCreateProgram
#define glCreateShader papyrus_glCreateShader
#define glDeleteFramebuffers papyrus_glDeleteFramebuffers
#define glDeleteProgram papyrus_glDeleteProgram
#define glDeleteRenderbuffers papyrus_glDeleteRenderbuffers
#define glDeleteShader papyrus_glDeleteShader
#define glDeleteSync papyrus_glDeleteSync
#define glDeleteTextures papyrus_glDeleteTextures
#define glDepthFunc papyrus_glDepthFunc
#define glDisable papyrus_glDisable
#define glDrawArrays papyrus_glDrawArrays
#define glDrawElements papyrus_glDrawElements
#define glEnable papyrus_glEnable
#define glEnableVertexAttribArray papyrus_glEnableVertexAttribArray
#define glFenceSync papyrus_glFenceSync
#define glFlush papyrus_glFlush
#define glFramebufferRenderbuffer papyrus_glFramebufferRenderbuffer
#define glFramebufferTexture2D papyrus_glFramebufferTexture2D
#define glGenBuffers papyrus_glGenBuffers
#define glGenerateMipmap papyrus_glGenerateMipmap
#define glGenFramebuffers papyrus_glGenFramebuffers
#define glGenRenderbuffers papyrus_glGenRenderbuffers
#define glGenTextures papyrus_glGenTextures
#define glGenVertexArrays papyrus_glGenVertexArrays
#define glGetError papyrus_glGetError
#define glGetIntegerv papyrus_glGetIntegerv
#define glGetProgramInfoLog papyrus_glGetProgramInfoLog
#define glGetProgramiv papyrus_glGetProgramiv
#define glGetShaderInfoLog papyrus_glGetShaderInfoLog
#define glGetShaderiv papyrus_glGetShaderiv
#define glGetString papyrus_glGetString
#define glGetUniformLocation papyrus_glGetUniformLocation
#define glLinkProgram papyrus_glLinkProgram
#define glMapBufferRange papyrus_glMapBufferRange
#define glPixelStorei papyrus_glPixelStorei
#define glReadPixels papyrus_glReadPixels
#define glRenderbufferStorage papyrus_glRenderbufferStorage
#define glRenderbufferStorageMultisample papyrus_glRenderbufferStorageMultisample
#define glShaderSource papyrus_glShaderSource
#define glTexImage2D papyrus_glTexImage2D
#define glTexImage3D papyrus_glTexImage3D
#define glTexParameterf papyrus_glTexParameterf
#define glTexParameteri papyrus_glTexParameteri
#define glTexSubImage2D papyrus_glTexSubImage2D
#define glTexSubImage3D papyrus_glTexSubImage3D
#define glUniform1f papyrus_glUniform1f
#define glUniform1i papyrus_glUniform1i
#define glUniform4fv papyrus_glUniform4fv
#define glUnmapBuffer papyrus_glUnmapBuffer
#define glUseProgram papyrus_glUseProgram
#define glVertexAttribPointer papyrus_glVertexAttribPointer
#define glViewport papyrus_glViewport
#endif

#endif

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84fe
#endif

#endif
