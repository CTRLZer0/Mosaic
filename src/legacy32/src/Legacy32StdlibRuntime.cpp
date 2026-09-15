#include <Legacy32StdlibRuntime.h>

#include <algorithm>
#include <array>
#include <limits>

namespace mosaic::legacy32 {
namespace {

constexpr uint64_t kMaximumComparatorCalls = 16U * 1024U * 1024U;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidArgument, message);
}

core::Status exhausted(const char* message) {
    return core::Status::error(core::StatusCode::ResourceExhausted, message);
}

uint32_t decodeU32(const std::array<uint8_t, 4>& bytes) {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) |
           (static_cast<uint32_t>(bytes[3]) << 24U);
}

} // namespace

core::Status Legacy32StdlibRuntime::validateArray(uint32_t base, uint32_t count,
                                                   uint32_t width, MemoryAccess access) const {
    if (count == 0U) return core::Status::ok();
    if (width == 0U) return invalid("Legacy32 stdlib array has zero-width elements");
    const uint64_t bytes = static_cast<uint64_t>(count) * width;
    if (bytes > std::numeric_limits<uint32_t>::max() ||
        static_cast<uint64_t>(base) + bytes > (uint64_t{1} << 32U)) {
        return exhausted("Legacy32 stdlib array exceeds ARM32 address space");
    }
    return memory_.validate(base, static_cast<size_t>(bytes), access);
}

core::Status Legacy32StdlibRuntime::elementAddress(const Context& context, uint32_t index,
                                                    uint32_t& address) const {
    if (index >= context.count)
        return invalid("Legacy32 stdlib element index exceeds array bounds");
    const uint64_t value = static_cast<uint64_t>(context.base) +
                           static_cast<uint64_t>(index) * context.width;
    if (value > std::numeric_limits<uint32_t>::max())
        return exhausted("Legacy32 stdlib element address exceeds ARM32 range");
    address = static_cast<uint32_t>(value);
    return core::Status::ok();
}

core::Status Legacy32StdlibRuntime::swapElements(const Context& context, uint32_t lhs,
                                                  uint32_t rhs) {
    if (lhs == rhs) return core::Status::ok();
    uint32_t lhsAddress = 0U, rhsAddress = 0U;
    auto status = elementAddress(context, lhs, lhsAddress);
    if (!status) return status;
    status = elementAddress(context, rhs, rhsAddress);
    if (!status) return status;
    auto* lhsBytes = memory_.base() + lhsAddress;
    auto* rhsBytes = memory_.base() + rhsAddress;
    std::swap_ranges(lhsBytes, lhsBytes + context.width, rhsBytes);
    return core::Status::ok();
}

core::Status Legacy32StdlibRuntime::requestComparison(Context& context, uint32_t lhs,
                                                       uint32_t rhs,
                                                       CallbackRequest& request) const {
    if (++context.comparisons > kMaximumComparatorCalls)
        return exhausted("Legacy32 stdlib comparator call budget exhausted");
    auto status = elementAddress(context, lhs, request.first);
    if (!status) return status;
    status = elementAddress(context, rhs, request.second);
    if (!status) return status;
    request.target = context.comparator;
    return core::Status::ok();
}

core::Status Legacy32StdlibRuntime::beginQsort(Arm32State& state, CallbackRequest& request) {
    request = {};
    const uint32_t base = state.r[0];
    const uint32_t count = state.r[1];
    const uint32_t width = state.r[2];
    const uint32_t comparator = state.r[3];
    if (count < 2U) { state.r[0] = 0U; return core::Status::ok(); }
    if (comparator == 0U) return invalid("Legacy32 qsort received a null comparator");
    auto status = validateArray(base, count, width, MemoryAccess::Read | MemoryAccess::Write);
    if (!status) return status;

    Context context;
    context.kind = Kind::Qsort;
    context.returnAddress = state.lr;
    context.comparator = comparator;
    context.base = base;
    context.count = count;
    context.width = width;
    context.buildIndex = static_cast<int64_t>(count / 2U) - 1;
    context.heapEnd = count - 1U;
    contexts_.push_back(context);
    bool complete = false;
    status = advanceQsort(contexts_.back(), false, 0, state, request, complete);
    if (!status || complete) contexts_.pop_back();
    return status;
}

core::Status Legacy32StdlibRuntime::beginBsearch(Arm32State& state, CallbackRequest& request) {
    request = {};
    const uint32_t key = state.r[0];
    const uint32_t base = state.r[1];
    const uint32_t count = state.r[2];
    const uint32_t width = state.r[3];
    if (count == 0U) { state.r[0] = 0U; return core::Status::ok(); }
    auto status = validateArray(base, count, width, MemoryAccess::Read);
    if (!status) return status;
    status = memory_.validate(key, width, MemoryAccess::Read);
    if (!status) return status;
    std::array<uint8_t, 4> comparatorBytes{};
    status = memory_.read(state.sp, comparatorBytes);
    if (!status) return status;
    const uint32_t comparator = decodeU32(comparatorBytes);
    if (comparator == 0U) return invalid("Legacy32 bsearch received a null comparator");

    Context context;
    context.kind = Kind::Bsearch;
    context.returnAddress = state.lr;
    context.comparator = comparator;
    context.base = base;
    context.count = count;
    context.width = width;
    context.key = key;
    context.low = 0U;
    context.high = count;
    contexts_.push_back(context);
    bool complete = false;
    status = advanceBsearch(contexts_.back(), false, 0, state, request, complete);
    if (!status || complete) contexts_.pop_back();
    return status;
}

