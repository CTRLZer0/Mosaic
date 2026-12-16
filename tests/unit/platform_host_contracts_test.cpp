/*
 * Mosaic - shared host platform contract tests.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/platform/Environment.h>
#include <mosaic/platform/Memory.h>
#include <mosaic/platform/Path.h>
#include <mosaic/platform/Process.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "platform host contract test failed: " << message << '\n';
        std::exit(1);
    }
}

void testMemoryContracts() {
    using namespace mosaic::platform;
    const size_t page = pageSize();
    require(page > 0 && (page & (page - 1)) == 0, "host page size is a non-zero power of two");

    size_t rounded = 0;
    require(roundUpToPage(0, rounded) && rounded == 0, "zero rounds to zero pages");
    require(roundUpToPage(page, rounded) && rounded == page, "exact page size stays one page");
    require(roundUpToPage(page + 1, rounded) && rounded == page * 2,
            "partial page rounds up to the next page");
    require(!roundUpToPage(std::numeric_limits<size_t>::max(), rounded),
            "page rounding rejects size_t overflow");
    require(allocateAnonymous(0, MemoryProtect::ReadWrite) == nullptr,
            "zero-sized anonymous allocation is rejected");
    require(!protectMemory(nullptr, page, MemoryProtect::ReadWrite),
            "protecting a null range fails explicitly");

    void* allocation = allocateAnonymous(page * 2, MemoryProtect::ReadWrite);
    require(allocation != nullptr, "anonymous read-write allocation succeeds");
    auto* bytes = static_cast<unsigned char*>(allocation);
    bytes[0] = 0x5a;
    bytes[page] = 0xa5;
    require(protectMemory(allocation, page * 2, MemoryProtect::Read),
            "anonymous pages can be reprotected read-only");
    require(bytes[0] == 0x5a && bytes[page] == 0xa5,
            "reprotected anonymous pages retain their contents");
    require(protectMemory(allocation, page * 2, MemoryProtect::ReadWrite),
            "anonymous pages can be reprotected read-write");
    bytes[1] = 0x33;
    require(protectMemory(allocation, page * 2, MemoryProtect::None),
            "anonymous pages can be protected as no-access");
    require(protectMemory(allocation, page * 2, MemoryProtect::ReadWrite),
            "anonymous pages can return from no-access");
    flushInstructionCache(allocation, page);
    deallocateAnonymous(allocation, page * 2);
}

void testFileMappingContracts() {
    using namespace mosaic::platform;
    const auto path = std::filesystem::temp_directory_path() /
                      ("mosaic-platform-map-" + std::to_string(currentProcessId()) + ".bin");
    const std::string contents = "mosaic host memory contract";
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        require(output.good(), "mapped-file fixture can be created");
        output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        require(output.good(), "mapped-file fixture contents can be written");
    }

    std::string error = "not cleared";
    void* mapping = mapFileReadOnly(path.string().c_str(), 0, contents.size(), error);
    require(mapping != nullptr && error.empty(), "read-only file mapping returns a valid view");
    require(std::memcmp(mapping, contents.data(), contents.size()) == 0,
            "read-only file mapping exposes fixture contents");
    unmapFile(mapping, contents.size());

    std::string oversizedError;
    require(mapFileReadOnly(path.string().c_str(), 0, contents.size() + 1, oversizedError) ==
                    nullptr &&
                !oversizedError.empty(),
            "file mapping rejects ranges past end-of-file");
    unmapFile(nullptr, 0);

    std::error_code cleanupError;
    std::filesystem::remove(path, cleanupError);
}

void testProcessPathAndEnvironmentContracts() {
    using namespace mosaic::platform;
    require(currentProcessId() != 0, "current process id is non-zero");

    const auto input = std::filesystem::path("relative") / "child";
    const auto hostPath = hostFilesystemPath(input);
#if defined(_WIN32)
    require(hostPath.is_absolute() && hostPath.native().starts_with(L"\\\\?\\"),
            "Windows host paths use the absolute extended-length namespace");
#else
    require(hostPath == input, "POSIX host path normalization preserves the input path");
#endif

    const char* name = "MOSAIC_PLATFORM_CONTRACT_TEST_VARIABLE";
    unsetEnvironmentVariable(name);
    setEnvironmentVariable(name, "mosaic-value");
    const std::string expected = std::string(name) + "=mosaic-value";
    const auto pointers = environmentPointers();
    require(pointers.size() >= 2 && pointers.back() == nullptr,
            "environment pointers are null-terminated");
    const bool present = std::any_of(pointers.begin(), pointers.end() - 1, [&](const char* entry) {
        return entry != nullptr && expected == entry;
    });
    require(present, "set environment variable is visible to host contract");

    unsetEnvironmentVariable(name);
    const std::string prefix = std::string(name) + "=";
    const auto after = environmentPointers();
    require(after.size() >= 1 && after.back() == nullptr,
            "environment pointers remain null-terminated after unset");
    const bool absent = std::none_of(after.begin(), after.end() - 1, [&](const char* entry) {
        return entry != nullptr && std::string_view(entry).starts_with(prefix);
    });
    require(absent, "unset environment variable is removed from host contract");
}

} // namespace

int main() {
    testMemoryContracts();
    testFileMappingContracts();
    testProcessPathAndEnvironmentContracts();
    std::cout << "platform host contracts passed\n";
    return 0;
}
