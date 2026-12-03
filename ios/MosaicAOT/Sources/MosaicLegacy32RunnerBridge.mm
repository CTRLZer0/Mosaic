/*
 * Mosaic — Legacy32 isolated-runner execution bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. This bridge never translates guest code. It only
 * loads a signed carrier containing pretranslated AArch64 blocks, reconstructs
 * data-only guest state, and dispatches immutable .mo32 block records.
 */
#import <Foundation/Foundation.h>

#include <mosaic/appkit/UIKitPresenter.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <limits.h>

#include <AOT32Executor.h>
#include <AOT32MemoryArena.h>
#include <Legacy32PlatformRuntime.h>
#include <AppleObjC32HostRuntime.h>
#include <Darwin32Commpage.h>
#include <Darwin32ProcessBootstrap.h>
#include <Darwin32Syscall.h>
#include <Dyld32ImageSetLoader.h>
#include <ImageLoader.h>
#include <mosaic/vfs/VirtualFileSystem.h>

namespace {

using namespace mosaic::legacy32;

void CopyError(std::string_view message, char* output, size_t capacity) {
    if (output == nullptr || capacity == 0U) return;
    const size_t count = std::min(capacity - 1U, message.size());
    if (count != 0U) std::memcpy(output, message.data(), count);
    output[count] = '\0';
}

std::string CanonicalPath(const char* raw) {
    if (raw == nullptr || raw[0] == '\0') return {};
    char buffer[PATH_MAX];
    if (::realpath(raw, buffer) != nullptr) return std::string(buffer);
    return std::string(raw);
}

const uint8_t* FindLoadedCarrierCode(const char* carrierPath) {
    const std::string expected = CanonicalPath(carrierPath);
    if (expected.empty()) return nullptr;

    const uint32_t count = _dyld_image_count();
    for (uint32_t imageIndex = 0U; imageIndex < count; ++imageIndex) {
        const char* name = _dyld_get_image_name(imageIndex);
        if (CanonicalPath(name) != expected) continue;

        const mach_header* generic = _dyld_get_image_header(imageIndex);
        if (generic == nullptr || generic->magic != MH_MAGIC_64) return nullptr;
        const auto* header = reinterpret_cast<const mach_header_64*>(generic);
        const uint8_t* cursor = reinterpret_cast<const uint8_t*>(header + 1);
        const uint8_t* commandsEnd = cursor + header->sizeofcmds;
        const intptr_t slide = _dyld_get_image_vmaddr_slide(imageIndex);

        for (uint32_t commandIndex = 0U; commandIndex < header->ncmds; ++commandIndex) {
            if (static_cast<size_t>(commandsEnd - cursor) < sizeof(load_command)) return nullptr;
            const auto* command = reinterpret_cast<const load_command*>(cursor);
            if (command->cmdsize < sizeof(load_command) ||
                command->cmdsize > static_cast<uint32_t>(commandsEnd - cursor)) {
                return nullptr;
            }
            if (command->cmd == LC_SEGMENT_64) {
                if (command->cmdsize < sizeof(segment_command_64)) return nullptr;
                const auto* segment = reinterpret_cast<const segment_command_64*>(cursor);
                const uint64_t sectionBytes =
                    static_cast<uint64_t>(segment->nsects) * sizeof(section_64);
                if (sectionBytes > command->cmdsize - sizeof(segment_command_64)) return nullptr;
                const auto* sections = reinterpret_cast<const section_64*>(segment + 1);
                for (uint32_t sectionIndex = 0U; sectionIndex < segment->nsects; ++sectionIndex) {
                    const section_64& section = sections[sectionIndex];
                    if (std::strncmp(section.segname, "__TEXT", sizeof(section.segname)) == 0 &&
                        std::strncmp(section.sectname, "__mo32", sizeof(section.sectname)) == 0) {
                        if (section.size == 0U ||
                            section.addr > static_cast<uint64_t>(UINTPTR_MAX) ||
                            (slide > 0 && section.addr > UINTPTR_MAX - static_cast<uintptr_t>(slide))) {
                            return nullptr;
                        }
                        const uintptr_t address = static_cast<uintptr_t>(slide) +
                                                  static_cast<uintptr_t>(section.addr);
                        return reinterpret_cast<const uint8_t*>(address);
                    }
                }
            }
            cursor += command->cmdsize;
        }
        return nullptr;
    }
    return nullptr;
}

class CarrierBlockInvoker final : public AOT32BlockInvoker {
public:
    CarrierBlockInvoker(const uint8_t* codeBase, uint8_t* memoryBase)
        : codeBase_(codeBase), memoryBase_(memoryBase) {}

