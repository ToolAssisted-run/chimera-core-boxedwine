/* Chimera GPU-bridge KOpenGL backend for BoxedWine.
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "boxedwine.h"

#ifdef BOXEDWINE_OPENGL_CHIMERA
#include "chimera-gl-bridge.h"
#include "chimera-gl-compat.h"
#include <SDL3/SDL_opengl.h>
#include "../extern/boxedwine/source/opengl/glcommon.h"
#include "../extern/boxedwine/source/x11/x11.h"
#include "knativesystem.h"
#include "kopengl.h"
#include "pixelformat.h"
#include "gl-bridge.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER 0x8CA8
#endif
#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#endif
#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_DRAW_FRAMEBUFFER_BINDING
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_READ_FRAMEBUFFER_BINDING
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#endif
#ifndef GL_RENDERBUFFER
#define GL_RENDERBUFFER 0x8D41
#endif
#ifndef GL_RENDERBUFFER_BINDING
#define GL_RENDERBUFFER_BINDING 0x8CA7
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#endif
#ifndef GL_DEPTH_ATTACHMENT
#define GL_DEPTH_ATTACHMENT 0x8D00
#endif
#ifndef GL_DEPTH_STENCIL_ATTACHMENT
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#endif
#ifndef GL_DEPTH24_STENCIL8
#define GL_DEPTH24_STENCIL8 0x88F0
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
#ifndef GL_PIXEL_PACK_BUFFER
#define GL_PIXEL_PACK_BUFFER 0x88EB
#endif
#ifndef GL_PIXEL_PACK_BUFFER_BINDING
#define GL_PIXEL_PACK_BUFFER_BINDING 0x88ED
#endif
#ifndef GL_DRAW_BUFFER0
#define GL_DRAW_BUFFER0 0x8825
#endif
#ifndef GL_BGRA
#define GL_BGRA 0x80E1
#endif

extern void glExtensionsLoaded();

namespace {

static bool g_bridgeInstalled = false;
static bool g_loggedGlInfo = false;

typedef void (OPENGL_CALL_TYPE* fn_glFinish)();
typedef void (OPENGL_CALL_TYPE* fn_glFlush)();
typedef void (OPENGL_CALL_TYPE* fn_glBindFramebuffer)(GLenum, GLuint);
typedef void (OPENGL_CALL_TYPE* fn_glDeleteFramebuffers)(GLsizei, const GLuint*);
typedef void (OPENGL_CALL_TYPE* fn_glGenFramebuffers)(GLsizei, GLuint*);
typedef void (OPENGL_CALL_TYPE* fn_glGenRenderbuffers)(GLsizei, GLuint*);
typedef void (OPENGL_CALL_TYPE* fn_glDeleteRenderbuffers)(GLsizei, const GLuint*);
typedef void (OPENGL_CALL_TYPE* fn_glBindRenderbuffer)(GLenum, GLuint);
typedef void (OPENGL_CALL_TYPE* fn_glRenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
typedef void (OPENGL_CALL_TYPE* fn_glFramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
typedef GLenum (OPENGL_CALL_TYPE* fn_glCheckFramebufferStatus)(GLenum);
typedef void (OPENGL_CALL_TYPE* fn_glDrawBuffer)(GLenum);
typedef void (OPENGL_CALL_TYPE* fn_glDrawBuffers)(GLsizei, const GLenum*);
typedef void (OPENGL_CALL_TYPE* fn_glReadBuffer)(GLenum);
typedef void (OPENGL_CALL_TYPE* fn_glGetIntegerv)(GLenum, GLint*);
typedef void (OPENGL_CALL_TYPE* fn_glReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, GLvoid*);
typedef void (OPENGL_CALL_TYPE* fn_glPixelStorei)(GLenum, GLint);
typedef void (OPENGL_CALL_TYPE* fn_glBindBuffer)(GLenum, GLuint);
typedef void (OPENGL_CALL_TYPE* fn_glViewport)(GLint, GLint, GLsizei, GLsizei);
typedef void (OPENGL_CALL_TYPE* fn_glScissor)(GLint, GLint, GLsizei, GLsizei);
typedef const GLubyte* (OPENGL_CALL_TYPE* fn_glGetString)(GLenum);
typedef GLboolean (OPENGL_CALL_TYPE* fn_glIsEnabled)(GLenum);
typedef void (OPENGL_CALL_TYPE* fn_glEnable)(GLenum);
typedef void (OPENGL_CALL_TYPE* fn_glDisable)(GLenum);
typedef void (OPENGL_CALL_TYPE* fn_glClearColor)(GLclampf, GLclampf, GLclampf, GLclampf);
typedef void (OPENGL_CALL_TYPE* fn_glClear)(GLbitfield);
typedef void (OPENGL_CALL_TYPE* fn_glGetFloatv)(GLenum, GLfloat*);
typedef void (OPENGL_CALL_TYPE* fn_glGetBooleanv)(GLenum, GLboolean*);
typedef void (OPENGL_CALL_TYPE* fn_glColorMask)(GLboolean, GLboolean, GLboolean, GLboolean);

static fn_glFinish real_glFinish = nullptr;
static fn_glFlush real_glFlush = nullptr;
static fn_glBindFramebuffer real_glBindFramebuffer = nullptr;
static fn_glBindFramebuffer real_glBindFramebufferEXT = nullptr;
static fn_glDeleteFramebuffers real_glDeleteFramebuffers = nullptr;
static fn_glDeleteFramebuffers real_glDeleteFramebuffersEXT = nullptr;
static fn_glGenFramebuffers real_glGenFramebuffers = nullptr;
static fn_glGenRenderbuffers real_glGenRenderbuffers = nullptr;
static fn_glDeleteRenderbuffers real_glDeleteRenderbuffers = nullptr;
static fn_glBindRenderbuffer real_glBindRenderbuffer = nullptr;
static fn_glRenderbufferStorage real_glRenderbufferStorage = nullptr;
static fn_glFramebufferRenderbuffer real_glFramebufferRenderbuffer = nullptr;
static fn_glCheckFramebufferStatus real_glCheckFramebufferStatus = nullptr;
static fn_glDrawBuffer real_glDrawBuffer = nullptr;
static fn_glDrawBuffers real_glDrawBuffers = nullptr;
static fn_glDrawBuffers real_glDrawBuffersARB = nullptr;
static fn_glReadBuffer real_glReadBuffer = nullptr;
static fn_glGetIntegerv real_glGetIntegerv = nullptr;
static fn_glReadPixels real_glReadPixels = nullptr;
static fn_glPixelStorei real_glPixelStorei = nullptr;
static fn_glBindBuffer real_glBindBuffer = nullptr;
static fn_glViewport real_glViewport = nullptr;
static fn_glScissor real_glScissor = nullptr;
static fn_glGetString real_glGetString = nullptr;
static fn_glIsEnabled real_glIsEnabled = nullptr;
static fn_glEnable real_glEnable = nullptr;
static fn_glDisable real_glDisable = nullptr;
static fn_glClearColor real_glClearColor = nullptr;
static fn_glClear real_glClear = nullptr;
static fn_glGetFloatv real_glGetFloatv = nullptr;
static fn_glGetBooleanv real_glGetBooleanv = nullptr;
static fn_glColorMask real_glColorMask = nullptr;

class ChimeraBridgeContext {
public:
	XDrawablePtr drawable;
	U32 width = 0;
	U32 height = 0;
	bool doubleBuffered = true;
	bool firstMakeCurrent = true;

	GLuint defaultFbo = 0;
	GLuint colorRbo = 0;
	GLuint depthStencilRbo = 0;
	uint64_t fboHostContextId = 0;

	GLuint guestDrawFbo = 0;
	GLuint guestReadFbo = 0;
	GLenum guestDrawBuf = GL_BACK;
	GLenum guestReadBuf = GL_BACK;
	std::vector<uint8_t> readbackBuf;
};

typedef std::shared_ptr<ChimeraBridgeContext> ChimeraBridgeContextPtr;

static BHashTable<U32, GLPixelFormatPtr> g_formatsById;
static std::vector<GLPixelFormatPtr> g_formats;

static void addBridgeDoubleBuffer(U32 nativeId, U32 rBits, U32 rShift, U32 gBits, U32 gShift, U32 bBits, U32 bShift, U32 aBits, U32 aShift, U32 depth, U32 bitsPerPixel, U32 depthBuffers, U32 stencil, U32 accum, bool doubleBuffer) {
	GLPixelFormatPtr format = std::make_shared<GLPixelFormat>();
	format->id = (U32)(g_formats.size()) | PIXEL_FORMAT_NATIVE_INDEX_MASK;
	format->nativeId = nativeId;
	format->depth = depth;
	format->bitsPerPixel = bitsPerPixel;
	format->pf.nSize = sizeof(PixelFormat);
	format->pf.nVersion = 1;
	format->pf.dwFlags = K_PFD_SUPPORT_OPENGL | K_PFD_DRAW_TO_WINDOW | K_PFD_DRAW_TO_BITMAP;
	if (doubleBuffer) {
		format->pf.dwFlags |= K_PFD_DOUBLEBUFFER;
	}
	format->pf.iPixelType = (bitsPerPixel > 8) ? K_PFD_TYPE_RGBA : K_PFD_TYPE_COLORINDEX;
	format->pf.cColorBits = (U8)bitsPerPixel;
	format->pf.cRedBits = (U8)rBits;
	format->pf.cRedShift = (U8)rShift;
	format->pf.cGreenBits = (U8)gBits;
	format->pf.cGreenShift = (U8)gShift;
	format->pf.cBlueBits = (U8)bBits;
	format->pf.cBlueShift = (U8)bShift;
	format->pf.cAlphaBits = (U8)aBits;
	format->pf.cAlphaShift = (U8)aShift;
	format->pf.cAccumBits = (U8)(accum * 3 + (aBits ? accum : 0));
	format->pf.cAccumRedBits = (U8)accum;
	format->pf.cAccumGreenBits = (U8)accum;
	format->pf.cAccumBlueBits = (U8)accum;
	format->pf.cAccumAlphaBits = (U8)(aBits ? accum : 0);
	format->pf.cDepthBits = (U8)depthBuffers;
	format->pf.cStencilBits = (U8)stencil;
	format->pf.cAuxBuffers = 0;
	format->pf.iLayerType = K_PFD_MAIN_PLANE;
	format->pf.bReserved = 0;
	format->pf.dwLayerMask = 0;
	format->pf.dwVisibleMask = 0;
	format->pf.dwDamageMask = 0;

	g_formatsById.set(format->id, format);
	g_formats.push_back(format);
}

static void addBridgeFormatSet(U32 nativeId, U32 rBits, U32 rShift, U32 gBits, U32 gShift, U32 bBits, U32 bShift, U32 aBits, U32 aShift, U32 depth, U32 bitsPerPixel) {
	const U32 depths[4] = { 0, 16, 24, 32 };
	const U32 stencils[2] = { 0, 8 };
	const U32 accums[2] = { 0, 16 };
	for (U32 d : depths) {
		for (U32 s : stencils) {
			for (U32 a : accums) {
				addBridgeDoubleBuffer(nativeId, rBits, rShift, gBits, gShift, bBits, bShift, aBits, aShift, depth, bitsPerPixel, d, s, a, true);
				addBridgeDoubleBuffer(nativeId, rBits, rShift, gBits, gShift, bBits, bShift, aBits, aShift, depth, bitsPerPixel, d, s, a, false);
			}
		}
	}
}

static void ensureBridgeFormats() {
	if (!g_formats.empty()) return;
	addBridgeFormatSet(1, 8, 16, 8, 8, 8, 0, 8, 24, 32, 32);
	addBridgeFormatSet(2, 8, 16, 8, 8, 8, 0, 0, 0, 24, 24);
	addBridgeFormatSet(3, 5, 11, 6, 5, 5, 0, 0, 0, 16, 16);
	addBridgeFormatSet(4, 0, 0, 0, 0, 0, 0, 0, 0, 8, 8);
}

static GLenum mapDefaultFboBuffer(GLenum mode) {
	switch (mode) {
	case GL_FRONT:
	case GL_BACK:
	case GL_FRONT_AND_BACK:
	case GL_FRONT_LEFT:
	case GL_BACK_LEFT:
	case GL_LEFT:
	case GL_FRONT_RIGHT:
	case GL_BACK_RIGHT:
	case GL_RIGHT:
		return GL_COLOR_ATTACHMENT0;
	default:
		return mode;
	}
}

static bool isWindowSystemColorBuffer(GLenum mode) {
	switch (mode) {
	case GL_FRONT:
	case GL_BACK:
	case GL_FRONT_AND_BACK:
	case GL_FRONT_LEFT:
	case GL_BACK_LEFT:
	case GL_LEFT:
	case GL_FRONT_RIGHT:
	case GL_BACK_RIGHT:
	case GL_RIGHT:
		return true;
	default:
		return false;
	}
}

class ChimeraBridgeGL : public KOpenGL {
public:
	U32 glCreateContext(KThread* thread, const std::shared_ptr<GLPixelFormat>& pixelFormat, int major, int minor, int profile, int flags, U32 sharedContext) override;
	void glDestroyContext(KThread* thread, U32 contextId) override;
	bool glMakeCurrent(KThread* thread, const std::shared_ptr<XDrawable>& d, U32 contextId) override;
	bool glRestoreCurrentContext(KThread* thread) override;
	void glSwapBuffers(KThread* thread, const std::shared_ptr<XDrawable>& d) override;
	void glCreateWindow(KThread* thread, const std::shared_ptr<XWindow>& wnd, const CLXFBConfigPtr& cfg) override {}
	void glDestroyWindow(KThread* thread, const std::shared_ptr<XWindow>& wnd) override {}
	void glResizeWindow(const std::shared_ptr<XWindow>& wnd) override;
	bool glCreatePbuffer(KThread* thread, const std::shared_ptr<XDrawable>& pbuffer, const CLXFBConfigPtr& cfg) override { return true; }
	void glDestroyPbuffer(KThread* thread, const std::shared_ptr<XDrawable>& pbuffer) override {}
	bool isActive() override { return contextsById.size() > 0; }
	bool presentedSinceLastCheck() override { bool p = presented; presented = false; return p; }
	GLPixelFormatPtr getFormat(U32 pixelFormatId) override { ensureBridgeFormats(); return g_formatsById.get(pixelFormatId); }
	void warpMouse(int x, int y) override { KNativeSystem::getScreen()->warpMouse(x, y); }
	U32 getLastUpdateTime() override { return lastUpdateTime; }
	void hideCurrentWindow() override {}

	ChimeraBridgeContextPtr getActiveContext();
	void ensureContextFbo(const ChimeraBridgeContextPtr& ctx, U32 w, U32 h);
	void destroyContextFbo(const ChimeraBridgeContextPtr& ctx);

	U32 lastUpdateTime = 0;
	bool presented = false;
	U32 activeContextId = 0;
	U32 nextId = 1;
	BHashTable<U32, ChimeraBridgeContextPtr> contextsById;
};

static std::weak_ptr<ChimeraBridgeGL> g_bridgeGlInstance;

static std::shared_ptr<ChimeraBridgeGL> activeBridgeGl() {
	return g_bridgeGlInstance.lock();
}

ChimeraBridgeContextPtr ChimeraBridgeGL::getActiveContext() {
	if (!activeContextId) return nullptr;
	return contextsById.get(activeContextId);
}

void ChimeraBridgeGL::destroyContextFbo(const ChimeraBridgeContextPtr& ctx) {
	if (!ctx) return;
	uint64_t curId = chimera_gl_context_id();
	if (ctx->fboHostContextId == curId) {
		if (ctx->defaultFbo && real_glDeleteFramebuffers) {
			real_glDeleteFramebuffers(1, &ctx->defaultFbo);
		}
		if (ctx->colorRbo && real_glDeleteRenderbuffers) {
			real_glDeleteRenderbuffers(1, &ctx->colorRbo);
		}
		if (ctx->depthStencilRbo && real_glDeleteRenderbuffers) {
			real_glDeleteRenderbuffers(1, &ctx->depthStencilRbo);
		}
	}
	ctx->defaultFbo = 0;
	ctx->colorRbo = 0;
	ctx->depthStencilRbo = 0;
	ctx->width = 0;
	ctx->height = 0;
	ctx->fboHostContextId = 0;
}

void ChimeraBridgeGL::ensureContextFbo(const ChimeraBridgeContextPtr& ctx, U32 w, U32 h) {
	if (!ctx) return;
	if (!w) w = 1;
	if (!h) h = 1;
	if (!real_glGenFramebuffers || !real_glGenRenderbuffers || !real_glBindFramebuffer ||
	    !real_glBindRenderbuffer || !real_glRenderbufferStorage || !real_glFramebufferRenderbuffer) {
		return;
	}

	uint64_t hostCtxId = chimera_gl_context_id();
	bool recreated = false;
	if (ctx->defaultFbo == 0 || ctx->fboHostContextId != hostCtxId) {
		// Host context changed (e.g. after a savestate load) or first creation:
		// never delete GL names that belonged to a previous host context.
		ctx->defaultFbo = 0;
		ctx->colorRbo = 0;
		ctx->depthStencilRbo = 0;
		ctx->width = 0;
		ctx->height = 0;
		real_glGenFramebuffers(1, &ctx->defaultFbo);
		real_glGenRenderbuffers(1, &ctx->colorRbo);
		real_glGenRenderbuffers(1, &ctx->depthStencilRbo);
		ctx->fboHostContextId = hostCtxId;
		recreated = true;
	}
	if (!recreated && ctx->width == w && ctx->height == h) {
		return;
	}

	GLint prevDrawFbo = 0, prevReadFbo = 0, prevRbo = 0;
	if (real_glGetIntegerv) {
		real_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDrawFbo);
		real_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
		real_glGetIntegerv(GL_RENDERBUFFER_BINDING, &prevRbo);
	}

	real_glBindRenderbuffer(GL_RENDERBUFFER, ctx->colorRbo);
	real_glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, (GLsizei)w, (GLsizei)h);

	real_glBindRenderbuffer(GL_RENDERBUFFER, ctx->depthStencilRbo);
	real_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, (GLsizei)w, (GLsizei)h);

	real_glBindFramebuffer(GL_FRAMEBUFFER, ctx->defaultFbo);
	real_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, ctx->colorRbo);
	real_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, ctx->depthStencilRbo);

	if (real_glCheckFramebufferStatus && real_glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		real_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
		real_glBindRenderbuffer(GL_RENDERBUFFER, ctx->depthStencilRbo);
		real_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, (GLsizei)w, (GLsizei)h);
		real_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, ctx->depthStencilRbo);
	}

	if (real_glDrawBuffer) real_glDrawBuffer(mapDefaultFboBuffer(ctx->guestDrawBuf));
	if (real_glReadBuffer) real_glReadBuffer(mapDefaultFboBuffer(ctx->guestReadBuf));

	// Clear newly allocated offscreen surface to opaque black while preserving GL state.
	if (real_glClearColor && real_glClear) {
		GLboolean prevScissor = real_glIsEnabled ? real_glIsEnabled(GL_SCISSOR_TEST) : GL_FALSE;
		GLfloat prevClear[4] = { 0, 0, 0, 0 };
		GLboolean prevMask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };
		if (real_glGetFloatv) real_glGetFloatv(GL_COLOR_CLEAR_VALUE, prevClear);
		if (real_glGetBooleanv) real_glGetBooleanv(GL_COLOR_WRITEMASK, prevMask);
		if (prevScissor && real_glDisable) real_glDisable(GL_SCISSOR_TEST);
		if (real_glColorMask) real_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		real_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
		real_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
		real_glClearColor(prevClear[0], prevClear[1], prevClear[2], prevClear[3]);
		if (real_glColorMask) real_glColorMask(prevMask[0], prevMask[1], prevMask[2], prevMask[3]);
		if (prevScissor && real_glEnable) real_glEnable(GL_SCISSOR_TEST);
	}

	real_glBindRenderbuffer(GL_RENDERBUFFER, (GLuint)prevRbo);
	real_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ctx->guestDrawFbo ? ctx->guestDrawFbo : (GLuint)(prevDrawFbo ? prevDrawFbo : ctx->defaultFbo));
	real_glBindFramebuffer(GL_READ_FRAMEBUFFER, ctx->guestReadFbo ? ctx->guestReadFbo : (GLuint)(prevReadFbo ? prevReadFbo : ctx->defaultFbo));

	ctx->width = w;
	ctx->height = h;
}

U32 ChimeraBridgeGL::glCreateContext(KThread*, const std::shared_ptr<GLPixelFormat>& pixelFormat, int, int, int, int, U32) {
	auto ctx = std::make_shared<ChimeraBridgeContext>();
	if (pixelFormat) {
		ctx->doubleBuffered = (pixelFormat->pf.dwFlags & K_PFD_DOUBLEBUFFER) != 0;
	}
	U32 id = nextId++;
	contextsById.set(id, ctx);
	return id;
}

void ChimeraBridgeGL::glDestroyContext(KThread*, U32 contextId) {
	ChimeraBridgeContextPtr ctx = contextsById.get(contextId);
	if (ctx) {
		if (activeContextId == contextId) {
			activeContextId = 0;
		}
		destroyContextFbo(ctx);
	}
	contextsById.remove(contextId);
}

bool ChimeraBridgeGL::glMakeCurrent(KThread*, const std::shared_ptr<XDrawable>& d, U32 contextId) {
	if (!contextId || !d) {
		activeContextId = 0;
		return true;
	}
	ChimeraBridgeContextPtr ctx = contextsById.get(contextId);
	if (!ctx) return false;

	if (!g_loggedGlInfo && real_glGetString) {
		g_loggedGlInfo = true;
		const char* v = (const char*)real_glGetString(GL_VENDOR);
		const char* r = (const char*)real_glGetString(GL_RENDERER);
		const char* ver = (const char*)real_glGetString(GL_VERSION);
		fprintf(stderr, "boxedwine opengl-hw: vendor=%s renderer=%s version=%s\n",
			v ? v : "(null)", r ? r : "(null)", ver ? ver : "(null)");
	}

	ctx->drawable = d;
	activeContextId = contextId;
	U32 w = d->width() ? d->width() : 1;
	U32 h = d->height() ? d->height() : 1;
	bool hostContextChanged = (ctx->defaultFbo == 0 || ctx->fboHostContextId != chimera_gl_context_id());
	ensureContextFbo(ctx, w, h);

	if (real_glBindFramebuffer && ctx->defaultFbo) {
		real_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ctx->guestDrawFbo ? ctx->guestDrawFbo : ctx->defaultFbo);
		real_glBindFramebuffer(GL_READ_FRAMEBUFFER, ctx->guestReadFbo ? ctx->guestReadFbo : ctx->defaultFbo);
	}
	if (ctx->guestDrawFbo == 0 && real_glDrawBuffer) {
		real_glDrawBuffer(mapDefaultFboBuffer(ctx->guestDrawBuf));
	}
	if (ctx->guestReadFbo == 0 && real_glReadBuffer) {
		real_glReadBuffer(mapDefaultFboBuffer(ctx->guestReadBuf));
	}
	if (ctx->firstMakeCurrent || hostContextChanged) {
		ctx->firstMakeCurrent = false;
		if (real_glViewport) real_glViewport(0, 0, (GLsizei)w, (GLsizei)h);
		if (real_glScissor) real_glScissor(0, 0, (GLsizei)w, (GLsizei)h);
	}
	return true;
}

bool ChimeraBridgeGL::glRestoreCurrentContext(KThread* thread) {
	if (!thread || !thread->currentContext) return true;
	ChimeraBridgeContextPtr ctx = contextsById.get(thread->currentContext);
	if (!ctx || !ctx->drawable) return false;
	if (activeContextId == thread->currentContext &&
	    ctx->defaultFbo != 0 &&
	    ctx->fboHostContextId == chimera_gl_context_id()) {
		return true;
	}
	return glMakeCurrent(thread, ctx->drawable, thread->currentContext);
}

void ChimeraBridgeGL::glResizeWindow(const std::shared_ptr<XWindow>& wnd) {
	if (!wnd) return;
	ChimeraBridgeContextPtr ctx = getActiveContext();
	if (ctx && ctx->drawable.get() == wnd.get()) {
		U32 w = wnd->width() ? wnd->width() : 1;
		U32 h = wnd->height() ? wnd->height() : 1;
		if (ctx->width != w || ctx->height != h) {
			ensureContextFbo(ctx, w, h);
		}
	}
}

void ChimeraBridgeGL::glSwapBuffers(KThread* thread, const std::shared_ptr<XDrawable>& d) {
	if (real_glFlush) real_glFlush();

	U32 ctxId = (thread && thread->currentContext) ? thread->currentContext : activeContextId;
	ChimeraBridgeContextPtr ctx = ctxId ? contextsById.get(ctxId) : nullptr;
	if (!ctx || !d || !real_glReadPixels) {
		lastUpdateTime = KSystem::getMilliesSinceStart();
		presented = true;
		return;
	}

	U32 dw = d->width() ? d->width() : 1;
	U32 dh = d->height() ? d->height() : 1;
	if (ctx->defaultFbo == 0 || ctx->fboHostContextId != chimera_gl_context_id()) {
		ensureContextFbo(ctx, dw, dh);
	}
	U32 rw = std::min(ctx->width ? ctx->width : dw, dw);
	U32 rh = std::min(ctx->height ? ctx->height : dh, dh);

	if (rw > 0 && rh > 0 && ctx->defaultFbo != 0) {
		GLint prevReadFbo = 0, prevReadBuf = GL_COLOR_ATTACHMENT0, prevPackBuf = 0;
		GLint prevPackAlign = 4, prevPackRowLen = 0, prevPackSkipRows = 0;
		GLint prevPackSkipPixels = 0, prevPackSwapBytes = 0;
		if (real_glGetIntegerv) {
			real_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
			real_glGetIntegerv(GL_READ_BUFFER, &prevReadBuf);
			if (real_glBindBuffer) real_glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPackBuf);
			real_glGetIntegerv(GL_PACK_ALIGNMENT, &prevPackAlign);
			real_glGetIntegerv(GL_PACK_ROW_LENGTH, &prevPackRowLen);
			real_glGetIntegerv(GL_PACK_SKIP_ROWS, &prevPackSkipRows);
			real_glGetIntegerv(GL_PACK_SKIP_PIXELS, &prevPackSkipPixels);
			real_glGetIntegerv(GL_PACK_SWAP_BYTES, &prevPackSwapBytes);
		}

		if (real_glBindFramebuffer) real_glBindFramebuffer(GL_READ_FRAMEBUFFER, ctx->defaultFbo);
		if (real_glReadBuffer) real_glReadBuffer(GL_COLOR_ATTACHMENT0);
		if (real_glBindBuffer && prevPackBuf != 0) real_glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
		if (real_glPixelStorei) {
			real_glPixelStorei(GL_PACK_ALIGNMENT, 1);
			real_glPixelStorei(GL_PACK_ROW_LENGTH, 0);
			real_glPixelStorei(GL_PACK_SKIP_ROWS, 0);
			real_glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
			real_glPixelStorei(GL_PACK_SWAP_BYTES, 0);
		}

		ctx->readbackBuf.resize((size_t)rw * (size_t)rh * 4);
		real_glReadPixels(0, 0, (GLsizei)rw, (GLsizei)rh, GL_BGRA, GL_UNSIGNED_BYTE, ctx->readbackBuf.data());

		if (real_glPixelStorei) {
			real_glPixelStorei(GL_PACK_ALIGNMENT, prevPackAlign);
			real_glPixelStorei(GL_PACK_ROW_LENGTH, prevPackRowLen);
			real_glPixelStorei(GL_PACK_SKIP_ROWS, prevPackSkipRows);
			real_glPixelStorei(GL_PACK_SKIP_PIXELS, prevPackSkipPixels);
			real_glPixelStorei(GL_PACK_SWAP_BYTES, prevPackSwapBytes);
		}
		if (real_glBindBuffer && prevPackBuf != 0) real_glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)prevPackBuf);
		if (real_glBindFramebuffer) real_glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)prevReadFbo);
		if (real_glReadBuffer && prevReadBuf != 0) real_glReadBuffer((GLenum)prevReadBuf);

		d->lockData();
		U8* dstBase = d->getData();
		U32 dstPitch = d->getBytesPerLine();
		U32 dstSize = d->getDataSize();
		U32 bpp = d->getBitsPerPixel();
		if (dstBase && dstPitch > 0) {
			for (U32 y = 0; y < rh; y++) {
				size_t dstOff = (size_t)y * dstPitch;
				if (dstOff >= dstSize) break;
				const uint8_t* srcRow = ctx->readbackBuf.data() + (size_t)(rh - 1 - y) * rw * 4;
				U8* dstRow = dstBase + dstOff;
				size_t avail = std::min((size_t)dstPitch, (size_t)dstSize - dstOff);
				if (bpp == 32) {
					size_t n = std::min((size_t)rw * 4, avail);
					memcpy(dstRow, srcRow, n);
				} else if (bpp == 24) {
					U32 cols = std::min(rw, (U32)(avail / 3));
					for (U32 x = 0; x < cols; x++) {
						dstRow[x * 3 + 0] = srcRow[x * 4 + 0];
						dstRow[x * 3 + 1] = srcRow[x * 4 + 1];
						dstRow[x * 3 + 2] = srcRow[x * 4 + 2];
					}
				} else if (bpp == 16) {
					U32 cols = std::min(rw, (U32)(avail / 2));
					U16* dst16 = (U16*)dstRow;
					for (U32 x = 0; x < cols; x++) {
						U16 b = srcRow[x * 4 + 0] >> 3;
						U16 g = srcRow[x * 4 + 1] >> 2;
						U16 r = srcRow[x * 4 + 2] >> 3;
						dst16[x] = (U16)((r << 11) | (g << 5) | b);
					}
				}
			}
		}
		d->unlockData();
		d->setDirty();
	}

	if (ctx->width != dw || ctx->height != dh) {
		ensureContextFbo(ctx, dw, dh);
	}

	lastUpdateTime = KSystem::getMilliesSinceStart();
	presented = true;
}

// ---- Wrapped GL functions keeping guest framebuffer 0 mapped to defaultFbo --

static void bridgeBindFramebufferImpl(fn_glBindFramebuffer fn, GLenum target, GLuint framebuffer) {
	if (!fn) return;
	auto gl = activeBridgeGl();
	ChimeraBridgeContextPtr ctx = gl ? gl->getActiveContext() : nullptr;
	if (!ctx) {
		fn(target, framebuffer);
		return;
	}
	if (ctx->defaultFbo == 0 || ctx->fboHostContextId != chimera_gl_context_id()) {
		U32 w = ctx->drawable && ctx->drawable->width() ? ctx->drawable->width() : (ctx->width ? ctx->width : 640);
		U32 h = ctx->drawable && ctx->drawable->height() ? ctx->drawable->height() : (ctx->height ? ctx->height : 480);
		gl->ensureContextFbo(ctx, w, h);
	}
	if (target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER) {
		ctx->guestDrawFbo = framebuffer;
	}
	if (target == GL_FRAMEBUFFER || target == GL_READ_FRAMEBUFFER) {
		ctx->guestReadFbo = framebuffer;
	}
	GLuint realFbo = (framebuffer == 0 && ctx->defaultFbo != 0) ? ctx->defaultFbo : framebuffer;
	fn(target, realFbo);
}

static void OPENGL_CALL_TYPE bridge_glBindFramebuffer(GLenum target, GLuint framebuffer) {
	bridgeBindFramebufferImpl(real_glBindFramebuffer, target, framebuffer);
}

static void OPENGL_CALL_TYPE bridge_glBindFramebufferEXT(GLenum target, GLuint framebuffer) {
	bridgeBindFramebufferImpl(real_glBindFramebufferEXT ? real_glBindFramebufferEXT : real_glBindFramebuffer, target, framebuffer);
}

static void bridgeDeleteFramebuffersImpl(fn_glDeleteFramebuffers fn, GLsizei n, const GLuint* framebuffers) {
	if (!fn || n <= 0 || !framebuffers) return;
	auto gl = activeBridgeGl();
	ChimeraBridgeContextPtr ctx = gl ? gl->getActiveContext() : nullptr;
	if (!ctx || !ctx->defaultFbo) {
		fn(n, framebuffers);
		return;
	}
	bool hasDefault = false;
	for (GLsizei i = 0; i < n; i++) {
		if (framebuffers[i] == ctx->defaultFbo) { hasDefault = true; break; }
	}
	if (!hasDefault) {
		fn(n, framebuffers);
		return;
	}
	std::vector<GLuint> filtered;
	filtered.reserve((size_t)n);
	for (GLsizei i = 0; i < n; i++) {
		if (framebuffers[i] != ctx->defaultFbo) filtered.push_back(framebuffers[i]);
	}
	if (!filtered.empty()) fn((GLsizei)filtered.size(), filtered.data());
}

static void OPENGL_CALL_TYPE bridge_glDeleteFramebuffers(GLsizei n, const GLuint* framebuffers) {
	bridgeDeleteFramebuffersImpl(real_glDeleteFramebuffers, n, framebuffers);
}

static void OPENGL_CALL_TYPE bridge_glDeleteFramebuffersEXT(GLsizei n, const GLuint* framebuffers) {
	bridgeDeleteFramebuffersImpl(real_glDeleteFramebuffersEXT ? real_glDeleteFramebuffersEXT : real_glDeleteFramebuffers, n, framebuffers);
}

static void OPENGL_CALL_TYPE bridge_glDrawBuffer(GLenum mode) {
	if (!real_glDrawBuffer) return;
	auto gl = activeBridgeGl();
	ChimeraBridgeContextPtr ctx = gl ? gl->getActiveContext() : nullptr;
	if (ctx && ctx->guestDrawFbo == 0) {
		ctx->guestDrawBuf = mode;
		real_glDrawBuffer(mapDefaultFboBuffer(mode));
		return;
	}
	real_glDrawBuffer(mode);
}

static void bridgeDrawBuffersImpl(fn_glDrawBuffers fn, GLsizei n, const GLenum* bufs) {
	if (!fn) return;
	auto gl = activeBridgeGl();
	ChimeraBridgeContextPtr ctx = gl ? gl->getActiveContext() : nullptr;
	if (ctx && ctx->guestDrawFbo == 0 && n > 0 && bufs) {
		std::vector<GLenum> mapped((size_t)n);
		for (GLsizei i = 0; i < n; i++) {
			mapped[i] = mapDefaultFboBuffer(bufs[i]);
		}
		if (n == 1 && isWindowSystemColorBuffer(bufs[0])) {
			ctx->guestDrawBuf = bufs[0];
		}
		fn(n, mapped.data());
		return;
	}
	fn(n, bufs);
}

static void OPENGL_CALL_TYPE bridge_glDrawBuffers(GLsizei n, const GLenum* bufs) {
	bridgeDrawBuffersImpl(real_glDrawBuffers, n, bufs);
}

static void OPENGL_CALL_TYPE bridge_glDrawBuffersARB(GLsizei n, const GLenum* bufs) {
	bridgeDrawBuffersImpl(real_glDrawBuffersARB ? real_glDrawBuffersARB : real_glDrawBuffers, n, bufs);
}

static void OPENGL_CALL_TYPE bridge_glReadBuffer(GLenum mode) {
	if (!real_glReadBuffer) return;
	auto gl = activeBridgeGl();
	ChimeraBridgeContextPtr ctx = gl ? gl->getActiveContext() : nullptr;
	if (ctx && ctx->guestReadFbo == 0) {
		ctx->guestReadBuf = mode;
		real_glReadBuffer(mapDefaultFboBuffer(mode));
		return;
	}
	real_glReadBuffer(mode);
}

static void OPENGL_CALL_TYPE bridge_glGetIntegerv(GLenum pname, GLint* data) {
	if (!real_glGetIntegerv) return;
	real_glGetIntegerv(pname, data);
	if (!data) return;
	auto gl = activeBridgeGl();
	ChimeraBridgeContextPtr ctx = gl ? gl->getActiveContext() : nullptr;
	if (!ctx || !ctx->defaultFbo) return;
	if (pname == GL_DRAW_FRAMEBUFFER_BINDING || pname == GL_READ_FRAMEBUFFER_BINDING) {
		if ((GLuint)(*data) == ctx->defaultFbo) {
			*data = 0;
		}
	} else if ((pname == GL_DRAW_BUFFER || pname == GL_DRAW_BUFFER0) && ctx->guestDrawFbo == 0) {
		if ((GLenum)(*data) == GL_COLOR_ATTACHMENT0) {
			*data = (GLint)ctx->guestDrawBuf;
		}
	} else if (pname == GL_READ_BUFFER && ctx->guestReadFbo == 0) {
		if ((GLenum)(*data) == GL_COLOR_ATTACHMENT0) {
			*data = (GLint)ctx->guestReadBuf;
		}
	}
}

static void bridge_int99_glFinish(CPU* cpu) {
	if (real_glFinish) real_glFinish();
	auto gl = activeBridgeGl();
	if (gl && cpu && cpu->thread) {
		ChimeraBridgeContextPtr ctx = gl->contextsById.get(cpu->thread->currentContext);
		if (ctx && !ctx->doubleBuffered && ctx->drawable) {
			gl->glSwapBuffers(cpu->thread, ctx->drawable);
		}
	}
}

static void bridge_int99_glFlush(CPU* cpu) {
	auto gl = activeBridgeGl();
	if (gl && cpu && cpu->thread) {
		ChimeraBridgeContextPtr ctx = gl->contextsById.get(cpu->thread->currentContext);
		if (ctx && !ctx->doubleBuffered && ctx->drawable) {
			gl->glSwapBuffers(cpu->thread, ctx->drawable);
			return;
		}
	}
	if (real_glFlush) real_glFlush();
}

static void* chimeraBridgeLookup(const char* name) {
	if (!name) return nullptr;
	if (void* p = chimera_gl_lookup(name)) return p;
	// Fall back to exact core-equivalent entry points for ARB/EXT/NV aliases
	// that miniBox's un-suffixed GL bridge table does not list separately.
	const ChimeraGlAlias* begin = kChimeraGlAliases;
	const ChimeraGlAlias* end = begin + (sizeof(kChimeraGlAliases) / sizeof(kChimeraGlAliases[0]));
	const ChimeraGlAlias* it = std::lower_bound(begin, end, name,
		[](const ChimeraGlAlias& a, const char* key) { return std::strcmp(a.alias, key) < 0; });
	if (it != end && std::strcmp(it->alias, name) == 0) {
		return chimera_gl_lookup(it->core);
	}
	return nullptr;
}

static void initChimeraBridgeOpenGL() {
	g_loggedGlInfo = false;

#undef GL_FUNCTION
#define GL_FUNCTION(func, RET, PARAMS, ARGS, PRE, POST, LOG) pgl##func = (gl##func##_func)chimeraBridgeLookup("gl" #func);

#undef GL_FUNCTION_FMT
#define GL_FUNCTION_FMT(func, RET, PARAMS, ARGS, PRE, POST, LOG) pgl##func = (gl##func##_func)chimeraBridgeLookup("gl" #func);

#undef GL_FUNCTION_CUSTOM
#define GL_FUNCTION_CUSTOM(func, RET, PARAMS) pgl##func = (gl##func##_func)chimeraBridgeLookup("gl" #func);

#undef GL_EXT_FUNCTION
#define GL_EXT_FUNCTION(func, RET, PARAMS) ext_gl##func = (gl##func##_func)chimeraBridgeLookup("gl" #func);

#include "../extern/boxedwine/source/opengl/glfunctions.h"

	real_glFinish = (fn_glFinish)chimera_gl_lookup("glFinish");
	real_glFlush = (fn_glFlush)chimera_gl_lookup("glFlush");
	real_glBindFramebuffer = (fn_glBindFramebuffer)chimera_gl_lookup("glBindFramebuffer");
	real_glBindFramebufferEXT = (fn_glBindFramebuffer)chimera_gl_lookup("glBindFramebufferEXT");
	if (!real_glBindFramebuffer) real_glBindFramebuffer = real_glBindFramebufferEXT;
	real_glDeleteFramebuffers = (fn_glDeleteFramebuffers)chimera_gl_lookup("glDeleteFramebuffers");
	real_glDeleteFramebuffersEXT = (fn_glDeleteFramebuffers)chimera_gl_lookup("glDeleteFramebuffersEXT");
	if (!real_glDeleteFramebuffers) real_glDeleteFramebuffers = real_glDeleteFramebuffersEXT;
	real_glGenFramebuffers = (fn_glGenFramebuffers)chimera_gl_lookup("glGenFramebuffers");
	if (!real_glGenFramebuffers) real_glGenFramebuffers = (fn_glGenFramebuffers)chimera_gl_lookup("glGenFramebuffersEXT");
	real_glGenRenderbuffers = (fn_glGenRenderbuffers)chimera_gl_lookup("glGenRenderbuffers");
	if (!real_glGenRenderbuffers) real_glGenRenderbuffers = (fn_glGenRenderbuffers)chimera_gl_lookup("glGenRenderbuffersEXT");
	real_glDeleteRenderbuffers = (fn_glDeleteRenderbuffers)chimera_gl_lookup("glDeleteRenderbuffers");
	if (!real_glDeleteRenderbuffers) real_glDeleteRenderbuffers = (fn_glDeleteRenderbuffers)chimera_gl_lookup("glDeleteRenderbuffersEXT");
	real_glBindRenderbuffer = (fn_glBindRenderbuffer)chimera_gl_lookup("glBindRenderbuffer");
	if (!real_glBindRenderbuffer) real_glBindRenderbuffer = (fn_glBindRenderbuffer)chimera_gl_lookup("glBindRenderbufferEXT");
	real_glRenderbufferStorage = (fn_glRenderbufferStorage)chimera_gl_lookup("glRenderbufferStorage");
	if (!real_glRenderbufferStorage) real_glRenderbufferStorage = (fn_glRenderbufferStorage)chimera_gl_lookup("glRenderbufferStorageEXT");
	real_glFramebufferRenderbuffer = (fn_glFramebufferRenderbuffer)chimera_gl_lookup("glFramebufferRenderbuffer");
	if (!real_glFramebufferRenderbuffer) real_glFramebufferRenderbuffer = (fn_glFramebufferRenderbuffer)chimera_gl_lookup("glFramebufferRenderbufferEXT");
	real_glCheckFramebufferStatus = (fn_glCheckFramebufferStatus)chimera_gl_lookup("glCheckFramebufferStatus");
	if (!real_glCheckFramebufferStatus) real_glCheckFramebufferStatus = (fn_glCheckFramebufferStatus)chimera_gl_lookup("glCheckFramebufferStatusEXT");
	real_glDrawBuffer = (fn_glDrawBuffer)chimera_gl_lookup("glDrawBuffer");
	real_glDrawBuffers = (fn_glDrawBuffers)chimera_gl_lookup("glDrawBuffers");
	real_glDrawBuffersARB = (fn_glDrawBuffers)chimera_gl_lookup("glDrawBuffersARB");
	real_glReadBuffer = (fn_glReadBuffer)chimera_gl_lookup("glReadBuffer");
	real_glGetIntegerv = (fn_glGetIntegerv)chimera_gl_lookup("glGetIntegerv");
	real_glReadPixels = (fn_glReadPixels)chimera_gl_lookup("glReadPixels");
	real_glPixelStorei = (fn_glPixelStorei)chimera_gl_lookup("glPixelStorei");
	real_glBindBuffer = (fn_glBindBuffer)chimera_gl_lookup("glBindBuffer");
	real_glViewport = (fn_glViewport)chimera_gl_lookup("glViewport");
	real_glScissor = (fn_glScissor)chimera_gl_lookup("glScissor");
	real_glGetString = (fn_glGetString)chimera_gl_lookup("glGetString");
	real_glIsEnabled = (fn_glIsEnabled)chimera_gl_lookup("glIsEnabled");
	real_glEnable = (fn_glEnable)chimera_gl_lookup("glEnable");
	real_glDisable = (fn_glDisable)chimera_gl_lookup("glDisable");
	real_glClearColor = (fn_glClearColor)chimera_gl_lookup("glClearColor");
	real_glClear = (fn_glClear)chimera_gl_lookup("glClear");
	real_glGetFloatv = (fn_glGetFloatv)chimera_gl_lookup("glGetFloatv");
	real_glGetBooleanv = (fn_glGetBooleanv)chimera_gl_lookup("glGetBooleanv");
	real_glColorMask = (fn_glColorMask)chimera_gl_lookup("glColorMask");

	// Route default-framebuffer (0) calls through the per-context offscreen FBO.
	if (real_glBindFramebuffer) ext_glBindFramebuffer = bridge_glBindFramebuffer;
	if (real_glBindFramebufferEXT || real_glBindFramebuffer) ext_glBindFramebufferEXT = bridge_glBindFramebufferEXT;
	if (real_glDeleteFramebuffers) ext_glDeleteFramebuffers = bridge_glDeleteFramebuffers;
	if (real_glDeleteFramebuffersEXT || real_glDeleteFramebuffers) ext_glDeleteFramebuffersEXT = bridge_glDeleteFramebuffersEXT;
	if (real_glDrawBuffer) pglDrawBuffer = bridge_glDrawBuffer;
	if (real_glDrawBuffers) ext_glDrawBuffers = bridge_glDrawBuffers;
	if (real_glDrawBuffersARB || real_glDrawBuffers) ext_glDrawBuffersARB = bridge_glDrawBuffersARB;
	if (real_glReadBuffer) pglReadBuffer = bridge_glReadBuffer;
	if (real_glGetIntegerv) pglGetIntegerv = bridge_glGetIntegerv;

	glExtensionsLoaded();

	int99Callback[Finish] = bridge_int99_glFinish;
	int99Callback[Flush] = bridge_int99_glFlush;
}

} // namespace

bool chimeraBridgeGlInstall(uint64_t fn) {
	if (!fn) {
		g_bridgeInstalled = false;
		return false;
	}
	g_bridgeInstalled = chimera_gl_install((chimera_gl_bridge_fn)(uintptr_t)fn);
	if (!g_bridgeInstalled) {
		fprintf(stderr, "boxedwine opengl-hw: host GPU bridge opcode list is too old; falling back\n");
	}
	return g_bridgeInstalled;
}

bool chimeraBridgeGlIsReady() {
	return g_bridgeInstalled;
}

void chimeraBridgeGlIterateFormats(std::function<void(const GLPixelFormatPtr& format)> callback) {
	ensureBridgeFormats();
	for (auto& fmt : g_formats) {
		callback(fmt);
	}
}

KOpenGLPtr chimeraBridgeGlCreate() {
	initChimeraBridgeOpenGL();
	auto inst = std::make_shared<ChimeraBridgeGL>();
	g_bridgeGlInstance = inst;
	return inst;
}

bool chimeraBridgeGlExtensionAllowed(const char* ext, bool (*isProcAvailable)(const char*)) {
	if (!ext || !isProcAvailable) return true;
	const ChimeraGlExtRequirement* begin = kChimeraGlExtRequirements;
	const ChimeraGlExtRequirement* end = begin + (sizeof(kChimeraGlExtRequirements) / sizeof(kChimeraGlExtRequirements[0]));
	const ChimeraGlExtRequirement* it = std::lower_bound(begin, end, ext,
		[](const ChimeraGlExtRequirement& a, const char* key) { return std::strcmp(a.extension, key) < 0; });
	if (it != end && std::strcmp(it->extension, ext) == 0) {
		return it->requiredProc && it->requiredProc[0] != '\0' && isProcAvailable(it->requiredProc);
	}
	return true;
}

#endif
