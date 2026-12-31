#pragma once
// Stands in for GLEW on the Quest: OpenGL ES 3.2 has nearly everything the renderers use
#define GL_GLEXT_PROTOTYPES
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include <string.h>
typedef double GLdouble;
typedef double GLclampd;
#define GL_FRAMEBUFFER_SRGB 0x8DB9
// Only the Model 1 renderer's texture uploads use these, and it is not used on the Quest
#define GL_BGRA 0x80E1
#define GL_UNSIGNED_INT_8_8_8_8_REV 0x8367
static inline void glDrawBuffer(GLenum buffer) { glDrawBuffers(1, &buffer); }
