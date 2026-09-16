#include <mosaic/platform/DynamicLoader.h>

#include <cassert>
#include <iostream>

int main() {
#if defined(__APPLE__)
    void* handle = mosaic::platform::openLibrary("/usr/lib/libSystem.B.dylib");
    assert(handle != nullptr);
    assert(mosaic::platform::lookupSymbol(handle, "malloc") != nullptr);
    mosaic::platform::closeLibrary(handle);
#else
    void* handle = mosaic::platform::defaultLibraryHandle();
    assert(handle != nullptr);
#endif
    std::cout << "platform dynamic-loader contracts passed\n";
    return 0;
}
