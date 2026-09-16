#import <Foundation/Foundation.h>

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;

void MosaicOpenGLShaderSource(GLuint shader, GLsizei count,
                              const char* const* strings, const GLint* lengths);

static unsigned char gCaptured[4096];
static size_t gCapturedLength;
static GLint gForwardedLength;

static void CaptureShaderSource(GLuint shader, GLsizei count,
                                const char* const* strings, const GLint* lengths) {
    (void)shader;
    assert(count == 1);
    assert(strings != NULL && lengths != NULL && lengths[0] >= 0);
    gForwardedLength = lengths[0];
    gCapturedLength = (size_t)lengths[0];
    assert(gCapturedLength <= sizeof(gCaptured));
    memcpy(gCaptured, strings[0], gCapturedLength);
}

void* MosaicOpenGLESResolve(const char* name) {
    return strcmp(name, "glShaderSource") == 0 ? (void*)CaptureShaderSource : NULL;
}

unsigned int MosaicOpenGLDefaultFramebuffer(void) { return 0; }

static void resetCapture(void) {
    memset(gCaptured, 0, sizeof(gCaptured));
    gCapturedLength = 0;
    gForwardedLength = -1;
}

int main(void) {
    const char legacyLiteral[] = "#version 120\nvoid main(){gl_FragColor=vec4(1.0);}";
    const size_t legacyLength = sizeof(legacyLiteral) - 1U;
    char* legacy = malloc(legacyLength);
    assert(legacy != NULL);
    memcpy(legacy, legacyLiteral, legacyLength);
    const char* legacyStrings[] = {legacy};
    const GLint legacyLengths[] = {(GLint)legacyLength};
    MosaicOpenGLShaderSource(1, 1, legacyStrings, legacyLengths);
    assert(gForwardedLength > 0);
    assert(memmem(gCaptured, gCapturedLength, "#version 300 es", 15) != NULL);
    free(legacy);

    resetCapture();
    const unsigned char opaque[] = {'x', 'y', '\0', 'z'};
    const char* opaqueStrings[] = {(const char*)opaque};
    const GLint opaqueLengths[] = {4};
    MosaicOpenGLShaderSource(2, 1, opaqueStrings, opaqueLengths);
    assert(gForwardedLength == 4 && gCapturedLength == 4);
    assert(memcmp(gCaptured, opaque, sizeof(opaque)) == 0);

    puts("OpenGL explicit shader-length security contracts passed");
    return 0;
}