    mosaic::core::Status invoke(const AOT32Artifact& artifact,
                                const AOT32BlockRecord& block,
                                Arm32State& state,
                                AOT32RuntimeExit& exit) override {
        if (codeBase_ == nullptr || memoryBase_ == nullptr) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::InternalError,
                "Legacy32 carrier invoker has no executable/data mapping");
        }
        if ((artifact.header.flags & kAOT32FlagSharedEntryTrampoline) == 0U) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::InvalidFormat,
                "Legacy32 artifact does not use the shared execution trampoline");
        }
        if (block.hostCodeOffset > artifact.code.size() ||
            block.hostCodeSize > artifact.code.size() - block.hostCodeOffset) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::InvalidFormat,
                "Legacy32 translated block exceeds carrier payload");
        }

        const auto entry = reinterpret_cast<AOT32EntryFunction>(
            const_cast<uint8_t*>(codeBase_));
        const void* target = codeBase_ + block.hostCodeOffset;
        exit = {};
        entry(&state, &exit, target, memoryBase_);
        return mosaic::core::Status::ok();
    }

private:
    const uint8_t* codeBase_ = nullptr;
    uint8_t* memoryBase_ = nullptr;
};

bool BundleExecutable(const char* bundlePath,
                      std::string& executablePath,
                      std::string& executableRelative) {
    if (bundlePath == nullptr) return false;
    @autoreleasepool {
        NSString* bundle = [NSString stringWithUTF8String:bundlePath];
        NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:
            [bundle stringByAppendingPathComponent:@"Info.plist"]];
        NSString* executable = info[@"CFBundleExecutable"];
        if (bundle.length == 0 || executable.length == 0 ||
            [executable containsString:@"/"] || [executable isEqualToString:@"."] ||
            [executable isEqualToString:@".."]) {
            return false;
        }
        NSString* path = [bundle stringByAppendingPathComponent:executable];
        executablePath = std::string(path.fileSystemRepresentation);
        executableRelative = std::string(executable.UTF8String);
        return !executablePath.empty();
    }
}

mosaic::core::Status BuildGuestLocator(const std::string& guestMainPath,
                                       const std::string& hostBundlePath,
                                       Dyld32ImageLocator& locator) {
    const auto slash = guestMainPath.find_last_of('/');
    if (slash == std::string::npos) {
        return mosaic::core::Status::error(
            mosaic::core::StatusCode::InvalidFormat,
            "Legacy32 main guest path has no bundle directory");
    }
    const std::string guestRoot = guestMainPath.substr(0U, slash);
    if (guestRoot.empty()) {
        return mosaic::core::Status::error(
            mosaic::core::StatusCode::InvalidFormat,
            "Legacy32 main guest root is empty");
    }

    locator = [guestRoot, hostBundlePath](std::string_view guestPath,
                                          std::string& sourcePath) {
        if (guestPath.size() < guestRoot.size() ||
            guestPath.substr(0U, guestRoot.size()) != guestRoot ||
            (guestPath.size() > guestRoot.size() && guestPath[guestRoot.size()] != '/')) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::NotFound,
                "Legacy32 dependency is external to the staged guest bundle");
        }
        std::string relative(guestPath.substr(guestRoot.size()));
        while (!relative.empty() && relative.front() == '/') relative.erase(relative.begin());
        std::filesystem::path relativePath(relative);
        if (relativePath.is_absolute()) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::InvalidFormat,
                "Legacy32 staged dependency became absolute");
        }
        for (const auto& part : relativePath) {
            if (part == "..") {
                return mosaic::core::Status::error(
                    mosaic::core::StatusCode::InvalidFormat,
                    "Legacy32 staged dependency contains parent traversal");
            }
        }
        const std::filesystem::path candidate =
            std::filesystem::path(hostBundlePath) / relativePath;
        std::error_code error;
        if (!std::filesystem::is_regular_file(candidate, error) || error) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::NotFound,
                "Legacy32 staged dependency is missing");
        }
        sourcePath = candidate.string();
        return mosaic::core::Status::ok();
    };
    return mosaic::core::Status::ok();
}

}  // namespace

