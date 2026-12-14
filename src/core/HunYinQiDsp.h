#pragma once
#include <juce_core/juce_core.h>
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <future>
#include <list>
#include <mutex>

namespace qianzou {
uint64_t availableDspMemory();
inline uint64_t singleDspGroupBudget(uint64_t available) {
    return std::min<uint64_t>(1536ull << 20, available - available / 4);
}
inline uint64_t dspGroupBudget(uint64_t ceiling, uint64_t largestGroup = 0) {
    const auto available = availableDspMemory();
    return std::max(std::min(ceiling, available / 2), std::min(largestGroup, singleDspGroupBudget(available)));
}

class MixerDspJobs {
  public:
    std::mutex mutex;
    std::condition_variable released;
    static inline thread_local MixerDspJobs *current = nullptr;

    bool help(std::unique_lock<std::mutex> &lock) {
        if (ready.empty()) return false;
        auto task = std::move(ready.front());
        ready.pop_front();
        lock.unlock();
        task();
        lock.lock();
        return true;
    }

    template <typename Work> static void forLanes(size_t count, Work work) {
        auto *jobs = current;
        if (!jobs || count < 2) {
            for (size_t i = 0; i < count; ++i) work(i);
            return;
        }

        std::list<std::packaged_task<void()>> batch;
        std::vector<std::future<void>> results;
        for (size_t i = 0; i < count; ++i)
            results.push_back(batch.emplace_back([&, i] { work(i); }).get_future());
        {
            std::unique_lock lock(jobs->mutex);
            jobs->ready.splice(jobs->ready.end(), batch);
            jobs->released.notify_all();
            while (jobs->help(lock)) {}
        }
        // The lane closures borrow the caller's buffers, including when another lane fails.
        for (auto &result : results) result.wait();
        for (auto &result : results) result.get();
    }

  private:
    std::list<std::packaged_task<void()>> ready;
};
}
