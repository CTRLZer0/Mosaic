#include <mosaic/platform/Environment.h>

#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <stdlib.h>
#include <windows.h>
#endif

#if !defined(_WIN32)
extern char** environ;
#endif

namespace mosaic::platform {
namespace {

#if defined(_WIN32)
std::mutex& environmentMutex() {
    static std::mutex mutex;
    return mutex;
}

std::vector<std::string>& ownedEnvironment() {
    static std::vector<std::string> values;
    return values;
}

std::vector<char*>& environmentCache() {
    static std::vector<char*> cache;
    return cache;
}

void rebuildCacheLocked() {
    auto& cache = environmentCache();
    cache.clear();
    for (auto& value : ownedEnvironment()) {
        cache.push_back(value.data());
    }
    cache.push_back(nullptr);
}
#endif  // _WIN32

}  // namespace

void setEnvironmentVariable(const char* name, const char* value) {
    if (name == nullptr) return;
#if defined(_WIN32)
    _putenv_s(name, value != nullptr ? value : "");
#else
    if (value == nullptr) {
        unsetenv(name);
    } else {
        setenv(name, value, 1);
    }
#endif
}

void unsetEnvironmentVariable(const char* name) {
    if (name == nullptr) return;
#if defined(_WIN32)
    _putenv_s(name, "");
#else
    unsetenv(name);
#endif
}

char** environmentEntries() {
#if defined(_WIN32)
    std::lock_guard lock(environmentMutex());
    auto& owned = ownedEnvironment();
    owned.clear();
    char** entries = _environ;
    if (entries != nullptr) {
        for (char** cursor = entries; *cursor != nullptr; ++cursor) {
            owned.emplace_back(*cursor);
        }
    }
    rebuildCacheLocked();
    return environmentCache().data();
#else
    return ::environ;
#endif
}

std::vector<const char*> environmentPointers() {
    std::vector<const char*> pointers;
    char** entries = environmentEntries();
    if (entries == nullptr) {
        pointers.push_back(nullptr);
        return pointers;
    }
    for (char** cursor = entries; *cursor != nullptr; ++cursor) {
        pointers.push_back(*cursor);
    }
    pointers.push_back(nullptr);
    return pointers;
}

}  // namespace mosaic::platform
