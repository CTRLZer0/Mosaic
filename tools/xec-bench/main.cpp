/*
 * Mosaic — XEC benchmark harness
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: opt-in host benchmark comparing CPU XEC and persistent specialized
 * Metal XEC over identical XIR blocks and context batch sizes.
 * Changelog:
 * - 2026-09-01: benchmark Metal Hot, Dataflow and Stitched with cold/warm preparation cost.
 * - 2026-09-01: report Metal end-to-end, submit, queue and GPU timing separately.
 */
#include <mosaic/exec/XECExecutor.h>
#include <mosaic/gpuexec/GPUExecutionEngine.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
using namespace mosaic::exec;
using namespace mosaic::gpuexec;

struct Distribution {
    double p50 = 0.0;
    double p95 = 0.0;
    double p99 = 0.0;
};

struct MetalDistributions {
    Distribution endToEnd;
    Distribution submission;
    Distribution queue;
    Distribution gpu;
};

struct PreparationTiming {
    uint64_t coldNanoseconds = 0;
    uint64_t warmShapeNanoseconds = 0;
};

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

uint64_t elapsedNanoseconds(Clock::time_point start, Clock::time_point end) {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count());
}

Distribution summarize(std::vector<uint64_t> samples) {
    if (samples.empty()) return {};
    std::sort(samples.begin(), samples.end());
    const auto percentile = [&](double p) {
        const double position = p * static_cast<double>(samples.size() - 1);
        const size_t lower = static_cast<size_t>(position);
        const size_t upper = std::min(lower + 1, samples.size() - 1);
        const double fraction = position - static_cast<double>(lower);
        return static_cast<double>(samples[lower]) * (1.0 - fraction) +
               static_cast<double>(samples[upper]) * fraction;
    };
    return {
        .p50 = percentile(0.50),
        .p95 = percentile(0.95),
        .p99 = percentile(0.99),
    };
}

size_t parseCount(const char* text, size_t fallback) {
    if (text == nullptr || *text == '\0') return fallback;
    char* end = nullptr;
    const unsigned long long value = std::strtoull(text, &end, 10);
    if (end == text || *end != '\0' || value == 0 ||
        value > static_cast<unsigned long long>(std::numeric_limits<size_t>::max())) return fallback;
    return static_cast<size_t>(value);
}

void printResult(const char* tier,
                 size_t batch,
                 const Distribution& total,
                 const Distribution& submission = {},
                 const Distribution& queue = {},
                 const Distribution& gpu = {}) {
    const double perContext = batch == 0 ? 0.0 : total.p50 / static_cast<double>(batch);
    std::cout << std::left << std::setw(18) << tier
              << std::right << std::setw(8) << batch
              << std::setw(13) << std::fixed << std::setprecision(1) << total.p50
              << std::setw(13) << total.p95
              << std::setw(13) << total.p99
              << std::setw(13) << submission.p50
              << std::setw(13) << queue.p50
              << std::setw(13) << gpu.p50
              << std::setw(15) << perContext << '\n';
}

void printPreparation(const char* tier, const PreparationTiming& timing) {
    std::cout << std::left << std::setw(18) << tier
              << " cold=" << std::right << std::setw(12) << timing.coldNanoseconds << " ns";
    if (timing.warmShapeNanoseconds != 0) {
        std::cout << "  warm-shape=" << std::setw(12) << timing.warmShapeNanoseconds << " ns";
        if (timing.coldNanoseconds != 0) {
            const double ratio = static_cast<double>(timing.coldNanoseconds) /
                                 static_cast<double>(timing.warmShapeNanoseconds);
            std::cout << "  reuse=" << std::fixed << std::setprecision(2) << ratio << "x";
        }
    }
    std::cout << '\n';
}

Distribution benchmarkCPU(const XECCompiledProgram& compiled,
                          size_t contexts,
                          size_t warmups,
                          size_t samples) {
    XECCPUExecutor executor;
    std::vector<XECMachineState> states(contexts);
    std::array<std::byte, 1> memory{};
    std::vector<uint64_t> timings;
    timings.reserve(samples);

    const auto runOnce = [&]() {
        for (auto& state : states) state = {};
        const auto start = Clock::now();
        for (auto& state : states) {
            const auto result = executor.execute(
                compiled, memory, state, compiled.instructions.size());
            if (result.status != XECStatus::BudgetExhausted) std::abort();
        }
        return elapsedNanoseconds(start, Clock::now());
    };

    for (size_t i = 0; i < warmups; ++i) (void)runOnce();
    for (size_t i = 0; i < samples; ++i) timings.push_back(runOnce());
    return summarize(std::move(timings));
}

