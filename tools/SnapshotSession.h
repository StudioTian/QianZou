#pragma once
#include "core/Core.h"
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace qianzou::fixture {
inline File vst3Bundle(const String &name) {
    return File::getSpecialLocation(File::currentExecutableFile)
        .getSiblingFile(name + "_artefacts/" QIANZOU_FIXTURE_CONFIG "/VST3/" + name + ".vst3");
}

inline void require(bool ok, const String &message) {
    if (!ok) throw std::runtime_error(message.toStdString());
}

inline std::optional<double> snapshotProgress(double lastProgress, std::pair<int, int> previous,
                                              std::pair<int, int> current, double now) {
    if (previous != current) return now;
    if (now - lastProgress < 120000) return lastProgress;
    return {};
}

#if !JUCE_WINDOWS
inline String snapshotOutputPath(const char *arg) { return String::fromUTF8(arg); }
#endif

enum class Voice { drum, snare, cymbal, tone, clipped };
struct Stem {
    const char *name;
    Voice voice;
    double hz, gain;
    int channels = 1;
};
constexpr Stem stems[]{
    {"Kick In", Voice::drum, 55, .82},       {"Kick Out", Voice::drum, 48, .62},
    {"SN Top", Voice::snare, 194, .73},      {"SnareDown", Voice::snare, 303, .46},
    {"Tom1", Voice::drum, 143, .62},         {"FT", Voice::drum, 83, .65},
    {"OH L", Voice::cymbal, 1320, .43},      {"OH R", Voice::cymbal, 1320, .38},
    {"Room", Voice::snare, 223, .22},        {"Bass DI", Voice::tone, 55, .38},
    {"Bass Amp", Voice::tone, 55.3, .46},    {"Gtr1 L", Voice::tone, 196, .36},
    {"Gtr1 R", Voice::tone, 196, .33},       {"Ldvox", Voice::tone, 246.94, .4},
    {"BV2", Voice::tone, 329.63, .31},       {"Keys Stereo", Voice::tone, 392, .3, 2},
    {"Gtr Overdrive", Voice::clipped, 146.83, 2.6}};
constexpr int trackCount = (int)std::size(stems) + 1;

inline double sample(const Stem &stem, double t, double noise) {
    constexpr double tau = 2 * std::numbers::pi;
    if (std::string_view(stem.name)=="Kick Out") return t<.0023 ? 0. : -.77 * sample(stems[0],t-.0023,noise);
    if (stem.voice == Voice::tone || stem.voice == Voice::clipped) {
        if ((std::string_view(stem.name) == "Ldvox" || std::string_view(stem.name) == "BV2") &&
            std::fmod(t, 3.) > 1.85)
            return 0;
        if(std::string_view(stem.name)=="Ldvox"){
            double pos=std::fmod(t,1.5);
            if(pos>.24&&pos<.35)return .19*std::sin(tau*6900*t)+.12*std::sin(tau*7500*t)+.04*noise;
            if(pos>.84&&pos<.95)return .53*std::sin(tau*68*t)*std::sin(std::numbers::pi*(pos-.84)/.11);
        }
        constexpr double notes[]{1, 1.25, 1.5, 1.125};
        int beat = (int)(t / .75);
        double age = t - beat * .75;
        double phase = tau * stem.hz * notes[beat % 4] * age + .16 * std::sin(tau * 5 * t);
        double envelope = std::min(1., age * 48) * (1 - std::exp(-36 * (.75 - age))) * std::exp(-1.6 * age);
        if(std::string_view(stem.name)=="Ldvox"){
            // A quieter second phrase and a dipped syllable exercise the two gain-riding layers.
            if(t>=3. && t<6.)envelope*=.31;
            if(std::fmod(t,1.5)>.45 && std::fmod(t,1.5)<.7)envelope*=.43;
        }
        return std::clamp(stem.gain * envelope * (std::sin(phase) + .28 * std::sin(2 * phase)), -1., 1.);
    }
    double period = stem.voice == Voice::cymbal ? .25 : .5;
    double age = std::fmod(t + (stem.voice == Voice::snare ? .25 : 0.), period);
    double pitch = tau * (stem.hz * age + 1.5 * (1 - std::exp(-32 * age)));
    double noiseMix = stem.voice == Voice::cymbal ? .87 : stem.voice == Voice::snare ? .67 : .04;
    double velocity = (int)(t / period) % 4 == 0 ? 1. : .76;
    return stem.gain * velocity * std::exp(-15 * age) * std::lerp(std::sin(pitch), noise, noiseMix);
}

inline void writeSession(const File &folder) {
    require(folder.createDirectory().wasOk(), "Cannot create fixture library");
    constexpr int rate = 48000, length = 8 * rate, block = 1024;
    juce::WavAudioFormat wav;
    for (const auto &stem : stems) {
        auto file = folder.getChildFile(String(stem.name) + ".wav");
        std::unique_ptr<juce::OutputStream> out = file.createOutputStream();
        auto options = juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(stem.channels)
                                                       .withBitsPerSample(24);
        require(out != nullptr, "Cannot open " + file.getFileName());
        auto writer = wav.createWriterFor(out, options);
        require(writer != nullptr, "Cannot create " + file.getFileName());
        juce::AudioBuffer<float> audio(stem.channels, block);
        juce::Random random(751);
        for (int start = 0; start < length; start += block) {
            int count = std::min(block, length - start);
            for (int i = 0; i < count; ++i)
                audio.setSample(0, i, (float)sample(stem, (start + i) / (double)rate, 2 * random.nextDouble() - 1));
            if (stem.channels == 2) audio.copyFrom(1, 0, audio, 0, 0, count);
            require(writer->writeFromAudioSampleBuffer(audio, 0, count), "Cannot write " + file.getFileName());
        }
        require(writer->flush(), "Cannot flush " + file.getFileName());
    }
    require(folder.getChildFile("Ldvox.wav").copyFileTo(folder.getChildFile("Vox copy.wav")),
            "Cannot create duplicate vocal");
}
} // namespace qianzou::fixture
