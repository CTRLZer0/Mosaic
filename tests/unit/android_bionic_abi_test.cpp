/*
 * Mosaic — Android bionic C provider contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Verifies the C platform surface the runtime provides, the entry points it
 *         must refuse, and the support catalog it publishes to the Dependency Engine.
 * Changelog:
 * - 2026-09-18: initial bionic provider tier contract.
 */
#include <mosaic/android/AndroidBionicABI.h>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>

namespace {
int gOnceRuns = 0;
}  // namespace

int main() {
    using namespace mosaic::android;

    // Only the C platform libraries route here; graphics and window libraries keep
    // their own providers.
    assert(isAndroidBionicLibrary("libc.so"));
    assert(isAndroidBionicLibrary("libm.so"));
    assert(isAndroidBionicLibrary("liblog.so"));
    assert(isAndroidBionicLibrary("libstdc++.so"));
    assert(!isAndroidBionicLibrary("libGLESv2.so"));
    // libandroid.so carries the looper entries alongside the NDK asset/window surface.
    assert(isAndroidBionicLibrary("libandroid.so"));

    const auto symbol = [](std::string_view name) {
        return resolveAndroidBionicSymbol("libc.so", name);
    };

    // Provided families execute with host semantics.
    assert(symbol("memcpy") != nullptr);
    assert(symbol("strlen") != nullptr);
    assert(symbol("strtoull") != nullptr);
    assert(symbol("qsort") != nullptr);
    assert(symbol("snprintf") != nullptr);
    assert(symbol("__android_log_print") != nullptr);
    assert(symbol("android_set_abort_message") != nullptr);
    assert(resolveAndroidBionicSymbol("libm.so", "pow") != nullptr);
    assert(isAndroidBionicSymbol("libc.so", "memcpy"));

    const auto memcpyAddress = reinterpret_cast<void* (*)(void*, const void*, size_t)>(
        symbol("memcpy"));
    char destination[8] = {};
    const char source[] = "mosaic";
    memcpyAddress(destination, source, sizeof(source));
    assert(std::strcmp(destination, "mosaic") == 0);

    const auto powAddress = reinterpret_cast<double (*)(double, double)>(
        resolveAndroidBionicSymbol("libm.so", "pow"));
    assert(std::abs(powAddress(2.0, 10.0) - 1024.0) < 1e-9);

    const auto snprintfAddress =
        reinterpret_cast<int (*)(char*, size_t, const char*, ...)>(symbol("snprintf"));
    char text[16] = {};
    assert(snprintfAddress(text, sizeof(text), "%s-%d", "clan", 7) == 6);
    assert(std::strcmp(text, "clan-7") == 0);

    // The fortified surface keeps bionic's object-size contract.
    const auto memcpyChecked = reinterpret_cast<void* (*)(void*, const void*, size_t, size_t)>(
        symbol("__memcpy_chk"));
    char checked[8] = {};
    memcpyChecked(checked, source, sizeof(source), sizeof(checked));
    assert(std::strcmp(checked, "mosaic") == 0);
    const auto strlenChecked =
        reinterpret_cast<size_t (*)(const char*, size_t)>(symbol("__strlen_chk"));
    assert(strlenChecked("mosaic", 7) == 6);

    // errno and the GNU error-string contract stay tied to the host's per-thread
    // errno, which is the one every provided entry point maintains.
    const auto errnoAddress = reinterpret_cast<int* (*)()>(symbol("__errno"));
    assert(errnoAddress() != nullptr);
    // The guest errno is thread local and carries Linux error numbers, so it is not
    // the host's errno location.
    *errnoAddress() = 5;
    assert(*errnoAddress() == 5);
    *errnoAddress() = 0;
    const auto strerrorAddress =
        reinterpret_cast<char* (*)(int, char*, size_t)>(symbol("strerror_r"));
    char message[64] = {};
    assert(strerrorAddress(0, message, sizeof(message)) == message);
    assert(message[0] != '\0');

    // Families whose Android semantics are not the host's must stay unresolved so a
    // guest fails closed instead of observing divergent behaviour.
    assert(symbol("dlopen") == nullptr);
    assert(symbol("dlsym") == nullptr);
    assert(symbol("socket") == nullptr);
    assert(symbol("connect") == nullptr);
    assert(symbol("getaddrinfo") == nullptr);
    assert(symbol("__sF") == nullptr);
    // The stat family needs the bionic struct layout, which this provider does not
    // guess, and Linux-only process I/O has no host equivalent to delegate to.
    assert(symbol("stat") == nullptr);
    assert(symbol("fstat") == nullptr);
    assert(symbol("epoll_create") == nullptr);
    assert(symbol("inotify_init") == nullptr);
    assert(symbol("syscall") == nullptr);
    // long double and locale_t have different representations than Android's.
    assert(symbol("strtold") == nullptr);
    assert(symbol("strtoll_l") == nullptr);

    // The published support catalog is sorted, unique and non-empty.
    std::vector<std::string> names;
    appendAndroidBionicSymbolNames(names);
    assert(names.size() > 300);
    assert(std::is_sorted(names.begin(), names.end()));
    assert(std::adjacent_find(names.begin(), names.end()) == names.end());
    assert(std::binary_search(names.begin(), names.end(), std::string("memcpy")));
    assert(std::binary_search(names.begin(), names.end(), std::string("open")));
    assert(!std::binary_search(names.begin(), names.end(), std::string("socket")));

    // Threads: bionic objects are opaque, so the provider owns a slot per guest
    // object and the guest word only carries a handle.
    const auto pthreadCreate =
        reinterpret_cast<int (*)(uintptr_t*, const void*, void* (*)(void*), void*)>(
            resolveAndroidBionicSymbol("libc.so", "pthread_create"));
    const auto pthreadJoin = reinterpret_cast<int (*)(uintptr_t, void**)>(
        resolveAndroidBionicSymbol("libc.so", "pthread_join"));
    const auto pthreadSelf =
        reinterpret_cast<uintptr_t (*)()>(resolveAndroidBionicSymbol("libc.so", "pthread_self"));
    const auto pthreadEqual = reinterpret_cast<int (*)(uintptr_t, uintptr_t)>(
        resolveAndroidBionicSymbol("libc.so", "pthread_equal"));
    const auto mutexLock = reinterpret_cast<int (*)(void*)>(
        resolveAndroidBionicSymbol("libc.so", "pthread_mutex_lock"));
    const auto mutexUnlock = reinterpret_cast<int (*)(void*)>(
        resolveAndroidBionicSymbol("libc.so", "pthread_mutex_unlock"));
    const auto mutexTrylock = reinterpret_cast<int (*)(void*)>(
        resolveAndroidBionicSymbol("libc.so", "pthread_mutex_trylock"));
    const auto mutexDestroy = reinterpret_cast<int (*)(void*)>(
        resolveAndroidBionicSymbol("libc.so", "pthread_mutex_destroy"));
    const auto conditionTimedWait = reinterpret_cast<int (*)(void*, void*, const void*)>(
        resolveAndroidBionicSymbol("libc.so", "pthread_cond_timedwait"));
    const auto onceCall = reinterpret_cast<int (*)(void*, void (*)())>(
        resolveAndroidBionicSymbol("libc.so", "pthread_once"));
    const auto keyCreate = reinterpret_cast<int (*)(uint32_t*, void (*)(void*))>(
        resolveAndroidBionicSymbol("libc.so", "pthread_key_create"));
    const auto setSpecific = reinterpret_cast<int (*)(uint32_t, void*)>(
        resolveAndroidBionicSymbol("libc.so", "pthread_setspecific"));
    const auto getSpecific = reinterpret_cast<void* (*)(uint32_t)>(
        resolveAndroidBionicSymbol("libc.so", "pthread_getspecific"));

    const uintptr_t mainThread = pthreadSelf();
    assert(mainThread != 0);
    assert(pthreadEqual(mainThread, pthreadSelf()) == 1);

    struct ThreadState {
        uintptr_t (*self)() = nullptr;
        int (*conditionTimedWait)(void*, void*, const void*) = nullptr;
        int (*mutexLock)(void*) = nullptr;
        int (*mutexUnlock)(void*) = nullptr;
        int (*setSpecific)(uint32_t, void*) = nullptr;
        unsigned char* mutex = nullptr;
        unsigned char* condition = nullptr;
        uint32_t key = 0;
        int* destructorCounter = nullptr;
        uintptr_t workerThread = 0;
        int waitResult = 0;
    };

    // Bionic's default-initialized mutex, condition variable and once control are
    // all zero, which is exactly what the provider uses to allocate a slot lazily.
    alignas(8) unsigned char mutex[40] = {};
    alignas(8) unsigned char condition[48] = {};
    alignas(8) unsigned char onceControl[8] = {};
    assert(mutexLock(mutex) == 0);
    assert(mutexTrylock(mutex) != 0);
    assert(mutexUnlock(mutex) == 0);
    assert(mutexTrylock(mutex) == 0);
    assert(mutexUnlock(mutex) == 0);

    int destructorRuns = 0;
    ThreadState state{};
    state.self = pthreadSelf;
    state.conditionTimedWait = conditionTimedWait;
    state.mutexLock = mutexLock;
    state.mutexUnlock = mutexUnlock;
    state.setSpecific = setSpecific;
    state.mutex = mutex;
    state.condition = condition;

    // The worker holds the mutex, waits on the condition with a bounded deadline,
    // stores a thread specific value and returns it. The deadline keeps the test
    // independent of signalling order.
    auto worker = +[](void* raw) -> void* {
        auto* state = static_cast<ThreadState*>(raw);
        state->workerThread = state->self();
        state->setSpecific(state->key, state->destructorCounter);
        if (state->mutexLock(state->mutex) != 0) return nullptr;
        struct timespec deadline{};
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_nsec += 50 * 1000 * 1000;
        if (deadline.tv_nsec >= 1000000000L) {
            deadline.tv_nsec -= 1000000000L;
            deadline.tv_sec += 1;
        }
        state->waitResult = state->conditionTimedWait(state->condition, state->mutex, &deadline);
        state->mutexUnlock(state->mutex);
        return state;
    };

    uint32_t key = 0;
    int* destructorCounter = &destructorRuns;
    assert(keyCreate(&key, +[](void* value) {
        if (value == nullptr) return;
        static_cast<int*>(value)[0] += 1;
    }) == 0);
    state.key = key;
    state.destructorCounter = &destructorRuns;
    assert(setSpecific(key, destructorCounter) == 0);
    assert(getSpecific(key) == destructorCounter);

    uintptr_t workerThread = 0;
    assert(pthreadCreate(&workerThread, nullptr, worker, &state) == 0);
    assert(pthreadEqual(workerThread, mainThread) == 0);
    void* workerResult = nullptr;
    assert(pthreadJoin(workerThread, &workerResult) == 0);
    assert(workerResult == &state);
    assert(state.workerThread != 0 && state.workerThread != mainThread);
    assert(state.waitResult == 110 /* ETIMEDOUT */);
    // The thread specific destructor ran when the guest thread returned.
    assert(destructorRuns == 1);

    // A recursive mutex accepts two locks from one thread, and pthread_once runs
    // its routine exactly once even when called repeatedly.
    alignas(8) unsigned char recursiveMutex[40] = {};
    alignas(8) unsigned char recursiveAttributes[8] = {};
    const auto mutexattrInit = reinterpret_cast<int (*)(void*)>(
        resolveAndroidBionicSymbol("libc.so", "pthread_mutexattr_init"));
    const auto mutexattrSettype = reinterpret_cast<int (*)(void*, int)>(
        resolveAndroidBionicSymbol("libc.so", "pthread_mutexattr_settype"));
    const auto mutexInit = reinterpret_cast<int (*)(void*, const void*)>(
        resolveAndroidBionicSymbol("libc.so", "pthread_mutex_init"));
    assert(mutexattrInit(recursiveAttributes) == 0);
    assert(mutexattrSettype(recursiveAttributes, 1 /* PTHREAD_MUTEX_RECURSIVE */) == 0);
    assert(mutexInit(recursiveMutex, recursiveAttributes) == 0);
    assert(mutexLock(recursiveMutex) == 0);
    assert(mutexLock(recursiveMutex) == 0);
    assert(mutexUnlock(recursiveMutex) == 0);
    assert(mutexUnlock(recursiveMutex) == 0);
    assert(mutexDestroy(recursiveMutex) == 0);

    assert(onceCall(onceControl, +[]() { gOnceRuns += 1; }) == 0);
    assert(onceCall(onceControl, +[]() { gOnceRuns += 1; }) == 0);
    assert(gOnceRuns == 1);

    assert(mutexDestroy(mutex) == 0);
    assert(resolveAndroidBionicSymbol("libc.so", "pthread_sigmask") != nullptr);

    // Allocation: the global operators share the same heap as the C entry points.
    const auto operatorNew = reinterpret_cast<void* (*)(size_t)>(
        resolveAndroidBionicSymbol("libc.so", "_Znwm"));
    const auto operatorDelete = reinterpret_cast<void (*)(void*)>(
        resolveAndroidBionicSymbol("libc.so", "_ZdlPv"));
    assert(operatorNew != nullptr && operatorDelete != nullptr);
    void* allocated = operatorNew(64);
    assert(allocated != nullptr);
    std::memset(allocated, 0x5a, 64);
    operatorDelete(allocated);

    // Exit handlers are the runtime's, so they run while guest code is mapped.
    int exitRuns = 0;
    const auto cxaAtexit = reinterpret_cast<int (*)(void (*)(void*), void*, void*)>(
        resolveAndroidBionicSymbol("libc.so", "__cxa_atexit"));
    assert(cxaAtexit(+[](void* counter) { *static_cast<int*>(counter) += 1; }, &exitRuns, nullptr) == 0);
    assert(exitRuns == 0);
    runAndroidBionicExitHandlers();
    assert(exitRuns == 1);
    runAndroidBionicExitHandlers();
    assert(exitRuns == 1);

    // Files: paths resolve only inside the registered sandbox root.
    char rootTemplate[] = "/tmp/mosaic-bionic-XXXXXX";
    char* root = mkdtemp(rootTemplate);
    assert(root != nullptr);
    configureAndroidBionicFileSandbox("/data/data/mosaic.contract", root);

    const auto openFile = reinterpret_cast<int (*)(const char*, int, unsigned int)>(
        resolveAndroidBionicSymbol("libc.so", "open"));
    const auto closeFile = reinterpret_cast<int (*)(int)>(
        resolveAndroidBionicSymbol("libc.so", "close"));
    const auto writeFile = reinterpret_cast<long (*)(int, const void*, unsigned long)>(
        resolveAndroidBionicSymbol("libc.so", "write"));
    const auto readFile = reinterpret_cast<long (*)(int, void*, unsigned long)>(
        resolveAndroidBionicSymbol("libc.so", "read"));
    const auto seekFile = reinterpret_cast<long (*)(int, long, int)>(
        resolveAndroidBionicSymbol("libc.so", "lseek"));
    const auto unlinkFile = reinterpret_cast<int (*)(const char*)>(
        resolveAndroidBionicSymbol("libc.so", "unlink"));
    const auto fopenStream = reinterpret_cast<void* (*)(const char*, const char*)>(
        resolveAndroidBionicSymbol("libc.so", "fopen"));
    const auto fwriteStream = reinterpret_cast<unsigned long (*)(const void*, unsigned long, unsigned long, void*)>(
        resolveAndroidBionicSymbol("libc.so", "fwrite"));
    const auto freadStream = reinterpret_cast<unsigned long (*)(void*, unsigned long, unsigned long, void*)>(
        resolveAndroidBionicSymbol("libc.so", "fread"));
    const auto fcloseStream = reinterpret_cast<int (*)(void*)>(
        resolveAndroidBionicSymbol("libc.so", "fclose"));

    const std::string guestFile = "/data/data/mosaic.contract/contract.txt";
    const int descriptor = openFile(guestFile.c_str(), 0x242 /* O_RDWR|O_CREAT|O_TRUNC */, 0600);
    assert(descriptor >= 0);
    assert(writeFile(descriptor, "mosaic", 6) == 6);
    assert(seekFile(descriptor, 0, 0) == 0);
    char buffer[8] = {};
    assert(readFile(descriptor, buffer, sizeof(buffer)) == 6);
    assert(std::strcmp(buffer, "mosaic") == 0);
    assert(closeFile(descriptor) == 0);
    assert(unlinkFile(guestFile.c_str()) == 0);

    // A path the sandbox does not own fails closed and reports a Linux error number.
    *errnoAddress() = 0;
    assert(openFile("/etc/passwd", 0, 0) < 0);
    assert(*errnoAddress() == 2 /* ENOENT */);
    assert(openFile("relative.txt", 0x242, 0600) >= 0);
    assert(unlinkFile("relative.txt") == 0);

    void* stream = fopenStream("stream.txt", "w");
    assert(stream != nullptr);
    assert(fwriteStream("abc", 1, 3, stream) == 3);
    assert(fcloseStream(stream) == 0);
    stream = fopenStream("stream.txt", "r");
    assert(stream != nullptr);
    char streamed[4] = {};
    assert(freadStream(streamed, 1, 3, stream) == 3);
    assert(std::strcmp(streamed, "abc") == 0);
    assert(fcloseStream(stream) == 0);
    assert(std::remove((std::string(root) + "/stream.txt").c_str()) == 0);
    assert(rmdir(root) == 0);

    // The looper owns the descriptors the guest registers plus its wake channel.
    const auto looperPrepare = reinterpret_cast<void* (*)(int)>(
        resolveAndroidBionicSymbol("libandroid.so", "ALooper_prepare"));
    const auto looperAddFd =
        reinterpret_cast<int (*)(void*, int, int, int, int (*)(int, int, void*), void*)>(
            resolveAndroidBionicSymbol("libandroid.so", "ALooper_addFd"));
    const auto looperPollOnce =
        reinterpret_cast<int (*)(void*, int, int*, int*, void**)>(
            resolveAndroidBionicSymbol("libandroid.so", "ALooper_pollOnce"));
    const auto looperWake = reinterpret_cast<void (*)(void*)>(
        resolveAndroidBionicSymbol("libandroid.so", "ALooper_wake"));
    const auto looperRemoveFd = reinterpret_cast<int (*)(void*, int)>(
        resolveAndroidBionicSymbol("libandroid.so", "ALooper_removeFd"));
    const auto looperForThread = reinterpret_cast<void* (*)()>(
        resolveAndroidBionicSymbol("libandroid.so", "ALooper_forThread"));

    assert(looperPrepare != nullptr && looperAddFd != nullptr && looperPollOnce != nullptr);
    assert(looperWake != nullptr && looperRemoveFd != nullptr && looperForThread != nullptr);
    void* looper = looperPrepare(0);
    assert(looper != nullptr);
    assert(looperForThread() == looper);
    looperWake(looper);
    int outFd = -1;
    int outEvents = 0;
    void* outData = nullptr;
    assert(looperPollOnce(looper, 100, &outFd, &outEvents, &outData) == -1 /* ALOOPER_POLL_WAKE */);
    assert(looperPollOnce(looper, 0, &outFd, &outEvents, &outData) == -3 /* TIMEOUT */);

    int pipeFds[2] = {-1, -1};
    assert(pipe(pipeFds) == 0);
    assert(looperAddFd(looper, pipeFds[0], 77, 1 /* INPUT */, nullptr, nullptr) == 1);
    assert(write(pipeFds[1], "x", 1) == 1);
    assert(looperPollOnce(looper, 100, &outFd, &outEvents, &outData) == 77);
    assert(outFd == pipeFds[0]);
    assert((outEvents & 1) != 0);
    assert(looperRemoveFd(looper, pipeFds[0]) == 1);
    close(pipeFds[0]);
    close(pipeFds[1]);

    // Build properties, process identity and the fortified variants.
    const auto propertyGet = reinterpret_cast<int (*)(const char*, char*)>(
        resolveAndroidBionicSymbol("libc.so", "__system_property_get"));
    const auto basenameOf = reinterpret_cast<char* (*)(char*)>(
        resolveAndroidBionicSymbol("libc.so", "basename"));
    const auto getpidValue =
        reinterpret_cast<int (*)()>(resolveAndroidBionicSymbol("libc.so", "getpid"));
    const auto gettidValue =
        reinterpret_cast<int (*)()>(resolveAndroidBionicSymbol("libc.so", "gettid"));
    const auto multibyteMaximum = reinterpret_cast<int (*)()>(
        resolveAndroidBionicSymbol("libc.so", "__ctype_get_mb_cur_max"));
    const auto openChecked = reinterpret_cast<int (*)(const char*, int)>(
        resolveAndroidBionicSymbol("libc.so", "__open_2"));
    assert(propertyGet != nullptr && basenameOf != nullptr && multibyteMaximum != nullptr);
    assert(getpidValue != nullptr && gettidValue != nullptr && openChecked != nullptr);

    char propertyValue[64] = {};
    assert(propertyGet("ro.build.version.sdk", propertyValue) == 2);
    assert(std::strcmp(propertyValue, "34") == 0);
    assert(propertyGet("ro.product.cpu.abi", propertyValue) == 9);
    assert(std::strcmp(propertyValue, "arm64-v8a") == 0);
    assert(propertyGet("mosaic.missing", propertyValue) == 0);
    assert(propertyValue[0] == '\0');

    char pathBuffer[] = "/data/data/pkg/files/contract.txt";
    assert(std::strcmp(basenameOf(pathBuffer), "contract.txt") == 0);
    char rootBuffer[] = "/";
    assert(std::strcmp(basenameOf(rootBuffer), "/") == 0);

    assert(getpidValue() > 0);
    assert(gettidValue() > 0);
    assert(gettidValue() == gettidValue());
    assert(multibyteMaximum() >= 1);
    assert(openChecked("/etc/passwd", 0x40 /* O_CREAT */) < 0);

    // Stream helpers, process queries and the global stream object.
    const auto synCos = reinterpret_cast<void (*)(double, double*, double*)>(
        resolveAndroidBionicSymbol("libc.so", "sincos"));
    const auto pageSizeValue =
        reinterpret_cast<int (*)()>(resolveAndroidBionicSymbol("libc.so", "getpagesize"));
    const auto systemConfiguration =
        reinterpret_cast<long (*)(int)>(resolveAndroidBionicSymbol("libc.so", "sysconf"));
    const auto standardError = reinterpret_cast<void* (*)()>(
        resolveAndroidBionicSymbol("libc.so", "stderr"));
    const auto createPipeWithFlags = reinterpret_cast<int (*)(int*, int)>(
        resolveAndroidBionicSymbol("libc.so", "pipe2"));
    const auto waitForChild =
        reinterpret_cast<long (*)(int*)>(resolveAndroidBionicSymbol("libc.so", "wait"));
    const auto auxiliaryValue = reinterpret_cast<unsigned long (*)(unsigned long)>(
        resolveAndroidBionicSymbol("libc.so", "getauxval"));
    const auto openLocale = reinterpret_cast<void* (*)(int, const char*, void*)>(
        resolveAndroidBionicSymbol("libc.so", "newlocale"));
    const auto useLocaleValue = reinterpret_cast<void* (*)(void*)>(
        resolveAndroidBionicSymbol("libc.so", "uselocale"));
    assert(synCos != nullptr && pageSizeValue != nullptr && systemConfiguration != nullptr);
    assert(standardError != nullptr && createPipeWithFlags != nullptr && waitForChild != nullptr);
    assert(auxiliaryValue != nullptr && openLocale != nullptr && useLocaleValue != nullptr);

    double sine = 0.0;
    double cosine = 0.0;
    synCos(0.0, &sine, &cosine);
    assert(sine == 0.0 && cosine == 1.0);
    synCos(3.14159265358979 / 2.0, &sine, &cosine);
    assert(std::abs(sine - 1.0) < 1e-9);

    assert(pageSizeValue() >= 4096);
    assert(systemConfiguration(30 /* _SC_PAGESIZE */) == pageSizeValue());
    assert(systemConfiguration(84 /* _SC_NPROCESSORS_ONLN */) >= 1);
    assert(systemConfiguration(9999) < 0);
    // The guest sees the host's standard error as its stderr variable.
    assert(*static_cast<void**>(standardError()) != nullptr);

    int flagged[2] = {-1, -1};
    assert(createPipeWithFlags(flagged, 0x800 /* O_NONBLOCK */) == 0);
    assert(flagged[0] >= 0 && flagged[1] >= 0);
    close(flagged[0]);
    close(flagged[1]);
    assert(waitForChild(nullptr) < 0);
    assert(*errnoAddress() == 10 /* ECHILD */);
    assert(auxiliaryValue(0) == 0);
    assert(openLocale(0, "C", nullptr) != nullptr);
    assert(openLocale(0, "fr_FR.UTF-8", nullptr) == nullptr);
    assert(useLocaleValue(nullptr) != nullptr);

    // Semaphores, signal sets, directory streams and the C locale variants.
    const auto semInit = reinterpret_cast<int (*)(void*, int, unsigned int)>(
        resolveAndroidBionicSymbol("libc.so", "sem_init"));
    const auto semTryWait =
        reinterpret_cast<int (*)(void*)>(resolveAndroidBionicSymbol("libc.so", "sem_trywait"));
    const auto semPost =
        reinterpret_cast<int (*)(void*)>(resolveAndroidBionicSymbol("libc.so", "sem_post"));
    const auto semWait =
        reinterpret_cast<int (*)(void*)>(resolveAndroidBionicSymbol("libc.so", "sem_wait"));
    const auto semDestroy =
        reinterpret_cast<int (*)(void*)>(resolveAndroidBionicSymbol("libc.so", "sem_destroy"));
    const auto sigEmpty = reinterpret_cast<int (*)(void*)>(
        resolveAndroidBionicSymbol("libc.so", "sigemptyset"));
    const auto sigAdd = reinterpret_cast<int (*)(void*, int)>(
        resolveAndroidBionicSymbol("libc.so", "sigaddset"));
    const auto openDirectory = reinterpret_cast<void* (*)(const char*)>(
        resolveAndroidBionicSymbol("libc.so", "opendir"));
    const auto readDirectory = reinterpret_cast<void* (*)(void*)>(
        resolveAndroidBionicSymbol("libc.so", "readdir"));
    const auto closeDirectory = reinterpret_cast<int (*)(void*)>(
        resolveAndroidBionicSymbol("libc.so", "closedir"));
    const auto makeDirectoryAt = reinterpret_cast<int (*)(int, const char*, unsigned int)>(
        resolveAndroidBionicSymbol("libc.so", "mkdirat"));
    const auto renamePathAt = reinterpret_cast<int (*)(int, const char*, int, const char*)>(
        resolveAndroidBionicSymbol("libc.so", "renameat"));
    const auto isWideAlphaLocale = reinterpret_cast<int (*)(void*, int)>(
        resolveAndroidBionicSymbol("libc.so", "iswalpha_l"));
    const auto narrowTransform = reinterpret_cast<unsigned long (*)(void*, char*, const char*, unsigned long)>(
        resolveAndroidBionicSymbol("libc.so", "strxfrm_l"));
    const auto userIdValue = reinterpret_cast<unsigned int (*)()>(
        resolveAndroidBionicSymbol("libc.so", "getuid"));
    const auto sendSignal = reinterpret_cast<int (*)(int, int)>(
        resolveAndroidBionicSymbol("libc.so", "kill"));
    assert(semInit != nullptr && semTryWait != nullptr && semPost != nullptr);
    assert(openDirectory != nullptr && readDirectory != nullptr && closeDirectory != nullptr);
    assert(isWideAlphaLocale != nullptr && narrowTransform != nullptr && userIdValue != nullptr);

    alignas(8) unsigned char semaphore[32] = {};
    assert(semInit(semaphore, 0, 1u) == 0);
    assert(semTryWait(semaphore) == 0);
    *errnoAddress() = 0;
    assert(semTryWait(semaphore) < 0);
    assert(*errnoAddress() == 11 /* EAGAIN */);
    assert(semPost(semaphore) == 0);
    assert(semWait(semaphore) == 0);
    assert(semDestroy(semaphore) == 0);

    alignas(8) unsigned char signalSet[128] = {};
    assert(sigEmpty(signalSet) == 0);
    assert(signalSet[0] == 0 && signalSet[127] == 0);
    assert(sigAdd(signalSet, 9) == 0);
    assert((signalSet[(9 - 1) / 8] & (1u << ((9 - 1) % 8))) != 0);
    *errnoAddress() = 0;
    assert(sendSignal(1, 9) < 0);
    assert(*errnoAddress() == 38 /* ENOSYS */);

    // The directory stream returns entries repacked into the Linux dirent layout.
    // The earlier file checks removed their root, so a fresh one is registered.
    char directoryRootTemplate[] = "/tmp/mosaic-bionic-posix-XXXXXX";
    char* directoryRoot = mkdtemp(directoryRootTemplate);
    assert(directoryRoot != nullptr);
    configureAndroidBionicFileSandbox("/data/data/mosaic.contract", directoryRoot);
    const std::string relativeDirectory = ".";
    void* directory = openDirectory(relativeDirectory.c_str());
    assert(directory != nullptr);
    bool sawEntry = false;
    for (int attempt = 0; attempt < 32; ++attempt) {
        auto* entry = static_cast<unsigned char*>(readDirectory(static_cast<void*>(directory)));
        if (entry == nullptr) break;
        const char* name = reinterpret_cast<const char*>(entry + 19);
        if (name[0] != '\0') sawEntry = true;
    }
    assert(sawEntry);
    assert(closeDirectory(directory) == 0);

    assert(makeDirectoryAt(-100, "contract-dir", 0700) == 0);
    assert(renamePathAt(-100, "contract-dir", -100, "contract-dir2") == 0);
    assert(rmdir((std::string(directoryRoot) + "/contract-dir2").c_str()) == 0);
    assert(rmdir(directoryRoot) == 0);
    assert(isWideAlphaLocale(nullptr, 'A') != 0);
    assert(isWideAlphaLocale(nullptr, '5') == 0);
    char transformed[8] = {};
    assert(narrowTransform(nullptr, transformed, "abc", sizeof(transformed)) == 3);
    assert(std::strcmp(transformed, "abc") == 0);
    assert(userIdValue() > 0);
    return 0;
}
