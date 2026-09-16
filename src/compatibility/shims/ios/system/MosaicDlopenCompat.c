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
#include <fcntl.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "MosaicSandboxFastPath.h"
#include "MosaicSandboxPermissionGate.h"

#ifdef MOSAIC_DLOPEN_COMPAT_TESTING
extern void mosaicDlopenCompatTestAfterAuthorization(const char* path);
#define MOSAIC_DLOPEN_AFTER_AUTHORIZATION(path) mosaicDlopenCompatTestAfterAuthorization(path)
#else
#define MOSAIC_DLOPEN_AFTER_AUTHORIZATION(path) ((void)(path))
#endif

// Guest Mach-O images import dlopen from libSystem. Mosaic rewrites that
// dependency to MSys, so this small interposer is the reliable place to map
// macOS-only framework paths before they reach iOS dyld. The mapping is
// intentionally limited to OpenGL.framework; every other allowed call is
// delegated unchanged to libSystem through RTLD_NEXT.
typedef void* (*MosaicNativeDlopen)(const char*, int);
typedef const char* (*MosaicNativeDlerror)(void);
typedef int (*MosaicNativeOpen)(const char*, int, ...);
typedef int (*MosaicGuestFaultIn)(const char*);

static MosaicNativeDlopen MosaicNativeDlopenImpl;
static MosaicNativeDlerror MosaicNativeDlerrorImpl;
static MosaicNativeOpen MosaicNativeOpenImpl;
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
    const char* guestRoot = mosaicSandboxConfigValue("MOSAIC_GUEST_BUNDLE_PATH");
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
    if (MosaicNativeOpenImpl == NULL) {
        MosaicNativeOpenImpl = (MosaicNativeOpen)dlsym(RTLD_NEXT, "open");
    }
}

