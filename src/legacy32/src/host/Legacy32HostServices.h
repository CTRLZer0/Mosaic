#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32::host {

enum class OpenAccess : uint8_t { ReadOnly, WriteOnly, ReadWrite };
struct OpenOptions {
    OpenAccess access = OpenAccess::ReadOnly;
    bool nonBlocking = false;
    bool append = false;
    bool create = false;
    bool truncate = false;
    bool exclusive = false;
    bool noFollow = false;
    uint32_t mode = 0;
};

int openFile(const std::filesystem::path& path, const OpenOptions& options);
std::ptrdiff_t readFile(int fd, void* data, size_t size);
std::ptrdiff_t writeFile(int fd, const void* data, size_t size);
std::int64_t seekFile(int fd, std::int64_t offset, int whence) noexcept;
int closeFile(int fd) noexcept;
int accessPath(const std::filesystem::path& path, int mode) noexcept;
bool secureRandomBytes(std::span<uint8_t> out) noexcept;

uint32_t processId() noexcept;
uint32_t parentProcessId() noexcept;
std::optional<uint32_t> userId() noexcept;
std::optional<uint32_t> effectiveUserId() noexcept;
std::optional<uint32_t> groupId() noexcept;
std::optional<uint32_t> effectiveGroupId() noexcept;

core::Status syncFile(const std::filesystem::path& path);
core::Status syncDirectory(const std::filesystem::path& path);
core::Status atomicReplace(const std::filesystem::path& source,
                           const std::filesystem::path& destination);

size_t pageSize() noexcept;
void* reserveVirtualMemory(size_t size) noexcept;
core::Status setVirtualMemoryProtection(void* address, size_t size,
                                        bool readable, bool writable);
void releaseVirtualMemory(void* address, size_t size) noexcept;
core::Status restrictDirectoryToCurrentUser(const std::filesystem::path& path);

}  // namespace mosaic::legacy32::host
