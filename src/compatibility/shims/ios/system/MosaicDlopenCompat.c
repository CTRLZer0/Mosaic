/*
 * Mosaic — dlopen compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS system SDK compatibility shim.
 * Changelog:
 * - 2026-09-03 — resolve guest-relative @rpath/@executable_path dlopen strings to in-bundle absolute paths.
 * - 2026-09-01 — preserve native loader diagnostics consumed by compatibility logging.
 * - 2026-09-01 — keep policy failures in thread-local dlerror state and clear stale runner diagnostics.
 * - 2026-08-28 — enforce strict per-guest dynamic-load boundaries before dyld.
 * - 2026-08-28 — resolve every Qt plugin eagerly to prevent lazy-binding crashes.
 * - 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 */

#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "MosaicSandboxFastPath.h"

// Guest Mach-O images import dlopen from libSystem. Mosaic rewrites that
// dependency to MSys, so this small interposer is the reliable place to map
// macOS-only framework paths before they reach iOS dyld. The mapping is
// intentionally limited to OpenGL.framework; every other allowed call is
// delegated unchanged to libSystem through RTLD_NEXT.
typedef void* (*MosaicNativeDlopen)(const char*, int);
typedef const char* (*MosaicNativeDlerror)(void);
typedef int (*MosaicGuestFaultIn)(const char*);

static MosaicNativeDlopen MosaicNativeDlopenImpl;
static MosaicNativeDlerror MosaicNativeDlerrorImpl;
static _Thread_local char MosaicSyntheticDlerror[1024];
static _Thread_local int MosaicSyntheticDlerrorPending;
// dlerror() must return a char* that stays valid until the next loader call.
// The native diagnostic is copied here so the signature matches the SDK
// declaration exactly (char* dlerror(void)); returning it as const char*
// conflicts with the SDK prototype and fails the MosaicSys build.
static _Thread_local char MosaicNativeDlerrorCopy[1024];

static void MosaicLogDynamicLoad(const char* event, const char* requested,
                                 const char* resolved, int mode) {
    if (event == NULL || requested == NULL || requested[0] == '\0') return;
    char requestedSafe[PATH_MAX];
    char resolvedSafe[PATH_MAX];
    const char* inputs[2] = {requested, resolved != NULL ? resolved : requested};
    char* outputs[2] = {requestedSafe, resolvedSafe};
    for (size_t item = 0; item < 2; ++item) {
        size_t out = 0;
        for (const unsigned char* cursor = (const unsigned char*)inputs[item];
             *cursor != '\0' && out + 1 < PATH_MAX; ++cursor) {
            const unsigned char value = *cursor;
            outputs[item][out++] = (value < 0x20 || value == 0x7f) ? '_' : (char)value;
        }
        outputs[item][out] = '\0';
    }
    fprintf(stderr,
            "[MosaicDynamicLoad] event=%s path=%s resolved=%s mode=0x%x\n",
            event, requestedSafe, resolvedSafe, mode);
    fflush(stderr);
}

static void MosaicObserveDyldImage(const struct mach_header* header, intptr_t slide) {
    (void)slide;
    if (header == NULL) return;
    Dl_info info = {0};
    if (dladdr((const void*)header, &info) == 0 ||
        info.dli_fname == NULL || info.dli_fname[0] != '/') return;
    const char* guestRoot = getenv("MOSAIC_GUEST_BUNDLE_PATH");
    if (guestRoot == NULL || guestRoot[0] != '/' ||
        !mosaicSandboxFastPathWithin(info.dli_fname, guestRoot)) return;
    MosaicLogDynamicLoad("dyld-image", info.dli_fname, info.dli_fname, 0);
}

__attribute__((constructor))
static void MosaicInstallDyldImageObserver(void) {
    _dyld_register_func_for_add_image(MosaicObserveDyldImage);
}

static void MosaicResolveNativeLoader(void) {
    if (MosaicNativeDlopenImpl == NULL) {
        MosaicNativeDlopenImpl = (MosaicNativeDlopen)dlsym(RTLD_NEXT, "dlopen");
    }
    if (MosaicNativeDlerrorImpl == NULL) {
        MosaicNativeDlerrorImpl = (MosaicNativeDlerror)dlsym(RTLD_NEXT, "dlerror");
    }
}

static int MosaicRequestGuestImageFaultIn(const char* path) {
    if (path == NULL || path[0] == '\0') return 0;
    dlerror();
    MosaicGuestFaultIn faultIn = (MosaicGuestFaultIn)dlsym(
        RTLD_DEFAULT, "mosaic_runner_request_guest_image_fault_in");
    const char* lookupError = dlerror();
    if (faultIn == NULL || lookupError != NULL) return 0;
    int repaired = faultIn(path);
    dlerror();
    return repaired;
}

static void MosaicClearLoaderError(void) {
    MosaicSyntheticDlerrorPending = 0;
    if (MosaicNativeDlerrorImpl != NULL) {
        // dlerror() is intentionally destructive. Clear any diagnostic left by
        // runner-side dlsym probes before the guest starts a new loader call.
        (void)MosaicNativeDlerrorImpl();
    }
}

static void MosaicSetLoaderErrorText(const char* reason) {
    snprintf(MosaicSyntheticDlerror, sizeof(MosaicSyntheticDlerror), "%s",
             reason != NULL ? reason : "dynamic loader failed without diagnostic");
    MosaicSyntheticDlerrorPending = 1;
}

