#include <mosaic/platform/DynamicLoader.h>

#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace mosaic::platform {
namespace {

thread_local std::string lastError;

} // namespace

void* defaultLibraryHandle() {
#if defined(_WIN32)
    return GetModuleHandleA(nullptr);
#else
    return RTLD_DEFAULT;
#endif
}

void* openLibrary(const char* path) {
    lastError.clear();
#if defined(_WIN32)
    if (path == nullptr)
        return GetModuleHandleA(nullptr);
    constexpr DWORD kSafeSearch =
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
    HMODULE module = LoadLibraryExA(path, nullptr, kSafeSearch);
    if (module == nullptr) {
        lastError = "unable to load library with safe dependency search";
    }
    return module;
#else
    void* handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr) {
        const char* error = dlerror();
        lastError = error != nullptr ? error : "unable to load library";
    }
    return handle;
#endif
}

void closeLibrary(void* library) {
    if (library == nullptr)
        return;
#if defined(_WIN32)
    if (library == GetModuleHandleA(nullptr))
        return;
    FreeLibrary(static_cast<HMODULE>(library));
#else
    if (library == RTLD_DEFAULT)
        return;
    dlclose(library);
#endif
}

void* lookupSymbol(void* library, const char* name) {
    lastError.clear();
    if (name == nullptr)
        return nullptr;
#if defined(_WIN32)
    if (library == nullptr)
        library = GetModuleHandleA(nullptr);
    FARPROC symbol = GetProcAddress(static_cast<HMODULE>(library), name);
    if (symbol == nullptr)
        lastError = "symbol not found";
    return reinterpret_cast<void*>(symbol);
#else
    void* symbol = dlsym(library, name);
    if (symbol == nullptr) {
        const char* error = dlerror();
        if (error != nullptr)
            lastError = error;
    }
    return symbol;
#endif
}

const char* lastLoaderError() {
    return lastError.empty() ? nullptr : lastError.c_str();
}

} // namespace mosaic::platform
