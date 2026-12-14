#include "GuestClosurePlanner.h"

#include <mach-o/loader.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

constexpr size_t kImageSize = 0x1000;
constexpr uint32_t kDylibCommandSize = 96;

bool require(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

void writeDylibCommand(uint8_t* destination, uint32_t command,
                       const std::string& name) {
    std::memset(destination, 0, kDylibCommandSize);
    auto* dylib = reinterpret_cast<dylib_command*>(destination);
    dylib->cmd = command;
    dylib->cmdsize = kDylibCommandSize;
    dylib->dylib.name.offset = sizeof(dylib_command);
    const size_t capacity = kDylibCommandSize - sizeof(dylib_command);
    if (name.size() + 1 > capacity) std::abort();
    std::memcpy(destination + sizeof(dylib_command), name.c_str(), name.size() + 1);
}

void writeDylib(const std::filesystem::path& path,
                const std::string& installName,
                const std::vector<std::string>& dependencies) {
    std::vector<uint8_t> bytes(kImageSize, 0);
    auto* header = reinterpret_cast<mach_header_64*>(bytes.data());
    header->magic = MH_MAGIC_64;
    header->cputype = CPU_TYPE_ARM64;
    header->cpusubtype = 0;
    header->filetype = MH_DYLIB;
    header->ncmds = static_cast<uint32_t>(2 + dependencies.size());
    header->sizeofcmds = sizeof(segment_command_64) +
        kDylibCommandSize * static_cast<uint32_t>(1 + dependencies.size());

    auto* segment = reinterpret_cast<segment_command_64*>(header + 1);
    segment->cmd = LC_SEGMENT_64;
    segment->cmdsize = sizeof(segment_command_64);
    std::memcpy(segment->segname, "__TEXT", 6);
    segment->vmaddr = 0x100000000ULL;
    segment->vmsize = kImageSize;
    segment->fileoff = 0;
    segment->filesize = kImageSize;
    segment->maxprot = 5;
    segment->initprot = 5;

    uint8_t* cursor = reinterpret_cast<uint8_t*>(segment) + sizeof(*segment);
    writeDylibCommand(cursor, LC_ID_DYLIB, installName);
    cursor += kDylibCommandSize;
    for (const auto& dependency : dependencies) {
        writeDylibCommand(cursor, LC_LOAD_DYLIB, dependency);
        cursor += kDylibCommandSize;
    }

    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    if (!stream) std::abort();
}

std::vector<uint8_t> readBytes(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    stream.seekg(0, std::ios::end);
    const auto size = stream.tellg();
    stream.seekg(0, std::ios::beg);
    if (size <= 0) std::abort();
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    stream.read(reinterpret_cast<char*>(bytes.data()), size);
    if (!stream) std::abort();
    return bytes;
}

void writeBytes(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    if (!stream) std::abort();
}

bool isNamed(const std::string& path, const char* parent, const char* file) {
    const std::filesystem::path value(path);
    return value.filename() == file && value.parent_path().filename() == parent;
}

}  // namespace

