#include <mosaic/dbt/TranslationEngine.h>

namespace mosaic::dbt {

core::Status TranslationEngine::translateBlock(uint64_t guestPC, TranslatedBlock& out) {
    out = TranslatedBlock{guestPC, 0};
    return core::Status::error(core::StatusCode::Unsupported,
                               "x86_64 translation backend not implemented yet");
}

}  // namespace mosaic::dbt
