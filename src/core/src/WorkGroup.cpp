/*
 * Mosaic — parallel work coordination.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded worker implementation used by preparation and runtime code.
 * Changelog:
 * - 2026-08-27: initial thread-safe worker implementation.
 */
#include <mosaic/core/WorkGroup.h>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace mosaic::core {

struct WorkGroup::State {
    explicit State(size_t count) : workerCount(count == 0 ? defaultWorkerCount() : count) {
        workers.reserve(workerCount);
        for (size_t index = 0; index < workerCount; ++index) {
            workers.emplace_back([this] { run(); });
        }
    }

    ~State() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        wake.notify_all();
        for (auto& worker : workers) {
            if (worker.joinable()) worker.join();
        }
    }

    static size_t defaultWorkerCount() {
        const auto hardware = std::thread::hardware_concurrency();
        return std::max<size_t>(1, hardware == 0 ? 2 : hardware);
    }

    void run() {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [this] { return stopping || !jobs.empty(); });
                if (stopping && jobs.empty()) return;
                job = std::move(jobs.front());
                jobs.pop_front();
                ++activeJobs;
            }
            try {
                job();
            } catch (...) {
                // A worker must remain available even when a client task fails.
            }
            {
                std::lock_guard lock(mutex);
                --activeJobs;
                if (jobs.empty() && activeJobs == 0) idle.notify_all();
            }
        }
    }

    const size_t workerCount;
    std::mutex mutex;
    std::condition_variable wake;
    std::condition_variable idle;
    std::deque<std::function<void()>> jobs;
    std::vector<std::thread> workers;
    size_t activeJobs = 0;
    bool stopping = false;
};

WorkGroup::WorkGroup(size_t workerCount)
    : state_(std::make_shared<State>(workerCount)) {}

WorkGroup::~WorkGroup() = default;

bool WorkGroup::submit(std::function<void()> job) {
    if (!job) return false;
    std::lock_guard lock(state_->mutex);
    if (state_->stopping) return false;
    state_->jobs.push_back(std::move(job));
    state_->wake.notify_one();
    return true;
}

void WorkGroup::wait() {
    std::unique_lock lock(state_->mutex);
    state_->idle.wait(lock, [this] {
        return state_->jobs.empty() && state_->activeJobs == 0;
    });
}

size_t WorkGroup::workerCount() const {
    return state_->workerCount;
}

}  // namespace mosaic::core
