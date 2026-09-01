/*
 * Mosaic — XEC translation cache tests
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECTranslationCache.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <string>

using namespace mosaic::exec;

namespace {

XIRInstruction op(XIROpcode opcode, uint64_t immediate = 0) {
    return {
        .opcode = static_cast<uint32_t>(opcode),
        .immediate = immediate,
    };
}

}  // namespace

int main() {
    const std::array program = {
        op(XIROpcode::MoveImmediate, 9),
        op(XIROpcode::Store64),
        op(XIROpcode::Halt),
    };
    auto changed = program;
    changed[0].immediate = 10;

    const uint64_t hash = XECTranslationCache::hashXIR(program);
    assert(hash == XECTranslationCache::hashXIR(program));
    assert(hash != XECTranslationCache::hashXIR(changed));

    XECTranslationCache cache({.maxBlocks = 3, .maxInstructions = 8});
    std::string diagnostic;
    const XECBlockKey generation1{.guestAddress = 0x4000, .generation = 1};
    const XECBlockKey generation2{.guestAddress = 0x4000, .generation = 2};

    assert(cache.insert(
        generation1,
        program,
        diagnostic,
        {.fallthroughGuestAddress = 0x4010}));
    assert(diagnostic.empty());
    assert(!cache.insert(generation1, changed, diagnostic));

    auto first = cache.find(generation1);
    assert(first != nullptr);
    assert(first->key == generation1);
    assert(first->contentHash == hash);
    assert(first->profile.writesMemory());
    assert(first->instructions[0].immediate == 9);
    assert(first->metadata.fallthroughGuestAddress == 0x4010);

    // A new generation can coexist at the same address until the frontend
    // explicitly invalidates older generations. Metadata is immutable with the
    // exact generation and therefore cannot leak from the older translation.
    assert(cache.insert(generation2, changed, diagnostic));
    assert(cache.find(generation1) != nullptr);
    assert(cache.find(generation2) != nullptr);
    assert(cache.find(generation2)->metadata.fallthroughGuestAddress == 0);

    const auto beforeCapacityFailure = cache.snapshot();
    assert(beforeCapacityFailure.blockCount == 2);
    assert(beforeCapacityFailure.instructionCount == 6);

    const std::array tooManyInstructions = {
        op(XIROpcode::Nop), op(XIROpcode::Nop), op(XIROpcode::Nop),
    };
    assert(!cache.insert(
        {.guestAddress = 0x5000, .generation = 1},
        tooManyInstructions,
        diagnostic));
    const auto afterCapacityFailure = cache.snapshot();
    assert(afterCapacityFailure.blockCount == beforeCapacityFailure.blockCount);
    assert(afterCapacityFailure.instructionCount == beforeCapacityFailure.instructionCount);

    assert(cache.eraseAddress(0x4000) == 2);
    assert(cache.find(generation1) == nullptr);
    assert(cache.find(generation2) == nullptr);
    assert(cache.snapshot().instructionCount == 0);

    assert(cache.insert(
        {.guestAddress = 0x6000, .generation = 1}, program, diagnostic));
    assert(cache.erase({.guestAddress = 0x6000, .generation = 1}));
    assert(!cache.erase({.guestAddress = 0x6000, .generation = 1}));

    XECTranslationCache sanitized({.maxBlocks = 0, .maxInstructions = 0});
    assert(sanitized.limits().maxBlocks == 1);
    assert(sanitized.limits().maxInstructions == 1);

    cache.clear();
    assert(cache.snapshot().blockCount == 0);
    return 0;
}