bool waitHotBlock(GPUExecutionSession& session,
                  HotBlockHandle handle,
                  std::string& diagnostic) {
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (Clock::now() < deadline) {
        const auto snapshot = session.hotBlockSnapshot(handle);
        if (snapshot.state == HotBlockState::Ready) return true;
        if (snapshot.state == HotBlockState::Failed) {
            diagnostic = snapshot.diagnostic;
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    diagnostic = "timed out waiting for specialized Metal XEC pipeline";
    return false;
}

bool waitSubmission(GPUExecutionSession& session,
                    SubmissionTicket ticket,
                    std::string& diagnostic) {
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (Clock::now() < deadline) {
        if (session.submissionComplete(ticket)) {
            if (!session.submissionDiagnostic(ticket, diagnostic)) return false;
            return diagnostic.empty();
        }
        std::this_thread::yield();
    }
    diagnostic = "timed out waiting for Metal XEC submission";
    return false;
}

template <typename Prepare>
bool prepareTimed(GPUExecutionSession& session,
                  Prepare&& prepare,
                  HotBlockHandle& handle,
                  uint64_t& elapsed,
                  std::string& diagnostic) {
    handle = 0;
    elapsed = 0;
    const auto start = Clock::now();
    if (!std::forward<Prepare>(prepare)(handle, diagnostic)) return false;
    if (!waitHotBlock(session, handle, diagnostic)) return false;
    elapsed = elapsedNanoseconds(start, Clock::now());
    return true;
}

MetalDistributions benchmarkMetal(GPUExecutionSession& session,
                                  HotBlockHandle handle,
                                  size_t contexts,
                                  size_t warmups,
                                  size_t samples) {
    std::vector<uint32_t> indices(contexts);
    for (size_t i = 0; i < contexts; ++i) indices[i] = static_cast<uint32_t>(i);

    std::vector<uint64_t> total;
    std::vector<uint64_t> submission;
    std::vector<uint64_t> queue;
    std::vector<uint64_t> gpu;
    total.reserve(samples);
    submission.reserve(samples);
    queue.reserve(samples);
    gpu.reserve(samples);

    const auto runOnce = [&](bool collect) {
        SubmissionTicket ticket;
        std::string diagnostic;
        if (!session.submitHotBlock(handle, indices, ticket, diagnostic)) {
            std::cerr << "Metal submit failed: " << diagnostic << '\n';
            std::abort();
        }
        if (!waitSubmission(session, ticket, diagnostic)) {
            std::cerr << "Metal completion failed: " << diagnostic << '\n';
            std::abort();
        }
        SubmissionMetrics metrics{};
        if (!session.submissionMetrics(ticket, metrics)) {
            std::cerr << "Metal submission metrics unavailable\n";
            std::abort();
        }
        if (metrics.submittedContexts != contexts || metrics.dispatchCapacity < contexts) {
            std::cerr << "Metal dispatch geometry mismatch\n";
            std::abort();
        }
        if (!collect) return;
        total.push_back(metrics.endToEndNanoseconds);
        submission.push_back(metrics.submissionNanoseconds);
        if (metrics.queueNanoseconds != 0) queue.push_back(metrics.queueNanoseconds);
        if (metrics.gpuNanoseconds != 0) gpu.push_back(metrics.gpuNanoseconds);
    };

    for (size_t i = 0; i < warmups; ++i) runOnce(false);
    for (size_t i = 0; i < samples; ++i) runOnce(true);

    return {
        .endToEnd = summarize(std::move(total)),
        .submission = summarize(std::move(submission)),
        .queue = summarize(std::move(queue)),
        .gpu = summarize(std::move(gpu)),
    };
}

void benchmarkMetalTier(const char* label,
                        GPUExecutionSession& session,
                        HotBlockHandle handle,
                        const std::array<size_t, 7>& batches,
                        size_t warmups,
                        size_t samples) {
    for (size_t batch : batches) {
        const auto metal = benchmarkMetal(session, handle, batch, warmups, samples);
        printResult(label, batch, metal.endToEnd,
                    metal.submission, metal.queue, metal.gpu);
    }
}

}  // namespace

int main(int argc, char** argv) {
    const size_t samples = argc > 1 ? parseCount(argv[1], 100) : 100;
    const size_t warmups = argc > 2 ? parseCount(argv[2], 20) : 20;
    constexpr size_t kMaximumContexts = 256;
    constexpr std::array<size_t, 7> kBatches = {1, 8, 16, 32, 64, 128, 256};

    const std::array program = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 0x1234),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 0x0101),
        op(XIROpcode::Add, 2, 0, 1),
        op(XIROpcode::BitXor, 3, 2, 1),
        op(XIROpcode::ShiftLeft, 4, 3, 1),
        op(XIROpcode::BitOr, 5, 4, 2),
        op(XIROpcode::Subtract, 6, 5, 1),
        op(XIROpcode::BitAnd, 7, 6, 0),
    };

    XECCompiledProgram compiled;
    std::string diagnostic;
    if (!XECCompiler::compile(program, compiled, diagnostic)) {
        std::cerr << "CPU XEC compile failed: " << diagnostic << '\n';
        return 1;
    }

    std::cout << "Mosaic XEC benchmark (samples=" << samples
              << ", warmups=" << warmups << ")\n";
    std::cout << std::left << std::setw(18) << "tier"
              << std::right << std::setw(8) << "batch"
              << std::setw(13) << "p50 total"
              << std::setw(13) << "p95 total"
              << std::setw(13) << "p99 total"
              << std::setw(13) << "p50 submit"
              << std::setw(13) << "p50 queue"
              << std::setw(13) << "p50 GPU"
              << std::setw(15) << "p50 ns/ctx" << '\n';

    for (size_t batch : kBatches)
        printResult("CPU-superops", batch, benchmarkCPU(compiled, batch, warmups, samples));

    auto engine = GPUExecutionEngine::create();
    const auto capabilities = engine->capabilities();
    if (!capabilities.available || !capabilities.hotBlockCompilation ||
        !capabilities.batchedDispatch) {
        std::cout << "Metal specialized batch path unavailable on this device/build.\n";
        return 0;
    }

    std::cout << "Metal device: " << capabilities.deviceName
              << " | dataflow=" << (capabilities.registerDataflow ? "yes" : "no")
              << " | stitching=" << (capabilities.dynamicFunctions ? "yes" : "no")
              << " | ICB=" << (capabilities.indirectCompute ? "yes" : "no") << '\n';

    auto session = engine->createSession(
        {.maxProgramInstructions = program.size(),
         .guestMemoryBytes = 0,
         .contextCount = kMaximumContexts,
         .maxInFlightBatches = 8},
        diagnostic);
    if (!session) {
        std::cerr << "Metal XEC session creation failed: " << diagnostic << '\n';
        return 2;
    }

    std::cout << "\nPreparation cost\n";
    HotBlockHandle hotHandle = 0;
    PreparationTiming hotPreparation;
    if (!prepareTimed(
            *session,
            [&](HotBlockHandle& handle, std::string& error) {
                return session->prepareHotBlock(program, handle, error);
            },
            hotHandle, hotPreparation.coldNanoseconds, diagnostic)) {
        std::cerr << "Metal hot-block preparation failed: " << diagnostic << '\n';
        return 3;
    }
    printPreparation("Metal-hot", hotPreparation);

    HotBlockHandle dataflowHandle = 0;
    PreparationTiming dataflowPreparation;
    bool dataflowReady = false;
    if (capabilities.registerDataflow) {
        dataflowReady = prepareTimed(
            *session,
            [&](HotBlockHandle& handle, std::string& error) {
                return session->prepareRegisterDataflowBlock(program, handle, error);
            },
            dataflowHandle, dataflowPreparation.coldNanoseconds, diagnostic);
        if (dataflowReady)
            printPreparation("Metal-dataflow", dataflowPreparation);
        else
            std::cout << "Metal-dataflow     unavailable for benchmark block: " << diagnostic << '\n';
    }

    HotBlockHandle stitchedHandle = 0;
    HotBlockHandle warmStitchedHandle = 0;
    PreparationTiming stitchedPreparation;
    bool stitchedReady = false;
    if (capabilities.dynamicFunctions) {
        stitchedReady = prepareTimed(
            *session,
            [&](HotBlockHandle& handle, std::string& error) {
                return session->prepareStitchedBlock(program, handle, error);
            },
            stitchedHandle, stitchedPreparation.coldNanoseconds, diagnostic);
        if (!stitchedReady) {
            std::cerr << "Metal stitched preparation failed despite advertised capability: "
                      << diagnostic << '\n';
            return 4;
        }

        auto sameShapeProgram = program;
        sameShapeProgram[0].immediate = 0x9876543210ULL;
        sameShapeProgram[1].immediate = 0x2222ULL;
        stitchedReady = prepareTimed(
            *session,
            [&](HotBlockHandle& handle, std::string& error) {
                return session->prepareStitchedBlock(sameShapeProgram, handle, error);
            },
            warmStitchedHandle, stitchedPreparation.warmShapeNanoseconds, diagnostic);
        if (!stitchedReady) {
            std::cerr << "Metal stitched same-shape reuse failed: " << diagnostic << '\n';
            return 5;
        }
        if (warmStitchedHandle == stitchedHandle) {
            std::cerr << "Metal stitched content handles unexpectedly alias across operand variants\n";
            return 6;
        }
        printPreparation("Metal-stitched", stitchedPreparation);
    }

    std::cout << "\nExecution latency\n";
    benchmarkMetalTier("Metal-hot", *session, hotHandle, kBatches, warmups, samples);
    if (dataflowReady)
        benchmarkMetalTier("Metal-dataflow", *session, dataflowHandle, kBatches, warmups, samples);
    if (stitchedReady)
        benchmarkMetalTier("Metal-stitched", *session, warmStitchedHandle, kBatches, warmups, samples);

    return 0;
}
