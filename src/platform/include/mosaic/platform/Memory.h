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
};

size_t pageSize();
bool roundUpToPage(size_t value, size_t& result);

void* allocateAnonymous(size_t size, MemoryProtect protect);
bool protectMemory(void* address, size_t size, MemoryProtect protect);
void deallocateAnonymous(void* address, size_t size);
void flushInstructionCache(void* address, size_t size);

void* mapFileReadOnly(const char* path, uint64_t offset, size_t size, std::string& error);
void unmapFile(void* address, size_t size);

}  // namespace mosaic::platform
