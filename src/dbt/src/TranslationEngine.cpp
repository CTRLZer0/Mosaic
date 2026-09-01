/*
 * Mosaic — dynamic binary translation frontend
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslationEngine.h>

#include <exception>
#include <string>
#include <vector>

#include <mosaic/exec/XIRAnalysis.h>

namespace mosaic::dbt {
namespace {

[[nodiscard]] const char* validationName(exec::XIRValidationError error) noexcept {
    switch (error) {
        case exec::XIRValidationError::None: return "none";
        case exec::XIRValidationError::EmptyProgram: return "empty program";
        case exec::XIRValidationError::InvalidOpcode: return "invalid opcode";
        case exec::XIRValidationError::InvalidRegister: return "invalid register";
        case exec::XIRValidationError::InvalidBranchTarget: return "invalid branch target";
    }
    return "unknown validation error";
}

}  // namespace

core::Status TranslationEngine::translateBlock(uint64_t guestPC, TranslatedBlock& out) {
    out = TranslatedBlock{guestPC, 0};
    return core::Status::error(core::StatusCode::Unsupported,
                               "x86_64 translation backend not implemented yet");
}

core::Status TranslationEngine::translateToXIR(
    const XIRTranslationRequest& request,
    GuestBlockDecoder& decoder,
    exec::XECTranslationCache& cache,
    XIRTranslatedBlock& out) {
    out = {};
    const exec::XECBlockKey key{
        .guestAddress = request.guestPC,
        .generation = request.generation,
    };

    if (auto cached = cache.find(key)) {
        out.key = key;
        out.translation = std::move(cached);
        return core::Status::ok();
    }

    if (request.guestCode.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "DBT request has no guest machine-code bytes");
    }

    std::vector<exec::XIRInstruction> decoded;
    core::Status decodeStatus;
    try {
        decodeStatus = decoder.decodeBlock(request.guestPC, request.guestCode, decoded);
    } catch (const std::exception&) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "guest block decoder threw an exception");
    } catch (...) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "guest block decoder failed with a non-standard exception");
    }
    if (!decodeStatus) return decodeStatus;

    const exec::XIRValidationResult validation = exec::validateXIR(decoded);
    if (!validation.valid()) {
        std::string message = "decoder produced invalid XIR at instruction ";
        message += std::to_string(validation.instructionIndex);
        message += ": ";
        message += validationName(validation.error);
        return core::Status::error(core::StatusCode::InvalidFormat, message);
    }

    std::string diagnostic;
    if (!cache.insert(
            key,
            decoded,
            diagnostic,
            {.fallthroughGuestAddress = request.fallthroughGuestAddress})) {
        // Another translation worker may have inserted the exact generation
        // between the initial lookup and this insertion attempt. Reuse it
        // instead of turning a benign race into a launch failure.
        if (auto raced = cache.find(key)) {
            out.key = key;
            out.translation = std::move(raced);
            return core::Status::ok();
        }

        std::string message = "failed to cache decoded XIR";
        if (!diagnostic.empty()) {
            message += ": ";
            message += diagnostic;
        }
        return core::Status::error(core::StatusCode::InternalError, message);
    }

    auto translation = cache.find(key);
    if (!translation) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "XIR translation disappeared after cache insertion");
    }

    out.key = key;
    out.translation = std::move(translation);
    return core::Status::ok();
}

}  // namespace mosaic::dbt
