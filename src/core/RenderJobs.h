#pragma once
#include "Core.h"
#include "HunYinQiDsp.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace qianzou {
// Workers only see the stop flag. Client progress and cancellation callbacks stay on the render thread.
template <typename Work, typename Finished>
void runRenderJobs(const std::vector<uint64_t> &bytes, size_t threads, uint64_t budget,
                   const Cancel &cancel, Work work, Finished finished) {
    std::vector<size_t> pending(bytes.size());
    std::iota(pending.begin(), pending.end(), 0);
    std::stable_sort(pending.begin(), pending.end(), [&](auto a, auto b) { return bytes[a] > bytes[b]; });
    if (!pending.empty() && bytes[pending.front()] > budget)
        throw std::runtime_error("Insufficient memory to process this microphone group. Shorten the take or split the group.");
    std::atomic<bool> stop{false};
    Cancel stopped = [&] { return stop.load(std::memory_order_relaxed); };
    struct Running {
        size_t index;
        std::future<void> result;
    };
    std::vector<Running> running;
    uint64_t available = budget;
    threads = std::max<size_t>(1, threads);
    running.reserve(std::min(threads, bytes.size()));
    using namespace std::chrono_literals;
    try {
        while (!pending.empty() || !running.empty()) {
            if (cancel && cancel()) throw std::runtime_error("Cancelled");
            for (auto it = pending.begin(); it != pending.end() && running.size() < threads;) {
                const auto i = *it;
                if (bytes[i] > available) { ++it; continue; }
                available -= bytes[i];
                running.push_back({i, std::async(std::launch::async, [&, i] { work(i, stopped); })});
                it = pending.erase(it);
            }
            running.front().result.wait_for(10ms);
            for (auto it = running.begin(); it != running.end();) {
                if (it->result.wait_for(0ms) != std::future_status::ready) { ++it; continue; }
                it->result.get();
                available += bytes[it->index];
                finished(it->index);
                it = running.erase(it);
            }
        }
    } catch (...) {
        stop.store(true, std::memory_order_relaxed);
        throw; // The async futures join before the stop flag and borrowed staging paths go out of scope.
    }
}
}
