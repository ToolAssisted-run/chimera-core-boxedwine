/* Chimera GPU-bridge KOpenGL backend for BoxedWine.
 * Routes guest OpenGL / WineD3D calls across miniBox's compatibility-profile
 * GPU bridge into a per-context offscreen FBO and reads back BGRA frames on
 * swap into BoxedWine's XDrawable.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CHIMERA_BOXEDWINE_GL_BRIDGE_H
#define CHIMERA_BOXEDWINE_GL_BRIDGE_H

#include <cstdint>
#include <functional>
#include <memory>

class KOpenGL;
typedef std::shared_ptr<KOpenGL> KOpenGLPtr;
class GLPixelFormat;
typedef std::shared_ptr<GLPixelFormat> GLPixelFormatPtr;

bool chimeraBridgeGlInstall(uint64_t fn);
bool chimeraBridgeGlIsReady();
KOpenGLPtr chimeraBridgeGlCreate();
void chimeraBridgeGlIterateFormats(std::function<void(const GLPixelFormatPtr& format)> callback);
bool chimeraBridgeGlExtensionAllowed(const char* ext, bool (*isProcAvailable)(const char*));

#endif
