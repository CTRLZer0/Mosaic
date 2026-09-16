/*
 * Mosaic — canonical OpenGL.framework compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: M8.framework/M8 desktop OpenGL and CGL compatibility surface.
 */

#import <Foundation/Foundation.h>

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

// Preserve the previous inert CGL fallback semantics while keeping the symbols
// owned by the same canonical OpenGL provider as the GL entry points.
__attribute__((visibility("default"))) uintptr_t CGLChoosePixelFormat(void) { return 0; }
__attribute__((visibility("default"))) uintptr_t CGLReleasePixelFormat(void) { return 0; }

//
// OpenGL legacy surface. macOS guests that link OpenGL.framework are patched
// onto @rpath/M8.framework/M8 (the OpenGL alias of this framework). iOS has no
// OpenGL.framework at all. Legacy fixed-function calls remain inert when GLES
// has no equivalent, while modern state/rendering calls are forwarded into the
// EAGL target owned by MosaicAppKitCompat.
//
typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef unsigned int GLbitfield;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLboolean;
typedef unsigned char GLubyte;
typedef unsigned short GLushort;
typedef float GLfloat;
typedef float GLclampf;
typedef double GLdouble;
typedef double GLclampd;
typedef void GLvoid;
typedef ptrdiff_t GLintptr;
typedef ptrdiff_t GLsizeiptr;

extern void* MosaicOpenGLESResolve(const char* name);
extern unsigned int MosaicOpenGLDefaultFramebuffer(void);

static unsigned int MosaicGLTraceClearCount;
static unsigned int MosaicGLTraceDrawCount;
static unsigned int MosaicGLTraceBaseVertexCount;
static unsigned int MosaicGLTraceProgramCount;

