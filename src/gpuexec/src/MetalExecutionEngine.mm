/*
 * Mosaic — GPU dynamic execution engine
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: public-Metal backend for executing Mosaic micro-IR without creating
 * CPU executable memory. This is an experimental correctness-first tier.
 * Changelog:
 * - 2026-08-31: initial Metal compute interpreter and capability probe.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <TargetConditionals.h>

#include <mosaic/gpuexec/GPUExecutionEngine.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace mosaic::gpuexec {
namespace {

static NSString* const kExecutionKernelSource = @R"METAL(
#include <metal_stdlib>
using namespace metal;

struct MicroOp {
    uint opcode;
    uint destination;
    uint source0;
    uint source1;
    ulong immediate;
};

struct MachineState {
    ulong registers[32];
    ulong programCounter;
    ulong steps;
    uint predicate;
    uint status;
};

enum Status : uint {
    StatusRunning = 0,
    StatusHalted = 1,
    StatusBudgetExhausted = 2,
    StatusInvalidOpcode = 3,
    StatusInvalidRegister = 4,
    StatusInvalidMemoryAccess = 5,
    StatusInvalidBranchTarget = 6,
    StatusBackendUnavailable = 7,
    StatusBackendFailure = 8,
};

inline bool valid_register(uint index) {
    return index < 32;
}

inline bool valid_memory_range(ulong address, ulong memorySize) {
    return address <= memorySize && memorySize - address >= 8;
}

inline ulong load_u64(device const uchar* memory, ulong address) {
    ulong value = 0;
    for (uint byteIndex = 0; byteIndex < 8; ++byteIndex) {
        value |= ((ulong)memory[address + byteIndex]) << (byteIndex * 8);
    }
    return value;
}

inline void store_u64(device uchar* memory, ulong address, ulong value) {
    for (uint byteIndex = 0; byteIndex < 8; ++byteIndex) {
        memory[address + byteIndex] = (uchar)((value >> (byteIndex * 8)) & 0xff);
    }
}

kernel void mosaic_execute_ir(device const MicroOp* program [[buffer(0)]],
                              device MachineState* state [[buffer(1)]],
                              device uchar* memory [[buffer(2)]],
                              constant ulong& operationCount [[buffer(3)]],
                              constant ulong& memorySize [[buffer(4)]],
                              constant ulong& instructionBudget [[buffer(5)]],
                              uint gid [[thread_position_in_grid]]) {
    if (gid != 0 || state->status != StatusRunning) return;

    ulong executed = 0;
    while (executed < instructionBudget) {
        const ulong pc = state->programCounter;
        if (pc >= operationCount) {
            state->status = StatusInvalidBranchTarget;
            break;
        }

        const MicroOp op = program[pc];
        state->programCounter = pc + 1;
        ++state->steps;
        ++executed;

        switch (op.opcode) {
            case 0: // Nop
                break;

            case 1: // MoveImmediate
                if (!valid_register(op.destination)) {
                    state->status = StatusInvalidRegister;
                    return;
                }
                state->registers[op.destination] = op.immediate;
                break;

            case 2: // Move
                if (!valid_register(op.destination) || !valid_register(op.source0)) {
                    state->status = StatusInvalidRegister;
                    return;
                }
                state->registers[op.destination] = state->registers[op.source0];
                break;

            case 3: // Add
            case 4: // Subtract
            case 5: // BitAnd
            case 6: // BitOr
            case 7: // BitXor
            case 8: // ShiftLeft
            case 9: // ShiftRight
                if (!valid_register(op.destination) || !valid_register(op.source0) ||
                    !valid_register(op.source1)) {
                    state->status = StatusInvalidRegister;
                    return;
                }
                if (op.opcode == 3)
                    state->registers[op.destination] = state->registers[op.source0] + state->registers[op.source1];
                else if (op.opcode == 4)
                    state->registers[op.destination] = state->registers[op.source0] - state->registers[op.source1];
                else if (op.opcode == 5)
                    state->registers[op.destination] = state->registers[op.source0] & state->registers[op.source1];
                else if (op.opcode == 6)
                    state->registers[op.destination] = state->registers[op.source0] | state->registers[op.source1];
                else if (op.opcode == 7)
                    state->registers[op.destination] = state->registers[op.source0] ^ state->registers[op.source1];
                else if (op.opcode == 8)
                    state->registers[op.destination] = state->registers[op.source0] << (state->registers[op.source1] & 63);
                else
                    state->registers[op.destination] = state->registers[op.source0] >> (state->registers[op.source1] & 63);
                break;

            case 10: { // Load64
                if (!valid_register(op.destination) || !valid_register(op.source0)) {
                    state->status = StatusInvalidRegister;
                    return;
                }
                const ulong address = state->registers[op.source0] + op.immediate;
                if (!valid_memory_range(address, memorySize)) {
                    state->status = StatusInvalidMemoryAccess;
                    return;
                }
                state->registers[op.destination] = load_u64(memory, address);
                break;
            }

            case 11: { // Store64
                if (!valid_register(op.source0) || !valid_register(op.source1)) {
                    state->status = StatusInvalidRegister;
                    return;
                }
                const ulong address = state->registers[op.source0] + op.immediate;
                if (!valid_memory_range(address, memorySize)) {
                    state->status = StatusInvalidMemoryAccess;
                    return;
                }
                store_u64(memory, address, state->registers[op.source1]);
                break;
            }

            case 12: // CompareEqual
                if (!valid_register(op.source0) || !valid_register(op.source1)) {
                    state->status = StatusInvalidRegister;
                    return;
                }
                state->predicate = state->registers[op.source0] == state->registers[op.source1];
                break;

            case 13: // BranchIf
                if (state->predicate != 0) {
                    if (op.immediate >= operationCount) {
                        state->status = StatusInvalidBranchTarget;
                        return;
                    }
                    state->programCounter = op.immediate;
                }
                break;

            case 14: // Halt
                state->status = StatusHalted;
                return;

            default:
                state->status = StatusInvalidOpcode;
                return;
        }
    }

    if (state->status == StatusRunning)
        state->status = StatusBudgetExhausted;
}
)METAL";

ExecutionStatus statusFromRaw(uint32_t value) {
    if (value <= static_cast<uint32_t>(ExecutionStatus::BackendFailure))
        return static_cast<ExecutionStatus>(value);
    return ExecutionStatus::BackendFailure;
}

class MetalGPUExecutionEngine final : public GPUExecutionEngine {
public:
    MetalGPUExecutionEngine() {
        device_ = MTLCreateSystemDefaultDevice();
        if (device_ == nil) {
            initializationError_ = "MTLCreateSystemDefaultDevice returned nil";
            return;
        }

        queue_ = [device_ newCommandQueue];
        if (queue_ == nil) {
            initializationError_ = "failed to create Metal command queue";
            return;
        }

        NSError* error = nil;
        MTLCompileOptions* options = [[MTLCompileOptions alloc] init];
        library_ = [device_ newLibraryWithSource:kExecutionKernelSource options:options error:&error];
        if (library_ == nil) {
            initializationError_ = error.localizedDescription.UTF8String ?: "Metal source compilation failed";
            return;
        }

        id<MTLFunction> function = [library_ newFunctionWithName:@"mosaic_execute_ir"];
        if (function == nil) {
            initializationError_ = "mosaic_execute_ir was not found in the compiled Metal library";
            return;
        }

        pipeline_ = [device_ newComputePipelineStateWithFunction:function error:&error];
        if (pipeline_ == nil) {
            initializationError_ = error.localizedDescription.UTF8String ?: "Metal compute pipeline creation failed";
            return;
        }
    }

    [[nodiscard]] Capabilities capabilities() const override {
        Capabilities result;
        result.available = pipeline_ != nil;
        result.runtimeMetalCompilation = library_ != nil;
        result.sharedStorage = device_ != nil;
        result.threadExecutionWidth = pipeline_ == nil ? 0 : static_cast<uint32_t>(pipeline_.threadExecutionWidth);
        if (device_ != nil && device_.name != nil) result.deviceName = device_.name.UTF8String;

        // Function tables and indirect compute are intentionally left false in
        // tier 0. They become capability bits only once the corresponding fast
        // paths are implemented and validated instead of being inferred from an
        // SDK version.
        result.indirectCompute = false;
        result.dynamicFunctions = false;
        return result;
    }

    [[nodiscard]] RunResult run(const RunRequest& request) override {
        if (pipeline_ == nil || queue_ == nil) {
            return {
                .status = ExecutionStatus::BackendUnavailable,
                .steps = 0,
                .diagnostic = initializationError_.empty() ? "Metal execution backend unavailable" : initializationError_,
            };
        }
        if (request.state == nullptr)
            return {.status = ExecutionStatus::BackendFailure, .steps = 0, .diagnostic = "missing machine state"};
        if (request.program.empty())
            return {.status = ExecutionStatus::BackendFailure, .steps = request.state->steps, .diagnostic = "empty program"};

        const size_t programBytes = request.program.size_bytes();
        const size_t memoryBytes = std::max<size_t>(request.memory.size_bytes(), 1);

        id<MTLBuffer> programBuffer = [device_ newBufferWithBytes:request.program.data()
                                                          length:programBytes
                                                         options:MTLResourceStorageModeShared];
        id<MTLBuffer> stateBuffer = [device_ newBufferWithBytes:request.state
                                                        length:sizeof(MachineState)
                                                       options:MTLResourceStorageModeShared];
        id<MTLBuffer> memoryBuffer = [device_ newBufferWithLength:memoryBytes
                                                          options:MTLResourceStorageModeShared];
        if (programBuffer == nil || stateBuffer == nil || memoryBuffer == nil)
            return {.status = ExecutionStatus::BackendFailure, .steps = request.state->steps, .diagnostic = "failed to allocate shared Metal buffers"};

        if (!request.memory.empty())
            std::memcpy(memoryBuffer.contents, request.memory.data(), request.memory.size_bytes());

        id<MTLCommandBuffer> commandBuffer = [queue_ commandBuffer];
        id<MTLComputeCommandEncoder> encoder = [commandBuffer computeCommandEncoder];
        if (commandBuffer == nil || encoder == nil)
            return {.status = ExecutionStatus::BackendFailure, .steps = request.state->steps, .diagnostic = "failed to create Metal compute command"};

        const uint64_t operationCount = request.program.size();
        const uint64_t guestMemorySize = request.memory.size_bytes();
        const uint64_t instructionBudget = request.instructionBudget;

        [encoder setComputePipelineState:pipeline_];
        [encoder setBuffer:programBuffer offset:0 atIndex:0];
        [encoder setBuffer:stateBuffer offset:0 atIndex:1];
        [encoder setBuffer:memoryBuffer offset:0 atIndex:2];
        [encoder setBytes:&operationCount length:sizeof(operationCount) atIndex:3];
        [encoder setBytes:&guestMemorySize length:sizeof(guestMemorySize) atIndex:4];
        [encoder setBytes:&instructionBudget length:sizeof(instructionBudget) atIndex:5];
        [encoder dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        [encoder endEncoding];
        [commandBuffer commit];
        [commandBuffer waitUntilCompleted];

        if (commandBuffer.status != MTLCommandBufferStatusCompleted) {
            const char* message = commandBuffer.error.localizedDescription.UTF8String;
            return {
                .status = ExecutionStatus::BackendFailure,
                .steps = request.state->steps,
                .diagnostic = message == nullptr ? "Metal command failed" : message,
            };
        }

        std::memcpy(request.state, stateBuffer.contents, sizeof(MachineState));
        if (!request.memory.empty())
            std::memcpy(request.memory.data(), memoryBuffer.contents, request.memory.size_bytes());

        return {
            .status = statusFromRaw(request.state->status),
            .steps = request.state->steps,
            .diagnostic = {},
        };
    }

private:
    id<MTLDevice> device_ = nil;
    id<MTLCommandQueue> queue_ = nil;
    id<MTLLibrary> library_ = nil;
    id<MTLComputePipelineState> pipeline_ = nil;
    std::string initializationError_;
};

}  // namespace

std::unique_ptr<GPUExecutionEngine> GPUExecutionEngine::create() {
    return std::make_unique<MetalGPUExecutionEngine>();
}

}  // namespace mosaic::gpuexec
