/*
 * Mosaic — parallel work coordination.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: small bounded worker group for independent runtime tasks.
 * Changelog:
 * - 2026-08-27: initial thread-safe worker implementation.
 */
#pragma once

#include <cstddef>
#include <functional>
#include <memory>

namespace mosaic::core {

/// Executes independent jobs on a bounded set of reusable workers.
/// Submission is thread-safe; destruction waits for accepted jobs.
class WorkGroup {
public:
    explicit WorkGroup(size_t workerCount = 0);
    ~WorkGroup();

    WorkGroup(const WorkGroup&) = delete;
    WorkGroup& operator=(const WorkGroup&) = delete;

    bool submit(std::function<void()> job);
    void wait();
    size_t workerCount() const;

private:
    struct State;
    std::shared_ptr<State> state_;
};

}  // namespace mosaic::core
