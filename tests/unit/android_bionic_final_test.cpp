/*
 * Mosaic — Android bionic final tier contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Verifies non-local jumps, the quad precision conversion against the
 *         IEEE 754 binary128 encoding, message based sockets, the timestamp update
 *         and the JNI-shaped bridge.
 * Changelog:
 * - 2026-09-18: initial final tier contract.
 */
#include <mosaic/android/AndroidBionicABI.h>
#include <mosaic/android/AndroidBionicJniABI.h>

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <thread>
#include <cwchar>
#include <string>

#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

void* symbol(const char* name) {
    return mosaic::android::resolveAndroidBionicSymbol("libc.so", name);
}

void* androidSymbol(const char* name) {
    return mosaic::android::resolveAndroidBionicSymbol("libandroid.so", name);
}

/// The Android long double is IEEE 754 binary128, returned in the floating point
/// register pair v0/v1, so the reader must use a floating point aggregate to reach
/// the same registers.
struct Quad {
    double low;
    double high;
};

uint64_t quadBits(const Quad& value, bool upper) {
    uint64_t bits = 0;
    std::memcpy(&bits, upper ? reinterpret_cast<const void*>(&value.high)
                             : reinterpret_cast<const void*>(&value.low),
                sizeof(bits));
    return bits;
}

/// The Android msghdr the guest builds.
struct GuestMessage {
    void* name;
    uint32_t nameLength;
    uint32_t padding;
    void* iov;
    uint64_t iovLength;
    void* control;
    uint64_t controlLength;
    int32_t flags;
    int32_t padding2;
};
static_assert(sizeof(GuestMessage) == 56, "the Android msghdr is 56 bytes");

struct GuestControl {
    uint64_t length;
    int32_t level;
    int32_t type;
};
static_assert(sizeof(GuestControl) == 16, "the Android cmsghdr is 16 bytes");

struct FakeJni {
    int assetCalls = 0;
    int windowCalls = 0;
    int describeCalls = 0;
    int lockCalls = 0;
    int unlockCalls = 0;
    int lockResult = 0;
};

void* fakeAssetManager(void* context, void*, void*) noexcept {
    static_cast<FakeJni*>(context)->assetCalls += 1;
    return reinterpret_cast<void*>(0xa55e7);
}

void* fakeNativeWindow(void* context, void*, void*) noexcept {
    static_cast<FakeJni*>(context)->windowCalls += 1;
    return reinterpret_cast<void*>(0x1d0);
}

int fakeDescribeBitmap(void* context, void*, void*, int32_t* width, int32_t* height,
                       int32_t* stride, int32_t* format) noexcept {
    static_cast<FakeJni*>(context)->describeCalls += 1;
    *width = 64;
    *height = 32;
    *stride = 256;
    *format = 1;
    return 1;
}

int fakeLockBitmap(void* context, void*, void*, void** pixels) noexcept {
    auto* state = static_cast<FakeJni*>(context);
    state->lockCalls += 1;
    *pixels = reinterpret_cast<void*>(0xb17);
    return state->lockResult;
}

int fakeUnlockBitmap(void* context, void*, void*) noexcept {
    static_cast<FakeJni*>(context)->unlockCalls += 1;
    return 0;
}

}  // namespace

