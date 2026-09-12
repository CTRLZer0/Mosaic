/*
 * Mosaic — provider-neutral desktop OpenGL facade.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/graphics/OpenGLFacade.h>

#include <mosaic/graphics/GraphicsBackendC.h>

namespace {

template <typename Function>
Function resolve(const char* symbol) {
    return reinterpret_cast<Function>(
        MOSAICGraphicsResolveCurrentSymbol(MOSAICGraphicsAPIOpenGL, symbol));
}

}  // namespace

extern "C" {

void* MOSAICOpenGLResolveCurrentSymbol(const char* symbol) {
    if (symbol == nullptr || symbol[0] == '\0') return nullptr;
    return MOSAICGraphicsResolveCurrentSymbol(MOSAICGraphicsAPIOpenGL, symbol);
}

const unsigned char* MOSAICOpenGLGetString(uint32_t name) {
    using Proc = const unsigned char* (*)(uint32_t);
    const auto proc = resolve<Proc>("glGetString");
    return proc != nullptr ? proc(name) : nullptr;
}

const unsigned char* MOSAICOpenGLGetStringi(uint32_t name, uint32_t index) {
    using Proc = const unsigned char* (*)(uint32_t, uint32_t);
    const auto proc = resolve<Proc>("glGetStringi");
    return proc != nullptr ? proc(name, index) : nullptr;
}

int MOSAICOpenGLGetInteger(uint32_t pname, int32_t* value) {
    if (value == nullptr) return 0;
    using Proc = void (*)(uint32_t, int32_t*);
    const auto proc = resolve<Proc>("glGetIntegerv");
    if (proc == nullptr) return 0;
    proc(pname, value);
    return 1;
}

uint32_t MOSAICOpenGLGetError(void) {
    using Proc = uint32_t (*)(void);
    const auto proc = resolve<Proc>("glGetError");
    return proc != nullptr ? proc() : 0;
}

}  // extern "C"