static void MosaicSetPolicyLoaderError(const char* path) {
    snprintf(MosaicSyntheticDlerror, sizeof(MosaicSyntheticDlerror),
             "Mosaic sandbox denied dynamic load outside the guest boundary: %s",
             path != NULL ? path : "(null)");
    MosaicSyntheticDlerrorPending = 1;
}

__attribute__((visibility("default")))
char* dlerror(void) {
    MosaicResolveNativeLoader();
    if (MosaicSyntheticDlerrorPending) {
        MosaicSyntheticDlerrorPending = 0;
        return MosaicSyntheticDlerror;
    }
    if (MosaicNativeDlerrorImpl == NULL) return NULL;
    const char* native = MosaicNativeDlerrorImpl();
    if (native == NULL) return NULL;
    snprintf(MosaicNativeDlerrorCopy, sizeof(MosaicNativeDlerrorCopy), "%s", native);
    return MosaicNativeDlerrorCopy;
}

__attribute__((visibility("default")))
void* dlopen(const char* path, int mode) {
    MosaicResolveNativeLoader();
    if (MosaicNativeDlopenImpl == NULL) {
        return NULL;
    }
    MosaicClearLoaderError();

    // dyld anchors @rpath/@executable_path to the image issuing the loader
    // call, which is this shim inside the runner appex rather than the guest.
    // When the string maps onto an existing file inside the guest bundle, hand
    // dyld the absolute path; the sandbox check below then covers it like any
    // other in-bundle load.
    char resolvedGuestPath[PATH_MAX];
    const char* loadPath = path;
    if (mosaicSandboxResolveGuestRelativePath(path, resolvedGuestPath,
                                              sizeof(resolvedGuestPath))) {
        loadPath = resolvedGuestPath;
    }

    if (path != NULL) MosaicLogDynamicLoad("request", path, loadPath, mode);

    if (!mosaicSandboxFastPathAllowsDynamicLoad(loadPath)) {
        errno = EPERM;
        MosaicSetPolicyLoaderError(loadPath);
        fprintf(stderr, "[MosaicSandbox] denied dlopen outside guest boundary: %s\n",
                loadPath != NULL ? loadPath : "(null)");
        fflush(stderr);
        if (path != NULL) MosaicLogDynamicLoad("failed", path, loadPath, mode);
        return NULL;
    }

    const char* desktopOpenGLPath = "/System/Library/Frameworks/OpenGL.framework/OpenGL";
    if (loadPath != NULL && strcmp(loadPath, desktopOpenGLPath) == 0) {
        const char* shimPath = getenv("MOSAIC_OPENGL_SHIM_PATH");
        void* handle = (shimPath != NULL && shimPath[0] != '\0')
            ? MosaicNativeDlopenImpl(shimPath, mode | RTLD_GLOBAL)
            : MosaicNativeDlopenImpl(NULL, mode | RTLD_GLOBAL);
        if (handle != NULL) {
            fprintf(stderr, "[MosaicSys] redirect OpenGL.framework -> %s\n",
                    shimPath != NULL && shimPath[0] != '\0' ? shimPath : "global shim");
            fflush(stderr);
            if (path != NULL) MosaicLogDynamicLoad("loaded", path, loadPath, mode);
            return handle;
        }
        if (MosaicNativeDlerrorImpl != NULL) {
            (void)MosaicNativeDlerrorImpl();
        }
    }
    // Qt loads plugins with lazy/local handles. That is unsafe for desktop
    // plugins on iOS: two-level imports can retain a null lazy pointer even
    // after Mosaic has loaded a typed compatibility provider. Resolve every
    // Qt plugin against the global provider namespace while loading it, so a
    // missing symbol is reported by dlopen instead of crashing on first use.
    const int isQtPlugin = loadPath != NULL && strstr(loadPath, "/plugins/") != NULL;
    const int pluginMode = isQtPlugin
        ? (mode | RTLD_NOW | RTLD_GLOBAL)
        : mode;
    void* handle = MosaicNativeDlopenImpl(loadPath, pluginMode);
    if (handle == NULL && loadPath != NULL && MosaicRequestGuestImageFaultIn(loadPath)) {
        fprintf(stderr, "[MosaicSys] dlopen fault-in resolved -> retry %s\n", loadPath);
        fflush(stderr);
        if (path != NULL) MosaicLogDynamicLoad("fault-in", path, loadPath, pluginMode);
        handle = MosaicNativeDlopenImpl(loadPath, pluginMode);
    }
    if (handle == NULL && loadPath != NULL &&
        (strstr(loadPath, "/plugins/") != NULL ||
         strstr(loadPath, "libQt6") != NULL ||
         strstr(loadPath, "/lib-dynload/") != NULL)) {
        const char* reason = MosaicNativeDlerrorImpl != NULL ? MosaicNativeDlerrorImpl() : NULL;
        fprintf(stderr, "[MosaicSys] dlopen failed path=%s reason=%s\n",
                loadPath, reason != NULL ? reason : "unknown");
        fflush(stderr);
        // Logging consumed the native thread-local error. Copy it into Mosaic's
        // own one-shot slot so the guest observes the same dlerror() result.
        MosaicSetLoaderErrorText(reason);
    }
    if (path != NULL) {
        MosaicLogDynamicLoad(handle != NULL ? "loaded" : "failed", path, loadPath, pluginMode);
    }
    return handle;
}
