/*
 * Mosaic — Android SurfaceView runtime-session contract test.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: executes a launcher Activity whose DEX bytecode creates a SurfaceView,
 *         obtains SurfaceHolder/Surface, installs it as content and posts pixels
 *         through the resulting AndroidNativeWindow into Mosaic SurfaceSlot.
 */
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <unistd.h>
#include <zlib.h>

#include <mosaic/android/AndroidRuntimeSession.h>
#include <mosaic/core/SurfaceSlot.h>

#include "TestSupport.h"

namespace {

void append16(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back(static_cast<uint8_t>(value));
    out.push_back(static_cast<uint8_t>(value >> 8u));
}

void append32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value));
    out.push_back(static_cast<uint8_t>(value >> 8u));
    out.push_back(static_cast<uint8_t>(value >> 16u));
    out.push_back(static_cast<uint8_t>(value >> 24u));
}

void write16(std::vector<uint8_t>& bytes, size_t offset, uint16_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8u);
}

void write32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8u);
    bytes[offset + 2] = static_cast<uint8_t>(value >> 16u);
    bytes[offset + 3] = static_cast<uint8_t>(value >> 24u);
}

void appendUleb128(std::vector<uint8_t>& bytes, uint32_t value) {
    do {
        uint8_t byte = static_cast<uint8_t>(value & 0x7fu);
        value >>= 7u;
        if (value != 0) byte |= 0x80u;
        bytes.push_back(byte);
    } while (value != 0);
}

uint32_t appendDexString(std::vector<uint8_t>& bytes, std::string_view value) {
    const uint32_t offset = static_cast<uint32_t>(bytes.size());
    appendUleb128(bytes, static_cast<uint32_t>(value.size()));
    bytes.insert(bytes.end(), value.begin(), value.end());
    bytes.push_back(0);
    return offset;
}

void align4(std::vector<uint8_t>& bytes) {
    while ((bytes.size() & 3u) != 0) bytes.push_back(0);
}

uint32_t adler(std::span<const uint8_t> bytes) {
    uLong value = adler32(0L, Z_NULL, 0);
    size_t offset = 0;
    while (offset < bytes.size()) {
        const size_t count = std::min<size_t>(bytes.size() - offset,
                                              std::numeric_limits<uInt>::max());
        value = adler32(value,
                        reinterpret_cast<const Bytef*>(bytes.data() + offset),
                        static_cast<uInt>(count));
        offset += count;
    }
    return static_cast<uint32_t>(value);
}

uint32_t crc(const std::vector<uint8_t>& data) {
    uLong value = crc32(0L, Z_NULL, 0);
    size_t offset = 0;
    while (offset < data.size()) {
        const size_t count = std::min<size_t>(data.size() - offset,
                                              std::numeric_limits<uInt>::max());
        value = crc32(value,
                      reinterpret_cast<const Bytef*>(data.data() + offset),
                      static_cast<uInt>(count));
        offset += count;
    }
    return static_cast<uint32_t>(value);
}

