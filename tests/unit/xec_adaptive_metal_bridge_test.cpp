/*
 * Mosaic — XEC adaptive Metal scheduler bridge contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/XECAdaptiveMetalBridge.h>

#include <array>
#include <cassert>

using namespace mosaic::exec;
using namespace mosaic::gpuexec;

namespace {

XIRInstruction op(XIROpcode opcode,
                  uint32_t destination = 0,
                  uint32_t source0 = 0,
                  uint32_t source1 = 0,
                  uint64_t immediate = 0) {
    return {
        .opcode = static_cast<uint32_t>(opcode),
        .destination = destination,
        .source0 = source0,
        .source1 = source1,
        .immediate = immediate,
    };
}

class CompletedSession final : public GPUExecutionSession {
public:
    bool setProgram(std::span<const MicroOp>, std::string&) override { return false; }
    bool writeMemory(size_t, std::span<const std::byte>) override { return false; }
    bool readMemory(size_t, std::span<std::byte>) const override { return false; }
    bool writeState(size_t, const MachineState&) override { return false; }
    bool readState(size_t, MachineState&) const override { return false; }
    bool resetState(size_t) override { return false; }
    RunResult run(size_t, uint64_t) override { return {}; }

    bool prepareHotBlock(std::span<const MicroOp>,
                         HotBlockHandle& handle,
                         std::string& diagnostic) override {
        lastPrepared = XECBackendVariant::MetalHot;
        handle = 21;
        diagnostic.clear();
        return true;
    }

    bool prepareRegisterDataflowBlock(std::span<const MicroOp>,
                                      HotBlockHandle& handle,
                                      std::string& diagnostic) override {
        lastPrepared = XECBackendVariant::MetalDataflow;
        handle = 31;
        diagnostic.clear();
        return true;
    }

    bool prepareStitchedBlock(std::span<const MicroOp>,
                              HotBlockHandle& handle,
                              std::string& diagnostic) override {
        lastPrepared = XECBackendVariant::MetalStitched;
        handle = 41;
        diagnostic.clear();
        return true;
    }

    bool submitHotBlock(HotBlockHandle handle,
                        std::span<const uint32_t> contexts,
                        SubmissionTicket& ticket,
                        std::string& diagnostic) override {
        return submitHotBlockWithBackend(
            handle, contexts, XECSubmissionBackend::ClassicMetal, ticket, diagnostic);
    }

    bool submitHotBlockWithBackend(
        HotBlockHandle handle,
        std::span<const uint32_t> contexts,
        XECSubmissionBackend backend,
        SubmissionTicket& ticket,
        std::string& diagnostic) override {
        if (!xecIsMetalSubmissionBackend(backend)) {
            ticket = {};
            diagnostic = "invalid test submission backend";
            return false;
        }
        lastSubmittedHandle = handle;
        lastSubmittedContexts = contexts.size();
        lastSubmissionBackend = backend;
        ticket = {.value = 7, .contextCount = contexts.size()};
        diagnostic.clear();
        return true;
    }

    bool submissionComplete(SubmissionTicket ticket) const override {
        return ticket.value == 7;
    }

    bool submissionMetrics(SubmissionTicket ticket,
                           SubmissionMetrics& metrics) const override {
        if (!submissionComplete(ticket)) return false;
        metrics = {
            .endToEndNanoseconds = 700,
            .submissionNanoseconds = 70,
            .queueNanoseconds = 80,
            .gpuNanoseconds = 500,
            .submittedContexts = 16,
            .dispatchCapacity = 16,
        };
        return true;
    }

    SessionSnapshot snapshot() const override { return {}; }

    XECBackendVariant lastPrepared = XECBackendVariant::CPU;
    HotBlockHandle lastSubmittedHandle = 0;
    size_t lastSubmittedContexts = 0;
    XECSubmissionBackend lastSubmissionBackend = XECSubmissionBackend::CPU;
};

}  // namespace

int main() {
    Capabilities capabilities;
    capabilities.available = true;
    capabilities.hotBlockCompilation = true;
    capabilities.batchedDispatch = true;
    capabilities.registerDataflow = true;
    capabilities.dynamicFunctions = true;

    MetalRuntimeCapabilities runtimeCapabilities;
    runtimeCapabilities.classicMetalAPI = true;
    runtimeCapabilities.classicXECSubmission = true;
    runtimeCapabilities.metal4API = true;
    runtimeCapabilities.metal4Family = true;
    runtimeCapabilities.metal4GroupedCommit = true;
    runtimeCapabilities.metal4ReusableCommandBuffers = true;
    runtimeCapabilities.metal4ReusableCommandAllocators = true;

    // API/family presence is deliberately not enough to make Metal 4 routable.
    // Real XEC compute transport must be wired first.
    runtimeCapabilities.metal4XECSubmission = false;

    XECMetalVariantState state;
    state.hot = {.handle = 1, .state = HotBlockState::Missing};
    state.dataflow = {
        .handle = 2,
        .state = HotBlockState::Failed,
        .diagnostic = "unsupported dependency graph",
    };
    state.stitched = {.handle = 3, .state = HotBlockState::Ready};

    auto availability = xecMetalVariantAvailability(
        capabilities, runtimeCapabilities, state);
    assert(availability.cpu);
    assert(availability.classicMetal.submission);
    assert(availability.classicMetal.metalHot);
    assert(!availability.classicMetal.metalHotResident);
    assert(!availability.classicMetal.metalDataflow);
    assert(!availability.classicMetal.metalDataflowResident);
    assert(availability.classicMetal.metalStitched);
    assert(availability.classicMetal.metalStitchedResident);
    assert(!availability.metal4.submission);
    assert(!availability.metal4.metalHot);
    assert(!availability.metal4.metalStitched);

    state.stitchedEligible = false;
    availability = xecMetalVariantAvailability(
        capabilities, runtimeCapabilities, state);
    assert(!availability.classicMetal.metalStitched);
    assert(!availability.classicMetal.metalStitchedResident);

    const XECBlockKey block{.guestAddress = 0x9000, .generation = 4};
    const std::array program = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 2),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 3),
        op(XIROpcode::Add, 2, 0, 1),
    };

    XECAdaptiveScheduler routeScheduler({
        .costModel = {
            .explorationAfterExecutions = 1,
            .minimumSamplesForWinner = 1,
            .ewmaWeight = 0.5,
            .minimumSpeedupRatio = 1.05,
        },
    });
    const XECBlockKey routeBlock{.guestAddress = 0x8000, .generation = 1};
    assert(routeScheduler.registerBlock(routeBlock, program));

    XECMetalVariantState routeState;
    routeState.hotEligible = false;
    routeState.dataflowEligible = false;
    routeState.stitchedEligible = true;
    routeState.stitched = {.state = HotBlockState::Missing};

    auto route = xecSelectMetalRoute(
        routeScheduler, routeBlock, 32, 1000,
        capabilities, runtimeCapabilities, routeState);
    assert(route.has_value());
    assert(route->state == XECMetalRouteState::CPUReady);
    assert(route->decision.variant == XECBackendVariant::CPU);
    assert(route->decision.submissionBackend == XECSubmissionBackend::CPU);

    assert(routeScheduler.recordExecution(
        routeBlock,
        {
            .variant = XECBackendVariant::CPU,
            .submissionBackend = XECSubmissionBackend::CPU,
            .contextCount = 32,
            .executedInstructions = 96,
            .readyContexts = 32,
            .resident = true,
            .timing = {.endToEndNanoseconds = 3000},
        }));

    route = xecSelectMetalRoute(
        routeScheduler, routeBlock, 32, 1000,
        capabilities, runtimeCapabilities, routeState);
    assert(route.has_value());
    assert(route->decision.variant == XECBackendVariant::MetalStitched);
    assert(route->decision.submissionBackend == XECSubmissionBackend::ClassicMetal);
    assert(route->decision.probe);
    assert(route->state == XECMetalRouteState::PrepareMetal);
    assert(route->handle == 0);

    CompletedSession session;
    HotBlockHandle preparedHandle = 0;
    std::string diagnostic;
    assert(xecPrepareMetalRoute(
        session, *route, program, preparedHandle, diagnostic));
    assert(preparedHandle == 41);
    assert(session.lastPrepared == XECBackendVariant::MetalStitched);

    routeState.stitched = {.handle = preparedHandle, .state = HotBlockState::Compiling};
    route = xecSelectMetalRoute(
        routeScheduler, routeBlock, 32, 1000,
        capabilities, runtimeCapabilities, routeState);
    assert(route.has_value());
    assert(route->decision.variant == XECBackendVariant::MetalStitched);
    assert(route->state == XECMetalRouteState::AwaitMetal);

    routeState.stitched = {.handle = preparedHandle, .state = HotBlockState::Ready};
    route = xecSelectMetalRoute(
        routeScheduler, routeBlock, 32, 1000,
        capabilities, runtimeCapabilities, routeState);
    assert(route.has_value());
    assert(route->decision.variant == XECBackendVariant::MetalStitched);
    assert(route->state == XECMetalRouteState::MetalReady);
    assert(route->handle == 41);

    const std::array<uint32_t, 2> submitContexts = {0, 3};
    SubmissionTicket submittedTicket;
    assert(xecSubmitMetalRoute(
        session, *route, submitContexts, submittedTicket, diagnostic));
    assert(submittedTicket.value == 7);
    assert(session.lastSubmittedHandle == 41);
    assert(session.lastSubmittedContexts == submitContexts.size());
    assert(session.lastSubmissionBackend == XECSubmissionBackend::ClassicMetal);

    XECMetalRoute invalidCPU;
    invalidCPU.state = XECMetalRouteState::CPUReady;
    invalidCPU.decision.variant = XECBackendVariant::CPU;
    invalidCPU.decision.submissionBackend = XECSubmissionBackend::CPU;
    assert(!xecPrepareMetalRoute(
        session, invalidCPU, program, preparedHandle, diagnostic));
    assert(!xecSubmitMetalRoute(
        session, invalidCPU, submitContexts, submittedTicket, diagnostic));

    XECAdaptiveScheduler scheduler;
    assert(scheduler.registerBlock(block, program));

    const SubmissionMetrics hotMetrics{
        .endToEndNanoseconds = 1000,
        .submissionNanoseconds = 100,
        .queueNanoseconds = 200,
        .gpuNanoseconds = 600,
        .submittedContexts = 32,
        .dispatchCapacity = 32,
    };
    assert(xecRecordMetalSubmission(
        scheduler,
        block,
        XECBackendVariant::MetalHot,
        XECSubmissionBackend::ClassicMetal,
        hotMetrics,
        96,
        8,
        true));

    const auto hotEstimate = scheduler.estimate(
        block, XECBackendVariant::MetalHot,
        XECSubmissionBackend::ClassicMetal, 32);
    assert(hotEstimate.has_value());
    assert(hotEstimate->samples == 1);
    assert(hotEstimate->estimatedBatchNanoseconds == 1000.0);
    assert(hotEstimate->estimatedSubmissionNanoseconds == 100.0);
    assert(hotEstimate->estimatedQueueNanoseconds == 200.0);
    assert(hotEstimate->estimatedGPUNanoseconds == 600.0);

    auto telemetry = scheduler.telemetry(block);
    assert(telemetry.has_value());
    assert(telemetry->executionCount == 1);
    assert(telemetry->metalExecutions == 1);
    assert(telemetry->maximumReadyContexts == 32);
    assert(telemetry->metalProgramResident);

    assert(!xecRecordMetalSubmission(
        scheduler,
        block,
        XECBackendVariant::CPU,
        XECSubmissionBackend::ClassicMetal,
        hotMetrics,
        96,
        32,
        true));

    assert(!xecRecordCompletedMetalSubmission(
        scheduler,
        block,
        XECBackendVariant::MetalStitched,
        XECSubmissionBackend::ClassicMetal,
        session,
        SubmissionTicket{.value = 6, .contextCount = 16},
        48,
        16,
        true));
    assert(xecRecordCompletedMetalSubmission(
        scheduler,
        block,
        XECBackendVariant::MetalStitched,
        XECSubmissionBackend::ClassicMetal,
        session,
        SubmissionTicket{.value = 7, .contextCount = 16},
        48,
        16,
        true));

    const auto stitchedEstimate = scheduler.estimate(
        block, XECBackendVariant::MetalStitched,
        XECSubmissionBackend::ClassicMetal, 16);
    assert(stitchedEstimate.has_value());
    assert(stitchedEstimate->estimatedBatchNanoseconds == 700.0);

    telemetry = scheduler.telemetry(block);
    assert(telemetry.has_value());
    assert(telemetry->executionCount == 2);
    assert(telemetry->metalExecutions == 2);
    return 0;
}
