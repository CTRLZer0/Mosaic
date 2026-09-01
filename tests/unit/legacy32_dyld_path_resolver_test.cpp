/*
 * Mosaic — ARM32 dyld path-resolution contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/Dyld32PathResolver.h>

#include <cassert>
#include <string>
#include <vector>

using namespace mosaic::legacy32;

int main() {
    Dyld32PathContext context;
    context.executablePath = "/Applications/Legacy.app/Legacy";
    context.loaderPath = "/Applications/Legacy.app/Frameworks/A.framework/A";
    context.runPaths = {
        "@loader_path/..",
        "@executable_path/Frameworks",
        "/usr/lib",
    };

    std::vector<std::string> paths;

    assert(Dyld32PathResolver::expandedRunPaths(context, paths));
    // @loader_path/.. and @executable_path/Frameworks resolve to the same
    // absolute runpath and are deduplicated before the stack is inherited.
    assert(paths.size() == 2U);
    assert(paths[0] == "/Applications/Legacy.app/Frameworks");
    assert(paths[1] == "/usr/lib");

    // Once inherited by another loader, the absolute stack preserves the
    // declaring image's @loader_path meaning instead of being re-expanded.
    Dyld32PathContext child;
    child.executablePath = context.executablePath;
    child.loaderPath = "/Applications/Legacy.app/Frameworks/B.framework/B";
    child.runPaths = paths;
    assert(Dyld32PathResolver::candidates(
        "@rpath/C.framework/C", child, paths));
    assert(paths.size() == 2U);
    assert(paths[0] == "/Applications/Legacy.app/Frameworks/C.framework/C");
    assert(paths[1] == "/usr/lib/C.framework/C");

    assert(Dyld32PathResolver::candidates(
        "@loader_path/../C.framework/C", context, paths));
    assert(paths.size() == 1U);
    assert(paths[0] == "/Applications/Legacy.app/Frameworks/C.framework/C");

    assert(Dyld32PathResolver::candidates(
        "@executable_path/Frameworks/C.framework/C", context, paths));
    assert(paths.size() == 1U);
    assert(paths[0] == "/Applications/Legacy.app/Frameworks/C.framework/C");

    assert(Dyld32PathResolver::candidates(
        "@rpath/B.framework/B", context, paths));
    // The first two LC_RPATH entries collapse to the same candidate.
    assert(paths.size() == 2U);
    assert(paths[0] == "/Applications/Legacy.app/Frameworks/B.framework/B");
    assert(paths[1] == "/usr/lib/B.framework/B");

    assert(Dyld32PathResolver::candidates(
        "/usr/lib/../lib/libSystem.B.dylib", context, paths));
    assert(paths.size() == 1U);
    assert(paths[0] == "/usr/lib/libSystem.B.dylib");

    assert(!Dyld32PathResolver::candidates("relative/libBad.dylib", context, paths));

    auto nested = context;
    nested.runPaths = {"@rpath/Frameworks"};
    assert(!Dyld32PathResolver::candidates(
        "@rpath/B.framework/B", nested, paths));

    auto missing = context;
    missing.runPaths.clear();
    assert(!Dyld32PathResolver::candidates(
        "@rpath/B.framework/B", missing, paths));

    return 0;
}
