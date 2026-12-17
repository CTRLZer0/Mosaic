#include <mosaic/platform/Memory.h>

#include <cstring>
#include <limits>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <libkern/OSCacheControl.h>
#endif
#endif

namespace mosaic::platform {
namespace {

bool roundUp(size_t value, size_t alignment, size_t& result) {
    if (alignment == 0 || value > std::numeric_limits<size_t>::max() - (alignment - 1)) {
        return false;
    }
    result = (value + alignment - 1) & ~(alignment - 1);
    return true;
}

#if defined(_WIN32)
DWORD winProtect(MemoryProtect protect) {
    switch (protect) {
        case MemoryProtect::None:
            return PAGE_NOACCESS;
        case MemoryProtect::Read:
            return PAGE_READONLY;
        case MemoryProtect::ReadWrite:
            return PAGE_READWRITE;
        case MemoryProtect::ReadExecute:
            return PAGE_EXECUTE_READ;
        case MemoryProtect::ReadWriteExecute:
            return PAGE_EXECUTE_READWRITE;
    }
    return PAGE_NOACCESS;
}
#else
int posixProtect(MemoryProtect protect) {
    switch (protect) {
        case MemoryProtect::None:
            return PROT_NONE;
        case MemoryProtect::Read:
            return PROT_READ;
        case MemoryProtect::ReadWrite:
            return PROT_READ | PROT_WRITE;
        case MemoryProtect::ReadExecute:
            return PROT_READ | PROT_EXEC;
        case MemoryProtect::ReadWriteExecute:
            return PROT_READ | PROT_WRITE | PROT_EXEC;
    }
    return PROT_NONE;
}
#endif

}  // namespace

size_t pageSize() {
#if defined(_WIN32)
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return info.dwPageSize != 0 ? static_cast<size_t>(info.dwPageSize) : 4096;
#else
    const long value = sysconf(_SC_PAGESIZE);
    return value > 0 ? static_cast<size_t>(value) : 4096;
#endif
}

bool roundUpToPage(size_t value, size_t& result) {
    return roundUp(value, pageSize(), result);
}

void* allocateAnonymous(size_t size, MemoryProtect protect) {
    if (size == 0) return nullptr;
#if defined(_WIN32)
    return VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, winProtect(protect));
#else
#if defined(MAP_ANON)
    constexpr int anonymousFlag = MAP_ANON;
#else
    constexpr int anonymousFlag = MAP_ANONYMOUS;
#endif
    void* address = mmap(nullptr, size, posixProtect(protect),
                         MAP_PRIVATE | anonymousFlag, -1, 0);
    return address == MAP_FAILED ? nullptr : address;
#endif
}

void* reserveAnonymous(size_t size) {
    if (size == 0) return nullptr;
#if defined(_WIN32)
    return VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS);
#else
#if defined(MAP_ANON)
    constexpr int anonymousFlag = MAP_ANON;
#else
    constexpr int anonymousFlag = MAP_ANONYMOUS;
#endif
    void* address = mmap(nullptr, size, PROT_NONE,
                         MAP_PRIVATE | anonymousFlag, -1, 0);
    return address == MAP_FAILED ? nullptr : address;
#endif
}

bool commitAnonymous(void* address, size_t size, MemoryProtect protect) {
    if (address == nullptr || size == 0) return false;
#if defined(_WIN32)
    return VirtualAlloc(address, size, MEM_COMMIT, winProtect(protect)) != nullptr;
#else
    return mprotect(address, size, posixProtect(protect)) == 0;
#endif
}

bool protectMemory(void* address, size_t size, MemoryProtect protect) {
    if (address == nullptr || size == 0) return false;
#if defined(_WIN32)
    DWORD previous = 0;
    return VirtualProtect(address, size, winProtect(protect), &previous) != 0;
#else
    return mprotect(address, size, posixProtect(protect)) == 0;
#endif
}

void deallocateAnonymous(void* address, size_t size) {
    if (address == nullptr || size == 0) return;
#if defined(_WIN32)
    (void)size;
    VirtualFree(address, 0, MEM_RELEASE);
#else
    munmap(address, size);
#endif
}

void flushInstructionCache(void* address, size_t size) {
    if (address == nullptr || size == 0) return;
#if defined(_WIN32)
    FlushInstructionCache(GetCurrentProcess(), address, size);
#elif defined(__APPLE__)
    sys_icache_invalidate(address, size);
#elif defined(__GNUC__)
    __builtin___clear_cache(static_cast<char*>(address),
                            static_cast<char*>(address) + size);
#else
    (void)address;
    (void)size;
#endif
}

void* mapFileReadOnly(const char* path, uint64_t offset, size_t size, std::string& error) {
    error.clear();
    if (path == nullptr || size == 0) {
        error = "invalid file mapping arguments";
        return nullptr;
    }
#if defined(_WIN32)
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = "unable to open mapped file";
        return nullptr;
    }
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(file, &fileSize) ||
        offset > static_cast<uint64_t>(fileSize.QuadPart) ||
        size > static_cast<uint64_t>(fileSize.QuadPart) - offset) {
        CloseHandle(file);
        error = "mapped file is smaller than its requested range";
        return nullptr;
    }
    HANDLE mapping = CreateFileMappingA(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(file);
    if (mapping == nullptr) {
        error = "unable to create file mapping";
        return nullptr;
    }
    ULARGE_INTEGER mapOffset;
    mapOffset.QuadPart = offset;
    void* address = MapViewOfFile(mapping, FILE_MAP_READ, mapOffset.HighPart, mapOffset.LowPart,
                                  size);
    CloseHandle(mapping);
    if (address == nullptr) {
        error = "unable to map file view";
        return nullptr;
    }
    return address;
#else
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        error = "unable to open mapped file";
        return nullptr;
    }
    struct stat info {};
    if (fstat(fd, &info) != 0) {
        close(fd);
        error = "unable to inspect mapped file";
        return nullptr;
    }
    if (offset > static_cast<uint64_t>(info.st_size) ||
        size > static_cast<uint64_t>(info.st_size) - offset) {
        close(fd);
        error = "mapped file is smaller than its requested range";
        return nullptr;
    }
    void* address = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, static_cast<off_t>(offset));
    close(fd);
    if (address == MAP_FAILED) {
        error = "unable to map file";
        return nullptr;
    }
    return address;
#endif
}

void unmapFile(void* address, size_t size) {
    if (address == nullptr) return;
#if defined(_WIN32)
    (void)size;
    UnmapViewOfFile(address);
#else
    munmap(address, size);
#endif
}

}  // namespace mosaic::platform
