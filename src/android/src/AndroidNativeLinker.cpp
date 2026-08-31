/*
 * Mosaic — experimental Android native dependency planner.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Builds a bounded, deterministic dependency graph for APK-provided
 *         AArch64 ELF images before any guest mapping or relocation occurs.
 * Changelog:
 * - 2026-09-01: initial cycle-aware Android native link-plan implementation.
 */
#include <mosaic/android/AndroidNativeLinker.h>

#include <algorithm>
#include <array>
#include <functional>
#include <queue>
#include <unordered_map>
#include <utility>

namespace mosaic::android {
namespace {

constexpr size_t kMaxNativeLibrariesPerPlan = 2048;

constexpr std::array<std::string_view, 18> kPlatformLibraries = {
    "libEGL.so",
    "libGLESv1_CM.so",
    "libGLESv2.so",
    "libGLESv3.so",
    "libOpenSLES.so",
    "libaaudio.so",
    "libandroid.so",
    "libc.so",
    "libdl.so",
    "libjnigraphics.so",
    "liblog.so",
    "libm.so",
    "libmediandk.so",
    "libnativewindow.so",
    "libstdc++.so",
    "libvulkan.so",
    "libz.so",
    "libzstd.so",
};

void appendUnique(std::vector<std::string>& values, const std::string& value) {
    if (std::find(values.begin(), values.end(), value) == values.end()) {
        values.push_back(value);
    }
}

core::Status addAlias(std::unordered_map<std::string, size_t>& aliases,
                      std::string_view alias,
                      size_t libraryIndex) {
    if (alias.empty()) return core::Status::ok();
    const auto [it, inserted] = aliases.emplace(std::string(alias), libraryIndex);
    if (!inserted && it->second != libraryIndex) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "APK contains colliding native library SONAME/basename aliases");
    }
    return core::Status::ok();
}

}  // namespace

bool isMosaicAndroidPlatformLibrary(std::string_view soname) {
    return std::find(kPlatformLibraries.begin(), kPlatformLibraries.end(), soname) !=
           kPlatformLibraries.end();
}

