#pragma once
#include <juce_core/juce_core.h>

namespace qianzou {
class MixerReadThreads {
  public:
    explicit MixerReadThreads(juce::Thread::Priority p) : priority(p), binding(current, this) {}

    static bool readingAhead() { return current && current->priority == juce::Thread::Priority::high; }

    static juce::ThreadPool *forRoutes(size_t count) {
        static const int background = std::clamp(juce::SystemStats::getNumCpus() - 2, 0, 3);
        const int helpers = readingAhead() ? 3 : background;
        if (!current || count < 64 || !helpers) return nullptr;
        if (!current->pool)
            current->pool = std::make_unique<juce::ThreadPool>(juce::ThreadPoolOptions{}
                .withThreadName("Mixer file reader").withNumberOfThreads(helpers)
                .withDesiredThreadPriority(current->priority));
        return current->pool.get();
    }

  private:
    static inline thread_local MixerReadThreads *current = nullptr;
    juce::Thread::Priority priority;
    std::unique_ptr<juce::ThreadPool> pool;
    juce::ScopedValueSetter<MixerReadThreads *> binding;
};
}
