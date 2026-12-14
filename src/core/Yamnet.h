#pragma once
#include "Core.h"
#include <functional>
#include <span>
namespace qianzou {
struct Activation {
    int rows, cols, channels;
    std::vector<float> data;
};
struct Yamnet {
    struct Layer {
        int kind, input, output, stride;
        std::vector<float> weights, bias;
    };
    std::vector<Layer> layers;
    StringArray classes;
    String fingerprint, status;
    static Yamnet read(const File &, bool officialShape = true);
    static std::shared_ptr<const Yamnet> installed(const Settings &);
    static int patchCount(size_t samples);
    static Activation frontend(std::span<const float> waveform, int patch = 0);
    using Trace = std::function<void(const Activation &)>;
    std::vector<float> predict(Activation patch, const Trace &trace = {}, const Cancel &cancel = {}) const;
};
var heardTypes(const StringArray &classes, std::span<const float> scores);
var cachedSoundAnalysis(const File &, const File &cache, const Yamnet &);
var soundAnalysis(const File &, const File &cache, const Yamnet &, const Cancel &cancel);
void applySoundTypes(Review &, const var &state);
String heardDescription(const Track &);
} // namespace qianzou
