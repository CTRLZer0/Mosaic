#pragma once

#include <cstdint>
#include <vector>

#include <Arm32State.h>
#include <AOT32MemoryArena.h>
#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

class Legacy32StdlibRuntime final {
public:
    struct CallbackRequest {
        uint32_t target = 0U;
        uint32_t first = 0U;
        uint32_t second = 0U;
        [[nodiscard]] explicit operator bool() const { return target != 0U; }
    };

    explicit Legacy32StdlibRuntime(AOT32MemoryArena& memory) : memory_(memory) {}

    core::Status beginQsort(Arm32State& state, CallbackRequest& request);
    core::Status beginBsearch(Arm32State& state, CallbackRequest& request);
    core::Status resumeComparator(Arm32State& state, CallbackRequest& request);
    [[nodiscard]] bool active() const { return !contexts_.empty(); }

private:
    enum class Kind : uint8_t { Qsort, Bsearch };
    enum class QsortStage : uint8_t {
        BuildNext,
        SiftBegin,
        AfterLeft,
        AfterRight,
        ApplyCandidate,
        ExtractNext,
    };
    enum class SiftMode : uint8_t { Build, Extract };

    struct Context {
        Kind kind = Kind::Qsort;
        uint32_t returnAddress = 0U;
        uint32_t comparator = 0U;
        uint32_t base = 0U;
        uint32_t count = 0U;
        uint32_t width = 0U;
        uint64_t comparisons = 0U;

        QsortStage qsortStage = QsortStage::BuildNext;
        SiftMode siftMode = SiftMode::Build;
        int64_t buildIndex = -1;
        uint32_t heapEnd = 0U;
        uint32_t root = 0U;
        uint32_t child = 0U;
        uint32_t candidate = 0U;

        uint32_t key = 0U;
        uint32_t low = 0U;
        uint32_t high = 0U;
        uint32_t mid = 0U;
    };

    core::Status validateArray(uint32_t base, uint32_t count, uint32_t width,
                               MemoryAccess access) const;
    core::Status elementAddress(const Context& context, uint32_t index,
                                uint32_t& address) const;
    core::Status swapElements(const Context& context, uint32_t lhs, uint32_t rhs);
    core::Status requestComparison(Context& context, uint32_t lhs, uint32_t rhs,
                                   CallbackRequest& request) const;
    core::Status advanceQsort(Context& context, bool hasResult, int32_t result,
                              Arm32State& state, CallbackRequest& request, bool& complete);
    core::Status advanceBsearch(Context& context, bool hasResult, int32_t result,
                                Arm32State& state, CallbackRequest& request, bool& complete);

    AOT32MemoryArena& memory_;
    std::vector<Context> contexts_;
};

} // namespace mosaic::legacy32
