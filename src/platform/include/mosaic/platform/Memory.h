#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace mosaic::platform {

enum class MemoryProtect {
    None,
    Read,
    ReadWrite,
    ReadExecute,

    /// Writable and executable host pages. Guest images built for 4 KiB pages can
    /// place a writable and an executable segment inside one larger host page, so
    /// a direct mapping cannot represent them with host-granular protection.
    /// Hosts may refuse it: callers treat a null allocation or a failed protect as
    /// "this image needs a translation/emulated-page backend".
    ReadWriteExecute,
};

size_t pageSize();
bool roundUpToPage(size_t value, size_t& result);

void* allocateAnonymous(size_t size, MemoryProtect protect);
// Reserve address space without committing backing pages. Sparse guest images
// keep multi-gigabyte virtual gaps unmapped while materialized segments are
// committed individually with commitAnonymous().
void* reserveAnonymous(size_t size);
bool commitAnonymous(void* address, size_t size, MemoryProtect protect);
bool protectMemory(void* address, size_t size, MemoryProtect protect);
void deallocateAnonymous(void* address, size_t size);
void flushInstructionCache(void* address, size_t size);

void* mapFileReadOnly(const char* path, uint64_t offset, size_t size, std::string& error);
void unmapFile(void* address, size_t size);

}  // namespace mosaic::platform
