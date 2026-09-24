/*
 * Mosaic — Android bionic system surface contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Verifies the file status translation, guest memory, the guest
 *         environment, the dynamic loading boundary and the entry points this
 *         runtime refuses.
 * Changelog:
 * - 2026-09-18: initial system surface contract.
 */
#include <mosaic/android/AndroidBionicABI.h>
#include <mosaic/android/AndroidBionicDynamicABI.h>

#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>

#include <cstdio>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

void* symbol(const char* name) {
    return mosaic::android::resolveAndroidBionicSymbol("libc.so", name);
}

int* guestErrorPointer() {
    static const auto address = reinterpret_cast<int* (*)()>(symbol("__errno"));
    return address();
}

/// bionic's aarch64 file status, which the provider fills in.
struct AndroidFileStatus {
    uint64_t device;
    uint64_t inode;
    uint32_t mode;
    uint32_t links;
    uint32_t userId;
    uint32_t groupId;
    uint64_t specialDevice;
    uint64_t padding1;
    int64_t size;
    int32_t blockSize;
    int32_t padding2;
    int64_t blocks;
    struct { int64_t seconds, nanoseconds; } accessTime, modificationTime, changeTime;
    uint32_t unused4;
    uint32_t unused5;
};
static_assert(sizeof(AndroidFileStatus) == 128, "the Android stat structure is 128 bytes");

struct AndroidSystemName {
    char system[65];
    char node[65];
    char release[65];
    char version[65];
    char machine[65];
    char domain[65];
};

struct FakeLoaderState {
    int openCalls = 0;
    int symbolCalls = 0;
    int describeCalls = 0;
    int iterateCalls = 0;
    int closeCalls = 0;
};

int fakeCallback(void* info, unsigned long size, void* data) {
    assert(info != nullptr);
    assert(size == 64);
    ++static_cast<FakeLoaderState*>(data)->iterateCalls;
    return 0;
}

void* fakeOpen(void* context, const char* name) noexcept {
    auto* state = static_cast<FakeLoaderState*>(context);
    state->openCalls += 1;
    return std::strcmp(name, "libg.so") == 0 ? reinterpret_cast<void*>(0x1234) : nullptr;
}

void* fakeSymbol(void* context, void* handle, const char* name) noexcept {
    auto* state = static_cast<FakeLoaderState*>(context);
    state->symbolCalls += 1;
    if (handle != reinterpret_cast<void*>(0x1234)) return nullptr;
    return std::strcmp(name, "game_loop") == 0 ? reinterpret_cast<void*>(0x5678) : nullptr;
}

int fakeClose(void* context, void* handle) noexcept {
    auto* state = static_cast<FakeLoaderState*>(context);
    (void)handle;
    state->closeCalls += 1;
    return 0;
}

int fakeDescribe(void* context, const void* address, const char** libraryName,
                 void** libraryBase) noexcept {
    auto* state = static_cast<FakeLoaderState*>(context);
    state->describeCalls += 1;
    if (address != reinterpret_cast<const void*>(0x2000)) return 0;
    if (libraryName != nullptr) *libraryName = "libg.so";
    if (libraryBase != nullptr) *libraryBase = reinterpret_cast<void*>(0x1000);
    return 1;
}

int fakeIterate(void* context, int (*callback)(void*, unsigned long, void*), void* data,
                unsigned long size) noexcept {
    auto* state = static_cast<FakeLoaderState*>(context);
    state->iterateCalls += 1;
    return callback(data, size, data);
}

}  // namespace