core::Status buildAndroidNativeLinkPlan(const std::filesystem::path& apkPath,
                                        const ApkPackageInfo& package,
                                        ApkAbi abi,
                                        AndroidNativeLinkPlan& out) {
    out = {};
    out.abi = abi;

    // inspectAndroidElfFromApk intentionally implements only the Apple-native
    // AArch64 path today. Keeping the ABI check here prevents accidental host
    // execution assumptions from leaking into later x86/ARM32 translation work.
    if (abi != ApkAbi::Arm64V8a) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Android native linker currently supports arm64-v8a only");
    }

    size_t selectedCount = 0;
    for (const auto& library : package.nativeLibraries) {
        if (library.abi == abi) ++selectedCount;
    }
    if (selectedCount == 0) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "APK contains no native libraries for requested ABI");
    }
    if (selectedCount > kMaxNativeLibrariesPerPlan) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "APK contains too many native libraries for one link namespace");
    }

    out.libraries.reserve(selectedCount);
    std::unordered_map<std::string, size_t> aliases;
    aliases.reserve(std::min(selectedCount * 2, kMaxNativeLibrariesPerPlan * 2));

    for (size_t packageIndex = 0; packageIndex < package.nativeLibraries.size(); ++packageIndex) {
        const ApkNativeLibrary& packaged = package.nativeLibraries[packageIndex];
        if (packaged.abi != abi) continue;

        AndroidElfInfo elf;
        auto status = inspectAndroidElfFromApk(apkPath, packaged.path, elf);
        if (!status) return status;
        if (!elf.hasDynamicTable) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Android shared object has no PT_DYNAMIC table");
        }
        if (elf.requestsTextRelocations) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Android shared object requests text relocations");
        }

        AndroidNativeLibraryPlan node;
        node.packageLibraryIndex = packageIndex;
        node.path = packaged.path;
        node.fileName = std::filesystem::path(packaged.path).filename().string();
        if (node.fileName.empty()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "APK native library has no basename");
        }
        node.soname = elf.soname.empty() ? node.fileName : elf.soname;
        node.elf = std::move(elf);
        node.aliases.push_back(node.fileName);
        if (node.soname != node.fileName) node.aliases.push_back(node.soname);

        const size_t nodeIndex = out.libraries.size();
        out.libraries.push_back(std::move(node));
        for (const auto& alias : out.libraries.back().aliases) {
            status = addAlias(aliases, alias, nodeIndex);
            if (!status) return status;
        }
    }

    // Resolve each DT_NEEDED name only after the complete namespace is indexed;
    // dependency order in the APK is irrelevant and packaged images override the
    // platform namespace exactly as Android application namespaces expect.
    std::vector<std::vector<size_t>> graph(out.libraries.size());
    for (size_t index = 0; index < out.libraries.size(); ++index) {
        auto& node = out.libraries[index];
        node.dependencies.reserve(node.elf.neededLibraries.size());
        for (const std::string& needed : node.elf.neededLibraries) {
            AndroidNativeDependency dependency;
            dependency.soname = needed;

            const auto packaged = aliases.find(needed);
            if (packaged != aliases.end()) {
                dependency.kind = AndroidNativeDependencyKind::Packaged;
                dependency.packagedLibraryIndex = packaged->second;
                if (std::find(graph[index].begin(), graph[index].end(), packaged->second) ==
                    graph[index].end()) {
                    graph[index].push_back(packaged->second);
                }
            } else if (isMosaicAndroidPlatformLibrary(needed)) {
                dependency.kind = AndroidNativeDependencyKind::Platform;
                appendUnique(out.platformDependencies, needed);
            } else {
                dependency.kind = AndroidNativeDependencyKind::Unresolved;
                appendUnique(out.unresolvedDependencies, needed);
            }
            node.dependencies.push_back(std::move(dependency));
        }
    }

    // Tarjan SCC keeps legitimate ELF dependency cycles representable. A future
    // mapper can reserve/map every image in a cyclic group before resolving its
    // relocations instead of rejecting the package as an artificial DAG.
    const size_t count = out.libraries.size();
    std::vector<int64_t> discovery(count, -1);
    std::vector<int64_t> lowlink(count, -1);
    std::vector<size_t> stack;
    std::vector<bool> onStack(count, false);
    std::vector<size_t> componentOf(count, std::numeric_limits<size_t>::max());
    std::vector<std::vector<size_t>> components;
    stack.reserve(count);
    int64_t nextDiscovery = 0;

    std::function<void(size_t)> visit = [&](size_t nodeIndex) {
        discovery[nodeIndex] = nextDiscovery;
        lowlink[nodeIndex] = nextDiscovery;
        ++nextDiscovery;
        stack.push_back(nodeIndex);
        onStack[nodeIndex] = true;

        for (const size_t dependency : graph[nodeIndex]) {
            if (discovery[dependency] < 0) {
                visit(dependency);
                lowlink[nodeIndex] = std::min(lowlink[nodeIndex], lowlink[dependency]);
            } else if (onStack[dependency]) {
                lowlink[nodeIndex] = std::min(lowlink[nodeIndex], discovery[dependency]);
            }
        }

        if (lowlink[nodeIndex] != discovery[nodeIndex]) return;
        const size_t componentIndex = components.size();
        auto& component = components.emplace_back();
        for (;;) {
            const size_t member = stack.back();
            stack.pop_back();
            onStack[member] = false;
            componentOf[member] = componentIndex;
            component.push_back(member);
            if (member == nodeIndex) break;
        }
        std::sort(component.begin(), component.end(), [&](size_t lhs, size_t rhs) {
            if (out.libraries[lhs].soname != out.libraries[rhs].soname) {
                return out.libraries[lhs].soname < out.libraries[rhs].soname;
            }
            return out.libraries[lhs].path < out.libraries[rhs].path;
        });
    };

    for (size_t index = 0; index < count; ++index) {
        if (discovery[index] < 0) visit(index);
    }

    // Condense SCCs and Kahn-sort using reversed edges. Components with zero
    // dependencies become ready first, yielding the required dependency-first
    // mapping order without recursion in the second phase.
    std::vector<std::vector<size_t>> componentDependencies(components.size());
    std::vector<std::vector<size_t>> componentDependents(components.size());
    std::vector<size_t> dependencyCount(components.size(), 0);
    std::vector<bool> cyclic(components.size(), false);

    for (size_t component = 0; component < components.size(); ++component) {
        cyclic[component] = components[component].size() > 1;
    }
    for (size_t consumer = 0; consumer < graph.size(); ++consumer) {
        const size_t consumerComponent = componentOf[consumer];
        for (const size_t dependency : graph[consumer]) {
            const size_t dependencyComponent = componentOf[dependency];
            if (consumerComponent == dependencyComponent) {
                if (consumer == dependency) cyclic[consumerComponent] = true;
                continue;
            }
            auto& dependencies = componentDependencies[consumerComponent];
            if (std::find(dependencies.begin(), dependencies.end(), dependencyComponent) ==
                dependencies.end()) {
                dependencies.push_back(dependencyComponent);
                componentDependents[dependencyComponent].push_back(consumerComponent);
            }
        }
    }
    for (size_t component = 0; component < components.size(); ++component) {
        dependencyCount[component] = componentDependencies[component].size();
    }

    std::priority_queue<size_t, std::vector<size_t>, std::greater<size_t>> ready;
    for (size_t component = 0; component < components.size(); ++component) {
        if (dependencyCount[component] == 0) ready.push(component);
    }

    out.loadGroups.reserve(components.size());
    while (!ready.empty()) {
        const size_t component = ready.top();
        ready.pop();
        out.loadGroups.push_back(AndroidNativeLoadGroup{components[component], cyclic[component]});
        for (const size_t dependent : componentDependents[component]) {
            if (--dependencyCount[dependent] == 0) ready.push(dependent);
        }
    }
    if (out.loadGroups.size() != components.size()) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Android native SCC condensation unexpectedly contains a cycle");
    }

    std::sort(out.platformDependencies.begin(), out.platformDependencies.end());
    std::sort(out.unresolvedDependencies.begin(), out.unresolvedDependencies.end());
    return core::Status::ok();
}

}  // namespace mosaic::android