int main() {
    using namespace mosaic::android;

    // --- non-local jumps ---------------------------------------------------
    const auto setJump = reinterpret_cast<int (*)(void*)>(symbol("setjmp"));
    const auto longJump = reinterpret_cast<void (*)(void*, int)>(symbol("longjmp"));
    assert(setJump != nullptr && longJump != nullptr);
    alignas(16) unsigned char jumpBuffer[256] = {};
    static volatile int jumpStage = 0;
    const int first = setJump(jumpBuffer);
    if (first == 0) {
        jumpStage = 1;
        longJump(jumpBuffer, 7);
        assert(false);  // longjmp must not return
    }
    assert(first == 7);
    assert(jumpStage == 1);

    // --- quad precision ----------------------------------------------------
    const auto parseLongDouble =
        reinterpret_cast<Quad (*)(const char*, char**)>(symbol("strtold"));
    const auto parseWideLongDouble =
        reinterpret_cast<Quad (*)(const wchar_t*, wchar_t**)>(symbol("wcstold"));
    const auto parseLongDoubleLocale =
        reinterpret_cast<Quad (*)(const char*, char**, void*)>(symbol("strtold_l"));
    assert(parseLongDouble && parseWideLongDouble && parseLongDoubleLocale);

    char* end = nullptr;
    // 1.0, 1.5, 2.0 and -0.5 have known IEEE 754 binary128 encodings.
    Quad value = parseLongDouble("1.0", &end);
    assert(quadBits(value, false) == 0 && quadBits(value, true) == 0x3FFF000000000000ull);
    value = parseLongDouble("1.5", &end);
    assert(quadBits(value, false) == 0 && quadBits(value, true) == 0x3FFF800000000000ull);
    value = parseLongDouble("2.0", &end);
    assert(quadBits(value, false) == 0 && quadBits(value, true) == 0x4000000000000000ull);
    value = parseLongDouble("-0.5", &end);
    assert(quadBits(value, false) == 0 && quadBits(value, true) == 0xBFFE000000000000ull);
    value = parseLongDouble("0", &end);
    assert(quadBits(value, false) == 0 && quadBits(value, true) == 0);
    value = parseLongDouble("0.1", &end);
    // 0.1 is not exactly representable: the mantissa must be the double's, shifted.
    assert(quadBits(value, true) != 0 &&
           (quadBits(value, true) & 0xFFFF000000000000ull) == 0x3FFB000000000000ull);
    value = parseWideLongDouble(L"1.5", nullptr);
    assert(quadBits(value, true) == 0x3FFF800000000000ull);
    value = parseLongDoubleLocale("1.5", nullptr, nullptr);
    assert(quadBits(value, true) == 0x3FFF800000000000ull);

    const auto parseLongLong =
        reinterpret_cast<long long (*)(const char*, char**, int, void*)>(symbol("strtoll_l"));
    const auto parseUnsignedLongLong =
        reinterpret_cast<unsigned long long (*)(const char*, char**, int, void*)>(symbol("strtoull_l"));
    assert(parseLongLong && parseUnsignedLongLong);
    assert(parseLongLong("-42", nullptr, 10, nullptr) == -42);
    assert(parseUnsignedLongLong("18446744073709551615", nullptr, 10, nullptr) ==
           18446744073709551615ull);

    const auto formatTime = reinterpret_cast<unsigned long (*)(char*, unsigned long, const char*,
                                                               const void*, void*)>(
        symbol("strftime_l"));
    assert(formatTime != nullptr);
    struct tm broken{};
    broken.tm_year = 124;
    broken.tm_mon = 0;
    broken.tm_mday = 2;
    char formatted[64] = {};
    assert(formatTime(formatted, sizeof(formatted), "%Y-%m-%d", &broken, nullptr) > 0);
    assert(std::strcmp(formatted, "2024-01-02") == 0);

    const auto formatWide = reinterpret_cast<int (*)(wchar_t*, unsigned long, const wchar_t*, ...)>(
        symbol("swprintf"));
    assert(formatWide != nullptr);
    wchar_t wide[32] = {};
    assert(formatWide(wide, 32, L"%ls-%d", L"mosaic", 7) == 8);
    assert(std::wcscmp(wide, L"mosaic-7") == 0);

    // --- message based sockets ---------------------------------------------
    const auto sendMessage = reinterpret_cast<long (*)(int, const void*, int)>(symbol("sendmsg"));
    const auto receiveMessage = reinterpret_cast<long (*)(int, void*, int)>(symbol("recvmsg"));
    const auto nextControl = reinterpret_cast<void* (*)(void*, const void*)>(symbol("__cmsg_nxthdr"));
    assert(sendMessage && receiveMessage && nextControl);

    int pair[2] = {-1, -1};
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
    char payload[8] = "message";
    struct iovec iov {};
    iov.iov_base = payload;
    iov.iov_len = 7;
    GuestMessage message{};
    message.iov = &iov;
    message.iovLength = 1;
    assert(sendMessage(pair[0], &message, 0) == 7);

    char received[8] = {};
    struct iovec receivedIov {};
    receivedIov.iov_base = received;
    receivedIov.iov_len = sizeof(received);
    GuestMessage incoming{};
    incoming.iov = &receivedIov;
    incoming.iovLength = 1;
    assert(receiveMessage(pair[1], &incoming, 0) == 7);
    assert(std::strcmp(received, "message") == 0);
    assert(incoming.iovLength == 1);
    assert(incoming.controlLength == 0);
    assert(nextControl(nullptr, &incoming) == nullptr);

    // A control message list in the Android layout walks from one header to the next
    // and stops at the end of the buffer.
    unsigned char control[32] = {};
    auto* header = reinterpret_cast<GuestControl*>(control);
    header->length = 16;
    header->level = 1;
    header->type = 2;
    auto* second = reinterpret_cast<GuestControl*>(control + 16);
    second->length = 16;
    second->level = 1;
    second->type = 3;
    incoming.control = control;
    incoming.controlLength = sizeof(control);
    auto* next = static_cast<GuestControl*>(nextControl(header, &incoming));
    assert(next == second);
    assert(next->type == 3);
    assert(nextControl(next, &incoming) == nullptr);
    // A header whose length cannot hold a header itself ends the list.
    header->length = 4;
    assert(nextControl(header, &incoming) == nullptr);
    close(pair[0]);
    close(pair[1]);

    // --- timestamps --------------------------------------------------------
    char rootTemplate[] = "/tmp/mosaic-bionic-final-XXXXXX";
    char* root = mkdtemp(rootTemplate);
    assert(root != nullptr);
    configureAndroidBionicFileSandbox("/data/data/mosaic.contract", root);
    const std::string hostPath = std::string(root) + "/stamp.txt";
    FILE* file = std::fopen(hostPath.c_str(), "w");
    assert(file != nullptr);
    std::fclose(file);
    const auto updateTimes =
        reinterpret_cast<int (*)(int, const char*, const void*, int)>(symbol("utimensat"));
    assert(updateTimes != nullptr);
    struct timespec times[2] = {};
    times[0].tv_sec = 1700000000;
    times[1].tv_sec = 1700000000;
    // The guest passes the Android flag value for "do not follow symlinks".
    assert(updateTimes(-100, "/data/data/mosaic.contract/stamp.txt", times, 0x100) == 0);
    struct stat status {};
    assert(::stat(hostPath.c_str(), &status) == 0);
    assert(status.st_mtime == 1700000000);

    // --- JNI-shaped bridge -------------------------------------------------
    const auto assetFromJava = reinterpret_cast<void* (*)(void*, void*)>(
        androidSymbol("AAssetManager_fromJava"));
    const auto windowFromSurface = reinterpret_cast<void* (*)(void*, void*)>(
        androidSymbol("ANativeWindow_fromSurface"));
    const auto bitmapInfo = reinterpret_cast<int (*)(void*, void*, void*)>(
        androidSymbol("AndroidBitmap_getInfo"));
    const auto bitmapLock = reinterpret_cast<int (*)(void*, void*, void**)>(
        androidSymbol("AndroidBitmap_lockPixels"));
    const auto bitmapUnlock = reinterpret_cast<int (*)(void*, void*)>(
        androidSymbol("AndroidBitmap_unlockPixels"));
    assert(assetFromJava && windowFromSurface && bitmapInfo && bitmapLock && bitmapUnlock);

    // Without a bridge the objects are unknown rather than invented.
    registerAndroidBionicJniBridge(nullptr);
    assert(assetFromJava(nullptr, nullptr) == nullptr);
    assert(windowFromSurface(nullptr, nullptr) == nullptr);
    struct { uint32_t width, height, stride; int32_t format; uint32_t flags; } info{};
    assert(bitmapInfo(nullptr, nullptr, &info) == -3);

    FakeJni jni{};
    AndroidBionicJniBridge bridge{};
    bridge.context = &jni;
    bridge.resolveAssetManager = &fakeAssetManager;
    bridge.resolveNativeWindow = &fakeNativeWindow;
    bridge.describeBitmap = &fakeDescribeBitmap;
    bridge.lockBitmap = &fakeLockBitmap;
    bridge.unlockBitmap = &fakeUnlockBitmap;
    registerAndroidBionicJniBridge(&bridge);

    assert(assetFromJava(reinterpret_cast<void*>(0x1), reinterpret_cast<void*>(0x2)) ==
           reinterpret_cast<void*>(0xa55e7));
    assert(windowFromSurface(nullptr, nullptr) != nullptr);
    assert(bitmapInfo(nullptr, nullptr, &info) == 0);
    assert(info.width == 64 && info.height == 32 && info.stride == 256 && info.format == 1);
    void* pixels = nullptr;
    assert(bitmapLock(nullptr, nullptr, &pixels) == 0);
    assert(pixels == reinterpret_cast<void*>(0xb17));
    assert(bitmapUnlock(nullptr, nullptr) == 0);
    assert(jni.assetCalls == 1 && jni.windowCalls == 1 && jni.describeCalls == 1);
    assert(jni.lockCalls == 1 && jni.unlockCalls == 1);
    registerAndroidBionicJniBridge(nullptr);

    // --- raw syscalls ------------------------------------------------------
    const auto rawSyscall = reinterpret_cast<long (*)(long, ...)>(symbol("syscall"));
    assert(rawSyscall != nullptr);
    // getrandom is 278: it fills the buffer from the host entropy source.
    unsigned char randomness[16] = {};
    assert(rawSyscall(278, randomness, static_cast<unsigned long>(sizeof(randomness)), 0u) ==
           static_cast<long>(sizeof(randomness)));
    // getpid is 172 and gettid is 178.
    assert(rawSyscall(172) > 0);
    assert(rawSyscall(178) > 0);
    // clock_gettime is 113; identifier 1 is CLOCK_MONOTONIC on Android.
    struct timespec monotonic {};
    assert(rawSyscall(113, 1, &monotonic) == 0);
    assert(monotonic.tv_sec > 0);
    // An anonymous mapping through the raw entry point is writable.
    void* mapped = reinterpret_cast<void*>(rawSyscall(222, nullptr, 65536ul, 3, 0x22, -1, 0));
    assert(mapped != nullptr && mapped != reinterpret_cast<void*>(-1));
    std::memset(mapped, 0x33, 65536);
    assert(rawSyscall(215, mapped, 65536ul) == 0);
    // A futex round trip: the waiter blocks until the waker signals it. The waker
    // repeats until the waiter observes the wake, so the outcome does not depend on
    // which thread reaches the queue first.
    static std::atomic<int> futexWord{0};
    static std::atomic<int> waiterReady{0};
    static std::atomic<int> waiterDone{0};
    const auto errnoPointerLocal = reinterpret_cast<int* (*)()>(symbol("__errno"));
    std::thread waiter([&]() {
        waiterReady.store(1);
        long status = -1;
        for (int attempt = 0; attempt < 1000; ++attempt) {
            if (__atomic_load_n(reinterpret_cast<uint32_t*>(&futexWord), __ATOMIC_SEQ_CST) != 0) {
                status = 0;  // the wake raced ahead of the wait, which is a success here
                break;
            }
            status = rawSyscall(98, &futexWord, 0 /* FUTEX_WAIT */, 0u,
                                static_cast<struct timespec*>(nullptr), 0, 0);
            if (status == 0) break;
            // EAGAIN means the word changed before the wait started.
            if (*errnoPointerLocal() == 11) {
                status = 0;
                break;
            }
            std::this_thread::yield();
        }
        assert(status == 0);
        waiterDone.store(1);
    });
    while (waiterReady.load() == 0) std::this_thread::yield();
    for (int attempt = 0; attempt < 200 && waiterDone.load() == 0; ++attempt) {
        __atomic_store_n(reinterpret_cast<uint32_t*>(&futexWord), 1, __ATOMIC_SEQ_CST);
        rawSyscall(98, &futexWord, 1 /* FUTEX_WAKE */, 1, 0, 0, 0);
        std::this_thread::yield();
    }
    waiter.join();
    assert(waiterDone.load() == 1);

    // A request with no guest meaning reports its number and fails with ENOSYS.
    const auto errnoValue = reinterpret_cast<int* (*)()>(symbol("__errno"));
    int* guestError = errnoValue();
    *guestError = 0;
    assert(rawSyscall(293 /* rseq */, nullptr) < 0);
    assert(*guestError == 38);

    std::remove(hostPath.c_str());
    rmdir(root);
    return 0;
}
