#ifndef CHIMERA_SDL3_OPENGL_SHIM_H
#define CHIMERA_SDL3_OPENGL_SHIM_H
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES 1
#endif
#ifndef APIENTRY
#define APIENTRY
#endif
#ifndef APIENTRYP
#define APIENTRYP APIENTRY *
#endif
#if defined(BOXEDWINE_OPENGL_CHIMERA) && !defined(CHIMERA_STATIC_OSMESA)
#include <glad/gl.h>
#else
#include <GL/gl.h>
#include <GL/glext.h>
#endif
#endif