extern "C" int32_t MosaicLegacy32RunPreparedGuest(
    const char* bundlePath,
    const char* artifactPath,
    const char* carrierPath,
    const char* mainGuestPath,
    int32_t argc,
    char* const* argv,
    char* errorBuffer,
    size_t errorCapacity) {
    constexpr int32_t kRuntimeFailure = INT32_MIN;
    if (bundlePath == nullptr || artifactPath == nullptr || carrierPath == nullptr ||
        mainGuestPath == nullptr || argc < 0 || (argc > 0 && argv == nullptr)) {
        CopyError("Legacy32 runner received invalid launch arguments", errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }

    AOT32Artifact artifact;
    auto status = AOT32Image::read(artifactPath, artifact);
    if (!status) {
        CopyError(status.message, errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }

    void* carrierHandle = ::dlopen(carrierPath, RTLD_NOW | RTLD_LOCAL);
    if (carrierHandle == nullptr) {
        const char* detail = ::dlerror();
        CopyError(detail != nullptr ? detail : "unable to dlopen Legacy32 signed carrier",
                  errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }
    const uint8_t* carrierCode = FindLoadedCarrierCode(carrierPath);
    if (carrierCode == nullptr) {
        ::dlclose(carrierHandle);
        CopyError("unable to locate __TEXT,__mo32 in loaded Legacy32 carrier",
                  errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }

    std::string hostMainPath;
    std::string hostMainRelative;
    if (!BundleExecutable(bundlePath, hostMainPath, hostMainRelative)) {
        ::dlclose(carrierHandle);
        CopyError("Legacy32 staged bundle has no valid CFBundleExecutable",
                  errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }

    Dyld32ImageLocator locator;
    status = BuildGuestLocator(mainGuestPath, bundlePath, locator);
    if (!status) {
        ::dlclose(carrierHandle);
        CopyError(status.message, errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }

    GuestAddressSpace memory;
    Dyld32LoadedImageSet imageSet;
    Dyld32ImageSetConfig imageConfig;
    status = Dyld32ImageSetLoader::load(
        hostMainPath, mainGuestPath, locator, memory, imageConfig, imageSet);
    if (!status) {
        ::dlclose(carrierHandle);
        CopyError(status.message, errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }

    status = Darwin32Commpage::install(memory);
    if (!status) {
        ::dlclose(carrierHandle);
        CopyError(status.message, errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }

    ImageLoader stackLoader(memory);
    InitialStack stack;
    status = stackLoader.reserveStack(8U * 1024U * 1024U, stack);
    if (!status) {
        ::dlclose(carrierHandle);
        CopyError(status.message, errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }

    Darwin32ProcessArguments processArguments;
    processArguments.executablePath = mainGuestPath;
    for (int32_t index = 1; index < argc; ++index) {
        if (argv[index] != nullptr) processArguments.arguments.emplace_back(argv[index]);
    }
    if (const char* home = ::getenv("HOME")) {
        processArguments.environment.emplace_back(std::string("HOME=") + home);
    }
    if (const char* tmp = ::getenv("TMPDIR")) {
        processArguments.environment.emplace_back(std::string("TMPDIR=") + tmp);
    }
    Darwin32BootstrapLayout bootstrap;
    status = Darwin32ProcessBootstrap::buildInitialStack(
        memory, stack, processArguments, bootstrap);
    if (!status) {
        ::dlclose(carrierHandle);
        CopyError(status.message, errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }

    Arm32State state;
    if (imageSet.initialThreadState.has_value()) state = *imageSet.initialThreadState;
    state.pc = artifact.header.guestEntryPoint;
    state.setThumb((artifact.header.flags & kAOT32FlagEntryThumb) != 0U);
    state.sp = bootstrap.stackPointer;

    ObjC32ABICatalog objcCatalog;
    status = buildLegacy32ObjCCatalog(memory, imageSet, objcCatalog);
    if (!status) {
        ::dlclose(carrierHandle);
        CopyError(status.message, errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }

    AOT32MemoryArena arena;
    status = arena.populate(memory);
    if (!status) {
        ::dlclose(carrierHandle);
        CopyError(status.message, errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }

    auto objcRuntime = makeAppleObjC32HostRuntime();
    Legacy32PlatformRuntime platformRuntime(
        imageSet.platformImports, arena, std::move(objcRuntime), std::move(objcCatalog));

    mosaic::vfs::VirtualFileSystem vfs;
    const auto guestRootEnd = std::string(mainGuestPath).find_last_of('/');
    if (guestRootEnd != std::string::npos) {
        vfs.mount(std::string(mainGuestPath, guestRootEnd), bundlePath);
    }
    Darwin32SyscallDispatcher syscalls(arena, vfs);
    CarrierBlockInvoker invoker(carrierCode, arena.base());
    AOT32ExecuteConfig executeConfig;
    executeConfig.externalRuntime = &platformRuntime;
    AOT32ExecuteResult result;
    status = AOT32Executor::run(
        artifact, state, invoker, syscalls, executeConfig, result);
    ::dlclose(carrierHandle);
    if (!status) {
        CopyError(status.message, errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }
    if (!result.exited) {
        CopyError("Legacy32 executor returned without a guest exit",
                  errorBuffer, errorCapacity);
        return kRuntimeFailure;
    }
    if (errorBuffer != nullptr && errorCapacity > 0U) errorBuffer[0] = '\0';
    return result.exitCode;
}

// The AOT runner is an app extension and has no UIApplication scene of its
// own. The legacy32 platform runtime calls this hook from its cooperative main
// loop; presentation is owned by the host app, so pumping is a no-op here.
extern "C" void MosaicUIKitPresenterPumpEvents(void) {}
