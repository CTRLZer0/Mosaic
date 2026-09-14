/*
 * Mosaic — canonical Objective-C ABI catalog codec.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::objc {

struct ObjCABIMethodRecord {
    std::string className;
    std::string selector;
    std::string encoding;
    bool classMethod = false;
};

struct ObjCABICatalogParseOptions {
    bool allowLegacyHeaderless = false;
};
class ObjCABICatalogCodec final {
  public:
    static core::Status parse(std::string_view text, std::vector<ObjCABIMethodRecord>& out,
                              ObjCABICatalogParseOptions options = {});

    static core::Status serialize(std::span<const ObjCABIMethodRecord> records, std::string& out);
};

} // namespace mosaic::objc