std::vector<uint8_t> makeSurfaceViewDex() {
    constexpr uint32_t stringIdsOffset = 0x70;
    constexpr uint32_t typeIdsOffset = 0xb0;
    constexpr uint32_t protoIdsOffset = 0xd4;
    constexpr uint32_t methodIdsOffset = 0x11c;
    constexpr uint32_t classDefsOffset = 0x154;
    constexpr uint32_t dataOffset = 0x174;
    constexpr uint32_t constructorCodeOffset = 0x2e0;
    constexpr uint32_t codeOffset = 0x300;
    constexpr uint32_t finalSize = 0x340;

    const std::vector<std::string> strings = {
        "Lcom/example/MainActivity;",   // 0
        "Landroid/app/Activity;",       // 1
        "onCreate",                     // 2
        "V",                            // 3
        "Landroid/os/Bundle;",          // 4
        "VL",                           // 5
        "Landroid/content/Context;",    // 6
        "Landroid/view/SurfaceView;",   // 7
        "<init>",                       // 8
        "Landroid/view/SurfaceHolder;", // 9
        "getHolder",                    // 10
        "Landroid/view/Surface;",       // 11
        "getSurface",                   // 12
        "Landroid/view/View;",          // 13
        "setContentView",               // 14
        "L",                            // 15
    };

    std::vector<uint8_t> bytes(dataOffset, 0);
    bytes[0] = 'd'; bytes[1] = 'e'; bytes[2] = 'x'; bytes[3] = '\n';
    bytes[4] = '0'; bytes[5] = '3'; bytes[6] = '9'; bytes[7] = 0;
    write32(bytes, 36, 0x70);
    write32(bytes, 40, 0x12345678u);
    write32(bytes, 56, static_cast<uint32_t>(strings.size()));
    write32(bytes, 60, stringIdsOffset);
    write32(bytes, 64, 9); write32(bytes, 68, typeIdsOffset);
    write32(bytes, 72, 6); write32(bytes, 76, protoIdsOffset);
    write32(bytes, 80, 0); write32(bytes, 84, 0);
    write32(bytes, 88, 7); write32(bytes, 92, methodIdsOffset);
    write32(bytes, 96, 1); write32(bytes, 100, classDefsOffset);

    for (size_t index = 0; index < strings.size(); ++index) {
        const uint32_t offset = appendDexString(bytes, strings[index]);
        write32(bytes, stringIdsOffset + index * 4u, offset);
    }

    align4(bytes);
    const uint32_t bundleParams = static_cast<uint32_t>(bytes.size());
    bytes.resize(bytes.size() + 8, 0);
    write32(bytes, bundleParams, 1); write16(bytes, bundleParams + 4, 3);
    const uint32_t contextParams = static_cast<uint32_t>(bytes.size());
    bytes.resize(bytes.size() + 8, 0);
    write32(bytes, contextParams, 1); write16(bytes, contextParams + 4, 4);
    const uint32_t viewParams = static_cast<uint32_t>(bytes.size());
    bytes.resize(bytes.size() + 8, 0);
    write32(bytes, viewParams, 1); write16(bytes, viewParams + 4, 8);

    const uint32_t classDataOffset = static_cast<uint32_t>(bytes.size());
    appendUleb128(bytes, 0);
    appendUleb128(bytes, 0);
    appendUleb128(bytes, 1);
    appendUleb128(bytes, 1);
    appendUleb128(bytes, 6);  // method_id[6] MainActivity.<init>
    appendUleb128(bytes, 0x10001u);  // public | constructor
    appendUleb128(bytes, constructorCodeOffset);
    appendUleb128(bytes, 1);  // method_id[1] MainActivity.onCreate
    appendUleb128(bytes, 1);  // public
    appendUleb128(bytes, codeOffset);

    require(bytes.size() < constructorCodeOffset,
            "SurfaceView DEX metadata fits before constructor code_item");
    bytes.resize(finalSize, 0);

    const uint32_t typeStringIndexes[] = {0, 1, 3, 4, 6, 7, 9, 11, 13};
    for (size_t index = 0; index < 9; ++index) {
        write32(bytes, typeIdsOffset + index * 4u, typeStringIndexes[index]);
    }

    // (Bundle)V
    write32(bytes, protoIdsOffset + 0, 5);
    write32(bytes, protoIdsOffset + 4, 2);
    write32(bytes, protoIdsOffset + 8, bundleParams);
    // (Context)V
    write32(bytes, protoIdsOffset + 12, 5);
    write32(bytes, protoIdsOffset + 16, 2);
    write32(bytes, protoIdsOffset + 20, contextParams);
    // ()SurfaceHolder
    write32(bytes, protoIdsOffset + 24, 15);
    write32(bytes, protoIdsOffset + 28, 6);
    write32(bytes, protoIdsOffset + 32, 0);
    // ()Surface
    write32(bytes, protoIdsOffset + 36, 15);
    write32(bytes, protoIdsOffset + 40, 7);
    write32(bytes, protoIdsOffset + 44, 0);
    // (View)V
    write32(bytes, protoIdsOffset + 48, 5);
    write32(bytes, protoIdsOffset + 52, 2);
    write32(bytes, protoIdsOffset + 56, viewParams);
    // ()V
    write32(bytes, protoIdsOffset + 60, 3);
    write32(bytes, protoIdsOffset + 64, 2);
    write32(bytes, protoIdsOffset + 68, 0);

    // Activity.onCreate(Bundle)V
    write16(bytes, methodIdsOffset + 0, 1); write16(bytes, methodIdsOffset + 2, 0);
    write32(bytes, methodIdsOffset + 4, 2);
    // MainActivity.onCreate(Bundle)V
    write16(bytes, methodIdsOffset + 8, 0); write16(bytes, methodIdsOffset + 10, 0);
    write32(bytes, methodIdsOffset + 12, 2);
    // SurfaceView.<init>(Context)V
    write16(bytes, methodIdsOffset + 16, 5); write16(bytes, methodIdsOffset + 18, 1);
    write32(bytes, methodIdsOffset + 20, 8);
    // SurfaceView.getHolder()SurfaceHolder
    write16(bytes, methodIdsOffset + 24, 5); write16(bytes, methodIdsOffset + 26, 2);
    write32(bytes, methodIdsOffset + 28, 10);
    // SurfaceHolder.getSurface()Surface
    write16(bytes, methodIdsOffset + 32, 6); write16(bytes, methodIdsOffset + 34, 3);
    write32(bytes, methodIdsOffset + 36, 12);
    // Activity.setContentView(View)V
    write16(bytes, methodIdsOffset + 40, 1); write16(bytes, methodIdsOffset + 42, 4);
    write32(bytes, methodIdsOffset + 44, 14);
    // MainActivity.<init>()V
    write16(bytes, methodIdsOffset + 48, 0); write16(bytes, methodIdsOffset + 50, 5);
    write32(bytes, methodIdsOffset + 52, 8);

    write32(bytes, classDefsOffset + 0, 0);
    write32(bytes, classDefsOffset + 4, 1);
    write32(bytes, classDefsOffset + 8, 1);
    write32(bytes, classDefsOffset + 12, 0);
    write32(bytes, classDefsOffset + 16, 0xffffffffu);
    write32(bytes, classDefsOffset + 20, 0);
    write32(bytes, classDefsOffset + 24, classDataOffset);
    write32(bytes, classDefsOffset + 28, 0);

    // MainActivity.<init>()V: constructor existence is part of the runtime contract.
    write16(bytes, constructorCodeOffset + 0, 1);
    write16(bytes, constructorCodeOffset + 2, 1);
    write16(bytes, constructorCodeOffset + 4, 0);
    write16(bytes, constructorCodeOffset + 6, 0);
    write32(bytes, constructorCodeOffset + 8, 0);
    write32(bytes, constructorCodeOffset + 12, 1);
    write16(bytes, constructorCodeOffset + 16, 0x000e);  // return-void

    // v0 SurfaceView, v1 SurfaceHolder, v2 Surface, p0=v3 Activity, p1=v4 Bundle.
    write16(bytes, codeOffset + 0, 5);
    write16(bytes, codeOffset + 2, 2);
    write16(bytes, codeOffset + 4, 2);
    write16(bytes, codeOffset + 6, 0);
    write32(bytes, codeOffset + 8, 0);
    write32(bytes, codeOffset + 12, 20);

    size_t cursor = codeOffset + 16;
    auto emit = [&](uint16_t word) { write16(bytes, cursor, word); cursor += 2; };
    emit(0x206f); emit(0); emit(0x0043); // invoke-super {v3,v4}, Activity.onCreate
    emit(0x0022); emit(5);              // new-instance v0, SurfaceView
    emit(0x2070); emit(2); emit(0x0030); // invoke-direct {v0,v3}, SurfaceView.<init>
    emit(0x106e); emit(3); emit(0x0000); // invoke-virtual {v0}, getHolder
    emit(0x010c);                       // move-result-object v1
    emit(0x1072); emit(4); emit(0x0001); // invoke-interface {v1}, getSurface
    emit(0x020c);                       // move-result-object v2
    emit(0x206e); emit(5); emit(0x0003); // invoke-virtual {v3,v0}, setContentView
    emit(0x000e);                       // return-void
    require(cursor == codeOffset + 16 + 40,
            "SurfaceView DEX instruction stream matches code_item size");

    write32(bytes, 32, static_cast<uint32_t>(bytes.size()));
    write32(bytes, 104, finalSize - dataOffset);
    write32(bytes, 108, dataOffset);
    write32(bytes, 8, adler(std::span<const uint8_t>(bytes).subspan(12)));
    return bytes;
}

