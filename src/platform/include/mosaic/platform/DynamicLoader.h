#pragma once

namespace mosaic::platform {

void* defaultLibraryHandle();
void* openLibrary(const char* path);
void closeLibrary(void* library);
void* lookupSymbol(void* library, const char* name);
const char* lastLoaderError();

}  // namespace mosaic::platform