static void MosaicTraceGL(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    fprintf(stderr, "[MosaicOpenGL] ");
    vfprintf(stderr, format, arguments);
    fprintf(stderr, "\n");
    fflush(stderr);
    va_end(arguments);
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
#pragma clang diagnostic ignored "-Wunused-parameter"

#define MOSAIC_GL_STUB(name, ...) \
    __attribute__((visibility("default"))) void name(__VA_ARGS__) { }
#define MOSAIC_GL_RET_STUB(ret, name, ...) \
    __attribute__((visibility("default"))) ret name(__VA_ARGS__) { return (ret)0; }
#define MOSAIC_GL_DIRECT_VOID(name, signature, arguments) \
    __attribute__((visibility("default"))) void name signature { \
        typedef void (*MosaicProc) signature; \
        static MosaicProc proc; \
        if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve(#name); \
        if (proc != NULL) proc arguments; \
    }
#define MOSAIC_GL_DIRECT_RET(ret, name, signature, arguments, fallback) \
    __attribute__((visibility("default"))) ret name signature { \
        typedef ret (*MosaicProc) signature; \
        static MosaicProc proc; \
        if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve(#name); \
        return proc != NULL ? proc arguments : (fallback); \
    }

// Immediate mode and legacy raster
MOSAIC_GL_STUB(glBegin, GLenum)
MOSAIC_GL_STUB(glEnd)
MOSAIC_GL_STUB(glVertex2f, GLfloat, GLfloat)
MOSAIC_GL_STUB(glVertex2d, GLdouble, GLdouble)
MOSAIC_GL_STUB(glVertex2fv, const GLfloat *)
MOSAIC_GL_STUB(glVertex3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glVertex3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glVertex3fv, const GLfloat *)
MOSAIC_GL_STUB(glVertex4f, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glVertex4d, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glVertex4fv, const GLfloat *)
MOSAIC_GL_STUB(glColor3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glColor3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glColor3ub, GLubyte, GLubyte, GLubyte)
MOSAIC_GL_STUB(glColor3fv, const GLfloat *)
MOSAIC_GL_STUB(glColor4f, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glColor4d, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glColor4ub, GLubyte, GLubyte, GLubyte, GLubyte)
MOSAIC_GL_STUB(glColor4fv, const GLfloat *)
MOSAIC_GL_STUB(glTexCoord1f, GLfloat)
MOSAIC_GL_STUB(glTexCoord1d, GLdouble)
MOSAIC_GL_STUB(glTexCoord1fv, const GLfloat *)
MOSAIC_GL_STUB(glTexCoord2f, GLfloat, GLfloat)
MOSAIC_GL_STUB(glTexCoord2d, GLdouble, GLdouble)
MOSAIC_GL_STUB(glTexCoord2fv, const GLfloat *)
MOSAIC_GL_STUB(glTexCoord3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glTexCoord3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glTexCoord3fv, const GLfloat *)
MOSAIC_GL_STUB(glTexCoord4f, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glTexCoord4fv, const GLfloat *)
MOSAIC_GL_STUB(glNormal3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glNormal3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glNormal3fv, const GLfloat *)
MOSAIC_GL_STUB(glMultiTexCoord2f, GLenum, GLfloat, GLfloat)
MOSAIC_GL_STUB(glMultiTexCoord2d, GLenum, GLdouble, GLdouble)
MOSAIC_GL_STUB(glMultiTexCoord2fv, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glEdgeFlag, GLboolean)
MOSAIC_GL_STUB(glRectf, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glRectd, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glRasterPos2f, GLfloat, GLfloat)
MOSAIC_GL_STUB(glRasterPos2d, GLdouble, GLdouble)
MOSAIC_GL_STUB(glRasterPos3f, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glRasterPos3d, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glBitmap, GLsizei, GLsizei, GLfloat, GLfloat, GLfloat, GLfloat, const GLubyte *)
MOSAIC_GL_STUB(glDrawPixels, GLsizei, GLsizei, GLenum, GLenum, const GLvoid *)
MOSAIC_GL_STUB(glPixelZoom, GLfloat, GLfloat)
MOSAIC_GL_STUB(glPolygonMode, GLenum, GLenum)
MOSAIC_GL_STUB(glLineStipple, GLint, GLushort)
MOSAIC_GL_STUB(glPolygonStipple, const GLubyte *)

// GLES represents depth-range/clear values as GLfloat. Preserve desktop ABI at
// the export and narrow only at the backend boundary.
__attribute__((visibility("default")))
void glClearDepth(GLclampd depth) {
    typedef void (*MosaicProc)(GLclampf);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glClearDepthf");
    if (proc != NULL) proc((GLclampf)depth);
}

__attribute__((visibility("default")))
void glDepthRange(GLclampd nearValue, GLclampd farValue) {
    typedef void (*MosaicProc)(GLclampf, GLclampf);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glDepthRangef");
    if (proc != NULL) proc((GLclampf)nearValue, (GLclampf)farValue);
}

MOSAIC_GL_STUB(glOrtho, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glFrustum, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glClipPlane, GLenum, const GLdouble *)
MOSAIC_GL_STUB(glGetClipPlane, GLenum, GLdouble *)
MOSAIC_GL_STUB(glTexGeni, GLenum, GLenum, GLint)
MOSAIC_GL_STUB(glTexGenfv, GLenum, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glGetTexImage, GLenum, GLint, GLenum, GLenum, GLvoid *)

// Fixed-function pipeline (ES 1.x names) and vertex arrays
MOSAIC_GL_STUB(glMatrixMode, GLenum)
MOSAIC_GL_STUB(glLoadIdentity)
MOSAIC_GL_STUB(glLoadMatrixf, const GLfloat *)
MOSAIC_GL_STUB(glLoadMatrixd, const GLdouble *)
MOSAIC_GL_STUB(glMultMatrixf, const GLfloat *)
MOSAIC_GL_STUB(glMultMatrixd, const GLdouble *)
MOSAIC_GL_STUB(glPushMatrix)
MOSAIC_GL_STUB(glPopMatrix)
MOSAIC_GL_STUB(glTranslatef, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glTranslated, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glRotatef, GLfloat, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glRotated, GLdouble, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glScalef, GLfloat, GLfloat, GLfloat)
MOSAIC_GL_STUB(glScaled, GLdouble, GLdouble, GLdouble)
MOSAIC_GL_STUB(glEnableClientState, GLenum)
MOSAIC_GL_STUB(glDisableClientState, GLenum)
MOSAIC_GL_STUB(glVertexPointer, GLint, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glColorPointer, GLint, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glTexCoordPointer, GLint, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glNormalPointer, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glInterleavedArrays, GLenum, GLsizei, const GLvoid *)
MOSAIC_GL_STUB(glShadeModel, GLenum)
MOSAIC_GL_STUB(glHint, GLenum, GLenum)
MOSAIC_GL_DIRECT_VOID(glFrontFace, (GLenum mode), (mode))
MOSAIC_GL_DIRECT_VOID(glCullFace, (GLenum mode), (mode))
MOSAIC_GL_DIRECT_VOID(glPolygonOffset, (GLfloat factor, GLfloat units), (factor, units))
MOSAIC_GL_DIRECT_VOID(glLineWidth, (GLfloat width), (width))
MOSAIC_GL_STUB(glPointSize, GLfloat)
MOSAIC_GL_STUB(glPointParameterf, GLenum, GLfloat)
MOSAIC_GL_STUB(glPointParameterfv, GLenum, const GLfloat *)

// Blending, alpha, stencil, depth, lighting
MOSAIC_GL_DIRECT_VOID(glBlendColor,
                      (GLclampf red, GLclampf green, GLclampf blue, GLclampf alpha),
                      (red, green, blue, alpha))
MOSAIC_GL_STUB(glAlphaFunc, GLenum, GLclampf)
MOSAIC_GL_DIRECT_VOID(glDepthFunc, (GLenum function), (function))
MOSAIC_GL_DIRECT_VOID(glStencilFunc, (GLenum function, GLint reference, GLuint mask),
                      (function, reference, mask))
MOSAIC_GL_DIRECT_VOID(glStencilOp, (GLenum fail, GLenum depthFail, GLenum depthPass),
                      (fail, depthFail, depthPass))
MOSAIC_GL_DIRECT_VOID(glStencilFuncSeparate,
                      (GLenum face, GLenum function, GLint reference, GLuint mask),
                      (face, function, reference, mask))
MOSAIC_GL_DIRECT_VOID(glStencilOpSeparate,
                      (GLenum face, GLenum fail, GLenum depthFail, GLenum depthPass),
                      (face, fail, depthFail, depthPass))
MOSAIC_GL_STUB(glLogicOp, GLenum)
MOSAIC_GL_STUB(glColorMaterial, GLenum, GLenum)
MOSAIC_GL_STUB(glMaterialf, GLenum, GLenum, GLfloat)
MOSAIC_GL_STUB(glMaterialfv, GLenum, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glLightf, GLenum, GLenum, GLfloat)
MOSAIC_GL_STUB(glLightfv, GLenum, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glLightModelfv, GLenum, const GLfloat *)
MOSAIC_GL_DIRECT_VOID(glClearStencil, (GLint value), (value))
MOSAIC_GL_DIRECT_VOID(glClearDepthf, (GLclampf value), (value))
MOSAIC_GL_DIRECT_VOID(glColorMask,
                      (GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha),
                      (red, green, blue, alpha))
MOSAIC_GL_DIRECT_VOID(glDepthMask, (GLboolean enabled), (enabled))
MOSAIC_GL_DIRECT_VOID(glStencilMask, (GLuint mask), (mask))

// Textures
MOSAIC_GL_STUB(glClientActiveTexture, GLenum)
MOSAIC_GL_STUB(glTexImage1D, GLenum, GLint, GLint, GLsizei, GLint, GLenum, GLenum, const GLvoid *)
MOSAIC_GL_DIRECT_VOID(glTexSubImage2D,
                      (GLenum target, GLint level, GLint xOffset, GLint yOffset,
                       GLsizei width, GLsizei height, GLenum format, GLenum type,
                       const GLvoid* pixels),
                      (target, level, xOffset, yOffset, width, height, format, type, pixels))
MOSAIC_GL_DIRECT_VOID(glCopyTexImage2D,
                      (GLenum target, GLint level, GLenum internalFormat, GLint x, GLint y,
                       GLsizei width, GLsizei height, GLint border),
                      (target, level, internalFormat, x, y, width, height, border))
MOSAIC_GL_DIRECT_VOID(glCopyTexSubImage2D,
                      (GLenum target, GLint level, GLint xOffset, GLint yOffset,
                       GLint x, GLint y, GLsizei width, GLsizei height),
                      (target, level, xOffset, yOffset, x, y, width, height))
MOSAIC_GL_DIRECT_VOID(glTexParameterf, (GLenum target, GLenum pname, GLfloat value),
                      (target, pname, value))
MOSAIC_GL_DIRECT_VOID(glTexParameteriv, (GLenum target, GLenum pname, const GLint* values),
                      (target, pname, values))
MOSAIC_GL_DIRECT_VOID(glTexParameterfv, (GLenum target, GLenum pname, const GLfloat* values),
                      (target, pname, values))
MOSAIC_GL_STUB(glTexEnvi, GLenum, GLenum, GLint)
MOSAIC_GL_STUB(glTexEnvf, GLenum, GLenum, GLfloat)
MOSAIC_GL_STUB(glTexEnviv, GLenum, GLenum, const GLint *)
MOSAIC_GL_STUB(glTexEnvfv, GLenum, GLenum, const GLfloat *)
MOSAIC_GL_STUB(glPixelStoref, GLenum, GLfloat)
MOSAIC_GL_DIRECT_VOID(glGenerateMipmap, (GLenum target), (target))
MOSAIC_GL_DIRECT_RET(GLboolean, glIsTexture, (GLuint texture), (texture), 0)
MOSAIC_GL_DIRECT_VOID(glGetTexParameteriv, (GLenum target, GLenum pname, GLint* values),
                      (target, pname, values))
MOSAIC_GL_DIRECT_VOID(glGetTexParameterfv, (GLenum target, GLenum pname, GLfloat* values),
                      (target, pname, values))
MOSAIC_GL_DIRECT_VOID(glGetTexLevelParameteriv,
                      (GLenum target, GLint level, GLenum pname, GLint* values),
                      (target, level, pname, values))
MOSAIC_GL_DIRECT_VOID(glGetTexLevelParameterfv,
                      (GLenum target, GLint level, GLenum pname, GLfloat* values),
                      (target, level, pname, values))

// Framebuffer objects and render buffers
MOSAIC_GL_DIRECT_VOID(glGetRenderbufferParameteriv,
                      (GLenum target, GLenum pname, GLint* values),
                      (target, pname, values))
MOSAIC_GL_DIRECT_VOID(glGetFramebufferAttachmentParameteriv,
                      (GLenum target, GLenum attachment, GLenum pname, GLint* values),
                      (target, attachment, pname, values))

// Queries, attributes and sync
MOSAIC_GL_STUB(glPushAttrib, GLbitfield)
MOSAIC_GL_STUB(glPopAttrib)
MOSAIC_GL_STUB(glPushClientAttrib, GLbitfield)
MOSAIC_GL_STUB(glPopClientAttrib)
MOSAIC_GL_DIRECT_VOID(glGetFloatv, (GLenum pname, GLfloat* values), (pname, values))
MOSAIC_GL_DIRECT_VOID(glGetBooleanv, (GLenum pname, GLboolean* values), (pname, values))
MOSAIC_GL_STUB(glGetDoublev, GLenum, GLdouble *)
MOSAIC_GL_STUB(glCopyPixels, GLint, GLint, GLsizei, GLsizei, GLenum)

#define MOSAIC_GL_VENDOR 0x1F00
#define MOSAIC_GL_RENDERER 0x1F01
#define MOSAIC_GL_VERSION 0x1F02
#define MOSAIC_GL_EXTENSIONS 0x1F03
#define MOSAIC_GL_SHADING_LANGUAGE_VERSION 0x8B8C
#define MOSAIC_GL_MAJOR_VERSION 0x821B
#define MOSAIC_GL_MINOR_VERSION 0x821C
#define MOSAIC_GL_NUM_EXTENSIONS 0x821D
#define MOSAIC_GL_CONTEXT_FLAGS 0x821E
#define MOSAIC_GL_CONTEXT_PROFILE_MASK 0x9126
#define MOSAIC_GL_FRAMEBUFFER_BINDING 0x8CA6
#define MOSAIC_GL_READ_FRAMEBUFFER_BINDING 0x8CAA

const GLubyte* glGetString(GLenum name) {
    static const GLubyte vendor[] = "Mosaic";
    static const GLubyte renderer[] = "Mosaic OpenGL ES Translation";
    static const GLubyte version[] = "3.2.0 Mosaic OpenGL";
    static const GLubyte shadingLanguageVersion[] = "1.50 Mosaic GLSL";
    static const GLubyte extensions[] = "";

    switch (name) {
        case MOSAIC_GL_VENDOR: return vendor;
        case MOSAIC_GL_RENDERER: return renderer;
        case MOSAIC_GL_VERSION: return version;
        case MOSAIC_GL_SHADING_LANGUAGE_VERSION: return shadingLanguageVersion;
        case MOSAIC_GL_EXTENSIONS: return extensions;
        default: return NULL;
    }
}

const GLubyte* glGetStringi(GLenum name, GLuint index) {
    (void)index;
    if (name == MOSAIC_GL_EXTENSIONS) return NULL;
    return NULL;
}

// Keep only the desktop identity virtualized. Every other query must reflect
// the real EAGL context or callers such as Qt, Coin3D and Dear ImGui restore
// fabricated state. The internal off-screen FBO is translated back to desktop
// default framebuffer zero so guest-visible state remains self-consistent.
void glGetIntegerv(GLenum pname, GLint* data) {
    if (data == NULL) return;
    switch (pname) {
        case MOSAIC_GL_MAJOR_VERSION:
            *data = 3;
            return;
        case MOSAIC_GL_MINOR_VERSION:
            *data = 2;
            return;
        case MOSAIC_GL_NUM_EXTENSIONS:
            *data = 0;
            return;
        case MOSAIC_GL_CONTEXT_FLAGS:
            *data = 0;
            return;
        case MOSAIC_GL_CONTEXT_PROFILE_MASK:
            *data = 0x00000001; // GL_CONTEXT_CORE_PROFILE_BIT
            return;
        default:
            break;
    }

    typedef void (*MosaicProc)(GLenum, GLint*);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glGetIntegerv");
    if (proc == NULL) {
        *data = 0;
        return;
    }
    proc(pname, data);
    if ((pname == MOSAIC_GL_FRAMEBUFFER_BINDING ||
         pname == MOSAIC_GL_READ_FRAMEBUFFER_BINDING) &&
        *data == (GLint)MosaicOpenGLDefaultFramebuffer()) {
        *data = 0;
    }
}

#define MOSAIC_FORWARD_VOID(name, signature, arguments) \
    __attribute__((visibility("default"))) void name signature { \
        typedef void (*MosaicProc) signature; \
        static MosaicProc proc; \
        if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve(#name); \
        if (proc != NULL) proc arguments; \
    }
#define MOSAIC_FORWARD_RET(ret, name, signature, arguments, fallback) \
    __attribute__((visibility("default"))) ret name signature { \
        typedef ret (*MosaicProc) signature; \
        static MosaicProc proc; \
        if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve(#name); \
        return proc != NULL ? proc arguments : (fallback); \
    }

MOSAIC_FORWARD_VOID(glActiveTexture, (GLenum texture), (texture))
MOSAIC_FORWARD_VOID(glAttachShader, (GLuint program, GLuint shader), (program, shader))
MOSAIC_FORWARD_VOID(glBindBuffer, (GLenum target, GLuint buffer), (target, buffer))
MOSAIC_FORWARD_VOID(glBindSampler, (GLuint unit, GLuint sampler), (unit, sampler))
MOSAIC_FORWARD_VOID(glBindTexture, (GLenum target, GLuint texture), (target, texture))
MOSAIC_FORWARD_VOID(glBindVertexArray, (GLuint array), (array))
MOSAIC_FORWARD_VOID(glBlendEquation, (GLenum mode), (mode))
MOSAIC_FORWARD_VOID(glBlendEquationSeparate, (GLenum rgb, GLenum alpha), (rgb, alpha))
MOSAIC_FORWARD_VOID(glBlendFunc, (GLenum source, GLenum destination), (source, destination))
MOSAIC_FORWARD_VOID(glBlendFuncSeparate, (GLenum srcRGB, GLenum dstRGB, GLenum srcAlpha, GLenum dstAlpha),
                    (srcRGB, dstRGB, srcAlpha, dstAlpha))
MOSAIC_FORWARD_VOID(glBufferData, (GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage),
                    (target, size, data, usage))
MOSAIC_FORWARD_VOID(glCompileShader, (GLuint shader), (shader))
MOSAIC_FORWARD_VOID(glDeleteBuffers, (GLsizei count, const GLuint* buffers), (count, buffers))
MOSAIC_FORWARD_VOID(glDeleteProgram, (GLuint program), (program))
MOSAIC_FORWARD_VOID(glDeleteShader, (GLuint shader), (shader))
MOSAIC_FORWARD_VOID(glDeleteTextures, (GLsizei count, const GLuint* textures), (count, textures))
MOSAIC_FORWARD_VOID(glDeleteVertexArrays, (GLsizei count, const GLuint* arrays), (count, arrays))
MOSAIC_FORWARD_VOID(glDisable, (GLenum capability), (capability))
MOSAIC_FORWARD_VOID(glDisableVertexAttribArray, (GLuint index), (index))
MOSAIC_FORWARD_VOID(glEnable, (GLenum capability), (capability))
MOSAIC_FORWARD_VOID(glEnableVertexAttribArray, (GLuint index), (index))
MOSAIC_FORWARD_VOID(glGenBuffers, (GLsizei count, GLuint* buffers), (count, buffers))
MOSAIC_FORWARD_VOID(glGenTextures, (GLsizei count, GLuint* textures), (count, textures))
MOSAIC_FORWARD_VOID(glGenVertexArrays, (GLsizei count, GLuint* arrays), (count, arrays))
MOSAIC_FORWARD_VOID(glBufferSubData, (GLenum target, GLintptr offset, GLsizeiptr size,
                                       const GLvoid* data), (target, offset, size, data))

// OpenGL 1.5 promoted ARB_vertex_buffer_object without changing these ABIs.
// Some macOS CAD libraries still import the extension spellings directly.
// Export both names from the OpenGL facade and route them to the same GLES
// objects so dyld can load those libraries before they query capabilities.
__attribute__((visibility("default")))
void glBindBufferARB(GLenum target, GLuint buffer) {
    glBindBuffer(target, buffer);
}

__attribute__((visibility("default")))
void glBufferDataARB(GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage) {
    glBufferData(target, size, data, usage);
}

__attribute__((visibility("default")))
void glDeleteBuffersARB(GLsizei count, const GLuint* buffers) {
    glDeleteBuffers(count, buffers);
}

__attribute__((visibility("default")))
void glGenBuffersARB(GLsizei count, GLuint* buffers) {
    glGenBuffers(count, buffers);
}

MOSAIC_FORWARD_VOID(glPixelStorei, (GLenum pname, GLint parameter), (pname, parameter))
MOSAIC_FORWARD_VOID(glScissor, (GLint x, GLint y, GLsizei width, GLsizei height),
                    (x, y, width, height))
MOSAIC_FORWARD_VOID(glTexImage2D, (GLenum target, GLint level, GLint internalFormat,
                                    GLsizei width, GLsizei height, GLint border,
                                    GLenum format, GLenum type, const GLvoid* pixels),
                    (target, level, internalFormat, width, height, border, format, type, pixels))
MOSAIC_FORWARD_VOID(glTexParameteri, (GLenum target, GLenum pname, GLint parameter),
                    (target, pname, parameter))
MOSAIC_FORWARD_VOID(glUniform1i, (GLint location, GLint value), (location, value))
MOSAIC_FORWARD_VOID(glUniformMatrix4fv, (GLint location, GLsizei count, GLboolean transpose,
                                          const GLfloat* value),
                    (location, count, transpose, value))
MOSAIC_FORWARD_VOID(glLinkProgram, (GLuint program), (program))
MOSAIC_FORWARD_VOID(glDetachShader, (GLuint program, GLuint shader), (program, shader))
MOSAIC_FORWARD_VOID(glVertexAttribPointer, (GLuint index, GLint size, GLenum type,
                                             GLboolean normalized, GLsizei stride,
                                             const GLvoid* pointer),
                    (index, size, type, normalized, stride, pointer))
MOSAIC_FORWARD_VOID(glFinish, (void), ())
MOSAIC_FORWARD_VOID(glFlush, (void), ())
MOSAIC_FORWARD_VOID(glReadPixels, (GLint x, GLint y, GLsizei width, GLsizei height,
                                    GLenum format, GLenum type, GLvoid* pixels),
                    (x, y, width, height, format, type, pixels))

MOSAIC_FORWARD_RET(GLuint, glCreateProgram, (void), (), 0)
MOSAIC_FORWARD_RET(GLuint, glCreateShader, (GLenum type), (type), 0)
MOSAIC_FORWARD_RET(GLint, glGetAttribLocation, (GLuint program, const char* name),
                    (program, name), -1)
MOSAIC_FORWARD_RET(GLint, glGetUniformLocation, (GLuint program, const char* name),
                    (program, name), -1)
MOSAIC_FORWARD_VOID(glGetShaderiv, (GLuint shader, GLenum pname, GLint* value),
                    (shader, pname, value))
MOSAIC_FORWARD_VOID(glGetProgramiv, (GLuint program, GLenum pname, GLint* value),
                    (program, pname, value))
MOSAIC_FORWARD_VOID(glGetShaderInfoLog, (GLuint shader, GLsizei maxLength, GLsizei* length,
                                          char* infoLog),
                    (shader, maxLength, length, infoLog))
MOSAIC_FORWARD_VOID(glGetProgramInfoLog, (GLuint program, GLsizei maxLength, GLsizei* length,
                                           char* infoLog),
                    (program, maxLength, length, infoLog))
MOSAIC_FORWARD_VOID(glGetVertexAttribiv, (GLuint index, GLenum pname, GLint* value),
                    (index, pname, value))
MOSAIC_FORWARD_VOID(glGetVertexAttribPointerv, (GLuint index, GLenum pname, GLvoid** pointer),
                    (index, pname, pointer))
MOSAIC_FORWARD_RET(GLenum, glGetError, (void), (), 0)
MOSAIC_FORWARD_RET(GLboolean, glIsEnabled, (GLenum capability), (capability), 0)
MOSAIC_FORWARD_RET(GLboolean, glIsProgram, (GLuint program), (program), 0)
MOSAIC_FORWARD_RET(GLenum, glCheckFramebufferStatus, (GLenum target), (target), 0)
MOSAIC_FORWARD_RET(GLboolean, glIsFramebuffer, (GLuint framebuffer), (framebuffer), 0)
MOSAIC_FORWARD_RET(GLboolean, glIsRenderbuffer, (GLuint renderbuffer), (renderbuffer), 0)

__attribute__((visibility("default")))
void glClear(GLbitfield mask) {
    typedef void (*MosaicProc)(GLbitfield);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glClear");
    if (MosaicGLTraceClearCount < 4) {
        ++MosaicGLTraceClearCount;
        MosaicTraceGL("glClear #%u mask=0x%04x", MosaicGLTraceClearCount, mask);
    }
    if (proc != NULL) proc(mask);
}

__attribute__((visibility("default")))
void glClearColor(GLclampf red, GLclampf green, GLclampf blue, GLclampf alpha) {
    typedef void (*MosaicProc)(GLclampf, GLclampf, GLclampf, GLclampf);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glClearColor");
    if (MosaicGLTraceClearCount < 4) {
        MosaicTraceGL("glClearColor %.3f %.3f %.3f %.3f", red, green, blue, alpha);
    }
    if (proc != NULL) proc(red, green, blue, alpha);
}

__attribute__((visibility("default")))
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid* indices) {
    typedef void (*MosaicProc)(GLenum, GLsizei, GLenum, const GLvoid*);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glDrawElements");
    if (MosaicGLTraceDrawCount < 8) {
        ++MosaicGLTraceDrawCount;
        MosaicTraceGL("glDrawElements #%u mode=0x%04x count=%d type=0x%04x indices=%p",
                      MosaicGLTraceDrawCount, mode, count, type, indices);
    }
    if (proc != NULL) proc(mode, count, type, indices);
}

__attribute__((visibility("default")))
void glDrawElementsBaseVertex(GLenum mode, GLsizei count, GLenum type,
                              const GLvoid* indices, GLint baseVertex) {
    typedef void (*MosaicProc)(GLenum, GLsizei, GLenum, const GLvoid*);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glDrawElements");
    if (MosaicGLTraceBaseVertexCount < 8) {
        ++MosaicGLTraceBaseVertexCount;
        MosaicTraceGL("glDrawElementsBaseVertex #%u mode=0x%04x count=%d type=0x%04x base=%d indices=%p",
                      MosaicGLTraceBaseVertexCount, mode, count, type,
                      baseVertex, indices);
    }
    if (baseVertex != 0) {
        typedef void (*BaseVertexProc)(GLenum, GLsizei, GLenum, const GLvoid*, GLint);
        static BaseVertexProc baseProc;
        if (baseProc == NULL)
            baseProc = (BaseVertexProc)MosaicOpenGLESResolve("glDrawElementsBaseVertex");
        if (baseProc == NULL)
            baseProc = (BaseVertexProc)MosaicOpenGLESResolve("glDrawElementsBaseVertexEXT");
        if (baseProc != NULL) {
            baseProc(mode, count, type, indices, baseVertex);
            return;
        }
    }
    if (proc != NULL) proc(mode, count, type, indices);
}

__attribute__((visibility("default")))
void glUseProgram(GLuint program) {
    typedef void (*MosaicProc)(GLuint);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glUseProgram");
    if (MosaicGLTraceProgramCount < 8) {
        ++MosaicGLTraceProgramCount;
        MosaicTraceGL("glUseProgram #%u id=%u", MosaicGLTraceProgramCount, program);
    }
    if (proc != NULL) proc(program);
}

__attribute__((visibility("default")))
void glViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    typedef void (*MosaicProc)(GLint, GLint, GLsizei, GLsizei);
    static MosaicProc proc;
    if (proc == NULL) proc = (MosaicProc)MosaicOpenGLESResolve("glViewport");
    if (MosaicGLTraceClearCount < 4) {
        MosaicTraceGL("glViewport %d,%d %dx%d", x, y, width, height);
    }
    if (proc != NULL) proc(x, y, width, height);
}

__attribute__((visibility("default")))
void MosaicOpenGLBindFramebuffer(GLenum target, GLuint framebuffer) {
    typedef void (*MosaicProc)(GLenum, GLuint);
    MosaicProc proc = (MosaicProc)MosaicOpenGLESResolve("glBindFramebuffer");
    if (proc != NULL) {
        const GLuint actual = framebuffer == 0 ? MosaicOpenGLDefaultFramebuffer() : framebuffer;
        proc(target, actual);
    }
}

__attribute__((visibility("default")))
void glBindFramebuffer(GLenum target, GLuint framebuffer) {
    MosaicOpenGLBindFramebuffer(target, framebuffer);
}

static char* MosaicReplaceAllOwned(char* source, const char* needle, const char* replacement) {
    if (source == NULL || needle == NULL || replacement == NULL || needle[0] == '\0') return source;
    size_t count = 0;
    const size_t needleLength = strlen(needle);
    const size_t replacementLength = strlen(replacement);
    for (const char* cursor = source; (cursor = strstr(cursor, needle)) != NULL;
         cursor += needleLength) {
        ++count;
    }
    if (count == 0) return source;

    const size_t sourceLength = strlen(source);
    size_t resultLength = sourceLength;
    if (replacementLength >= needleLength) {
        const size_t growth = replacementLength - needleLength;
        if (growth != 0 && count > (SIZE_MAX - sourceLength - 1U) / growth) return source;
        resultLength += count * growth;
    } else {
        const size_t shrink = needleLength - replacementLength;
        if (shrink != 0 && count > sourceLength / shrink) return source;
        resultLength -= count * shrink;
    }
    if (resultLength == SIZE_MAX) return source;
    char* result = (char*)malloc(resultLength + 1U);
    if (result == NULL) return source;

    const char* input = source;
    char* output = result;
    const char* match;
    while ((match = strstr(input, needle)) != NULL) {
        const size_t prefixLength = (size_t)(match - input);
        memcpy(output, input, prefixLength);
        output += prefixLength;
        memcpy(output, replacement, replacementLength);
        output += replacementLength;
        input = match + needleLength;
    }
    strcpy(output, input);
    free(source);
    return result;
}

static const char* MosaicFindBytes(const char* bytes, size_t length,
                                   const char* needle, size_t needleLength) {
    if (bytes == NULL || needle == NULL || needleLength == 0 || needleLength > length) return NULL;
    const size_t last = length - needleLength;
    for (size_t offset = 0; offset <= last; ++offset) {
        if (bytes[offset] == needle[0] &&
            memcmp(bytes + offset, needle, needleLength) == 0) return bytes + offset;
    }
    return NULL;
}

static char* MosaicTranslateGLSLSource(const char* source, size_t sourceLength) {
    static const size_t kMaximumTranslatedGLSLBytes = 16U * 1024U * 1024U;
    static const char versionMarker[] = "#version";
    if (source == NULL || sourceLength == 0 || sourceLength > kMaximumTranslatedGLSLBytes ||
        memchr(source, '\0', sourceLength) != NULL) return NULL;

    const char* marker = MosaicFindBytes(source, sourceLength,
                                         versionMarker, sizeof(versionMarker) - 1U);
    if (marker == NULL) return NULL;
    const char* end = source + sourceLength;
    const char* version = marker + sizeof(versionMarker) - 1U;
    while (version < end && (*version == ' ' || *version == '\t')) ++version;
    if ((size_t)(end - version) < 3U) return NULL;
    const BOOL legacy120 = memcmp(version, "120", 3U) == 0;
    if (!legacy120 && memcmp(version, "150", 3U) != 0 && memcmp(version, "330", 3U) != 0)
        return NULL;
    if ((size_t)(end - version) > 3U) {
        const char delimiter = version[3];
        if (delimiter != ' ' && delimiter != '\t' && delimiter != '\r' && delimiter != '\n')
            return NULL;
    }

    const size_t markerOffset = (size_t)(marker - source);
    const char* lineEnd = memchr(marker, '\n', sourceLength - markerOffset);
    const size_t bodyOffset = lineEnd == NULL ? sourceLength : (size_t)(lineEnd - source) + 1U;
    const size_t prefixLength = markerOffset;
    const size_t bodyLength = sourceLength - bodyOffset;
    const BOOL fragment120 = legacy120 &&
        (MosaicFindBytes(source + bodyOffset, bodyLength, "gl_FragColor", sizeof("gl_FragColor") - 1U) != NULL ||
         MosaicFindBytes(source + bodyOffset, bodyLength, "gl_FragData[0]", sizeof("gl_FragData[0]") - 1U) != NULL);
    const char* replacement = fragment120
        ? "#version 300 es\n"
          "precision highp float;\n"
          "precision highp int;\n"
          "out vec4 mosaic_FragColor;\n"
        : "#version 300 es\n"
          "precision highp float;\n"
          "precision highp int;\n";
    const size_t replacementLength = strlen(replacement);
    if (prefixLength > SIZE_MAX - replacementLength ||
        prefixLength + replacementLength > SIZE_MAX - bodyLength - 1U) return NULL;
    char* translated = (char*)malloc(prefixLength + replacementLength + bodyLength + 1U);
    if (translated == NULL) return NULL;
    memcpy(translated, source, prefixLength);
    memcpy(translated + prefixLength, replacement, replacementLength);
    memcpy(translated + prefixLength + replacementLength, source + bodyOffset, bodyLength);
    translated[prefixLength + replacementLength + bodyLength] = '\0';

    if (legacy120) {
        translated = MosaicReplaceAllOwned(translated, "attribute ", "in ");
        translated = MosaicReplaceAllOwned(
            translated, "varying ", fragment120 ? "in " : "out ");
        translated = MosaicReplaceAllOwned(translated, "texture2D(", "texture(");
        translated = MosaicReplaceAllOwned(translated, "textureCube(", "texture(");
        translated = MosaicReplaceAllOwned(
            translated, "gl_FragData[0]", "mosaic_FragColor");
        translated = MosaicReplaceAllOwned(
            translated, "gl_FragColor", "mosaic_FragColor");
        static BOOL loggedVertex120 = NO;
        static BOOL loggedFragment120 = NO;
        BOOL* logged = fragment120 ? &loggedFragment120 : &loggedVertex120;
        if (!*logged) {
            *logged = YES;
            MosaicTraceGL("translated GLSL 120 %s shader to GLES 300",
                          fragment120 ? "fragment" : "vertex");
        }
    }
    return translated;
}

__attribute__((visibility("default")))
void MosaicOpenGLShaderSource(GLuint shader, GLsizei count, const char* const* strings,
                              const GLint* lengths) {
    typedef void (*MosaicProc)(GLuint, GLsizei, const char* const*, const GLint*);
    MosaicProc proc = (MosaicProc)MosaicOpenGLESResolve("glShaderSource");
    if (proc == NULL || strings == NULL || count <= 0) return;
    const size_t entryCount = (size_t)count;
    const char** translated = (const char**)calloc(entryCount, sizeof(char*));
    char** owned = (char**)calloc(entryCount, sizeof(char*));
    GLint* forwardedLengths = (GLint*)calloc(entryCount, sizeof(GLint));
    if (translated == NULL || owned == NULL || forwardedLengths == NULL) {
        free(translated);
        free(owned);
        free(forwardedLengths);
        proc(shader, count, strings, lengths);
        return;
    }
    for (GLsizei index = 0; index < count; ++index) {
        const char* source = strings[index] != NULL ? strings[index] : "";
        const GLint declaredLength = lengths != NULL ? lengths[index] : -1;
        const size_t sourceLength = declaredLength >= 0
            ? (size_t)declaredLength : strlen(source);
        char* copy = MosaicTranslateGLSLSource(source, sourceLength);
        if (copy == NULL) {
            translated[index] = source;
            forwardedLengths[index] = declaredLength;
            continue;
        }
        const size_t translatedLength = strlen(copy);
        if (translatedLength > INT32_MAX) {
            free(copy);
            translated[index] = source;
            forwardedLengths[index] = declaredLength;
            continue;
        }
        translated[index] = copy;
        owned[index] = copy;
        forwardedLengths[index] = (GLint)translatedLength;
    }
    proc(shader, count, translated, forwardedLengths);
    for (GLsizei index = 0; index < count; ++index) free(owned[index]);
    free(forwardedLengths);
    free(owned);
    free(translated);
}

__attribute__((visibility("default")))
void glShaderSource(GLuint shader, GLsizei count, const char* const* strings,
                    const GLint* lengths) {
    MosaicOpenGLShaderSource(shader, count, strings, lengths);
}

#undef MOSAIC_FORWARD_VOID
#undef MOSAIC_FORWARD_RET
#undef MOSAIC_GL_DIRECT_VOID
#undef MOSAIC_GL_DIRECT_RET

#pragma clang diagnostic pop
