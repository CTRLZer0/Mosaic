#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

struct CodeDirectoryInfo {
    std::string identifier;
    std::string teamIdentifier;
    std::string cdHash;
    uint32_t version = 0;
    uint32_t flags = 0;
    uint64_t codeLimit = 0;
    uint32_t codeSlotCount = 0;
    uint32_t specialSlotCount = 0;
    uint32_t pageSize = 0;
    uint8_t hashType = 0;
    uint8_t hashSize = 0;
    bool adHoc = false;
    bool codeSlotsValid = false;
};

struct CodeSignatureInfo {
    bool present = false;
    bool codeSlotsValid = false;
    std::string entitlementsXml;
    std::vector<CodeDirectoryInfo> codeDirectories;
    std::optional<ImageDigest> sourceDigest;
};

class CodeSignatureVerifier {
public:
    core::Status verify(const std::string& path, const ImageInfo& image,
                        CodeSignatureInfo& out) const;
};

}  // namespace mosaic::loader
