#pragma once
#include <juce_core/juce_core.h>

namespace qianzou {
class MixerReadThreads {
  public:
    explicit MixerReadThreads(juce::Thread::Priority p) : priority(p), binding(current, this) {}

    static bool readingAhead() { return current && current->priority == juce::Thread::Priority::high; }

    static inline thread_local const std::function<void(int)> *streamObserver = nullptr;
    static void streamCountChanged(int delta) {
        if (streamObserver) (*streamObserver)(delta);
    }

    static juce::ThreadPool *forRoutes(size_t count, int cpus = cpuCount()) {
        const int helpers = readingAhead() ? 3 : std::clamp(cpus - 2, 0, 3);
        if (!current || count < 64 || !helpers) return nullptr;
        if (!current->pool)
            current->pool = std::make_unique<juce::ThreadPool>(juce::ThreadPoolOptions{}
                .withThreadName("Mixer file reader").withNumberOfThreads(helpers)
                .withDesiredThreadPriority(current->priority));
        return current->pool.get();
    }

  private:
    static int cpuCount() {
        static const int count = juce::SystemStats::getNumCpus();
        return count;
    }
    static inline thread_local MixerReadThreads *current = nullptr;
    juce::Thread::Priority priority;
    std::unique_ptr<juce::ThreadPool> pool;
    juce::ScopedValueSetter<MixerReadThreads *> binding;
};
}