std::vector<uint8_t> makeStoredApk(std::string_view name, const std::vector<uint8_t>& data) {
    std::vector<uint8_t> bytes;
    const uint32_t checksum = crc(data);
    append32(bytes, 0x04034b50u);
    append16(bytes, 20); append16(bytes, 0); append16(bytes, 0);
    append16(bytes, 0); append16(bytes, 0);
    append32(bytes, checksum);
    append32(bytes, static_cast<uint32_t>(data.size()));
    append32(bytes, static_cast<uint32_t>(data.size()));
    append16(bytes, static_cast<uint16_t>(name.size())); append16(bytes, 0);
    bytes.insert(bytes.end(), name.begin(), name.end());
    bytes.insert(bytes.end(), data.begin(), data.end());

    const uint32_t centralOffset = static_cast<uint32_t>(bytes.size());
    append32(bytes, 0x02014b50u);
    append16(bytes, 20); append16(bytes, 20); append16(bytes, 0); append16(bytes, 0);
    append16(bytes, 0); append16(bytes, 0);
    append32(bytes, checksum);
    append32(bytes, static_cast<uint32_t>(data.size()));
    append32(bytes, static_cast<uint32_t>(data.size()));
    append16(bytes, static_cast<uint16_t>(name.size()));
    append16(bytes, 0); append16(bytes, 0); append16(bytes, 0); append16(bytes, 0);
    append32(bytes, 0); append32(bytes, 0);
    bytes.insert(bytes.end(), name.begin(), name.end());
    const uint32_t centralSize = static_cast<uint32_t>(bytes.size()) - centralOffset;

    append32(bytes, 0x06054b50u);
    append16(bytes, 0); append16(bytes, 0); append16(bytes, 1); append16(bytes, 1);
    append32(bytes, centralSize); append32(bytes, centralOffset); append16(bytes, 0);
    return bytes;
}