core::Status Legacy32StdlibRuntime::resumeComparator(Arm32State& state,
                                                      CallbackRequest& request) {
    request = {};
    if (contexts_.empty())
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 stdlib comparator continuation has no context");
    const int32_t result = static_cast<int32_t>(state.r[0]);
    bool complete = false;
    core::Status status;
    if (contexts_.back().kind == Kind::Qsort)
        status = advanceQsort(contexts_.back(), true, result, state, request, complete);
    else
        status = advanceBsearch(contexts_.back(), true, result, state, request, complete);
    if (!status || complete) contexts_.pop_back();
    return status;
}

core::Status Legacy32StdlibRuntime::advanceQsort(Context& context, bool hasResult,
                                                 int32_t result, Arm32State& state,
                                                 CallbackRequest& request, bool& complete) {
    complete = false;
    request = {};
    if (hasResult) {
        if (context.qsortStage == QsortStage::AfterLeft) {
            if (result < 0) context.candidate = context.child;
            const uint32_t right = context.child + 1U;
            if (right <= context.heapEnd) {
                context.qsortStage = QsortStage::AfterRight;
                return requestComparison(context, context.candidate, right, request);
            }
            context.qsortStage = QsortStage::ApplyCandidate;
        } else if (context.qsortStage == QsortStage::AfterRight) {
            if (result < 0) context.candidate = context.child + 1U;
            context.qsortStage = QsortStage::ApplyCandidate;
        } else {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 qsort received an unexpected comparator result");
        }
    }

    for (;;) {
        switch (context.qsortStage) {
        case QsortStage::BuildNext:
            if (context.buildIndex < 0) {
                context.qsortStage = QsortStage::ExtractNext;
                continue;
            }
            context.root = static_cast<uint32_t>(context.buildIndex);
            context.siftMode = SiftMode::Build;
            context.qsortStage = QsortStage::SiftBegin;
            continue;
        case QsortStage::SiftBegin: {
            const uint64_t left64 = static_cast<uint64_t>(context.root) * 2U + 1U;
            if (left64 > context.heapEnd) {
                if (context.siftMode == SiftMode::Build) {
                    --context.buildIndex;
                    context.qsortStage = QsortStage::BuildNext;
                } else {
                    context.qsortStage = QsortStage::ExtractNext;
                }
                continue;
            }
            context.child = static_cast<uint32_t>(left64);
            context.candidate = context.root;
            context.qsortStage = QsortStage::AfterLeft;
            return requestComparison(context, context.candidate, context.child, request);
        }
        case QsortStage::ApplyCandidate:
            if (context.candidate == context.root) {
                if (context.siftMode == SiftMode::Build) {
                    --context.buildIndex;
                    context.qsortStage = QsortStage::BuildNext;
                } else {
                    context.qsortStage = QsortStage::ExtractNext;
                }
                continue;
            }
            if (auto status = swapElements(context, context.root, context.candidate); !status)
                return status;
            context.root = context.candidate;
            context.qsortStage = QsortStage::SiftBegin;
            continue;
        case QsortStage::ExtractNext:
            if (context.heapEnd == 0U) {
                state.r[0] = 0U;
                state.lr = context.returnAddress;
                complete = true;
                return core::Status::ok();
            }
            if (auto status = swapElements(context, 0U, context.heapEnd); !status)
                return status;
            --context.heapEnd;
            context.root = 0U;
            context.siftMode = SiftMode::Extract;
            context.qsortStage = QsortStage::SiftBegin;
            continue;
        case QsortStage::AfterLeft:
        case QsortStage::AfterRight:
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 qsort is missing a comparator result");
        }
    }
}

core::Status Legacy32StdlibRuntime::advanceBsearch(Context& context, bool hasResult,
                                                   int32_t result, Arm32State& state,
                                                   CallbackRequest& request, bool& complete) {
    complete = false;
    request = {};
    if (hasResult) {
        if (result == 0) {
            auto status = elementAddress(context, context.mid, state.r[0]);
            if (!status) return status;
            state.lr = context.returnAddress;
            complete = true;
            return core::Status::ok();
        }
        if (result < 0) context.high = context.mid;
        else context.low = context.mid + 1U;
    }
    if (context.low >= context.high) {
        state.r[0] = 0U;
        state.lr = context.returnAddress;
        complete = true;
        return core::Status::ok();
    }
    if (++context.comparisons > kMaximumComparatorCalls)
        return exhausted("Legacy32 bsearch comparator call budget exhausted");
    context.mid = context.low + (context.high - context.low) / 2U;
    auto status = elementAddress(context, context.mid, request.second);
    if (!status) return status;
    request.target = context.comparator;
    request.first = context.key;
    return core::Status::ok();
}

} // namespace mosaic::legacy32
