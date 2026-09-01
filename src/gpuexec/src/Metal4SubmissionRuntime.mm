/*
 * Mosaic — Metal 4 XEC submission runtime
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: official Metal 4 command queue/buffer/allocator submission ring. This
 * file is compiled only after CMake proves the active Apple SDK declares the
 * Metal 4 interfaces; there is no source-level fallback to Metal 3 types.
 * Changelog:
 * - 2026-09-01: initial reusable allocator/command-buffer ring and grouped commit.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <mosaic/gpuexec/Metal4SubmissionRuntime.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

@interface MosaicXECMetal4Slot : NSObject
@property(nonatomic, strong) id<MTL4CommandAllocator> allocator;
@property(nonatomic, strong) id<MTL4CommandBuffer> commandBuffer;
@property(nonatomic, assign) uint64_t ticket;
@end

@implementation MosaicXECMetal4Slot
@end

namespace mosaic::gpuexec {
namespace {

constexpr size_t kMaximumMetal4SubmissionSlots = 4096;

[[nodiscard]] std::string deviceName(id<MTLDevice> device) {
    if (device == nil || device.name == nil) return {};
    const char* name = device.name.UTF8String;
    return name == nullptr ? std::string{} : std::string(name);
}

class AppleMetal4SubmissionRuntime final : public Metal4SubmissionRuntime {
public:
    explicit AppleMetal4SubmissionRuntime(size_t slotCapacity) {
        if (slotCapacity == 0 || slotCapacity > kMaximumMetal4SubmissionSlots) {
            diagnostic_ = "Metal 4 XEC slot capacity is outside supported limits";
            return;
        }

        device_ = MTLCreateSystemDefaultDevice();
        if (device_ == nil) {
            diagnostic_ = "MTLCreateSystemDefaultDevice returned nil";
            return;
        }
        if (![device_ supportsFamily:MTLGPUFamilyMetal4]) {
            diagnostic_ = "current Metal device does not report MTLGPUFamilyMetal4";
            return;
        }

        queue_ = [device_ newMTL4CommandQueue];
        completionEvent_ = [device_ newSharedEvent];
        if (queue_ == nil || completionEvent_ == nil) {
            diagnostic_ = "failed to create Metal 4 queue or shared completion event";
            return;
        }

        slots_ = [NSMutableArray arrayWithCapacity:slotCapacity];
        for (size_t index = 0; index < slotCapacity; ++index) {
            id<MTL4CommandAllocator> allocator = [device_ newCommandAllocator];
            id<MTL4CommandBuffer> commandBuffer = [device_ newCommandBuffer];
            if (allocator == nil || commandBuffer == nil) {
                [slots_ removeAllObjects];
                diagnostic_ = "failed to allocate Metal 4 command allocator/buffer ring";
                return;
            }
            MosaicXECMetal4Slot* slot = [[MosaicXECMetal4Slot alloc] init];
            slot.allocator = allocator;
            slot.commandBuffer = commandBuffer;
            slot.ticket = 0;
            [slots_ addObject:slot];
        }

        ready_ = slots_.count == slotCapacity;
        if (!ready_) diagnostic_ = "Metal 4 XEC submission ring is incomplete";
    }

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] const std::string& diagnostic() const noexcept { return diagnostic_; }

    [[nodiscard]] Metal4SubmissionSnapshot snapshot() const override {
        std::lock_guard lock(mutex_);
        size_t inFlight = 0;
        for (MosaicXECMetal4Slot* slot in slots_) {
            if (slot.ticket != 0) ++inFlight;
        }
        return {
            .available = ready_,
            .deviceSupportsMetal4 = ready_,
            .reusableCommandBuffers = ready_,
            .reusableCommandAllocators = ready_,
            .groupedCommit = ready_,
            .slotCapacity = static_cast<size_t>(slots_.count),
            .inFlightSlots = inFlight,
            .completedTicket = completionEvent_ == nil ? 0 : completionEvent_.signaledValue,
            .deviceName = deviceName(device_),
        };
    }

    [[nodiscard]] bool submitEmptyGroup(size_t commandBufferCount,
                                        Metal4SubmissionTicket& ticket,
                                        std::string& diagnostic) override {
        std::lock_guard lock(mutex_);
        ticket = {};
        diagnostic.clear();
        if (!ready_) {
            diagnostic = diagnostic_;
            return false;
        }
        if (commandBufferCount == 0 || commandBufferCount > slots_.count) {
            diagnostic = "Metal 4 grouped submission count is outside ring capacity";
            return false;
        }
        if (nextTicket_ == 0 || nextTicket_ == std::numeric_limits<uint64_t>::max()) {
            diagnostic = "Metal 4 submission ticket space exhausted";
            return false;
        }

        retireCompletedLocked();

        std::vector<MosaicXECMetal4Slot*> selected;
        std::vector<id<MTL4CommandBuffer>> commandBuffers;
        try {
            selected.reserve(commandBufferCount);
            commandBuffers.reserve(commandBufferCount);
        } catch (...) {
            diagnostic = "failed to allocate Metal 4 grouped-submit metadata";
            return false;
        }

        for (MosaicXECMetal4Slot* slot in slots_) {
            if (slot.ticket != 0) continue;
            selected.push_back(slot);
            if (selected.size() == commandBufferCount) break;
        }
        if (selected.size() != commandBufferCount) {
            diagnostic = "Metal 4 XEC submission ring has insufficient retired slots";
            return false;
        }

        for (MosaicXECMetal4Slot* slot : selected) {
            [slot.commandBuffer beginCommandBufferWithAllocator:slot.allocator];
            [slot.commandBuffer endCommandBuffer];
            commandBuffers.push_back(slot.commandBuffer);
        }

        const uint64_t ticketValue = nextTicket_++;
        for (MosaicXECMetal4Slot* slot : selected) slot.ticket = ticketValue;

        [queue_ commit:commandBuffers.data() count:commandBuffers.size()];
        [queue_ signalEvent:completionEvent_ value:ticketValue];

        ticket = {
            .value = ticketValue,
            .commandBufferCount = commandBufferCount,
        };
        return true;
    }

    [[nodiscard]] bool complete(Metal4SubmissionTicket ticket) const override {
        if (!ticket || completionEvent_ == nil) return false;
        std::lock_guard lock(mutex_);
        return completionEvent_.signaledValue >= ticket.value;
    }

    void retireCompleted() override {
        std::lock_guard lock(mutex_);
        retireCompletedLocked();
    }

private:
    void retireCompletedLocked() {
        if (completionEvent_ == nil) return;
        const uint64_t completed = completionEvent_.signaledValue;
        for (MosaicXECMetal4Slot* slot in slots_) {
            if (slot.ticket == 0 || slot.ticket > completed) continue;
            [slot.allocator reset];
            slot.ticket = 0;
        }
    }

    id<MTLDevice> device_ = nil;
    id<MTL4CommandQueue> queue_ = nil;
    id<MTLSharedEvent> completionEvent_ = nil;
    NSMutableArray<MosaicXECMetal4Slot*>* slots_ = nil;
    uint64_t nextTicket_ = 1;
    mutable std::mutex mutex_;
    std::string diagnostic_;
    bool ready_ = false;
};

}  // namespace

std::unique_ptr<Metal4SubmissionRuntime> createMetal4SubmissionRuntime(
    size_t slotCapacity,
    std::string& diagnostic) {
    diagnostic.clear();
    try {
        auto runtime = std::make_unique<AppleMetal4SubmissionRuntime>(slotCapacity);
        if (!runtime->ready()) {
            diagnostic = runtime->diagnostic();
            return nullptr;
        }
        return runtime;
    } catch (...) {
        diagnostic = "failed to allocate Metal 4 XEC submission runtime";
        return nullptr;
    }
}

}  // namespace mosaic::gpuexec