std::filesystem::path writeApk(const std::filesystem::path& root,
                               const std::vector<uint8_t>& bytes) {
    const auto path = root / "surfaceview.apk";
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    return path;
}

mosaic::android::AndroidPreparedPackage makePreparedPackage(
    const std::filesystem::path& apkPath,
    const std::vector<uint8_t>& dex) {
    using namespace mosaic::android;

    AndroidPreparedPackage package;
    package.launch.apkPath = apkPath;
    package.launch.packageName = "com.example.surfaceview";
    package.launch.componentName = "com.example.surfaceview/.MainActivity";
    package.launch.targetActivity = "com.example.MainActivity";
    package.launch.minSdk = 26;
    package.launch.targetSdk = 35;
    package.launch.dexEntries = {"classes.dex"};

    AndroidPreparedDex preparedDex;
    preparedDex.entryName = "classes.dex";
    require(static_cast<bool>(inspectDex(dex, preparedDex.info)),
            "SurfaceView fixture is a structurally valid DEX");
    package.dexFiles.push_back(std::move(preparedDex));

    package.launcherClassDescriptor = "Lcom/example/MainActivity;";
    package.launcherClass.dexEntryName = "classes.dex";
    require(static_cast<bool>(findDexClassDefinition(
                dex, package.launcherClassDescriptor, package.launcherClass.definition)),
            "SurfaceView launcher class resolves from DEX");

    DexApkMethodDefinition onCreate;
    onCreate.dexEntryName = "classes.dex";
    require(static_cast<bool>(findDexDefinedMethod(
                dex, package.launcherClassDescriptor, "onCreate",
                "(Landroid/os/Bundle;)V", onCreate.method)),
            "SurfaceView launcher onCreate resolves from DEX");
    package.launcherOnCreate = std::move(onCreate);
    return package;
}

}  // namespace

