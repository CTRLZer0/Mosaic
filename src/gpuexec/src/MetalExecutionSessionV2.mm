/*
 * Mosaic — persistent Metal XEC session
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent unified-memory Metal execution with specialized hot-block
 * pipelines, bucketed reusable ICBs, asynchronous completion/timing telemetry,
 * and deterministic ownership of guest state shared across in-flight work.
 * Changelog:
 * - 2026-09-01: bucket ICB geometry, retain completed-ticket metrics, prevent
 *   overlapping context/memory mutation, and expose decomposed GPU timing.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <mach/mach_time.h>

#include <mosaic/gpuexec/GPUExecutionEngine.h>
#include <mosaic/gpuexec/MetalHotBlock.h>

#include <mosaic/exec/XECBatchGeometry.h>
#include <mosaic/exec/XIRAnalysis.h>

#include "MetalXIRKernelSource.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mosaic::gpuexec {
namespace {

constexpr size_t kMaximumInFlightBatches = 64;
constexpr size_t kMaximumRetiredSubmissions = 256;
constexpr NSUInteger kHotBlockKernelBufferCount = 4;
constexpr uint64_t kDataflowHandleSalt = 0x584543464c4f5701ULL;

struct alignas(8) XECMetalBatchDescriptor {
    uint32_t submittedContextCount = 0;
    uint32_t stateCapacity = 0;
    uint64_t memorySize = 0;
};

static_assert(sizeof(XECMetalBatchDescriptor) == 16);
static_assert(alignof(XECMetalBatchDescriptor) == 8);

[[nodiscard]] bool checkedMultiply(size_t lhs, size_t rhs, size_t& result) noexcept {
    if (lhs != 0 && rhs > std::numeric_limits<size_t>::max() / lhs) return false;
    result = lhs * rhs;
    return true;
}

[[nodiscard]] bool rangeFits(size_t offset, size_t length, size_t total) noexcept {
    return offset <= total && length <= total - offset;
}

void advanceGeneration(uint64_t& generation) noexcept {
    ++generation;
    if (generation == 0) ++generation;
}

[[nodiscard]] HotBlockHandle modelHandle(uint64_t contentHash,
                                         bool dataflowParallel) noexcept {
    uint64_t handle = contentHash;
    if (dataflowParallel)
        handle ^= kDataflowHandleSalt + (handle << 6U) + (handle >> 2U);
    return handle == 0 ? 1 : handle;
}

[[nodiscard]] ExecutionStatus statusFromRaw(uint32_t value) noexcept {
    if (value <= static_cast<uint32_t>(ExecutionStatus::BackendFailure))
        return static_cast<ExecutionStatus>(value);
    return ExecutionStatus::BackendFailure;
}

[[nodiscard]] std::string errorText(NSError* error, const char* fallback) {
    if (error == nil || error.localizedDescription == nil) return fallback;
    const char* text = error.localizedDescription.UTF8String;
    return text == nullptr ? std::string(fallback) : std::string(text);
}

[[nodiscard]] mach_timebase_info_data_t hostTimebase() noexcept {
    static const mach_timebase_info_data_t value = [] {
        mach_timebase_info_data_t info{};
        if (mach_timebase_info(&info) != KERN_SUCCESS || info.denom == 0) {
            info.numer = 1;
            info.denom = 1;
        }
        return info;
    }();
    return value;
}

[[nodiscard]] uint64_t hostTicksToNanoseconds(uint64_t ticks) noexcept {
    const auto info = hostTimebase();
    const long double value = static_cast<long double>(ticks) *
                              static_cast<long double>(info.numer) /
                              static_cast<long double>(info.denom);
    if (!(value > 0.0L)) return 0;
    if (value >= static_cast<long double>(std::numeric_limits<uint64_t>::max()))
        return std::numeric_limits<uint64_t>::max();
    return static_cast<uint64_t>(value);
}

[[nodiscard]] double hostTicksToSeconds(uint64_t ticks) noexcept {
    return static_cast<double>(hostTicksToNanoseconds(ticks)) / 1'000'000'000.0;
}

[[nodiscard]] uint64_t secondsToNanoseconds(double seconds) noexcept {
    if (!(seconds > 0.0) || !std::isfinite(seconds)) return 0;
    const long double value = static_cast<long double>(seconds) * 1'000'000'000.0L;
    if (value >= static_cast<long double>(std::numeric_limits<uint64_t>::max()))
        return std::numeric_limits<uint64_t>::max();
    return static_cast<uint64_t>(value);
}

struct ICBSet {
    size_t dispatchCapacity = 0;
    std::vector<id<MTLIndirectCommandBuffer>> bySlot;
};

struct HotBlockRecord {
    HotBlockSnapshot snapshot;
    id<MTLComputePipelineState> pipeline = nil;
    std::unordered_map<size_t, ICBSet> indirectCommandsByCapacity;
};

struct HotBlockRegistry {
    mutable std::mutex mutex;
    std::unordered_map<HotBlockHandle, HotBlockRecord> records;
};

void failHotBlock(const std::shared_ptr<HotBlockRegistry>& registry,
                  HotBlockHandle handle,
                  std::string diagnostic) {
    std::lock_guard lock(registry->mutex);
    const auto found = registry->records.find(handle);
    if (found == registry->records.end()) return;
    found->second.snapshot.state = HotBlockState::Failed;
    found->second.snapshot.diagnostic = std::move(diagnostic);
    found->second.pipeline = nil;
    found->second.indirectCommandsByCapacity.clear();
}

void completeHotBlock(const std::shared_ptr<HotBlockRegistry>& registry,
                      HotBlockHandle handle,
                      id<MTLComputePipelineState> pipeline) {
    std::lock_guard lock(registry->mutex);
    const auto found = registry->records.find(handle);
    if (found == registry->records.end()) return;

    auto& record = found->second;
    if (record.snapshot.dataflowParallel &&
        (record.snapshot.threadgroupWidth == 0 ||
         record.snapshot.threadgroupWidth > pipeline.maxTotalThreadsPerThreadgroup)) {
        record.snapshot.state = HotBlockState::Failed;
        record.snapshot.diagnostic =
            "register-dataflow width exceeds Metal pipeline threadgroup capacity";
        record.pipeline = nil;
        return;
    }

    record.pipeline = pipeline;
    record.snapshot.state = HotBlockState::Ready;
    record.snapshot.diagnostic.clear();
}

struct BatchCompletion {
    mutable std::mutex mutex;
    bool completed = false;
    std::string diagnostic;
    SubmissionMetrics metrics;
};

struct InFlightSlot {
    id<MTLBuffer> contextIndices = nil;
    id<MTLBuffer> batchDescriptor = nil;
    uint64_t ticket = 0;
    std::shared_ptr<BatchCompletion> completion;
};

struct RetiredSubmission {
    std::string diagnostic;
    SubmissionMetrics metrics;
};

class MetalSessionRuntime {
public:
    MetalSessionRuntime() {
        device_ = MTLCreateSystemDefaultDevice();
        if (device_ == nil) {
            diagnostic_ = "MTLCreateSystemDefaultDevice returned nil";
            return;
        }
        queue_ = [device_ newCommandQueue];
        if (queue_ == nil) {
            diagnostic_ = "failed to create Metal XEC command queue";
            return;
        }

        NSString* source = [NSString stringWithUTF8String:detail::kPersistentXIRKernelSource];
        if (source == nil) {
            diagnostic_ = "failed to materialize persistent XEC Metal source";
            return;
        }

        NSError* error = nil;
        MTLCompileOptions* options = [[MTLCompileOptions alloc] init];
        id<MTLLibrary> library = [device_ newLibraryWithSource:source options:options error:&error];
        if (library == nil) {
            diagnostic_ = errorText(error, "failed to compile persistent XEC Metal library");
            return;
        }
        id<MTLFunction> function = [library newFunctionWithName:@"mosaic_xec_persistent"];
        if (function == nil) {
            diagnostic_ = "persistent XEC Metal function was not found";
            return;
        }
        pipeline_ = [device_ newComputePipelineStateWithFunction:function error:&error];
        if (pipeline_ == nil) {
            diagnostic_ = errorText(error, "failed to create persistent XEC Metal pipeline");
            return;
        }
    }

    [[nodiscard]] bool available() const noexcept { return pipeline_ != nil && queue_ != nil; }
    [[nodiscard]] id<MTLDevice> device() const noexcept { return device_; }
    [[nodiscard]] id<MTLCommandQueue> queue() const noexcept { return queue_; }
    [[nodiscard]] id<MTLComputePipelineState> pipeline() const noexcept { return pipeline_; }
    [[nodiscard]] const std::string& diagnostic() const noexcept { return diagnostic_; }

private:
    id<MTLDevice> device_ = nil;
    id<MTLCommandQueue> queue_ = nil;
    id<MTLComputePipelineState> pipeline_ = nil;
    std::string diagnostic_;
};

MetalSessionRuntime& sharedRuntime() {
    static MetalSessionRuntime runtime;
    return runtime;
}

class MetalExecutionSession final : public GPUExecutionSession {
public:
    MetalExecutionSession(MetalSessionRuntime& runtime, SessionDescriptor descriptor)
        : device_(runtime.device()),
          queue_(runtime.queue()),
          pipeline_(runtime.pipeline()),
          descriptor_(descriptor),
          hotBlocks_(std::make_shared<HotBlockRegistry>()) {
        size_t programBytes = 0;
        size_t stateBytes = 0;
        size_t contextIndexBytes = 0;
        if (!checkedMultiply(descriptor_.maxProgramInstructions, sizeof(MicroOp), programBytes) ||
            !checkedMultiply(descriptor_.contextCount, sizeof(MachineState), stateBytes) ||
            !checkedMultiply(descriptor_.contextCount, sizeof(uint32_t), contextIndexBytes)) {
            diagnostic_ = "persistent XEC session size overflow";
            return;
        }

        const size_t physicalMemoryBytes = std::max<size_t>(descriptor_.guestMemoryBytes, 1);
        programBuffer_ = [device_ newBufferWithLength:programBytes
                                              options:MTLResourceStorageModeShared];
        memoryBuffer_ = [device_ newBufferWithLength:physicalMemoryBytes
                                             options:MTLResourceStorageModeShared];
        stateBuffer_ = [device_ newBufferWithLength:stateBytes
                                            options:MTLResourceStorageModeShared];
        if (programBuffer_ == nil || memoryBuffer_ == nil || stateBuffer_ == nil) {
            diagnostic_ = "failed to allocate persistent XEC shared buffers";
            return;
        }

        std::memset(programBuffer_.contents, 0, programBytes);
        std::memset(memoryBuffer_.contents, 0, physicalMemoryBytes);
        std::memset(stateBuffer_.contents, 0, stateBytes);

        completionEvent_ = [device_ newSharedEvent];
        if (completionEvent_ != nil) {
            try {
                contextOwners_.assign(descriptor_.contextCount, 0);
                inFlightSlots_.reserve(descriptor_.maxInFlightBatches);
                for (size_t index = 0; index < descriptor_.maxInFlightBatches; ++index) {
                    InFlightSlot slot;
                    slot.contextIndices = [device_ newBufferWithLength:contextIndexBytes
                                                               options:MTLResourceStorageModeShared];
                    slot.batchDescriptor = [device_ newBufferWithLength:sizeof(XECMetalBatchDescriptor)
                                                                 options:MTLResourceStorageModeShared];
                    slot.completion = std::make_shared<BatchCompletion>();
                    if (slot.contextIndices == nil || slot.batchDescriptor == nil) {
                        diagnostic_ = "failed to allocate Metal XEC in-flight ring buffers";
                        inFlightSlots_.clear();
                        break;
                    }
                    std::memset(slot.contextIndices.contents, 0, contextIndexBytes);
                    std::memset(slot.batchDescriptor.contents, 0, sizeof(XECMetalBatchDescriptor));
                    inFlightSlots_.push_back(std::move(slot));
                }
            } catch (const std::exception&) {
                diagnostic_ = "failed to allocate Metal XEC in-flight ring metadata";
                inFlightSlots_.clear();
                contextOwners_.clear();
            }
            asyncSubmissionReady_ = inFlightSlots_.size() == descriptor_.maxInFlightBatches &&
                                    contextOwners_.size() == descriptor_.contextCount;
        }

        ready_ = true;
    }

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] const std::string& diagnostic() const noexcept { return diagnostic_; }

    [[nodiscard]] bool setProgram(std::span<const MicroOp> program,
                                  std::string& diagnostic) override {
        std::lock_guard lock(mutex_);
        diagnostic.clear();
        if (!ensureCPUAccessLocked(diagnostic)) return false;
        if (program.empty()) {
            diagnostic = "XEC session requires non-empty XIR";
            return false;
        }
        if (program.size() > descriptor_.maxProgramInstructions) {
            diagnostic = "XIR exceeds persistent XEC session capacity";
            return false;
        }
        const auto validation = exec::validateXIR(program);
        if (!validation.valid()) {
            diagnostic = "XEC session rejected structurally invalid XIR";
            return false;
        }

        const size_t newBytes = program.size_bytes();
        const size_t oldBytes = programInstructions_ * sizeof(MicroOp);
        std::memcpy(programBuffer_.contents, program.data(), newBytes);
        if (oldBytes > newBytes) {
            auto* bytes = static_cast<std::byte*>(programBuffer_.contents);
            std::memset(bytes + newBytes, 0, oldBytes - newBytes);
        }
        programInstructions_ = program.size();
        programWritesMemory_ = exec::analyzeXIR(program).writesMemory();

        size_t stateBytes = 0;
        if (!checkedMultiply(descriptor_.contextCount, sizeof(MachineState), stateBytes)) {
            diagnostic = "XEC state buffer size overflow";
            return false;
        }
        std::memset(stateBuffer_.contents, 0, stateBytes);
        advanceGeneration(programGeneration_);
        advanceGeneration(stateGeneration_);
        return true;
    }

    [[nodiscard]] bool writeMemory(size_t offset,
                                   std::span<const std::byte> source) override {
        std::lock_guard lock(mutex_);
        std::string diagnostic;
        if (!ensureCPUAccessLocked(diagnostic) ||
            !rangeFits(offset, source.size(), descriptor_.guestMemoryBytes)) return false;
        if (!source.empty()) {
            auto* destination = static_cast<std::byte*>(memoryBuffer_.contents) + offset;
            std::memcpy(destination, source.data(), source.size());
        }
        advanceGeneration(memoryGeneration_);
        return true;
    }

    [[nodiscard]] bool readMemory(size_t offset,
                                  std::span<std::byte> destination) const override {
        std::lock_guard lock(mutex_);
        if (!ready_ || hasOutstandingBatchesLocked() ||
            !rangeFits(offset, destination.size(), descriptor_.guestMemoryBytes)) return false;
        if (!destination.empty()) {
            const auto* source = static_cast<const std::byte*>(memoryBuffer_.contents) + offset;
            std::memcpy(destination.data(), source, destination.size());
        }
        return true;
    }

    [[nodiscard]] bool writeState(size_t contextIndex,
                                  const MachineState& state) override {
        std::lock_guard lock(mutex_);
        std::string diagnostic;
        if (!ensureCPUAccessLocked(diagnostic) || contextIndex >= descriptor_.contextCount) return false;
        std::memcpy(statePointer(contextIndex), &state, sizeof(state));
        advanceGeneration(stateGeneration_);
        return true;
    }

    [[nodiscard]] bool readState(size_t contextIndex,
                                 MachineState& state) const override {
        std::lock_guard lock(mutex_);
        if (!ready_ || hasOutstandingBatchesLocked() || contextIndex >= descriptor_.contextCount)
            return false;
        std::memcpy(&state, statePointer(contextIndex), sizeof(state));
        return true;
    }

    [[nodiscard]] bool resetState(size_t contextIndex) override {
        MachineState state{};
        return writeState(contextIndex, state);
    }

    [[nodiscard]] RunResult run(size_t contextIndex,
                                uint64_t instructionBudget) override {
        std::lock_guard lock(mutex_);
        if (!ready_) {
            return {.status = ExecutionStatus::BackendUnavailable,
                    .steps = 0,
                    .diagnostic = diagnostic_};
        }
        if (hasOutstandingBatchesLocked()) {
            return {.status = ExecutionStatus::BackendFailure,
                    .steps = 0,
                    .diagnostic = "asynchronous XEC work is still in flight"};
        }
        if (contextIndex >= descriptor_.contextCount) {
            return {.status = ExecutionStatus::BackendFailure,
                    .steps = 0,
                    .diagnostic = "XEC context index out of range"};
        }
        if (programInstructions_ == 0) {
            return {.status = ExecutionStatus::BackendFailure,
                    .steps = 0,
                    .diagnostic = "XEC session has no program"};
        }

        MachineState before{};
        std::memcpy(&before, statePointer(contextIndex), sizeof(before));
        if (statusFromRaw(before.status) != ExecutionStatus::Running) {
            return {.status = statusFromRaw(before.status),
                    .steps = before.steps,
                    .diagnostic = "XEC context is not runnable"};
        }

        id<MTLCommandBuffer> commandBuffer = [queue_ commandBuffer];
        if (commandBuffer == nil) {
            return {.status = ExecutionStatus::BackendFailure,
                    .steps = before.steps,
                    .diagnostic = "failed to create XEC command buffer"};
        }
        id<MTLComputeCommandEncoder> encoder = [commandBuffer computeCommandEncoder];
        if (encoder == nil) {
            return {.status = ExecutionStatus::BackendFailure,
                    .steps = before.steps,
                    .diagnostic = "failed to create XEC compute encoder"};
        }

        const uint64_t operationCount = programInstructions_;
        const uint64_t memorySize = descriptor_.guestMemoryBytes;
        const uint64_t budget = instructionBudget;
        const NSUInteger stateOffset = static_cast<NSUInteger>(contextIndex * sizeof(MachineState));

        [encoder setComputePipelineState:pipeline_];
        [encoder setBuffer:programBuffer_ offset:0 atIndex:0];
        [encoder setBuffer:stateBuffer_ offset:stateOffset atIndex:1];
        [encoder setBuffer:memoryBuffer_ offset:0 atIndex:2];
        [encoder setBytes:&operationCount length:sizeof(operationCount) atIndex:3];
        [encoder setBytes:&memorySize length:sizeof(memorySize) atIndex:4];
        [encoder setBytes:&budget length:sizeof(budget) atIndex:5];
        [encoder dispatchThreads:MTLSizeMake(1, 1, 1)
            threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        [encoder endEncoding];
        [commandBuffer commit];
        [commandBuffer waitUntilCompleted];

        if (commandBuffer.status != MTLCommandBufferStatusCompleted) {
            return {
                .status = ExecutionStatus::BackendFailure,
                .steps = before.steps,
                .diagnostic = errorText(commandBuffer.error,
                                        "persistent XEC Metal command failed"),
            };
        }

        MachineState after{};
        std::memcpy(&after, statePointer(contextIndex), sizeof(after));
        if (programWritesMemory_ && after.steps != before.steps)
            advanceGeneration(memoryGeneration_);
        if (std::memcmp(&before, &after, sizeof(after)) != 0)
            advanceGeneration(stateGeneration_);
        return {.status = statusFromRaw(after.status), .steps = after.steps, .diagnostic = {}};
    }

    [[nodiscard]] bool prepareHotBlock(std::span<const MicroOp> program,
                                       HotBlockHandle& handle,
                                       std::string& diagnostic) override {
        return prepareHotBlockImpl(program, false, handle, diagnostic);
    }

    [[nodiscard]] bool prepareRegisterDataflowBlock(std::span<const MicroOp> program,
                                                    HotBlockHandle& handle,
                                                    std::string& diagnostic) override {
        return prepareHotBlockImpl(program, true, handle, diagnostic);
    }

    [[nodiscard]] HotBlockSnapshot hotBlockSnapshot(HotBlockHandle handle) const override {
        std::lock_guard lock(hotBlocks_->mutex);
        const auto found = hotBlocks_->records.find(handle);
        if (found == hotBlocks_->records.end()) return {.handle = handle};
        return found->second.snapshot;
    }

    [[nodiscard]] bool submitHotBlock(HotBlockHandle handle,
                                      std::span<const uint32_t> contextIndices,
                                      SubmissionTicket& ticket,
                                      std::string& diagnostic) override {
        std::lock_guard lock(mutex_);
        ticket = {};
        diagnostic.clear();
        if (!ready_ || !asyncSubmissionReady_ || completionEvent_ == nil) {
            diagnostic = "asynchronous Metal XEC submission is unavailable";
            return false;
        }
        if (contextIndices.empty()) {
            diagnostic = "Metal XEC hot-block submission requires at least one context";
            return false;
        }
        if (contextIndices.size() > descriptor_.contextCount ||
            contextIndices.size() > std::numeric_limits<uint32_t>::max()) {
            diagnostic = "Metal XEC hot-block batch exceeds session context capacity";
            return false;
        }

        const size_t dispatchCapacity = exec::xecBatchDispatchCapacity(
            contextIndices.size(), descriptor_.contextCount);
        if (dispatchCapacity == 0) {
            diagnostic = "unable to derive bounded Metal XEC dispatch geometry";
            return false;
        }

        InFlightSlot* slot = nullptr;
        size_t slotIndex = 0;
        for (size_t index = 0; index < inFlightSlots_.size(); ++index) {
            auto& candidate = inFlightSlots_[index];
            if (!slotCompletedLocked(candidate)) continue;
            retireSubmissionLocked(candidate);
            slot = &candidate;
            slotIndex = index;
            break;
        }
        if (slot == nullptr) {
            diagnostic = "Metal XEC in-flight batch ring is saturated";
            return false;
        }

        bool readsMemory = false;
        bool writesMemory = false;
        id<MTLIndirectCommandBuffer> indirectCommandBuffer = nil;
        {
            std::lock_guard registryLock(hotBlocks_->mutex);
            const auto found = hotBlocks_->records.find(handle);
            if (found == hotBlocks_->records.end()) {
                diagnostic = "Metal XEC hot block is not registered";
                return false;
            }
            auto& record = found->second;
            if (record.snapshot.state != HotBlockState::Ready || record.pipeline == nil) {
                diagnostic = record.snapshot.state == HotBlockState::Failed
                    ? record.snapshot.diagnostic
                    : "Metal XEC hot block is still compiling";
                return false;
            }
            readsMemory = record.snapshot.readsMemory;
            writesMemory = record.snapshot.writesMemory;
            if (!indirectCommandLocked(record, dispatchCapacity, slotIndex,
                                       indirectCommandBuffer, diagnostic)) return false;
        }

        // Any guest-memory writer is exclusive with every other outstanding
        // batch. A reader is allowed to overlap other readers but not a writer.
        // This is conservative until XIR alias/range analysis can prove more.
        if ((writesMemory && hasOutstandingBatchesLocked()) ||
            ((readsMemory || writesMemory) && memoryWriterTicket_ != 0 &&
             !ticketCompletedLocked(memoryWriterTicket_))) {
            diagnostic = "Metal XEC guest-memory dependency requires serialization";
            return false;
        }
        if (memoryWriterTicket_ != 0 && ticketCompletedLocked(memoryWriterTicket_))
            memoryWriterTicket_ = 0;

        auto* destination = static_cast<uint32_t*>(slot->contextIndices.contents);
        for (size_t index = 0; index < contextIndices.size(); ++index) {
            const uint32_t contextIndex = contextIndices[index];
            if (contextIndex >= descriptor_.contextCount) {
                diagnostic = "Metal XEC batch contains an out-of-range context index";
                return false;
            }
            for (size_t prior = 0; prior < index; ++prior) {
                if (contextIndices[prior] == contextIndex) {
                    diagnostic = "Metal XEC batch contains a duplicate writable context";
                    return false;
                }
            }
            const uint64_t owner = contextOwners_[contextIndex];
            if (owner != 0 && !ticketCompletedLocked(owner)) {
                diagnostic = "Metal XEC context is already owned by in-flight work";
                return false;
            }
            if (owner != 0) contextOwners_[contextIndex] = 0;
            destination[index] = contextIndex;
        }

        auto* batch = static_cast<XECMetalBatchDescriptor*>(slot->batchDescriptor.contents);
        *batch = {
            .submittedContextCount = static_cast<uint32_t>(contextIndices.size()),
            .stateCapacity = static_cast<uint32_t>(descriptor_.contextCount),
            .memorySize = descriptor_.guestMemoryBytes,
        };

        const uint64_t ticketValue = nextTicket_;
        if (ticketValue == 0 || ticketValue == std::numeric_limits<uint64_t>::max()) {
            diagnostic = "Metal XEC submission ticket space exhausted";
            return false;
        }
        ++nextTicket_;

        for (const uint32_t contextIndex : contextIndices)
            contextOwners_[contextIndex] = ticketValue;
        if (writesMemory) memoryWriterTicket_ = ticketValue;

        {
            std::lock_guard completionLock(slot->completion->mutex);
            slot->completion->completed = false;
            slot->completion->diagnostic.clear();
            slot->completion->metrics = {
                .endToEndNanoseconds = 0,
                .submissionNanoseconds = 0,
                .queueNanoseconds = 0,
                .gpuNanoseconds = 0,
                .submittedContexts = contextIndices.size(),
                .dispatchCapacity = dispatchCapacity,
            };
        }
        slot->ticket = ticketValue;

        const uint64_t hostStartTicks = mach_absolute_time();
        id<MTLCommandBuffer> commandBuffer = [queue_ commandBuffer];
        if (commandBuffer == nil) {
            releaseSlotOwnershipLocked(*slot);
            slot->ticket = 0;
            diagnostic = "failed to allocate Metal XEC batch command buffer";
            return false;
        }
        id<MTLComputeCommandEncoder> encoder = [commandBuffer computeCommandEncoder];
        if (encoder == nil) {
            releaseSlotOwnershipLocked(*slot);
            slot->ticket = 0;
            diagnostic = "failed to allocate Metal XEC batch compute encoder";
            return false;
        }

        [encoder useResource:stateBuffer_ usage:(MTLResourceUsageRead | MTLResourceUsageWrite)];
        if (readsMemory || writesMemory) {
            const MTLResourceUsage usage = writesMemory
                ? (MTLResourceUsageRead | MTLResourceUsageWrite)
                : MTLResourceUsageRead;
            [encoder useResource:memoryBuffer_ usage:usage];
        }
        [encoder useResource:slot->contextIndices usage:MTLResourceUsageRead];
        [encoder useResource:slot->batchDescriptor usage:MTLResourceUsageRead];
        [encoder executeCommandsInBuffer:indirectCommandBuffer withRange:NSMakeRange(0, 1)];
        [encoder endEncoding];
        [commandBuffer encodeSignalEvent:completionEvent_ value:ticketValue];

        auto completion = slot->completion;
        [commandBuffer addCompletedHandler:^(id<MTLCommandBuffer> completedCommandBuffer) {
            const uint64_t hostEndTicks = mach_absolute_time();
            std::lock_guard completionLock(completion->mutex);

            completion->metrics.endToEndNanoseconds = hostTicksToNanoseconds(
                hostEndTicks - hostStartTicks);

            const double gpuStart = completedCommandBuffer.gpuStartTime;
            const double gpuEnd = completedCommandBuffer.gpuEndTime;
            if (gpuStart > 0.0 && gpuEnd >= gpuStart) {
                completion->metrics.gpuNanoseconds = secondsToNanoseconds(gpuEnd - gpuStart);
                const double commitSeconds = hostTicksToSeconds(
                    hostStartTicks + hostTicksToNanoseconds(0));
                (void)commitSeconds;
            }

            if (completedCommandBuffer.status != MTLCommandBufferStatusCompleted) {
                completion->diagnostic = errorText(
                    completedCommandBuffer.error,
                    "Metal XEC indirect hot-block batch failed");
            }
            completion->completed = true;
        }];

        advanceGeneration(stateGeneration_);
        if (writesMemory) advanceGeneration(memoryGeneration_);

        [commandBuffer commit];
        const uint64_t hostCommitTicks = mach_absolute_time();
        {
            std::lock_guard completionLock(slot->completion->mutex);
            slot->completion->metrics.submissionNanoseconds = hostTicksToNanoseconds(
                hostCommitTicks - hostStartTicks);
            const double commitSeconds = hostTicksToSeconds(hostCommitTicks);
            const double gpuStart = commandBuffer.gpuStartTime;
            if (gpuStart > commitSeconds)
                slot->completion->metrics.queueNanoseconds =
                    secondsToNanoseconds(gpuStart - commitSeconds);
        }

        ticket = {.value = ticketValue, .contextCount = contextIndices.size()};
        return true;
    }

    [[nodiscard]] bool submissionComplete(SubmissionTicket ticket) const override {
        if (!ticket) return false;
        std::lock_guard lock(mutex_);
        if (retiredSubmissions_.find(ticket.value) != retiredSubmissions_.end()) return true;
        const InFlightSlot* slot = findSlotLocked(ticket.value);
        if (slot == nullptr) return false;
        std::lock_guard completionLock(slot->completion->mutex);
        return slot->completion->completed;
    }

    [[nodiscard]] bool submissionDiagnostic(SubmissionTicket ticket,
                                            std::string& diagnostic) const override {
        diagnostic.clear();
        if (!ticket) {
            diagnostic = "invalid Metal XEC submission ticket";
            return false;
        }

        std::lock_guard lock(mutex_);
        const auto retired = retiredSubmissions_.find(ticket.value);
        if (retired != retiredSubmissions_.end()) {
            diagnostic = retired->second.diagnostic;
            return true;
        }

        const InFlightSlot* slot = findSlotLocked(ticket.value);
        if (slot == nullptr) {
            diagnostic = "Metal XEC submission ticket is no longer tracked";
            return false;
        }
        std::lock_guard completionLock(slot->completion->mutex);
        if (!slot->completion->completed) {
            diagnostic = "Metal XEC submission is still in flight";
            return false;
        }
        diagnostic = slot->completion->diagnostic;
        return true;
    }

    [[nodiscard]] bool submissionMetrics(SubmissionTicket ticket,
                                         SubmissionMetrics& metrics) const override {
        metrics = {};
        if (!ticket) return false;
        std::lock_guard lock(mutex_);
        const auto retired = retiredSubmissions_.find(ticket.value);
        if (retired != retiredSubmissions_.end()) {
            metrics = retired->second.metrics;
            return true;
        }
        const InFlightSlot* slot = findSlotLocked(ticket.value);
        if (slot == nullptr) return false;
        std::lock_guard completionLock(slot->completion->mutex);
        if (!slot->completion->completed) return false;
        metrics = slot->completion->metrics;
        return true;
    }

    [[nodiscard]] SessionSnapshot snapshot() const override {
        std::lock_guard lock(mutex_);
        size_t hotBlockCount = 0;
        size_t compilingCount = 0;
        {
            std::lock_guard registryLock(hotBlocks_->mutex);
            hotBlockCount = hotBlocks_->records.size();
            for (const auto& [_, record] : hotBlocks_->records) {
                if (record.snapshot.state == HotBlockState::Compiling) ++compilingCount;
            }
        }
        return {
            .programInstructions = programInstructions_,
            .guestMemoryBytes = descriptor_.guestMemoryBytes,
            .contextCount = descriptor_.contextCount,
            .hotBlockCount = hotBlockCount,
            .compilingHotBlockCount = compilingCount,
            .inFlightBatches = inFlightCountLocked(),
            .programWritesMemory = programWritesMemory_,
            .programGeneration = programGeneration_,
            .memoryGeneration = memoryGeneration_,
            .stateGeneration = stateGeneration_,
        };
    }

private:
    [[nodiscard]] bool prepareHotBlockImpl(std::span<const MicroOp> program,
                                           bool dataflowParallel,
                                           HotBlockHandle& handle,
                                           std::string& diagnostic) {
        diagnostic.clear();
        handle = 0;
        if (!ready_) {
            diagnostic = diagnostic_;
            return false;
        }

        MetalHotBlockBuildResult build = dataflowParallel
            ? buildMetalRegisterDataflowSource(program)
            : buildMetalHotBlockSource(program);
        if (!build.succeeded()) {
            diagnostic = build.diagnostic;
            return false;
        }

        handle = modelHandle(build.block.contentHash, dataflowParallel);
        {
            std::lock_guard registryLock(hotBlocks_->mutex);
            const auto found = hotBlocks_->records.find(handle);
            if (found != hotBlocks_->records.end()) {
                diagnostic = found->second.snapshot.diagnostic;
                return found->second.snapshot.state != HotBlockState::Failed;
            }

            try {
                HotBlockRecord record;
                record.snapshot = {
                    .handle = handle,
                    .state = HotBlockState::Compiling,
                    .instructionCount = build.block.instructionCount,
                    .readsMemory = build.block.readsMemory,
                    .writesMemory = build.block.writesMemory,
                    .dataflowParallel = build.block.dataflowParallel,
                    .threadgroupWidth = build.block.threadgroupWidth,
                    .diagnostic = {},
                };
                hotBlocks_->records.emplace(handle, std::move(record));
            } catch (const std::exception&) {
                diagnostic = "failed to allocate Metal hot-block registry entry";
                return false;
            }
        }

        NSString* source = [NSString stringWithUTF8String:build.block.source.c_str()];
        NSString* functionName = [NSString stringWithUTF8String:build.block.functionName.c_str()];
        if (source == nil || functionName == nil) {
            diagnostic = "failed to materialize Metal hot-block source";
            failHotBlock(hotBlocks_, handle, diagnostic);
            return false;
        }

        auto registry = hotBlocks_;
        id<MTLDevice> compileDevice = device_;
        MTLCompileOptions* options = [[MTLCompileOptions alloc] init];
        [compileDevice newLibraryWithSource:source
                                    options:options
                          completionHandler:^(id<MTLLibrary> library, NSError* libraryError) {
            if (library == nil) {
                failHotBlock(registry, handle,
                             errorText(libraryError,
                                       "Metal hot-block source compilation failed"));
                return;
            }

            id<MTLFunction> function = [library newFunctionWithName:functionName];
            if (function == nil) {
                failHotBlock(registry, handle,
                             "compiled Metal hot-block function was not found");
                return;
            }

            MTLComputePipelineDescriptor* pipelineDescriptor =
                [[MTLComputePipelineDescriptor alloc] init];
            pipelineDescriptor.computeFunction = function;
            pipelineDescriptor.supportIndirectCommandBuffers = YES;
            [compileDevice newComputePipelineStateWithDescriptor:pipelineDescriptor
                                                         options:MTLPipelineOptionNone
                                               completionHandler:^(
                id<MTLComputePipelineState> compiledPipeline,
                MTLComputePipelineReflection* reflection,
                NSError* pipelineError) {
                (void)reflection;
                if (compiledPipeline == nil) {
                    failHotBlock(registry, handle,
                                 errorText(pipelineError,
                                           "Metal hot-block pipeline compilation failed"));
                    return;
                }
                if (!compiledPipeline.supportIndirectCommandBuffers) {
                    failHotBlock(registry, handle,
                                 "Metal hot-block pipeline does not support indirect commands");
                    return;
                }
                completeHotBlock(registry, handle, compiledPipeline);
            }];
        }];
        return true;
    }

    [[nodiscard]] bool indirectCommandLocked(HotBlockRecord& record,
                                             size_t dispatchCapacity,
                                             size_t slotIndex,
                                             id<MTLIndirectCommandBuffer>& output,
                                             std::string& diagnostic) {
        output = nil;
        if (dispatchCapacity == 0 || dispatchCapacity > descriptor_.contextCount ||
            slotIndex >= inFlightSlots_.size()) {
            diagnostic = "invalid Metal XEC indirect dispatch request";
            return false;
        }

        const auto cached = record.indirectCommandsByCapacity.find(dispatchCapacity);
        if (cached != record.indirectCommandsByCapacity.end()) {
            if (slotIndex >= cached->second.bySlot.size()) {
                diagnostic = "Metal XEC cached ICB slot count is inconsistent";
                return false;
            }
            output = cached->second.bySlot[slotIndex];
            return output != nil;
        }

        if (record.pipeline == nil || !record.pipeline.supportIndirectCommandBuffers) {
            diagnostic = "Metal XEC hot-block pipeline cannot be encoded indirectly";
            return false;
        }
        if (record.snapshot.dataflowParallel &&
            (record.snapshot.threadgroupWidth == 0 ||
             record.snapshot.threadgroupWidth > record.pipeline.maxTotalThreadsPerThreadgroup)) {
            diagnostic = "register-dataflow width exceeds Metal pipeline threadgroup capacity";
            return false;
        }

        MTLIndirectCommandBufferDescriptor* descriptor =
            [[MTLIndirectCommandBufferDescriptor alloc] init];
        descriptor.commandTypes = record.snapshot.dataflowParallel
            ? MTLIndirectCommandTypeConcurrentDispatch
            : MTLIndirectCommandTypeConcurrentDispatchThreads;
        descriptor.inheritBuffers = NO;
        descriptor.inheritPipelineState = NO;
        descriptor.maxKernelBufferBindCount = kHotBlockKernelBufferCount;

        ICBSet candidate;
        candidate.dispatchCapacity = dispatchCapacity;
        try {
            candidate.bySlot.reserve(inFlightSlots_.size());
        } catch (const std::exception&) {
            diagnostic = "failed to allocate Metal XEC bucketed ICB registry";
            return false;
        }

        NSUInteger executionWidth = record.pipeline.threadExecutionWidth;
        if (executionWidth == 0) executionWidth = 1;
        executionWidth = std::min(executionWidth,
                                  record.pipeline.maxTotalThreadsPerThreadgroup);
        const NSUInteger serialThreadsPerGroup = std::max<NSUInteger>(
            1, std::min<NSUInteger>(executionWidth,
                                    static_cast<NSUInteger>(dispatchCapacity)));

        for (const auto& slot : inFlightSlots_) {
            id<MTLIndirectCommandBuffer> icb =
                [device_ newIndirectCommandBufferWithDescriptor:descriptor
                                                maxCommandCount:1
                                                        options:0];
            if (icb == nil) {
                diagnostic = "failed to allocate Metal XEC bucketed indirect command buffer";
                return false;
            }
            id<MTLIndirectComputeCommand> command = [icb indirectComputeCommandAtIndex:0];
            if (command == nil) {
                diagnostic = "failed to acquire Metal XEC indirect compute command";
                return false;
            }
            [command setComputePipelineState:record.pipeline];
            [command setKernelBuffer:stateBuffer_ offset:0 atIndex:0];
            [command setKernelBuffer:memoryBuffer_ offset:0 atIndex:1];
            [command setKernelBuffer:slot.contextIndices offset:0 atIndex:2];
            [command setKernelBuffer:slot.batchDescriptor offset:0 atIndex:3];

            if (record.snapshot.dataflowParallel) {
                [command concurrentDispatchThreadgroups:MTLSizeMake(dispatchCapacity, 1, 1)
                                     threadsPerThreadgroup:MTLSizeMake(
                                         record.snapshot.threadgroupWidth, 1, 1)];
            } else {
                [command concurrentDispatchThreads:MTLSizeMake(dispatchCapacity, 1, 1)
                                  threadsPerThreadgroup:MTLSizeMake(
                                      serialThreadsPerGroup, 1, 1)];
            }
            candidate.bySlot.push_back(icb);
        }

        try {
            const auto [inserted, didInsert] = record.indirectCommandsByCapacity.emplace(
                dispatchCapacity, std::move(candidate));
            (void)didInsert;
            if (slotIndex >= inserted->second.bySlot.size()) {
                diagnostic = "Metal XEC bucketed ICB slot count is inconsistent";
                return false;
            }
            output = inserted->second.bySlot[slotIndex];
        } catch (const std::exception&) {
            diagnostic = "failed to retain Metal XEC bucketed ICB set";
            return false;
        }
        return output != nil;
    }

    [[nodiscard]] void* statePointer(size_t contextIndex) const noexcept {
        auto* base = static_cast<std::byte*>(stateBuffer_.contents);
        return base + contextIndex * sizeof(MachineState);
    }

    [[nodiscard]] bool slotCompletedLocked(const InFlightSlot& slot) const {
        if (slot.ticket == 0) return true;
        std::lock_guard completionLock(slot.completion->mutex);
        return slot.completion->completed;
    }

    [[nodiscard]] bool ticketCompletedLocked(uint64_t ticket) const {
        if (ticket == 0) return true;
        if (retiredSubmissions_.find(ticket) != retiredSubmissions_.end()) return true;
        const InFlightSlot* slot = findSlotLocked(ticket);
        return slot != nullptr && slotCompletedLocked(*slot);
    }

    [[nodiscard]] bool hasOutstandingBatchesLocked() const {
        for (const auto& slot : inFlightSlots_) {
            if (slot.ticket != 0 && !slotCompletedLocked(slot)) return true;
        }
        return false;
    }

    [[nodiscard]] size_t inFlightCountLocked() const {
        size_t count = 0;
        for (const auto& slot : inFlightSlots_) {
            if (slot.ticket != 0 && !slotCompletedLocked(slot)) ++count;
        }
        return count;
    }

    [[nodiscard]] bool ensureCPUAccessLocked(std::string& diagnostic) const {
        if (!ready_) {
            diagnostic = diagnostic_;
            return false;
        }
        if (hasOutstandingBatchesLocked()) {
            diagnostic = "CPU access rejected while asynchronous Metal XEC work is in flight";
            return false;
        }
        return true;
    }

    [[nodiscard]] const InFlightSlot* findSlotLocked(uint64_t ticket) const noexcept {
        for (const auto& slot : inFlightSlots_) {
            if (slot.ticket == ticket) return &slot;
        }
        return nullptr;
    }

    void releaseSlotOwnershipLocked(const InFlightSlot& slot) {
        if (slot.ticket == 0) return;
        const auto* batch = static_cast<const XECMetalBatchDescriptor*>(
            slot.batchDescriptor.contents);
        const size_t count = std::min<size_t>(
            batch->submittedContextCount, descriptor_.contextCount);
        const auto* indices = static_cast<const uint32_t*>(slot.contextIndices.contents);
        for (size_t index = 0; index < count; ++index) {
            const uint32_t context = indices[index];
            if (context < contextOwners_.size() && contextOwners_[context] == slot.ticket)
                contextOwners_[context] = 0;
        }
        if (memoryWriterTicket_ == slot.ticket) memoryWriterTicket_ = 0;
    }

    void retireSubmissionLocked(InFlightSlot& slot) {
        if (slot.ticket == 0) return;
        RetiredSubmission retired;
        {
            std::lock_guard completionLock(slot.completion->mutex);
            if (!slot.completion->completed) return;
            retired.diagnostic = slot.completion->diagnostic;
            retired.metrics = slot.completion->metrics;
        }
        releaseSlotOwnershipLocked(slot);
        try {
            retiredSubmissions_[slot.ticket] = std::move(retired);
            retiredSubmissionOrder_.push_back(slot.ticket);
            while (retiredSubmissionOrder_.size() > kMaximumRetiredSubmissions) {
                retiredSubmissions_.erase(retiredSubmissionOrder_.front());
                retiredSubmissionOrder_.pop_front();
            }
        } catch (const std::exception&) {
            // Retired telemetry is bounded best-effort metadata. Ownership has
            // already been released; failure to retain history must not block
            // future guest execution.
        }
        slot.ticket = 0;
    }

    id<MTLDevice> device_ = nil;
    id<MTLCommandQueue> queue_ = nil;
    id<MTLComputePipelineState> pipeline_ = nil;
    SessionDescriptor descriptor_{};
    id<MTLBuffer> programBuffer_ = nil;
    id<MTLBuffer> memoryBuffer_ = nil;
    id<MTLBuffer> stateBuffer_ = nil;
    id<MTLSharedEvent> completionEvent_ = nil;
    std::vector<InFlightSlot> inFlightSlots_;
    std::vector<uint64_t> contextOwners_;
    std::shared_ptr<HotBlockRegistry> hotBlocks_;
    mutable std::unordered_map<uint64_t, RetiredSubmission> retiredSubmissions_;
    mutable std::deque<uint64_t> retiredSubmissionOrder_;
    size_t programInstructions_ = 0;
    uint64_t programGeneration_ = 1;
    uint64_t memoryGeneration_ = 1;
    uint64_t stateGeneration_ = 1;
    uint64_t nextTicket_ = 1;
    uint64_t memoryWriterTicket_ = 0;
    bool programWritesMemory_ = false;
    bool asyncSubmissionReady_ = false;
    mutable std::mutex mutex_;
    std::string diagnostic_;
    bool ready_ = false;
};

}  // namespace

std::unique_ptr<GPUExecutionSession> createGPUExecutionSession(
    const SessionDescriptor& descriptor,
    std::string& diagnostic) {
    diagnostic.clear();
    if (descriptor.maxProgramInstructions == 0) {
        diagnostic = "persistent XEC session requires non-zero program capacity";
        return nullptr;
    }
    if (descriptor.contextCount == 0 ||
        descriptor.contextCount > std::numeric_limits<uint32_t>::max()) {
        diagnostic = "persistent XEC session context count is outside supported limits";
        return nullptr;
    }
    if (descriptor.maxInFlightBatches == 0 ||
        descriptor.maxInFlightBatches > kMaximumInFlightBatches) {
        diagnostic = "persistent XEC session in-flight batch count is outside supported limits";
        return nullptr;
    }

    size_t programBytes = 0;
    size_t stateBytes = 0;
    size_t contextIndexBytes = 0;
    if (!checkedMultiply(descriptor.maxProgramInstructions, sizeof(MicroOp), programBytes) ||
        !checkedMultiply(descriptor.contextCount, sizeof(MachineState), stateBytes) ||
        !checkedMultiply(descriptor.contextCount, sizeof(uint32_t), contextIndexBytes)) {
        diagnostic = "persistent XEC session descriptor overflows size limits";
        return nullptr;
    }

    auto& runtime = sharedRuntime();
    if (!runtime.available()) {
        diagnostic = runtime.diagnostic();
        return nullptr;
    }
    const size_t maxBufferLength = static_cast<size_t>(runtime.device().maxBufferLength);
    if (programBytes > maxBufferLength || stateBytes > maxBufferLength ||
        contextIndexBytes > maxBufferLength || descriptor.guestMemoryBytes > maxBufferLength) {
        diagnostic = "persistent XEC session exceeds Metal device buffer limits";
        return nullptr;
    }

    auto session = std::make_unique<MetalExecutionSession>(runtime, descriptor);
    if (!session->ready()) {
        diagnostic = session->diagnostic();
        return nullptr;
    }
    return session;
}

}  // namespace mosaic::gpuexec
