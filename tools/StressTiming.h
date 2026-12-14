#pragma once
#include <juce_core/juce_core.h>
#include <iostream>
#include <algorithm>
#include <array>
#include <cstddef>

namespace qianzou {
struct Limits {
    std::ostream &out = std::cerr;
    bool passed = true;
    void maximum(const juce::String &name, double actual, double limit) {
        if (actual <= limit) return;
        out << "FAIL " << name << "=" << actual << " limit<=" << limit << std::endl;
        passed = false;
    }
    void positive(const juce::String &name, double actual) {
        if (actual > 0) return;
        out << "FAIL " << name << "=" << actual << " limit>0" << std::endl;
        passed = false;
    }
    void minimum(const juce::String &name, double actual, double limit) {
        if (actual >= limit) return;
        out << "FAIL " << name << "=" << actual << " limit>=" << limit << std::endl;
        passed = false;
    }
};

struct StressTiming {
    bool sharedRunner = false;
    bool enforceLimits = true;
    bool within(double wall, double cpu, double limit, double wallBackstop) const {
        return wall <= limit || (sharedRunner && cpu <= limit && wall <= wallBackstop);
    }
};

struct CallbackTiming {
    struct Block { double wallMs{}, cpuMs{}, periodMs{}; };
    static constexpr size_t windowSize = 16;
    static constexpr double target = 1. / 1.5;

    double record(Block b, double clockResolutionMs, double missingMs = 0.) {
        auto cost = b.wallMs / b.periodMs;
        if (cost > worstWall) {
            worstWall = cost;
            worstBlock = count;
        }
        worstCpu = std::max(worstCpu, b.cpuMs / b.periodMs);
        const auto blockWork = work(b, clockResolutionMs);
        worstWork = std::max(worstWork, blockWork);
        totalWall += b.wallMs;
        totalPeriod += b.periodMs - missingMs;
        auto &old = window[count++ % windowSize];
        sum.wallMs += b.wallMs - old.wallMs;
        sum.cpuMs += b.cpuMs - old.cpuMs;
        sum.periodMs += b.periodMs - old.periodMs;
        old = b;
        if (count >= windowSize) worstWindow = std::max(worstWindow, work(sum, clockResolutionMs));
        return blockWork;
    }

    template <class Maximum> void check(StressTiming mode, Maximum maximum) const {
        if (!count || !mode.enforceLimits) return;
        maximum("mean_wall_ratio", totalWall / totalPeriod, target);
        maximum("worst_wall_ratio", worstWall, mode.sharedRunner ? 3. : target);
        if (mode.sharedRunner) {
            maximum("worst_cpu_ratio", worstWork, 1.);
            maximum("worst_16_block_cpu_ratio", worstWindow, target);
        }
    }

    size_t count = 0, worstBlock = 0;
    double worstWall = 0, worstCpu = 0, worstWork = 0, worstWindow = 0, totalWall = 0, totalPeriod = 0;

  private:
    // A quantised CPU clock can charge the previous tick to this measurement.
    static double work(Block b, double resolution) {
        return std::min(b.wallMs, std::max(0., b.cpuMs - resolution)) / b.periodMs;
    }
    std::array<Block, windowSize> window{};
    Block sum;
};
}