int main() {
    using namespace mosaic;
    using namespace mosaic::android;

    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-android-surfaceview-session-" + std::to_string(getpid()));
    const auto packageRoot = root / "package";
    const auto surfaceRoot = root / "surfaces";
    std::filesystem::create_directories(packageRoot);

    const auto dex = makeSurfaceViewDex();
    const auto apkPath = writeApk(root, makeStoredApk("classes.dex", dex));

    auto transport = std::make_shared<process::ProcessTransport>();
    windowserver::WindowServer windowServer;
    AndroidRuntimeSessionConfig config;
    config.backend.storageRoot = (root / "containers").string();
    config.backend.packageRoot = packageRoot.string();
    config.backend.transport = transport;
    config.backend.surfaceSlotRoot = surfaceRoot.string();
    config.backend.windowServer = &windowServer;
    config.inputKey = "surfaceview-session";
    config.screenWidth = 320;
    config.screenHeight = 240;

    AndroidRuntimeSession session;
    auto status = AndroidRuntimeSession::create(makePreparedPackage(apkPath, dex),
                                                std::move(config), session);
    require(static_cast<bool>(status), "SurfaceView package composes runtime session");
    status = session.launch();
    require(static_cast<bool>(status),
            "SurfaceView launcher bytecode executes through runtime session");
    require(session.launcherWindow() != nullptr && session.execution() != nullptr,
            "SurfaceView session retains launcher and execution context");

    const AndroidWindowID windowID = session.launcherWindow()->windowID();
    require(windowID != 0 && windowServer.window(windowID).has_value(),
            "SurfaceView uses the launcher's authoritative WindowServer identity");

    AndroidExecutionContext* execution = session.execution();
    const AndroidObjectHandle surfaceViewHandle = execution->contentViewHandle();
    const AndroidObjectInfo* surfaceView = execution->object(surfaceViewHandle);
    require(surfaceView != nullptr && surfaceView->kind == AndroidObjectKind::SurfaceView &&
                surfaceView->relatedHandle != 0,
            "DEX setContentView retains the SurfaceView and its SurfaceHolder");

    const AndroidObjectInfo* holder = execution->object(surfaceView->relatedHandle);
    require(holder != nullptr && holder->kind == AndroidObjectKind::SurfaceHolder &&
                holder->relatedHandle != 0,
            "SurfaceView.getHolder returns the framework SurfaceHolder object");

    const AndroidObjectHandle surfaceHandle = holder->relatedHandle;
    const AndroidObjectInfo* surface = execution->object(surfaceHandle);
    AndroidNativeWindow* nativeWindow = execution->nativeWindowForSurface(surfaceHandle);
    require(surface != nullptr && surface->kind == AndroidObjectKind::Surface &&
                nativeWindow != nullptr && nativeWindow->windowID() == windowID,
            "SurfaceHolder.getSurface materializes one native window on the same WindowID");

    // Lifecycle metadata precedes frame data; clear it so the SurfaceSlot write
    // assertion measures only the native-window post path.
    (void)transport->takeOutput(1024 * 1024);

    AndroidNativeWindowBuffer buffer;
    status = nativeWindow->lock(buffer);
    require(static_cast<bool>(status) && buffer.bits != nullptr &&
                buffer.width == 320 && buffer.height == 240,
            "ANativeWindow lock exposes the Activity-sized producer buffer");

    auto* rgba = static_cast<uint8_t*>(buffer.bits);
    const size_t pixelBytes = static_cast<size_t>(buffer.stride) * buffer.height * 4u;
    std::fill(rgba, rgba + pixelBytes, 0);
    rgba[0] = 240; rgba[1] = 80; rgba[2] = 40; rgba[3] = 255;
    status = nativeWindow->unlockAndPost();
    require(static_cast<bool>(status),
            "ANativeWindow unlock/post publishes into Mosaic SurfaceSlot");

    std::vector<std::filesystem::path> slotFiles;
    if (std::filesystem::exists(surfaceRoot)) {
        for (const auto& entry : std::filesystem::directory_iterator(surfaceRoot)) {
            if (entry.is_regular_file()) slotFiles.push_back(entry.path());
        }
    }
    require(slotFiles.size() == 1,
            "SurfaceView path creates one shared SurfaceSlot backing file");

    std::ifstream input(slotFiles.front(), std::ios::binary);
    MosaicSurfaceSlotHeader header{};
    input.read(reinterpret_cast<char*>(&header), sizeof(header));
    require(input.good() && header.window_key == windowID &&
                header.width == 320 && header.height == 240 && header.generation == 1,
            "SurfaceSlot header preserves WindowServer identity and first frame generation");

    status = session.terminate();
    require(static_cast<bool>(status) && windowServer.snapshot().windows.empty(),
            "terminating SurfaceView session retires the shared WindowServer window");
    require(!std::filesystem::exists(slotFiles.front()),
            "terminating SurfaceView session removes its transient SurfaceSlot");

    std::error_code error;
    std::filesystem::remove_all(root, error);
    return 0;
}
