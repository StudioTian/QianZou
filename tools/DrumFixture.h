#pragma once
#include "core/Processing.h"
#include <numbers>
#include <stdexcept>

namespace qianzou::fixture {
struct CloseDrums {
    static constexpr int rate = 48000;
    Session session;
    std::map<String, var> analysis;
    var state = object();
    Audio kick, spill, snare;
    explicit CloseDrums(const Settings &settings, const File &folder) {
        session.source = session.trackRoot = folder;
        if (folder.createDirectory().failed())
            throw std::runtime_error("Cannot create drum fixture");
        for (auto *a : {&kick, &spill, &snare})
            a->assign(1, std::vector<double>(rate * 2));
        for (int i = 0; i < rate * 2; ++i) {
            double t = double(i) / rate, k = std::fmod(t, .5), s = std::fmod(t + .25, .5);
            kick[0][i] = k < .18 ? .75 * std::exp(-36 * k) * std::sin(2 * std::numbers::pi * 73 * k) : 0.;
            snare[0][i] = s < .13 ? .55 * std::exp(-29 * s) *
                                        (std::sin(2 * std::numbers::pi * 1043 * s) +
                                         .22 * std::sin(2 * std::numbers::pi * 2803 * s))
                                  : 0.;
            spill[0][i] = .23 * snare[0][i];
        }
        auto mixture = kick;
        for (size_t i = 0; i < mixture[0].size(); ++i)
            mixture[0][i] += spill[0][i];
        for (auto [name, a] : {std::pair{"Kick.wav", &mixture}, {"Snare.wav", &snare}}) {
            auto file = folder.getChildFile(name);
            std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
            auto format = juce::WavAudioFormat{};
            auto writer = format.createWriterFor(
                stream,
                juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(24));
            juce::AudioBuffer<float> b(1, (int)(*a)[0].size());
            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample(0, i, (float)(*a)[0][i]);
            if (!writer || !writer->writeFromAudioSampleBuffer(b, 0, b.getNumSamples()))
                throw std::runtime_error("Cannot write close mic fixture");
            writer.reset();
            session.tracks.add(name);
            analysis[name] = analyse(file, settings.cache);
        }
        auto opts = object();
        put(opts, "quLouYin", true);
        put(state, "sessionOptions", opts);
    }
};
} // namespace qianzou::fixture
