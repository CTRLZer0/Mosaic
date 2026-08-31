/*
 * Mosaic — DEX class/method metadata resolver.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounds-checked lookup of standard DEX class_defs, method_ids,
 *         prototypes and encoded class_data methods. This is the metadata
 *         bridge between APK launch descriptors and the bytecode interpreter.
 * Changelog:
 * - 2026-08-31: expose arbitrary method_idx resolution for invoke dispatch.
 * - 2026-08-31: expose multidex class ownership lookup for launcher preflight.
 * - 2026-08-31: initial class hierarchy and defined-method lookup contract.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::android {

struct DexClassDefinition {
    uint32_t classIndex = 0;
    uint32_t accessFlags = 0;
    uint32_t classDataOffset = 0;
    std::string descriptor;
    std::string superclassDescriptor;
};

struct DexMethodReference {
    uint32_t methodIndex = 0;
    std::string classDescriptor;
    std::string name;
    std::string prototypeDescriptor;
};

struct DexMethodDefinition {
    uint32_t methodIndex = 0;
    uint32_t accessFlags = 0;
    uint32_t codeOffset = 0;
    bool direct = false;
    std::string classDescriptor;
    std::string name;
    std::string prototypeDescriptor;
};

struct DexApkClassDefinition {
    std::string dexEntryName;
    DexClassDefinition definition;
};

struct DexApkMethodDefinition {
    std::string dexEntryName;
    DexMethodDefinition method;
};

/// Converts a Java binary class name (`com.example.MainActivity`) into its DEX
/// type descriptor (`Lcom/example/MainActivity;`). Existing array/primitive or
/// `L...;` descriptors are preserved when already well formed.
core::Status makeDexTypeDescriptor(std::string_view javaName,
                                   std::string& out);

/// Resolves one method_id entry into the semantic identity needed by invoke
/// dispatch. The DEX image is structurally/checksum validated before lookup.
core::Status resolveDexMethodReference(std::span<const uint8_t> dex,
                                       uint32_t methodIndex,
                                       DexMethodReference& out);

/// Looks up one concrete class_def in a fully validated classic DEX image.
core::Status findDexClassDefinition(std::span<const uint8_t> dex,
                                    std::string_view classDescriptor,
                                    DexClassDefinition& out);

/// Searches a multidex APK for the class that owns `classDescriptor`.
core::Status findDexClassDefinitionFromApk(const std::filesystem::path& apkPath,
                                           const std::vector<std::string>& dexEntries,
                                           std::string_view classDescriptor,
                                           DexApkClassDefinition& out);

/// Resolves one method encoded in the class_data_item of `classDescriptor`.
/// `prototypeDescriptor` uses JVM/DEX notation, for example
/// `(Landroid/os/Bundle;)V`. Abstract/native methods may legitimately return a
/// zero codeOffset; callers decide whether such a method is executable locally.
core::Status findDexDefinedMethod(std::span<const uint8_t> dex,
                                  std::string_view classDescriptor,
                                  std::string_view methodName,
                                  std::string_view prototypeDescriptor,
                                  DexMethodDefinition& out);

/// Searches a multidex APK in launch order. Malformed DEX images fail closed;
/// a normal NotFound in one member advances to the next member.
core::Status findDexDefinedMethodFromApk(const std::filesystem::path& apkPath,
                                         const std::vector<std::string>& dexEntries,
                                         std::string_view classDescriptor,
                                         std::string_view methodName,
                                         std::string_view prototypeDescriptor,
                                         DexApkMethodDefinition& out);

}  // namespace mosaic::android