int main() {
    using namespace mosaic::android;

    // --- file status -------------------------------------------------------
    char rootTemplate[] = "/tmp/mosaic-bionic-system-XXXXXX";
    char* root = mkdtemp(rootTemplate);
    assert(root != nullptr);
    configureAndroidBionicFileSandbox("/data/data/mosaic.contract", root);
    const std::string guestPath = "/data/data/mosaic.contract/status.bin";
    const std::string hostPath = std::string(root) + "/status.bin";
    {
        FILE* file = std::fopen(hostPath.c_str(), "wb");
        assert(file != nullptr);
        assert(std::fwrite("0123456789", 1, 10, file) == 10);
        std::fclose(file);
    }

    const auto pathStatus = reinterpret_cast<int (*)(const char*, void*)>(symbol("stat"));
    const auto fileStatus = reinterpret_cast<int (*)(int, void*)>(symbol("fstat"));
    const auto noFollowStatus = reinterpret_cast<int (*)(const char*, void*)>(symbol("lstat"));
    const auto systemName = reinterpret_cast<int (*)(void*)>(symbol("uname"));
    const auto resourceUsage = reinterpret_cast<int (*)(int, void*)>(symbol("getrusage"));
    assert(pathStatus && fileStatus && noFollowStatus && systemName && resourceUsage);

    AndroidFileStatus status{};
    assert(pathStatus(guestPath.c_str(), &status) == 0);
    assert(status.size == 10);
    assert((status.mode & 0xF000) == 0x8000 /* S_IFREG */);
    assert(status.inode != 0);
    assert(status.blockSize > 0);
    const int descriptor = ::open(hostPath.c_str(), O_RDONLY);
    assert(descriptor >= 0);
    AndroidFileStatus fdStatus{};
    assert(fileStatus(descriptor, &fdStatus) == 0);
    assert(fdStatus.size == status.size);
    assert(fdStatus.inode == status.inode);
    ::close(descriptor);
    assert(noFollowStatus(guestPath.c_str(), &fdStatus) == 0);
    assert(fdStatus.size == 10);
    AndroidFileStatus rejected{};
    *guestErrorPointer() = 0;
    assert(pathStatus("/etc/passwd", &rejected) < 0);
    assert(*guestErrorPointer() == 2);

    AndroidSystemName name{};
    assert(systemName(&name) == 0);
    assert(std::strcmp(name.system, "Linux") == 0);
    assert(std::strcmp(name.machine, "aarch64") == 0);
    assert(name.node[0] != '\0');
    assert(name.domain[0] == '\0');

    unsigned char usage[144] = {};
    assert(resourceUsage(0 /* RUSAGE_SELF */, usage) == 0);

    // --- guest memory ------------------------------------------------------
    const auto mapMemory =
        reinterpret_cast<void* (*)(void*, unsigned long, int, int, int, long)>(symbol("mmap"));
    const auto unmapMemory = reinterpret_cast<int (*)(void*, unsigned long)>(symbol("munmap"));
    const auto protectMemory =
        reinterpret_cast<int (*)(void*, unsigned long, int)>(symbol("mprotect"));
    const auto adviseMemory =
        reinterpret_cast<int (*)(void*, unsigned long, int)>(symbol("madvise"));
    const auto remapMemory =
        reinterpret_cast<void* (*)(void*, unsigned long, unsigned long, int, void*)>(symbol("mremap"));
    assert(mapMemory && unmapMemory && protectMemory && adviseMemory && remapMemory);

    // The guest asks with the Linux flags: 0x22 is MAP_PRIVATE|MAP_ANONYMOUS.
    void* memory = mapMemory(nullptr, 4096, 3 /* READ|WRITE */, 0x22, -1, 0);
    assert(memory != nullptr && memory != MAP_FAILED);
    std::memset(memory, 0x5a, 4096);
    assert(static_cast<unsigned char*>(memory)[4095] == 0x5a);
    assert(adviseMemory(memory, 4096, 3 /* MADV_WILLNEED */) == 0);
    assert(protectMemory(memory, 4096, 1 /* READ */) == 0);
    assert(unmapMemory(memory, 4096) == 0);
    *guestErrorPointer() = 0;
    assert(remapMemory(nullptr, 4096, 8192, 0, nullptr) == nullptr);
    assert(*guestErrorPointer() == 38);

    // --- environment -------------------------------------------------------
    configureAndroidBionicEnvironment("/data/data/mosaic.contract");
    const auto getEnvironment =
        reinterpret_cast<char* (*)(const char*)>(symbol("getenv"));
    assert(getEnvironment != nullptr);
    // `environ` is a variable the guest dereferences, so the symbol is its address.
    auto* environmentVariable = reinterpret_cast<char***>(symbol("environ"));
    assert(environmentVariable != nullptr);
    char* path = getEnvironment("PATH");
    assert(path != nullptr && std::strstr(path, "/system/bin") != nullptr);
    char* data = getEnvironment("ANDROID_DATA");
    assert(data != nullptr && std::strcmp(data, "/data/data/mosaic.contract") == 0);
    assert(getEnvironment("MOSAIC_NOT_SET") == nullptr);
    char** variables = *environmentVariable;
    assert(variables != nullptr);
    assert(variables[0] != nullptr);
    int variableCount = 0;
    for (char** entry = variables; *entry != nullptr; ++entry) ++variableCount;
    assert(variableCount >= 5);
    bool sawPath = false;
    for (char** entry = variables; *entry != nullptr; ++entry) {
        if (std::strncmp(*entry, "PATH=", 5) == 0) sawPath = true;
    }
    assert(sawPath);

    // --- dynamic loading ---------------------------------------------------
    const auto dynamicOpen = reinterpret_cast<void* (*)(const char*, int)>(symbol("dlopen"));
    const auto dynamicSymbol =
        reinterpret_cast<void* (*)(void*, const char*)>(symbol("dlsym"));
    const auto dynamicClose = reinterpret_cast<int (*)(void*)>(symbol("dlclose"));
    const auto dynamicError = reinterpret_cast<const char* (*)()>(symbol("dlerror"));
    const auto dynamicAddress = reinterpret_cast<int (*)(const void*, void*)>(symbol("dladdr"));
    const auto dynamicIterate = reinterpret_cast<int (*)(void*, void*)>(symbol("dl_iterate_phdr"));
    assert(dynamicOpen && dynamicSymbol && dynamicClose && dynamicError);
    assert(dynamicAddress && dynamicIterate);

    // Without a registered loader every call reports that instead of reaching the
    // host dynamic loader.
    registerAndroidBionicDynamicLoader(nullptr);
    assert(dynamicOpen("libg.so", 2) == nullptr);
    const char* message = dynamicError();
    assert(message != nullptr && std::strstr(message, "no dynamic loader") != nullptr);
    assert(dynamicError() == nullptr);

    FakeLoaderState loaderState{};
    AndroidBionicDynamicLoader loader{};
    loader.context = &loaderState;
    loader.open = &fakeOpen;
    loader.symbol = &fakeSymbol;
    loader.close = &fakeClose;
    loader.describeAddress = &fakeDescribe;
    loader.iterateImages = &fakeIterate;
    registerAndroidBionicDynamicLoader(&loader);

    void* handle = dynamicOpen("libg.so", 2);
    assert(handle == reinterpret_cast<void*>(0x1234));
    assert(loaderState.openCalls == 1);
    assert(dynamicOpen("libmissing.so", 2) == nullptr);
    assert(dynamicError() != nullptr);
    assert(dynamicSymbol(handle, "game_loop") == reinterpret_cast<void*>(0x5678));
    assert(dynamicSymbol(handle, "missing") == nullptr);
    assert(dynamicClose(handle) == 0);
    assert(loaderState.closeCalls == 1);

    struct { const char* name; void* base; const char* symbol; void* address; } info{};
    assert(dynamicAddress(reinterpret_cast<const void*>(0x2000), &info) == 1);
    assert(std::strcmp(info.name, "libg.so") == 0);
    assert(info.base == reinterpret_cast<void*>(0x1000));
    assert(dynamicAddress(reinterpret_cast<const void*>(0x9999), &info) == 0);
    assert(dynamicIterate(reinterpret_cast<void*>(&fakeCallback), &loaderState) == 0);
    assert(loaderState.iterateCalls == 2);
    registerAndroidBionicDynamicLoader(nullptr);

    // --- refused entry points ---------------------------------------------
    const auto forkProcess = reinterpret_cast<int (*)()>(symbol("fork"));
    const auto syscallEntry = reinterpret_cast<long (*)(long)>(symbol("syscall"));
    const auto epollCreate = reinterpret_cast<int (*)(int)>(symbol("epoll_create"));
    const auto openCommand = reinterpret_cast<void* (*)(const char*, const char*)>(symbol("popen"));
    const auto signalAction = reinterpret_cast<int (*)(int, const void*, void*)>(symbol("sigaction"));
    assert(forkProcess && syscallEntry && epollCreate && openCommand && signalAction);
    int* guestError = guestErrorPointer();
    *guestError = 0;
    assert(forkProcess() < 0);
    assert(*guestError == 38 /* ENOSYS */);
    *guestError = 0;
    assert(syscallEntry(172) < 0);
    assert(*guestError == 38);
    *guestError = 0;
    assert(epollCreate(8) < 0);
    assert(*guestError == 38);
    assert(openCommand("ls", "r") == nullptr);
    *guestError = 0;
    assert(signalAction(2, nullptr, nullptr) < 0);
    assert(*guestError == 38);

    // The guest standard stream array exists and the guest stderr is the host's.
    auto* standardStreams = reinterpret_cast<unsigned char (*)[3][152]>(symbol("__sF"));
    auto* standardError = reinterpret_cast<void**>(symbol("stderr"));
    auto* programName = reinterpret_cast<char**>(symbol("__progname"));
    assert(standardStreams != nullptr && standardError != nullptr);
    assert(*standardError != nullptr);
    assert(*programName != nullptr && **programName != '\0');
    assert(&(*standardStreams)[0][0] == reinterpret_cast<unsigned char*>(standardStreams));

    std::remove(hostPath.c_str());
    rmdir(root);
    return 0;
}
