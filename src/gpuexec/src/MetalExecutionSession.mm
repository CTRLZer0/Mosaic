/*
 * Mosaic — persistent Metal XEC session
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent unified-memory-backed Metal execution session. The legacy
 * XIR interpreter remains as a correctness path; hot XIR blocks can be compiled
 * asynchronously into direct Metal kernels and submitted in non-blocking batches.
 * Changelog:
 * - 2026-09-01: add async hot-block compilation, shared-event completion, and
 *   preallocated multi-context submission ring.
 * - 2026-08-31: initial persistent session implementation.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <mosaic/gpuexec/GPUExecutionEngine.h>
#include <mosaic/gpuexec/MetalHotBlock.h>

#include <mosaic/exec/XIRAnalysis.h>

#include "MetalXIRKernelSource.h"

#include <algorithm>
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
constexpr size_t kMaximumRetiredFailures = 64;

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

struct HotBlockRecord {
    HotBlockSnapshot snapshot;
    id<MTLComputePipelineState> pipeline = nil;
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
}

void completeHotBlock(const std::shared_ptr<HotBlockRegistry>& registry,
                      HotBlockHandle handle,
                      id<MTLComputePipelineState> pipeline) {
    std::lock_guard lock(registry->mutex);
    const auto found = registry->records.find(handle);
    if (found == registry->records.end()) return;
    found->second.pipeline = pipeline;
    found->second.snapshot.state = HotBlockState::Ready;
    found->second.snapshot.diagnostic.clear();
}

struct BatchCompletion {
    mutable std::mutex mutex;
    bool completed = false;
    std::string diagnostic;
};

struct InFlightSlot {
    id<MTLBuffer> contextIndices = nil;
    uint64_t ticket = 0;
    std::shared_ptr<BatchCompletion> completion;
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
        programBuffer_ = [device_ newBufferWithLength:programBytes options:MTLResourceStorageModeShared];
        memoryBuffer_ = [device_ newBufferWithLength:physicalMemoryBytes options:MTLResourceStorageModeShared];
        stateBuffer_ = [device_ newBufferWithLength:stateBytes options:MTLResourceStorageModeShared];
        if (programBuffer_ == nil || memoryBuffer_ == nil || stateBuffer_ == nil) {
            diagnostic_ = "failed to allocate persistent XEC shared buffers";
            return;
        }

        std::memset(programBuffer_.contents, 0, programBytes);
        std::memset(memoryBuffer_.contents, 0, physicalMemoryBytes);
        std::memset(stateBuffer_.contents, 0, stateBytes);

        try {
            contextValidationStamps_.assign(descriptor_.contextCount, 0);
            inFlightSlots_.reserve(descriptor_.maxInFlightBatches);
        } catch (const std::exception&) {
            diagnostic_ = "failed to allocate XEC session metadata";
            return;
        }

        completionEvent_ = [device_ newSharedEvent];
        if (completionEvent_ != nil) {
            bool ringReady = true;
            for (size_t index = 0; index < descriptor_.maxInFlightBatches; ++index) {
                id<MTLBuffer> buffer = [device_ newBufferWithLength:contextIndexBytes
                                                            options:MTLResourceStorageModeShared];
                if (buffer == nil) {
                    ringReady = false;
                    break;
                }
                InFlightSlot slot;
                slot.contextIndices = buffer;
                slot.completion = std::make_shared<BatchCompletion>();
                inFlightSlots_.push_back(std::move(slot));
            }
            asyncSubmissionReady_ = ringReady && inFlightSlots_.size() == descriptor_.maxInFlightBatches;
            if (!asyncSubmissionReady_) inFlightSlots_.clear();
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
        if (!ready_ || hasOutstandingBatchesLocked() || contextIndex >= descriptor_.contextCount) return false;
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
            return {.status = ExecutionStatus::BackendUnavailable, .steps = 0, .diagnostic = diagnostic_};
        }
        if (hasOutstandingBatchesLocked()) {
            return {.status = ExecutionStatus::BackendFailure, .steps = 0, .diagnostic = "asynchronous XEC work is still in flight"};
        }
        if (contextIndex >= descriptor_.contextCount) {
            return {.status = ExecutionStatus::BackendFailure, .steps = 0, .diagnostic = "XEC context index out of range"};
        }
        if (programInstructions_ == 0) {
            return {.status = ExecutionStatus::BackendFailure, .steps = 0, .diagnostic = "XEC session has no program"};
        }

        MachineState before{};
        std::memcpy(&before, statePointer(contextIndex), sizeof(before));
        if (statusFromRaw(before.status) != ExecutionStatus::Running) {
            return {.status = statusFromRaw(before.status), .steps = before.steps, .diagnostic = "XEC context is not runnable"};
        }

        id<MTLCommandBuffer> commandBuffer = [queue_ commandBuffer];
        if (commandBuffer == nil) {
            return {.status = ExecutionStatus::BackendFailure, .steps = before.steps, .diagnostic = "failed to create XEC command buffer"};
        }
        id<MTLComputeCommandEncoder> encoder = [commandBuffer computeCommandEncoder];
        if (encoder == nil) {
            return {.status = ExecutionStatus::BackendFailure, .steps = before.steps, .diagnostic = "failed to create XEC compute encoder"};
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
        [encoder dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        [encoder endEncoding];
        [commandBuffer commit];
        [commandBuffer waitUntilCompleted];

        if (commandBuffer.status != MTLCommandBufferStatusCompleted) {
            return {
                .status = ExecutionStatus::BackendFailure,
                .steps = before.steps,
                .diagnostic = errorText(commandBuffer.error, "persistent XEC Metal command failed"),
            };
        }

        MachineState after{};
        std::memcpy(&after, statePointer(contextIndex), sizeof(after));
        if (programWritesMemory_ && after.steps != before.steps) advanceGeneration(memoryGeneration_);
        if (std::memcmp(&before, &after, sizeof(after)) != 0) advanceGeneration(stateGeneration_);
        return {.status = statusFromRaw(after.status), .steps = after.steps, .diagnostic = {}};
    }

    [[nodiscard]] bool prepareHotBlock(std::span<const MicroOp> program,
                                       HotBlockHandle& handle,
                                       std::string& diagnostic) override {
        diagnostic.clear();
        handle = 0;
        if (!ready_) {
            diagnostic = diagnostic_;
            return false;
        }

        auto build = buildMetalHotBlockSource(program);
        if (!build.succeeded()) {
            diagnostic = build.diagnostic;
            return false;
        }
        handle = build.block.contentHash;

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
                             errorText(libraryError, "Metal hot-block source compilation failed"));
                return;
            }

            id<MTLFunction> function = [library newFunctionWithName:functionName];
            if (function == nil) {
                failHotBlock(registry, handle, "compiled Metal hot-block function was not found");
                return;
            }

            [compileDevice newComputePipelineStateWithFunction:function
                                              completionHandler:^(id<MTLComputePipelineState> compiledPipeline,
                                                                  NSError* pipelineError) {
                if (compiledPipeline == nil) {
                    failHotBlock(registry, handle,
                                 errorText(pipelineError, "Metal hot-block pipeline compilation failed"));
                    return;
                }
                completeHotBlock(registry, handle, compiledPipeline);
            }];
        }];
        return true;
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

        id<MTLComputePipelineState> hotPipeline = nil;
        bool writesMemory = false;
        {
            std::lock_guard registryLock(hotBlocks_->mutex);
            const auto found = hotBlocks_->records.find(handle);
            if (found == hotBlocks_->records.end()) {
                diagnostic = "Metal XEC hot block is not registered";
                return false;
            }
            if (found->second.snapshot.state != HotBlockState::Ready || found->second.pipeline == nil) {
                diagnostic = found->second.snapshot.state == HotBlockState::Failed
                    ? found->second.snapshot.diagnostic
                    : "Metal XEC hot block is still compiling";
                return false;
            }
            hotPipeline = found->second.pipeline;
            writesMemory = found->second.snapshot.writesMemory;
        }

        InFlightSlot* slot = nullptr;
        for (auto& candidate : inFlightSlots_) {
            if (!slotCompletedLocked(candidate)) continue;
            retireFailureLocked(candidate);
            slot = &candidate;
            break;
        }
        if (slot == nullptr) {
            diagnostic = "Metal XEC in-flight batch ring is saturated";
            return false;
        }

        advanceValidationEpochLocked();
        auto* destination = static_cast<uint32_t*>(slot->contextIndices.contents);
        for (size_t index = 0; index < contextIndices.size(); ++index) {
            const uint32_t contextIndex = contextIndices[index];
            if (contextIndex >= descriptor_.contextCount) {
                diagnostic = "Metal XEC batch contains an out-of-range context index";
                return false;
            }
            if (contextValidationStamps_[contextIndex] == contextValidationEpoch_) {
                diagnostic = "Metal XEC batch contains a duplicate writable context";
                return false;
            }
            contextValidationStamps_[contextIndex] = contextValidationEpoch_;
            destination[index] = contextIndex;
        }

        uint64_t ticketValue = nextTicket_;
        if (ticketValue == 0 || ticketValue == std::numeric_limits<uint64_t>::max()) {
            diagnostic = "Metal XEC submission ticket space exhausted";
            return false;
        }
        ++nextTicket_;

        {
            std::lock_guard completionLock(slot->completion->mutex);
            slot->completion->completed = false;
            slot->completion->diagnostic.clear();
        }
        slot->ticket = ticketValue;

        id<MTLCommandBuffer> commandBuffer = [queue_ commandBuffer];
        if (commandBuffer == nil) {
            slot->ticket = 0;
            diagnostic = "failed to allocate Metal XEC batch command buffer";
            return false;
        }
        id<MTLComputeCommandEncoder> encoder = [commandBuffer computeCommandEncoder];
        if (encoder == nil) {
            slot->ticket = 0;
            diagnostic = "failed to allocate Metal XEC batch compute encoder";
            return false;
        }

        const uint32_t submittedContextCount = static_cast<uint32_t>(contextIndices.size());
        const uint32_t stateCapacity = static_cast<uint32_t>(descriptor_.contextCount);
        const uint64_t memorySize = descriptor_.guestMemoryBytes;
        NSUInteger executionWidth = hotPipeline.threadExecutionWidth;
        if (executionWidth == 0) executionWidth = 1;
        executionWidth = std::min(executionWidth, hotPipeline.maxTotalThreadsPerThreadgroup);
        const NSUInteger threadsPerGroup = std::max<NSUInteger>(
            1, std::min<NSUInteger>(executionWidth, static_cast<NSUInteger>(contextIndices.size())));

        [encoder setComputePipelineState:hotPipeline];
        [encoder setBuffer:stateBuffer_ offset:0 atIndex:0];
        [encoder setBuffer:memoryBuffer_ offset:0 atIndex:1];
        [encoder setBuffer:slot->contextIndices offset:0 atIndex:2];
        [encoder setBytes:&submittedContextCount length:sizeof(submittedContextCount) atIndex:3];
        [encoder setBytes:&stateCapacity length:sizeof(stateCapacity) atIndex:4];
        [encoder setBytes:&memorySize length:sizeof(memorySize) atIndex:5];
        [encoder dispatchThreads:MTLSizeMake(contextIndices.size(), 1, 1)
             threadsPerThreadgroup:MTLSizeMake(threadsPerGroup, 1, 1)];
        [encoder endEncoding];
        [commandBuffer encodeSignalEvent:completionEvent_ value:ticketValue];

        auto completion = slot->completion;
        [commandBuffer addCompletedHandler:^(id<MTLCommandBuffer> completedCommandBuffer) {
            std::lock_guard completionLock(completion->mutex);
            completion->completed = true;
            if (completedCommandBuffer.status != MTLCommandBufferStatusCompleted) {
                completion->diagnostic = errorText(
                    completedCommandBuffer.error, "Metal XEC hot-block batch failed");
            }
        }];

        // Generation changes represent scheduled mutation. This is deliberately
        // pessimistic: cache invalidation may happen early, never late.
        advanceGeneration(stateGeneration_);
        if (writesMemory) advanceGeneration(memoryGeneration_);

        [commandBuffer commit];
        ticket = {.value = ticketValue, .contextCount = contextIndices.size()};
        return true;
    }

    [[nodiscard]] bool submissionComplete(SubmissionTicket ticket) const override {
        if (!ticket) return false;
        std::lock_guard lock(mutex_);
        if (completionEvent_ != nil && completionEvent_.signaledValue >= ticket.value) return true;
        if (retiredFailures_.find(ticket.value) != retiredFailures_.end()) return true;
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
        const auto retired = retiredFailures_.find(ticket.value);
        if (retired != retiredFailures_.end()) {
            diagnostic = retired->second;
            return true;
        }
        if (completionEvent_ != nil && completionEvent_.signaledValue >= ticket.value) return true;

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
    [[nodiscard]] void* statePointer(size_t contextIndex) const noexcept {
        auto* base = static_cast<std::byte*>(stateBuffer_.contents);
        return base + contextIndex * sizeof(MachineState);
    }

    [[nodiscard]] bool slotCompletedLocked(const InFlightSlot& slot) const {
        if (slot.ticket == 0) return true;
        if (completionEvent_ != nil && completionEvent_.signaledValue >= slot.ticket) return true;
        std::lock_guard completionLock(slot.completion->mutex);
        return slot.completion->completed;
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

    void retireFailureLocked(InFlightSlot& slot) {
        if (slot.ticket == 0) return;
        std::string failure;
        {
            std::lock_guard completionLock(slot.completion->mutex);
            if (slot.completion->completed) failure = slot.completion->diagnostic;
        }
        if (!failure.empty()) {
            retiredFailures_[slot.ticket] = std::move(failure);
            retiredFailureOrder_.push_back(slot.ticket);
            while (retiredFailureOrder_.size() > kMaximumRetiredFailures) {
                retiredFailures_.erase(retiredFailureOrder_.front());
                retiredFailureOrder_.pop_front();
            }
        }
        slot.ticket = 0;
    }

    void advanceValidationEpochLocked() {
        ++contextValidationEpoch_;
        if (contextValidationEpoch_ != 0) return;
        std::fill(contextValidationStamps_.begin(), contextValidationStamps_.end(), 0);
        contextValidationEpoch_ = 1;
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
    std::vector<uint64_t> contextValidationStamps_;
    std::shared_ptr<HotBlockRegistry> hotBlocks_;
    mutable std::unordered_map<uint64_t, std::string> retiredFailures_;
    mutable std::deque<uint64_t> retiredFailureOrder_;
    size_t programInstructions_ = 0;
    uint64_t programGeneration_ = 1;
    uint64_t memoryGeneration_ = 1;
    uint64_t stateGeneration_ = 1;
    uint64_t nextTicket_ = 1;
    uint64_t contextValidationEpoch_ = 0;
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