int main(int argc, char** argv) {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-closure-planner-" + std::to_string(nonce) + ".app");
    const auto frameworks = root / "Contents" / "Frameworks";
    const auto executable = root / "Contents" / "MacOS" / "TestApp";
    std::filesystem::create_directories(executable.parent_path());
    std::ofstream(executable, std::ios::binary).put('\0');

    const auto foo = frameworks / "Foo.framework" / "Foo";
    const auto bar = frameworks / "Bar.framework" / "Bar";
    writeDylib(bar, "@rpath/Bar.framework/Bar", {});
    writeDylib(foo, "@rpath/Foo.framework/Foo",
               {"@loader_path/../Bar.framework/Bar",
                "/usr/lib/libSystem.B.dylib"});

    mosaic::process::ApplicationInfo application;
    application.bundlePath = root.string();
    application.executablePath = executable.string();

    mosaic::loader::MachOLoader loader;
    mosaic::loader::CodeSignatureVerifier verifier;
    mosaic::loader::ImageInfo requester;
    requester.path = executable.string();
    requester.runPaths = {"@executable_path/../Frameworks"};

    mosaic::runtime::detail::FrameworkRouteLookup routes =
        [](std::string_view installName) -> std::optional<mosaic::routing::Route> {
        if (installName == "/usr/lib/libSystem.B.dylib") {
            return mosaic::routing::Route{std::string(installName), true};
        }
        return std::nullopt;
    };

#if defined(__APPLE__)
    const char* signedCorpusPath = argc > 1 ? argv[1] : argv[0];
    bool signatureIntegrityRegression = signedCorpusPath != nullptr;
    if (signatureIntegrityRegression) {
        mosaic::loader::ImageInfo selfImage;
        auto selfStatus = loader.inspectImage(signedCorpusPath, selfImage);
        signatureIntegrityRegression &= require(static_cast<bool>(selfStatus),
            "test executable is a valid Mach-O signature corpus");
        signatureIntegrityRegression &= require(selfImage.codeSignature.has_value(),
            "test executable has an embedded CodeDirectory");
        if (signatureIntegrityRegression) {
            auto tamperedBytes = readBytes(signedCorpusPath);
            const auto* header = reinterpret_cast<const mach_header_64*>(
                tamperedBytes.data() + selfImage.sliceOffset);
            const size_t tamperOffset = static_cast<size_t>(selfImage.sliceOffset) +
                sizeof(mach_header_64) + header->sizeofcmds + 16u;
            const size_t signatureOffset = static_cast<size_t>(selfImage.sliceOffset +
                selfImage.codeSignature->fileOffset);
            signatureIntegrityRegression &= require(tamperOffset < signatureOffset &&
                tamperOffset < tamperedBytes.size(),
                "tamper byte lies inside signed payload after load commands");
            if (signatureIntegrityRegression) {
                tamperedBytes[tamperOffset] ^= 0x01u;
                const auto tamperedTarget = root / "Contents" / "MacOS" / "TamperedExec";
                writeBytes(tamperedTarget, tamperedBytes);
                mosaic::loader::ImageInfo tamperedImage;
                auto tamperedInspect = loader.inspectImage(tamperedTarget.string(), tamperedImage);
                signatureIntegrityRegression &= require(static_cast<bool>(tamperedInspect),
                    "tampered signed executable remains structurally valid");
                mosaic::loader::CodeSignatureInfo tamperedSignature;
                auto signatureStatus = verifier.verify(
                    tamperedTarget.string(), tamperedImage, tamperedSignature);
                signatureIntegrityRegression &= require(
                    signatureStatus.code == mosaic::core::StatusCode::IntegrityFailure,
                    "tampered signed executable fails CodeDirectory integrity");

                const auto raceTarget = root / "Contents" / "MacOS" / "RaceExec";
                auto safeBytes = readBytes(signedCorpusPath);
                writeBytes(raceTarget, safeBytes);
                mosaic::loader::ImageInfo raceImage;
                auto raceInspect = loader.inspectImage(raceTarget.string(), raceImage);
                signatureIntegrityRegression &= require(static_cast<bool>(raceInspect),
                    "race fixture signed executable inspects before swap");
                mosaic::loader::CodeSignatureInfo raceSignature;
                auto raceVerify = verifier.verify(raceTarget.string(), raceImage, raceSignature);
                signatureIntegrityRegression &= require(
                    static_cast<bool>(raceVerify) && raceSignature.sourceDigest.has_value(),
                    "signature verification records the exact verified source digest");
                if (raceSignature.sourceDigest.has_value()) {
                    writeBytes(raceTarget, tamperedBytes);
                    mosaic::loader::MappedImage unboundMapping;
                    const auto unboundStatus = loader.materializeImage(
                        raceTarget.string(), 0, unboundMapping);
                    signatureIntegrityRegression &= require(static_cast<bool>(unboundStatus),
                        "unbound materialization demonstrates verify-to-load swap risk");
                    mosaic::loader::MappedImage boundMapping;
                    const auto boundStatus = loader.materializeImage(
                        raceTarget.string(), 0, boundMapping, nullptr,
                        &*raceSignature.sourceDigest);
                    signatureIntegrityRegression &= require(
                        !boundStatus &&
                        boundStatus.code == mosaic::core::StatusCode::IntegrityFailure,
                        "digest-bound materialization rejects a post-verification image swap");
                    writeBytes(raceTarget, safeBytes);
                }
                mosaic::runtime::detail::FrameworkRouteLookup signedRoutes =
                    [](std::string_view name) -> std::optional<mosaic::routing::Route> {
                        return mosaic::routing::Route{std::string(name), true};
                    };
                mosaic::runtime::detail::GuestClosurePlanner signedPlanner(
                    application, loader, verifier, signedRoutes, true);
                std::vector<mosaic::runtime::GuestImagePlan> signedClosure;
                const auto plannerStatus = signedPlanner.planDynamicExecutable(
                    executable.string(), requester, tamperedTarget.string(), signedClosure);
                signatureIntegrityRegression &= require(
                    !plannerStatus &&
                    plannerStatus.code == mosaic::core::StatusCode::IntegrityFailure,
                    "allow-unverified mode never bypasses a proven CodeDirectory integrity failure");

                mosaic::runtime::detail::GuestClosurePlanner digestPlanner(
                    application, loader, verifier, signedRoutes, true);
                std::vector<mosaic::runtime::GuestImagePlan> digestClosure;
                const auto digestPlannerStatus = digestPlanner.planDynamicExecutable(
                    executable.string(), requester, raceTarget.string(), digestClosure);
                signatureIntegrityRegression &= require(
                    static_cast<bool>(digestPlannerStatus) && !digestClosure.empty() &&
                    digestClosure.back().image.verifiedSourceDigest.has_value(),
                    "verified guest plans retain the digest required by later materialization");

            }
        }
    }
#else
    const bool signatureIntegrityRegression = true;
    (void)argc; (void)argv;
#endif

    mosaic::runtime::detail::GuestClosurePlanner planner(
        application, loader, verifier, routes, true);
    std::vector<mosaic::runtime::GuestImagePlan> closure;
    auto status = planner.planDynamic(
        executable.string(), requester, "@rpath/Foo.framework/Foo", closure);
    bool ok = signatureIntegrityRegression;
    ok &= require(static_cast<bool>(status), status.message.c_str());
    ok &= require(closure.size() == 2, "dynamic closure expands Foo and Bar");
    if (closure.size() == 2) {
        ok &= require(isNamed(closure[0].path, "Bar.framework", "Bar"),
                      "dependency is ordered before requesting image");
        ok &= require(isNamed(closure[1].path, "Foo.framework", "Foo"),
                      "requested image closes the dependency order");
        ok &= require(closure[1].dependencies.size() == 2,
                      "Foo dependency classification is retained");
        if (closure[1].dependencies.size() == 2) {
            ok &= require(closure[1].dependencies[0].disposition ==
                              mosaic::runtime::DependencyDisposition::GuestImage,
                          "private Bar dependency remains a guest image");
            ok &= require(closure[1].dependencies[1].disposition ==
                              mosaic::runtime::DependencyDisposition::HostForward,
                          "libSystem follows the supplied provider route");
        }
    }

    const auto outside = root.parent_path() /
        ("mosaic-closure-outside-" + std::to_string(nonce) + ".dylib");
    writeDylib(outside, "@rpath/Outside.dylib", {});
    mosaic::runtime::detail::GuestClosurePlanner escapePlanner(
        application, loader, verifier, routes, true);
    std::vector<mosaic::runtime::GuestImagePlan> escaped;
    const auto escapeStatus = escapePlanner.planDynamic(
        executable.string(), requester, outside.string(), escaped);
    ok &= require(!escapeStatus &&
                      escapeStatus.code == mosaic::core::StatusCode::NotFound,
                  "dynamic closure rejects images outside the application bundle");

    const auto systemRoot = root.parent_path() /
        ("mosaic-system-runtime-" + std::to_string(nonce));
    const auto systemLib = systemRoot / "usr" / "lib";
    writeDylib(systemLib / "libc++abi.dylib", "/usr/lib/libc++abi.dylib",
               {"/usr/lib/libSystem.B.dylib"});
    writeDylib(systemLib / "libc++.1.dylib", "/usr/lib/libc++.1.dylib",
               {"/usr/lib/libc++abi.dylib", "/usr/lib/libSystem.B.dylib"});
    auto systemRequester = requester;
    systemRequester.dependencies = {"/usr/lib/libc++.1.dylib"};
    mosaic::runtime::detail::FrameworkRouteLookup systemRoutes =
        [](std::string_view installName) -> std::optional<mosaic::routing::Route> {
        if (installName.starts_with("/usr/lib/"))
            return mosaic::routing::Route{std::string(installName), true};
        return std::nullopt;
    };
    mosaic::runtime::detail::GuestClosurePlanner systemPlanner(
        application, loader, verifier, systemRoutes, true, systemRoot.string());
    std::vector<mosaic::runtime::DependencyPlan> systemDependencies;
    const auto systemStatus = systemPlanner.classifyDependencies(
        executable.string(), systemRequester, systemDependencies);
    auto systemClosure = systemPlanner.takeImages();
    ok &= require(static_cast<bool>(systemStatus), systemStatus.message.c_str());
    ok &= require(systemDependencies.size() == 1 &&
                      systemDependencies[0].disposition ==
                          mosaic::runtime::DependencyDisposition::GuestImage,
                  "Darwin runtime image wins over generic host forwarding");
    ok &= require(systemClosure.size() == 2,
                  "system runtime expands libc++ and libc++abi as guest images");
    if (systemClosure.size() == 2) {
        ok &= require(systemClosure[0].path.find("libc++abi.dylib") != std::string::npos,
                      "libc++abi is ordered before libc++");
        ok &= require(systemClosure[1].path.find("libc++.1.dylib") != std::string::npos,
                      "libc++ closes after its ABI dependency");
        ok &= require(systemClosure[0].dependencies.size() == 1 &&
                          systemClosure[0].dependencies[0].disposition ==
                              mosaic::runtime::DependencyDisposition::HostForward,
                      "libSystem still falls through to the host provider");
    }

    // Toolchain system overlays are built with @rpath install names; the
    // runtime root is their bundle replacement.
    writeDylib(systemRoot / "usr" / "lib" / "swift" / "libswiftOverlay.dylib",
               "@rpath/libswiftOverlay.dylib", {"@rpath/libswiftCore.dylib"});
    writeDylib(systemRoot / "usr" / "lib" / "swift" / "libswiftCore.dylib",
               "/usr/lib/swift/libswiftCore.dylib", {});
    auto overlayRequester = requester;
    overlayRequester.dependencies = {"@rpath/libswiftOverlay.dylib"};
    mosaic::runtime::detail::GuestClosurePlanner overlayPlanner(
        application, loader, verifier, systemRoutes, true, systemRoot.string());
    std::vector<mosaic::runtime::DependencyPlan> overlayDependencies;
    const auto overlayStatus = overlayPlanner.classifyDependencies(
        executable.string(), overlayRequester, overlayDependencies);
    auto overlayClosure = overlayPlanner.takeImages();
    ok &= require(static_cast<bool>(overlayStatus), overlayStatus.message.c_str());
    ok &= require(overlayDependencies.size() == 1 &&
                      overlayDependencies[0].disposition ==
                          mosaic::runtime::DependencyDisposition::GuestImage,
                  "@rpath system overlay resolves inside the runtime root");
    if (!overlayDependencies.empty()) {
        ok &= require(isNamed(overlayDependencies[0].targetInstallName, "swift",
                              "libswiftOverlay.dylib"),
                      "@rpath system overlay resolves below usr/lib/swift");
    }
    ok &= require(overlayClosure.size() == 2,
                  "system overlay closes over its @rpath Swift core dependency");
    if (overlayClosure.size() == 2) {
        ok &= require(isNamed(overlayClosure[0].path, "swift", "libswiftCore.dylib"),
                      "@rpath Swift core dependency is ordered first");
        ok &= require(overlayClosure[1].dependencies.size() == 1 &&
                          overlayClosure[1].dependencies[0].disposition ==
                              mosaic::runtime::DependencyDisposition::GuestImage,
                      "@rpath Swift core dependency stays a guest image");
    }

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::filesystem::remove(outside, ignored);
    std::filesystem::remove_all(systemRoot, ignored);
    if (!ok) return 1;
    std::cout << "Guest closure planner contracts passed\n";
    return 0;
}
