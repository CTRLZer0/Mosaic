#pragma once

#include <cstdint>
#include <string>

#include <mosaic/core/Status.h>

namespace mosaic::dbt {

struct TranslatedBlock {
    uint64_t guestPC = 0;
    uint32_t hostCodeSize = 0;
};

class TranslationEngine {
public:
    core::Status translateBlock(uint64_t guestPC, TranslatedBlock& out);
};

}  // namespace mosaic::dbt
