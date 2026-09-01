/*
 * Mosaic — persistent Metal XEC session V3
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: hardened Metal 3 execution session for XEC. The session keeps guest
 * state in shared storage, compiles direct hot-block kernels asynchronously,
 * submits reusable bucketed ICBs without CPU waits, and centralizes collision-
 * safe code-cache admission plus in-flight ownership in portable exec modules.
 *
 * This backend intentionally uses documented Metal APIs only. Metal 4 is kept
 * as a separate future backend selected through MTLGPUFamilyMetal4 when built
 * with an SDK that declares the official Metal 4 interfaces.
 *
 * Changelog:
 * - 2026-09-01: reuse core checked arithmetic and Mosaic's process-wide Metal
 *   device; release stitched compiler artifacts with the final session owner.
 * - 2026-09-01: add range-aware memory hazards, backend-safe LRU eviction and
 *   lazy per-slot ICB materialization to bound long-running dynamic workloads.
 * - 2026-09-01: route operand-independent function-stitched pipelines through
 *   the existing V3 admission, ICB, submission-ring and ownership machinery.
 * - 2026-09-01: allow CPU access to disjoint contexts and compatible guest
 *   memory while asynchronous Metal batches are in flight.
 * - 2026-09-01: retire every completed slot before new ownership reservation.
 * - 2026-09-01: replace hash-derived handles with bounded structural admission.
 * - 2026-09-01: replace O(n^2) context checks with XECInFlightOwnership.
 * - 2026-09-01: keep Metal 3 queue timing unset; consume GPU timestamps only
 *   after command-buffer completion as required by Apple's documented contract.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <mach/mach_time.h>

#include <mosaic/gpuexec/GPUExecutionEngine.h>
#include <mosaic/gpuexec/MetalHotBlock.h>
#include <mosaic/gpuexec/MetalStitchCompiler.h>

#include <mosaic/core/CheckedArithmetic.h>
#include <mosaic/exec/XECBatchGeometry.h>
#include <mosaic/exec/XECHotBlockAdmission.h>
#include <mosaic/exec/XECInFlightOwnership.h>
#include <mosaic/exec/XECMemoryHazardTracker.h>
#include <mosaic/exec/XECStitchPlan.h>
#include <mosaic/exec/XIRAnalysis.h>
#include <mosaic/exec/XIRMemoryFootprint.h>
#include <mosaic/graphics/GraphicsBridge.h>

#include "MetalXIRKernelSource.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mosaic::gpuexec {
namespace {

constexpr size_t kMaximumInFlightBatches = 64;
constexpr size_t kMaximumRetiredSubmissions = 256;
constexpr size_t kAbsoluteMaximumHotBlocks = 65'536;
constexpr size_t kAbsoluteMaximumHotBlockInstructions = 16U << 20U;
constexpr NSUInteger kHotBlockKernelBufferCount = 5;

struct alignas(8) XECMetalBatchDescriptor {
    uint32_t submittedContextCount = 0;
    uint32_t stateCapacity = 0;
    uint64_t memorySize = 0;
};

static_assert(sizeof(XECMetalBatchDescriptor) == 16);
static_assert(alignof(XECMetalBatchDescriptor) == 8);

[[nodiscard]] bool memoryRangesOverlap(uint64_t lhsBegin,
                                       uint64_t lhsEnd,
                                       exec::XIRMemoryRange rhs) noexcept {
    return lhsBegin < rhs.end && rhs.begin < lhsEnd;
}

void advanceGeneration(uint64_t& generation) noexcept {
    ++generation;
    if (generation == 0) ++generation;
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
    MetalStitchedHandle stitchedPipelineHandle = 0;
    id<MTLBuffer> stitchedProgramBuffer = nil;
    std::shared_ptr<const exec::XIRMemoryFootprint> memoryFootprint;
    std::unordered_map<size_t, ICBSet> indirectCommandsByCapacity;
};

struct HotBlockRegistry {
    explicit HotBlockRegistry(const SessionDescriptor& descriptor)
        : admission({
              .maxEntries = descriptor.maxHotBlocks,
              .maxResidentInstructions = descriptor.maxResidentHotBlockInstructions,
          }) {}

    mutable std::mutex mutex;
    exec::XECHotBlockAdmissionTable admission;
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
    found->second.stitchedProgramBuffer = nil;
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
    HotBlockHandle hotBlockHandle = 0;
    exec::XECInFlightAccess access{};
    std::shared_ptr<const exec::XIRMemoryFootprint> memoryFootprint;
    std::shared_ptr<BatchCompletion> completion;
};

struct RetiredSubmission {
    std::string diagnostic;
    SubmissionMetrics metrics;
};

class MetalSessionRuntime {
public:
    MetalSessionRuntime() {
        device_ = (__bridge id<MTLDevice>)
            graphics::GraphicsBridge::nativeMetalDevice();
        if (device_ == nil) {
            diagnostic_ = "Mosaic shared Metal device is unavailable";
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
          ownership_(descriptor.contextCount),
          memoryHazards_(descriptor.maxInFlightBatches),
          hotBlocks_(std::make_shared<HotBlockRegistry>(descriptor)) {
        size_t programBytes = 0;
        size_t stateBytes = 0;
        size_t contextIndexBytes = 0;
        if (!core::checkedMultiply(descriptor_.maxProgramInstructions, sizeof(MicroOp), programBytes) ||
            !core::checkedMultiply(descriptor_.contextCount, sizeof(MachineState), stateBytes) ||
            !core::checkedMultiply(descriptor_.contextCount, sizeof(uint32_t), contextIndexBytes)) {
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
            asyncSubmissionReady_ =
                inFlightSlots_.size() == descriptor_.maxInFlightBatches;
        }

        std::string stitchDiagnostic;
        stitchCompiler_ = createMetalStitchCompiler(descriptor_.maxHotBlocks, stitchDiagnostic);
        stitchDiagnostic_ = std::move(stitchDiagnostic);
        ready_ = true;
    }

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] const std::string& diagnostic() const noexcept { return diagnostic_; }

    [[nodiscard]] bool setProgram(std::span<const MicroOp> program,
                                  std::string& diagnostic) override {
        std::lock_guard lock(mutex_);
        diagnostic.clear();
        retireCompletedSubmissionsLocked();
        if (!ensureExclusiveCPUAccessLocked(diagnostic)) return false;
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
        if (!core::checkedMultiply(descriptor_.contextCount, sizeof(MachineState), stateBytes)) {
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
        retireCompletedSubmissionsLocked();
        if (!ready_ ||
            !core::rangeFits(offset, source.size(), descriptor_.guestMemoryBytes) ||
            memoryRangeConflictsOutstandingLocked(offset, source.size(), true)) return false;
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
        if (!ready_ ||
            !core::rangeFits(offset, destination.size(), descriptor_.guestMemoryBytes) ||
            memoryRangeConflictsOutstandingLocked(offset, destination.size(), false)) return false;
        if (!destination.empty()) {
            const auto* source = static_cast<const std::byte*>(memoryBuffer_.contents) + offset;
            std::memcpy(destination.data(), source, destination.size());
        }
        return true;
    }

    [[nodiscard]] bool writeState(size_t contextIndex,
                                  const MachineState& state) override {
        std::lock_guard lock(mutex_);
        retireCompletedSubmissionsLocked();
        if (!ready_ || contextIndex >= descriptor_.contextCount ||
            ownership_.owner(contextIndex) != 0) return false;
        std::memcpy(statePointer(contextIndex), &state, sizeof(state));
        advanceGeneration(stateGeneration_);
        return true;
    }

    [[nodiscard]] bool readState(size_t contextIndex,
                                 MachineState& state) const override {
        std::lock_guard lock(mutex_);
        if (!ready_ || contextIndex >= descriptor_.contextCount ||
            contextHasOutstandingOwnerLocked(contextIndex)) return false;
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

    [[nodiscard]] bool prepareStitchedBlock(std::span<const MicroOp> program,
                                            HotBlockHandle& handle,
                                            std::string& diagnostic) override {
        handle = 0;
        diagnostic.clear();
        if (!ready_) {
            diagnostic = diagnostic_;
            return false;
        }
        if (!stitchCompiler_) {
            diagnostic = stitchDiagnostic_.empty()
                ? "Metal function stitching is unavailable for this session"
                : stitchDiagnostic_;
            return false;
        }

        const auto planned = exec::buildXECStitchPlan(program);
        if (!planned.succeeded()) {
            diagnostic = planned.diagnostic.empty()
                ? "XIR block cannot be represented as a stitched Metal shape"
                : planned.diagnostic;
            return false;
        }

        std::shared_ptr<const exec::XIRMemoryFootprint> footprint;
        try {
            footprint = std::make_shared<const exec::XIRMemoryFootprint>(
                exec::analyzeXIRMemoryFootprint(program));
        } catch (const std::exception&) {
            diagnostic = "failed to allocate stitched XEC memory-footprint metadata";
            return false;
        }

        id<MTLBuffer> descriptorBuffer = [device_ newBufferWithBytes:program.data()
                                                             length:program.size_bytes()
                                                            options:MTLResourceStorageModeShared];
        if (descriptorBuffer == nil) {
            diagnostic = "failed to allocate stitched XEC descriptor buffer";
            return false;
        }

        {
            std::lock_guard sessionLock(mutex_);
            retireCompletedSubmissionsLocked();
            std::lock_guard registryLock(hotBlocks_->mutex);
            exec::XECHotBlockAdmissionResult admission;
            if (!admitHotBlockLocked(planned.plan.contentHash,
                                     exec::XECHotBlockModel::MetalStitched,
                                     program, admission, diagnostic)) {
                return false;
            }
            handle = admission.handle;

            const auto found = hotBlocks_->records.find(handle);
            if (admission.reused()) {
                if (found == hotBlocks_->records.end()) {
                    diagnostic = "Metal XEC stitched admission/registry invariant failed";
                    return false;
                }
                refreshStitchedRecordLocked(found->second);
                diagnostic = found->second.snapshot.diagnostic;
                return found->second.snapshot.state != HotBlockState::Failed;
            }
            if (found != hotBlocks_->records.end()) {
                diagnostic = "Metal XEC stitched handle collision invariant failed";
                (void)hotBlocks_->admission.erase(handle);
                handle = 0;
                return false;
            }

            try {
                HotBlockRecord record;
                record.snapshot = {
                    .handle = handle,
                    .state = HotBlockState::Compiling,
                    .instructionCount = program.size(),
                    .readsMemory = planned.plan.readsMemory,
                    .writesMemory = planned.plan.writesMemory,
                    .dataflowParallel = false,
                    .threadgroupWidth = 1,
                    .diagnostic = {},
                };
                record.stitchedProgramBuffer = descriptorBuffer;
                record.memoryFootprint = footprint;
                hotBlocks_->records.emplace(handle, std::move(record));
            } catch (const std::exception&) {
                (void)hotBlocks_->admission.erase(handle);
                handle = 0;
                diagnostic = "failed to allocate Metal stitched-block registry entry";
                return false;
            }
        }

        MetalStitchedHandle stitchedHandle = 0;
        if (!stitchCompiler_->prepare(program, stitchedHandle, diagnostic) || stitchedHandle == 0) {
            if (diagnostic.empty()) diagnostic = "Metal XEC stitched compilation did not return a handle";
            failHotBlock(hotBlocks_, handle, diagnostic);
            return false;
        }

        {
            std::lock_guard registryLock(hotBlocks_->mutex);
            const auto found = hotBlocks_->records.find(handle);
            if (found == hotBlocks_->records.end()) {
                diagnostic = "Metal XEC stitched registry entry disappeared during compilation";
                return false;
            }
            found->second.stitchedPipelineHandle = stitchedHandle;
            refreshStitchedRecordLocked(found->second);
            diagnostic = found->second.snapshot.diagnostic;
            return found->second.snapshot.state != HotBlockState::Failed;
        }
    }

    [[nodiscard]] HotBlockSnapshot hotBlockSnapshot(HotBlockHandle handle) const override {
        std::lock_guard lock(hotBlocks_->mutex);
        const auto found = hotBlocks_->records.find(handle);
        if (found == hotBlocks_->records.end()) return {.handle = handle};
        refreshStitchedRecordLocked(found->second);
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

        retireCompletedSubmissionsLocked();

        InFlightSlot* slot = nullptr;
        size_t slotIndex = 0;
        for (size_t index = 0; index < inFlightSlots_.size(); ++index) {
            if (inFlightSlots_[index].ticket != 0) continue;
            slot = &inFlightSlots_[index];
            slotIndex = index;
            break;
        }
        if (slot == nullptr) {
            diagnostic = "Metal XEC in-flight batch ring is saturated";
            return false;
        }

        exec::XECInFlightAccess access{};
        std::shared_ptr<const exec::XIRMemoryFootprint> memoryFootprint;
        id<MTLIndirectCommandBuffer> indirectCommandBuffer = nil;
        id<MTLBuffer> stitchedProgramBuffer = nil;
        {
            std::lock_guard registryLock(hotBlocks_->mutex);
            const auto found = hotBlocks_->records.find(handle);
            if (found == hotBlocks_->records.end()) {
                diagnostic = "Metal XEC hot block is not registered";
                return false;
            }
            auto& record = found->second;
            refreshStitchedRecordLocked(record);
            if (record.snapshot.state != HotBlockState::Ready || record.pipeline == nil) {
                diagnostic = record.snapshot.state == HotBlockState::Failed
                    ? record.snapshot.diagnostic
                    : "Metal XEC hot block is still compiling";
                return false;
            }
            if (!record.memoryFootprint) {
                diagnostic = "Metal XEC hot block is missing memory-footprint metadata";
                return false;
            }
            access.readsMemory = record.snapshot.readsMemory;
            access.writesMemory = record.snapshot.writesMemory;
            memoryFootprint = record.memoryFootprint;
            stitchedProgramBuffer = record.stitchedProgramBuffer;
            if (!indirectCommandLocked(record, dispatchCapacity, slotIndex,
                                       indirectCommandBuffer, diagnostic)) return false;
        }

        const uint64_t ticketValue = nextTicket_;
        if (ticketValue == 0 || ticketValue == std::numeric_limits<uint64_t>::max()) {
            diagnostic = "Metal XEC submission ticket space exhausted";
            return false;
        }

        const exec::XECInFlightAccess contextOnlyAccess{};
        if (!ownership_.reserve(ticketValue, contextIndices, contextOnlyAccess, diagnostic))
            return false;
        if (!memoryHazards_.reserve(ticketValue, memoryFootprint, diagnostic)) {
            ownership_.release(ticketValue, contextIndices, contextOnlyAccess);
            return false;
        }
        ++nextTicket_;

        auto* destination = static_cast<uint32_t*>(slot->contextIndices.contents);
        std::copy(contextIndices.begin(), contextIndices.end(), destination);
        auto* batch = static_cast<XECMetalBatchDescriptor*>(slot->batchDescriptor.contents);
        *batch = {
            .submittedContextCount = static_cast<uint32_t>(contextIndices.size()),
            .stateCapacity = static_cast<uint32_t>(descriptor_.contextCount),
            .memorySize = descriptor_.guestMemoryBytes,
        };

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
        slot->hotBlockHandle = handle;
        slot->access = access;
        slot->memoryFootprint = memoryFootprint;

        const uint64_t hostStartTicks = mach_absolute_time();
        id<MTLCommandBuffer> commandBuffer = [queue_ commandBuffer];
        if (commandBuffer == nil) {
            releaseSlotOwnershipLocked(*slot);
            resetSlotMetadataLocked(*slot);
            diagnostic = "failed to allocate Metal XEC batch command buffer";
            return false;
        }
        id<MTLComputeCommandEncoder> encoder = [commandBuffer computeCommandEncoder];
        if (encoder == nil) {
            releaseSlotOwnershipLocked(*slot);
            resetSlotMetadataLocked(*slot);
            diagnostic = "failed to allocate Metal XEC batch compute encoder";
            return false;
        }

        [encoder useResource:stateBuffer_ usage:(MTLResourceUsageRead | MTLResourceUsageWrite)];
        if (access.readsMemory || access.writesMemory) {
            const MTLResourceUsage usage = access.writesMemory
                ? (MTLResourceUsageRead | MTLResourceUsageWrite)
                : MTLResourceUsageRead;
            [encoder useResource:memoryBuffer_ usage:usage];
        }
        [encoder useResource:slot->contextIndices usage:MTLResourceUsageRead];
        [encoder useResource:slot->batchDescriptor usage:MTLResourceUsageRead];
        if (stitchedProgramBuffer != nil)
            [encoder useResource:stitchedProgramBuffer usage:MTLResourceUsageRead];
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
            if (gpuStart > 0.0 && gpuEnd >= gpuStart)
                completion->metrics.gpuNanoseconds = secondsToNanoseconds(gpuEnd - gpuStart);

            if (completedCommandBuffer.status != MTLCommandBufferStatusCompleted) {
                completion->diagnostic = errorText(
                    completedCommandBuffer.error,
                    "Metal XEC indirect hot-block batch failed");
            }
            completion->completed = true;
        }];

        advanceGeneration(stateGeneration_);
        if (access.writesMemory) advanceGeneration(memoryGeneration_);

        [commandBuffer commit];
        const uint64_t hostCommitTicks = mach_absolute_time();
        {
            std::lock_guard completionLock(slot->completion->mutex);
            slot->completion->metrics.submissionNanoseconds = hostTicksToNanoseconds(
                hostCommitTicks - hostStartTicks);
        }
        {
            std::lock_guard registryLock(hotBlocks_->mutex);
            (void)hotBlocks_->admission.touch(handle);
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
            for (auto& [_, record] : hotBlocks_->records) {
                refreshStitchedRecordLocked(record);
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
    [[nodiscard]] bool memoryRangeConflictsOutstandingLocked(
        size_t offset,
        size_t length,
        bool write) const noexcept {
        if (length == 0) return false;
        const uint64_t begin = static_cast<uint64_t>(offset);
        const uint64_t end = begin + static_cast<uint64_t>(length);

        for (const auto& slot : inFlightSlots_) {
            if (slot.ticket == 0 || slotCompletedLocked(slot)) continue;
            const auto& footprint = slot.memoryFootprint;
            if (!footprint) {
                // Missing metadata is never treated as a proof of independence.
                if (write ? (slot.access.readsMemory || slot.access.writesMemory)
                          : slot.access.writesMemory) return true;
                continue;
            }

            if (write) {
                if (footprint->unknownReads || footprint->unknownWrites) return true;
                for (const auto range : footprint->reads)
                    if (memoryRangesOverlap(begin, end, range)) return true;
                for (const auto range : footprint->writes)
                    if (memoryRangesOverlap(begin, end, range)) return true;
            } else {
                if (footprint->unknownWrites) return true;
                for (const auto range : footprint->writes)
                    if (memoryRangesOverlap(begin, end, range)) return true;
            }
        }
        return false;
    }

    void refreshStitchedRecordLocked(HotBlockRecord& record) const {
        if (record.stitchedPipelineHandle == 0 ||
            record.snapshot.state != HotBlockState::Compiling || !stitchCompiler_) return;

        const auto stitched = stitchCompiler_->snapshot(record.stitchedPipelineHandle);
        if (stitched.state == MetalStitchedState::Compiling ||
            stitched.state == MetalStitchedState::Missing) return;
        if (stitched.state == MetalStitchedState::Failed) {
            record.snapshot.state = HotBlockState::Failed;
            record.snapshot.diagnostic = stitched.diagnostic.empty()
                ? "Metal XEC stitched pipeline compilation failed"
                : stitched.diagnostic;
            record.pipeline = nil;
            record.stitchedProgramBuffer = nil;
            record.indirectCommandsByCapacity.clear();
            return;
        }

        void* nativePipeline = stitchCompiler_->nativePipeline(record.stitchedPipelineHandle);
        if (nativePipeline == nullptr) {
            record.snapshot.state = HotBlockState::Failed;
            record.snapshot.diagnostic =
                "Metal XEC stitched compiler reported ready without a pipeline";
            record.stitchedProgramBuffer = nil;
            return;
        }
        id<MTLComputePipelineState> compiledPipeline =
            (__bridge id<MTLComputePipelineState>)nativePipeline;
        if (compiledPipeline.device != device_) {
            record.snapshot.state = HotBlockState::Failed;
            record.snapshot.diagnostic =
                "Metal XEC stitched pipeline belongs to a different Metal device";
            record.stitchedProgramBuffer = nil;
            return;
        }
        if (!compiledPipeline.supportIndirectCommandBuffers) {
            record.snapshot.state = HotBlockState::Failed;
            record.snapshot.diagnostic =
                "Metal XEC stitched pipeline lacks indirect-command support";
            record.stitchedProgramBuffer = nil;
            return;
        }
        record.pipeline = compiledPipeline;
        record.snapshot.state = HotBlockState::Ready;
        record.snapshot.diagnostic.clear();
    }

    [[nodiscard]] bool evictOneHotBlockLocked() {
        std::vector<uint64_t> excluded;
        try {
            excluded.reserve(hotBlocks_->records.size() + inFlightSlots_.size());
            for (auto& [handle, record] : hotBlocks_->records) {
                refreshStitchedRecordLocked(record);
                if (record.snapshot.state == HotBlockState::Compiling)
                    excluded.push_back(handle);
            }
            for (const auto& slot : inFlightSlots_) {
                if (slot.ticket != 0 && !slotCompletedLocked(slot) && slot.hotBlockHandle != 0)
                    excluded.push_back(slot.hotBlockHandle);
            }
        } catch (const std::exception&) {
            return false;
        }

        for (;;) {
            const uint64_t candidate = hotBlocks_->admission.leastRecentlyUsed(excluded);
            if (candidate == 0) return false;
            const auto found = hotBlocks_->records.find(candidate);
            if (found == hotBlocks_->records.end()) {
                (void)hotBlocks_->admission.erase(candidate);
                continue;
            }

            const MetalStitchedHandle stitchedHandle = found->second.stitchedPipelineHandle;
            if (stitchedHandle != 0 && stitchCompiler_) {
                bool sharedByAnotherRecord = false;
                for (const auto& [otherHandle, other] : hotBlocks_->records) {
                    if (otherHandle != candidate &&
                        other.stitchedPipelineHandle == stitchedHandle) {
                        sharedByAnotherRecord = true;
                        break;
                    }
                }
                if (!sharedByAnotherRecord) {
                    const auto stitched = stitchCompiler_->snapshot(stitchedHandle);
                    if (stitched.state != MetalStitchedState::Missing &&
                        !stitchCompiler_->release(stitchedHandle)) {
                        excluded.push_back(candidate);
                        continue;
                    }
                }
            }

            hotBlocks_->records.erase(found);
            return hotBlocks_->admission.erase(candidate);
        }
    }

    [[nodiscard]] bool admitHotBlockLocked(
        uint64_t contentHash,
        exec::XECHotBlockModel model,
        std::span<const MicroOp> program,
        exec::XECHotBlockAdmissionResult& admission,
        std::string& diagnostic) {
        for (size_t attempt = 0; attempt <= descriptor_.maxHotBlocks; ++attempt) {
            admission = hotBlocks_->admission.acquire(contentHash, model, program);
            if (admission.succeeded()) return true;
            if (admission.status != exec::XECHotBlockAdmissionStatus::EntryCapacityExceeded &&
                admission.status != exec::XECHotBlockAdmissionStatus::InstructionBudgetExceeded) {
                break;
            }
            if (!evictOneHotBlockLocked()) break;
        }

        switch (admission.status) {
            case exec::XECHotBlockAdmissionStatus::EntryCapacityExceeded:
                diagnostic = "Metal XEC hot-block cache has no evictable entry capacity";
                break;
            case exec::XECHotBlockAdmissionStatus::InstructionBudgetExceeded:
                diagnostic = "Metal XEC hot-block cache has no evictable instruction budget";
                break;
            case exec::XECHotBlockAdmissionStatus::HandleSpaceExhausted:
                diagnostic = "Metal XEC hot-block handle space exhausted";
                break;
            default:
                diagnostic = "Metal XEC hot-block admission failed";
                break;
        }
        return false;
    }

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

        std::shared_ptr<const exec::XIRMemoryFootprint> footprint;
        try {
            footprint = std::make_shared<const exec::XIRMemoryFootprint>(
                exec::analyzeXIRMemoryFootprint(program));
        } catch (const std::exception&) {
            diagnostic = "failed to allocate Metal hot-block memory-footprint metadata";
            return false;
        }

        const auto model = dataflowParallel
            ? exec::XECHotBlockModel::MetalDataflow
            : exec::XECHotBlockModel::MetalHot;
        {
            std::lock_guard sessionLock(mutex_);
            retireCompletedSubmissionsLocked();
            std::lock_guard registryLock(hotBlocks_->mutex);
            exec::XECHotBlockAdmissionResult admission;
            if (!admitHotBlockLocked(build.block.contentHash, model, program,
                                     admission, diagnostic)) {
                return false;
            }
            handle = admission.handle;

            const auto found = hotBlocks_->records.find(handle);
            if (admission.reused()) {
                if (found == hotBlocks_->records.end()) {
                    diagnostic = "Metal XEC hot-block admission/registry invariant failed";
                    return false;
                }
                diagnostic = found->second.snapshot.diagnostic;
                return found->second.snapshot.state != HotBlockState::Failed;
            }
            if (found != hotBlocks_->records.end()) {
                diagnostic = "Metal XEC hot-block handle collision invariant failed";
                (void)hotBlocks_->admission.erase(handle);
                handle = 0;
                return false;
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
                record.memoryFootprint = footprint;
                hotBlocks_->records.emplace(handle, std::move(record));
            } catch (const std::exception&) {
                (void)hotBlocks_->admission.erase(handle);
                handle = 0;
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

        auto cached = record.indirectCommandsByCapacity.find(dispatchCapacity);
        if (cached == record.indirectCommandsByCapacity.end()) {
            ICBSet candidate;
            candidate.dispatchCapacity = dispatchCapacity;
            try {
                candidate.bySlot.resize(inFlightSlots_.size());
                const auto [inserted, didInsert] = record.indirectCommandsByCapacity.emplace(
                    dispatchCapacity, std::move(candidate));
                (void)didInsert;
                cached = inserted;
            } catch (const std::exception&) {
                diagnostic = "failed to allocate Metal XEC bucketed ICB registry";
                return false;
            }
        }
        if (slotIndex >= cached->second.bySlot.size()) {
            diagnostic = "Metal XEC cached ICB slot count is inconsistent";
            return false;
        }
        if (cached->second.bySlot[slotIndex] != nil) {
            output = cached->second.bySlot[slotIndex];
            return true;
        }

        MTLIndirectCommandBufferDescriptor* descriptor =
            [[MTLIndirectCommandBufferDescriptor alloc] init];
        descriptor.commandTypes = record.snapshot.dataflowParallel
            ? MTLIndirectCommandTypeConcurrentDispatch
            : MTLIndirectCommandTypeConcurrentDispatchThreads;
        descriptor.inheritBuffers = NO;
        descriptor.inheritPipelineState = NO;
        descriptor.maxKernelBufferBindCount = kHotBlockKernelBufferCount;

        NSUInteger executionWidth = record.pipeline.threadExecutionWidth;
        if (executionWidth == 0) executionWidth = 1;
        executionWidth = std::min(executionWidth,
                                  record.pipeline.maxTotalThreadsPerThreadgroup);
        const NSUInteger serialThreadsPerGroup = std::max<NSUInteger>(
            1, std::min<NSUInteger>(executionWidth,
                                    static_cast<NSUInteger>(dispatchCapacity)));

        const auto& slot = inFlightSlots_[slotIndex];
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
        if (record.stitchedProgramBuffer != nil)
            [command setKernelBuffer:record.stitchedProgramBuffer offset:0 atIndex:4];

        if (record.snapshot.dataflowParallel) {
            [command concurrentDispatchThreadgroups:MTLSizeMake(dispatchCapacity, 1, 1)
                                 threadsPerThreadgroup:MTLSizeMake(
                                     record.snapshot.threadgroupWidth, 1, 1)];
        } else {
            [command concurrentDispatchThreads:MTLSizeMake(dispatchCapacity, 1, 1)
                              threadsPerThreadgroup:MTLSizeMake(
                                  serialThreadsPerGroup, 1, 1)];
        }

        cached->second.bySlot[slotIndex] = icb;
        output = icb;
        return true;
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

    [[nodiscard]] bool hasOutstandingBatchesLocked() const {
        for (const auto& slot : inFlightSlots_) {
            if (slot.ticket != 0 && !slotCompletedLocked(slot)) return true;
        }
        return false;
    }

    [[nodiscard]] bool contextHasOutstandingOwnerLocked(size_t contextIndex) const {
        const uint64_t ticket = ownership_.owner(contextIndex);
        if (ticket == 0) return false;
        const InFlightSlot* slot = findSlotLocked(ticket);
        return slot != nullptr && !slotCompletedLocked(*slot);
    }

    [[nodiscard]] size_t inFlightCountLocked() const {
        size_t count = 0;
        for (const auto& slot : inFlightSlots_) {
            if (slot.ticket != 0 && !slotCompletedLocked(slot)) ++count;
        }
        return count;
    }

    [[nodiscard]] bool ensureExclusiveCPUAccessLocked(std::string& diagnostic) const {
        if (!ready_) {
            diagnostic = diagnostic_;
            return false;
        }
        if (ownership_.ownedContextCount() != 0) {
            diagnostic = "exclusive CPU access rejected while asynchronous Metal XEC work is in flight";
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

    [[nodiscard]] std::span<const uint32_t> slotContextsLocked(
        const InFlightSlot& slot) const noexcept {
        const auto* batch = static_cast<const XECMetalBatchDescriptor*>(
            slot.batchDescriptor.contents);
        const size_t count = std::min<size_t>(
            batch->submittedContextCount, descriptor_.contextCount);
        const auto* indices = static_cast<const uint32_t*>(slot.contextIndices.contents);
        return {indices, count};
    }

    void releaseSlotOwnershipLocked(const InFlightSlot& slot) noexcept {
        if (slot.ticket == 0) return;
        ownership_.release(slot.ticket, slotContextsLocked(slot), {});
        memoryHazards_.release(slot.ticket);
    }

    void resetSlotMetadataLocked(InFlightSlot& slot) noexcept {
        slot.ticket = 0;
        slot.hotBlockHandle = 0;
        slot.access = {};
        slot.memoryFootprint.reset();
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
            retiredSubmissionOrder_.push_back(slot.ticket);
            try {
                retiredSubmissions_.insert_or_assign(slot.ticket, std::move(retired));
            } catch (...) {
                retiredSubmissionOrder_.pop_back();
                throw;
            }
            while (retiredSubmissionOrder_.size() > kMaximumRetiredSubmissions) {
                retiredSubmissions_.erase(retiredSubmissionOrder_.front());
                retiredSubmissionOrder_.pop_front();
            }
        } catch (const std::exception&) {
            // Completed telemetry is best-effort only. Ownership was already
            // released, and a history-allocation failure must never stall XEC.
        }
        resetSlotMetadataLocked(slot);
    }

    void retireCompletedSubmissionsLocked() {
        for (auto& slot : inFlightSlots_) {
            if (slot.ticket != 0 && slotCompletedLocked(slot))
                retireSubmissionLocked(slot);
        }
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
    exec::XECInFlightOwnership ownership_;
    exec::XECMemoryHazardTracker memoryHazards_;
    std::shared_ptr<HotBlockRegistry> hotBlocks_;
    std::unique_ptr<MetalStitchCompiler> stitchCompiler_;
    std::string stitchDiagnostic_;
    mutable std::unordered_map<uint64_t, RetiredSubmission> retiredSubmissions_;
    mutable std::deque<uint64_t> retiredSubmissionOrder_;
    size_t programInstructions_ = 0;
    uint64_t programGeneration_ = 1;
    uint64_t memoryGeneration_ = 1;
    uint64_t stateGeneration_ = 1;
    uint64_t nextTicket_ = 1;
    bool programWritesMemory_ = false;
    bool asyncSubmissionReady_ = false;
    mutable std::mutex mutex_;
    std::string diagnostic_;
    bool ready_ = false;
};

}  // namespace

std::unique_ptr<GPUExecutionSession> createGPUExecutionSessionV3(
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
    if (descriptor.maxHotBlocks == 0 || descriptor.maxHotBlocks > kAbsoluteMaximumHotBlocks) {
        diagnostic = "persistent XEC session hot-block count is outside supported limits";
        return nullptr;
    }
    if (descriptor.maxResidentHotBlockInstructions == 0 ||
        descriptor.maxResidentHotBlockInstructions > kAbsoluteMaximumHotBlockInstructions) {
        diagnostic = "persistent XEC session hot-block instruction budget is outside supported limits";
        return nullptr;
    }

    size_t programBytes = 0;
    size_t stateBytes = 0;
    size_t contextIndexBytes = 0;
    if (!core::checkedMultiply(descriptor.maxProgramInstructions, sizeof(MicroOp), programBytes) ||
        !core::checkedMultiply(descriptor.contextCount, sizeof(MachineState), stateBytes) ||
        !core::checkedMultiply(descriptor.contextCount, sizeof(uint32_t), contextIndexBytes)) {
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

    try {
        auto session = std::make_unique<MetalExecutionSession>(runtime, descriptor);
        if (!session->ready()) {
            diagnostic = session->diagnostic();
            return nullptr;
        }
        return session;
    } catch (const std::exception&) {
        diagnostic = "failed to allocate persistent XEC session metadata";
        return nullptr;
    }
}

}  // namespace mosaic::gpuexec