static int MosaicRequestGuestImageFaultIn(const char* path) {
    if (path == NULL || path[0] == '\0') return 0;
    // Internal symbol probes must never consume Mosaic's guest-visible
    // synthetic dlerror slot. Work directly with dyld's native error state.
    if (MosaicNativeDlerrorImpl != NULL) (void)MosaicNativeDlerrorImpl();
    MosaicGuestFaultIn faultIn = (MosaicGuestFaultIn)dlsym(
        RTLD_DEFAULT, "mosaic_runner_request_guest_image_fault_in");
    const char* lookupError = MosaicNativeDlerrorImpl != NULL
        ? MosaicNativeDlerrorImpl()
        : NULL;
    if (faultIn == NULL || lookupError != NULL) return 0;
    int repaired = faultIn(path);
    if (MosaicNativeDlerrorImpl != NULL) (void)MosaicNativeDlerrorImpl();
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

static void MosaicCaptureNativeLoaderError(char* output, size_t outputSize) {
    if (output == NULL || outputSize == 0) return;
    output[0] = '\0';
    if (MosaicNativeDlerrorImpl == NULL) return;
    const char* reason = MosaicNativeDlerrorImpl();
    if (reason == NULL || reason[0] == '\0') return;
    snprintf(output, outputSize, "%s", reason);
}

static int MosaicSafeRPathSuffix(const char* suffix) {
    if (suffix == NULL || suffix[0] == '\0' || suffix[0] == '/') return 0;
    const char* segment = suffix;
    for (const char* cursor = suffix;; ++cursor) {
        const unsigned char value = (unsigned char)*cursor;
        if (value != '\0' && value != '/') {
            if (value < 0x20 || value == 0x7f) return 0;
            continue;
        }
        const size_t length = (size_t)(cursor - segment);
        if (length == 0 ||
            (length == 1 && segment[0] == '.') ||
            (length == 2 && segment[0] == '.' && segment[1] == '.')) return 0;
        if (value == '\0') break;
        segment = cursor + 1;
    }
    return 1;
}

static int MosaicExtractMissingRPath(const char* reason,
                                     char* suffix,
                                     size_t suffixSize) {
    static const char marker[] = "Library not loaded: @rpath/";
    if (reason == NULL || suffix == NULL || suffixSize == 0) return 0;
    const char* start = strstr(reason, marker);
    if (start == NULL) return 0;
    start += sizeof(marker) - 1;
    const size_t length = strcspn(start, "\r\n");
    if (length == 0 || length >= suffixSize) return 0;
    memcpy(suffix, start, length);
    suffix[length] = '\0';
    return MosaicSafeRPathSuffix(suffix);
}

typedef struct {
    int fd;
    char policyPath[PATH_MAX];
    char loaderPath[64];
} MosaicPinnedImage;

static void MosaicPinnedImageInit(MosaicPinnedImage* image) {
    if (image == NULL) return;
    memset(image, 0, sizeof(*image));
    image->fd = -1;
}

static void MosaicPinnedImageRelease(MosaicPinnedImage* image) {
    if (image == NULL || image->fd < 0) return;
    (void)close(image->fd);
    image->fd = -1;
}

static int MosaicPreparePinnedImage(const char* path, MosaicPinnedImage* image) {
    if (image == NULL) { errno = EINVAL; return 0; }
    MosaicPinnedImageInit(image);
    if (path == NULL || path[0] != '/') return 1;
    MosaicSandboxNativeRealpathFn realpathFn = mosaicSandboxFastPathNativeRealpath();
    if (realpathFn == NULL || MosaicNativeOpenImpl == NULL) { errno = ENOSYS; return 0; }
    char canonical[PATH_MAX];
    if (realpathFn(path, canonical) == NULL) return 0;
    int fd = MosaicNativeOpenImpl(canonical, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    struct stat status;
    if (fstat(fd, &status) != 0) {
        const int saved = errno;
        (void)close(fd);
        errno = saved;
        return 0;
    }
    if (!S_ISREG(status.st_mode)) {
        (void)close(fd);
        errno = EACCES;
        return 0;
    }
    char openedPath[PATH_MAX];
#if defined(F_GETPATH)
    if (fcntl(fd, F_GETPATH, openedPath) != 0) {
        int saved = errno;
        (void)close(fd);
        errno = saved;
        return 0;
    }
#else
    snprintf(openedPath, sizeof(openedPath), "%s", canonical);
#endif
    if (realpathFn(openedPath, image->policyPath) == NULL) {
        int saved = errno;
        (void)close(fd);
        errno = saved;
        return 0;
    }
    int written = snprintf(image->loaderPath, sizeof(image->loaderPath), "/dev/fd/%d", fd);
    if (written <= 0 || (size_t)written >= sizeof(image->loaderPath)) {
        (void)close(fd);
        errno = ENAMETOOLONG;
        return 0;
    }
    image->fd = fd;
    return 1;
}

static void* MosaicPinnedDlopen(const MosaicPinnedImage* image, const char* fallbackPath, int mode) {
    if (MosaicNativeDlopenImpl == NULL) return NULL;
    const char* path = image != NULL && image->fd >= 0 ? image->loaderPath : fallbackPath;
    return MosaicNativeDlopenImpl(path, mode);
}

static int MosaicTryGuestRPathFaultIn(const char* reason,
                                      int mode,
                                      unsigned depth) {
    if (depth >= 12 || MosaicNativeDlopenImpl == NULL) return 0;
    char suffix[PATH_MAX];
    if (!MosaicExtractMissingRPath(reason, suffix, sizeof(suffix))) return 0;

    const char* guestRoot = mosaicSandboxConfigValue("MOSAIC_GUEST_BUNDLE_PATH");
    if (guestRoot == NULL || guestRoot[0] != '/') return 0;
    const char* runnerFrameworks = mosaicSandboxConfigValue("MOSAIC_RUNNER_FRAMEWORKS_PATH");
    static const char* guestRoots[] = {
        "Contents/SharedFrameworks",
        "Contents/Frameworks",
    };

    // Candidate roots are deliberately bounded: the prepared guest closure and
    // Mosaic's immutable, signed provider directory. Never search arbitrary
    // filesystem locations for a dyld-requested install name.
    for (size_t index = 0;
         index < sizeof(guestRoots) / sizeof(guestRoots[0]) + 1;
         ++index) {
        char candidate[PATH_MAX];
        int written = -1;
        if (index < sizeof(guestRoots) / sizeof(guestRoots[0])) {
            written = snprintf(candidate, sizeof(candidate), "%s/%s/%s",
                               guestRoot, guestRoots[index], suffix);
        } else if (runnerFrameworks != NULL && runnerFrameworks[0] == '/') {
            written = snprintf(candidate, sizeof(candidate), "%s/%s",
                               runnerFrameworks, suffix);
        }
        if (written <= 0 || (size_t)written >= sizeof(candidate) ||
            !mosaicSandboxFastPathAllowsDynamicLoad(candidate)) continue;

        MosaicPinnedImage candidateImage;
        if (!MosaicPreparePinnedImage(candidate, &candidateImage)) continue;
        if (!mosaicSandboxFastPathAllowsDynamicLoad(candidateImage.policyPath)) {
            MosaicPinnedImageRelease(&candidateImage);
            continue;
        }
        if (MosaicNativeDlerrorImpl != NULL) (void)MosaicNativeDlerrorImpl();
        void* dependency = MosaicPinnedDlopen(&candidateImage, candidate, RTLD_NOW | RTLD_GLOBAL);
        if (dependency != NULL) {
            char requested[PATH_MAX];
            snprintf(requested, sizeof(requested), "@rpath/%s", suffix);
            MosaicLogDynamicLoad("fault-in", requested, candidateImage.policyPath, mode);
            MosaicPinnedImageRelease(&candidateImage);
            return 1;
        }

        char nestedError[sizeof(MosaicSyntheticDlerror)];
        MosaicCaptureNativeLoaderError(nestedError, sizeof(nestedError));
        if (nestedError[0] != '\0' &&
            MosaicTryGuestRPathFaultIn(nestedError, mode, depth + 1)) {
            if (MosaicNativeDlerrorImpl != NULL) (void)MosaicNativeDlerrorImpl();
            dependency = MosaicPinnedDlopen(&candidateImage, candidate, RTLD_NOW | RTLD_GLOBAL);
            if (dependency != NULL) {
                char requested[PATH_MAX];
                snprintf(requested, sizeof(requested), "@rpath/%s", suffix);
                MosaicLogDynamicLoad("fault-in", requested, candidateImage.policyPath, mode);
                MosaicPinnedImageRelease(&candidateImage);
                return 1;
            }
            MosaicCaptureNativeLoaderError(nestedError, sizeof(nestedError));
        }
        if (nestedError[0] != '\0') {
            fprintf(stderr,
                    "[MosaicSys] @rpath candidate failed depth=%u path=%s reason=%s\n",
                    depth, candidate, nestedError);
            fflush(stderr);
        }
        MosaicPinnedImageRelease(&candidateImage);
    }
    return 0;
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
    } else if (mosaicSandboxResolveKnownRelativeLoad(path, resolvedGuestPath,
                                                     sizeof(resolvedGuestPath))) {
        // Resolve bare/relative dlopen names only inside known immutable guest,
        // runner and system roots. This preserves normal desktop lookup idioms
        // without falling back to dyld's process-global search namespace.
        loadPath = resolvedGuestPath;
    }

    const char* desktopOpenGLPath = "/System/Library/Frameworks/OpenGL.framework/OpenGL";
    MosaicPinnedImage pinnedImage;
    MosaicPinnedImageInit(&pinnedImage);
    const char* policyLoadPath = loadPath;
    if (loadPath != NULL && loadPath[0] == '/' &&
        strcmp(loadPath, desktopOpenGLPath) != 0 &&
        !mosaicSandboxFastPathSystemReadable(loadPath)) {
        if (!MosaicPreparePinnedImage(loadPath, &pinnedImage)) {
            const int savedErrno = errno;
            char reason[sizeof(MosaicSyntheticDlerror)];
            snprintf(reason, sizeof(reason), "Mosaic could not pin dynamic load target: %s",
                     strerror(savedErrno));
            MosaicSetLoaderErrorText(reason);
            errno = savedErrno;
            return NULL;
        }
        policyLoadPath = pinnedImage.policyPath;
    }

    if (path != NULL) MosaicLogDynamicLoad("request", path, policyLoadPath, mode);

    if (mosaicSandboxFastPathAuditOnly() &&
        !mosaicSandboxFastPathWouldAllowDynamicLoad(policyLoadPath)) {
        fprintf(stderr, "[MosaicSandboxAudit] would deny dlopen: %s\n",
                policyLoadPath != NULL ? policyLoadPath : "(null)");
        fflush(stderr);
        if (path != NULL) MosaicLogDynamicLoad("audit-allow", path, policyLoadPath, mode);
    }

    if (!mosaicSandboxFastPathAllowsDynamicLoad(policyLoadPath)) {
        const int userAllowed = policyLoadPath != NULL && policyLoadPath[0] == '/' &&
            mosaicSandboxPermissionGate("dynamic-load", policyLoadPath);
        if (!userAllowed) {
            errno = EPERM;
            MosaicSetPolicyLoaderError(policyLoadPath);
            fprintf(stderr, "[MosaicSandbox] denied dlopen outside guest boundary: %s\n",
                    policyLoadPath != NULL ? policyLoadPath : "(null)");
            fflush(stderr);
            if (path != NULL) MosaicLogDynamicLoad("failed", path, policyLoadPath, mode);
            MosaicPinnedImageRelease(&pinnedImage);
            return NULL;
        }
        if (path != NULL) MosaicLogDynamicLoad("permission-allow", path, policyLoadPath, mode);
    }
    MOSAIC_DLOPEN_AFTER_AUTHORIZATION(policyLoadPath);

    if (loadPath != NULL && strcmp(loadPath, desktopOpenGLPath) == 0) {
        const char* shimPath = mosaicSandboxConfigValue("MOSAIC_OPENGL_SHIM_PATH");
        void* handle = (shimPath != NULL && shimPath[0] != '\0')
            ? MosaicNativeDlopenImpl(shimPath, mode | RTLD_GLOBAL)
            : MosaicNativeDlopenImpl(NULL, mode | RTLD_GLOBAL);
        if (handle != NULL) {
            fprintf(stderr, "[MosaicSys] redirect OpenGL.framework -> %s\n",
                    shimPath != NULL && shimPath[0] != '\0' ? shimPath : "global shim");
            fflush(stderr);
            if (path != NULL) MosaicLogDynamicLoad("loaded", path, loadPath, mode);
            MosaicPinnedImageRelease(&pinnedImage);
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
    char firstNativeError[sizeof(MosaicSyntheticDlerror)] = {0};
    char finalNativeError[sizeof(MosaicSyntheticDlerror)] = {0};
    void* handle = MosaicPinnedDlopen(&pinnedImage, loadPath, pluginMode);
    if (handle == NULL) {
        // Capture this before fault-in: its dlsym/fault-in bookkeeping changes
        // dyld's thread-local error state. Xcode and other guests expect the
        // original dlopen diagnostic to remain available through dlerror().
        MosaicCaptureNativeLoaderError(firstNativeError, sizeof(firstNativeError));
    }
    if (handle == NULL && firstNativeError[0] != '\0') {
        char repairReason[sizeof(MosaicSyntheticDlerror)];
        snprintf(repairReason, sizeof(repairReason), "%s", firstNativeError);
        for (unsigned attempt = 0; attempt < 24 && handle == NULL; ++attempt) {
            if (!MosaicTryGuestRPathFaultIn(repairReason, pluginMode, 0)) break;
            fprintf(stderr, "[MosaicSys] guest @rpath fault-in resolved -> retry %s\n",
                    loadPath != NULL ? loadPath : "(null)");
            fflush(stderr);
            if (path != NULL) MosaicLogDynamicLoad("fault-in", path, loadPath, pluginMode);
            handle = MosaicPinnedDlopen(&pinnedImage, loadPath, pluginMode);
            if (handle != NULL) break;
            MosaicCaptureNativeLoaderError(finalNativeError, sizeof(finalNativeError));
            if (finalNativeError[0] == '\0' || strcmp(finalNativeError, repairReason) == 0) break;
            snprintf(repairReason, sizeof(repairReason), "%s", finalNativeError);
        }
    }
    if (handle == NULL && policyLoadPath != NULL && MosaicRequestGuestImageFaultIn(policyLoadPath)) {
        fprintf(stderr, "[MosaicSys] dlopen runner fault-in resolved -> retry %s\n", loadPath);
        fflush(stderr);
        if (path != NULL) MosaicLogDynamicLoad("fault-in", path, loadPath, pluginMode);
        handle = MosaicPinnedDlopen(&pinnedImage, loadPath, pluginMode);
        if (handle == NULL) {
            MosaicCaptureNativeLoaderError(finalNativeError, sizeof(finalNativeError));
        }
    }
    if (handle == NULL) {
        const char* reason = finalNativeError[0] != '\0'
            ? finalNativeError
            : (firstNativeError[0] != '\0' ? firstNativeError : NULL);
        // Always preserve a one-shot diagnostic for the guest. Without this,
        // Xcode's load_ide_application_loader_fatal path receives NULL from
        // dlerror() and crashes while trying to construct its error string.
        MosaicSetLoaderErrorText(reason);
        if (loadPath != NULL &&
            (strstr(loadPath, "/plugins/") != NULL ||
             strstr(loadPath, "libQt6") != NULL ||
             strstr(loadPath, "/lib-dynload/") != NULL)) {
            fprintf(stderr, "[MosaicSys] dlopen failed path=%s reason=%s\n",
                    loadPath, reason != NULL ? reason : "unknown");
            fflush(stderr);
        }
    }
    if (path != NULL) {
        MosaicLogDynamicLoad(handle != NULL ? "loaded" : "failed", path, policyLoadPath, pluginMode);
    }
    MosaicPinnedImageRelease(&pinnedImage);
    return handle;
}
