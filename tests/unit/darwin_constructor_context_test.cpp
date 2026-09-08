#include <mosaic/runtime/DarwinProcessContext.h>

#include <cassert>
#include <cstring>
#include <dlfcn.h>
#include <iostream>

namespace {
using IntGetter = int (*)();
using StringGetter = const char* (*)();

template <typename T>
T loadSymbol(void* handle, const char* name) {
    void* symbol = dlsym(handle, name);
    assert(symbol != nullptr);
    return reinterpret_cast<T>(symbol);
}
}

int main(int argc, char** argv) {
    assert(argc == 2);
    const char* hostProgname = getprogname();
    char guest0[] = "/guest/OpenCode";
    char guest1[] = "--version";
    char* guestArgv[] = {guest0, guest1, nullptr};
    char token[] = "MOSAIC_CONSTRUCTOR_TOKEN=constructor-visible";
    char* guestEnv[] = {token, nullptr};

    MosaicDarwinProcessGlobals globals{};
    mosaicDarwinInstallProcessGlobals(&globals, 2, guestArgv, guestEnv);
    void* handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    assert(handle != nullptr);

    auto getArgc = loadSymbol<IntGetter>(handle, "mosaic_fixture_constructor_argc");
    auto getArgv0 = loadSymbol<StringGetter>(handle, "mosaic_fixture_constructor_argv0");
    auto getToken = loadSymbol<StringGetter>(handle, "mosaic_fixture_constructor_token");
    auto getProgname = loadSymbol<StringGetter>(handle, "mosaic_fixture_constructor_progname");

    assert(getArgc() == 2);
    assert(std::strcmp(getArgv0(), "/guest/OpenCode") == 0);
    assert(std::strcmp(getToken(), "constructor-visible") == 0);
    assert(std::strcmp(getProgname(), "OpenCode") == 0);

    dlclose(handle);
    mosaicDarwinRestoreProcessGlobals(&globals);
    if (hostProgname != nullptr) assert(std::strcmp(getprogname(), hostProgname) == 0);

    std::cout << "darwin constructor process context passed\n";
    return 0;
}
