#pragma once
#include "XiaoGuoQiChuanJieWire.h"
#include <juce_audio_basics/juce_audio_basics.h>

namespace qianzou::filters {
template <class Sample> juce::Array<juce::var> meterSpectrum(Sample sample, double rate, int resolution) {
    constexpr int size = 2048;
    static const auto window = [] {
        std::array<double, size> w{};
        for (int i = 0; i < size; ++i)
            w[i] = .5 - .5 * std::cos(juce::MathConstants<double>::twoPi * i / size);
        return w;
    }();
    juce::Array<juce::var> bands;
    int count = std::clamp(resolution, 3, 12) * 10 + 1;
    for (int k = 0; k < count; ++k) {
        double hz = 20. * std::pow(1000., double(k) / (count - 1));
        double coeff = 2. * std::cos(juce::MathConstants<double>::twoPi * hz / rate), s1 = 0., s2 = 0.;
        for (int i = 0; i < size; ++i) {
            double v = window[i] * sample(i) + coeff * s1 - s2;
            s2 = s1;
            s1 = v;
        }
        bands.add(10. * std::log10(std::max(1.e-14, 16. * (s1 * s1 + s2 * s2 - coeff * s1 * s2) / (size * size))));
    }
    return bands;
}
struct Bell {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1[2]{}, z2[2]{};
    double bandPower = 0, fullPower = 0, level = 1, smoothing = 1, makeup = 0;
    bool match = false;
    int observations = 0;
    void tune(juce::var band, double sr, bool inverse) {
        double w = 2 * juce::MathConstants<double>::pi *
                   std::clamp((double)band.getProperty("hz", 1600.), 20., sr * .48) / sr;
        double a = std::pow(10., std::clamp((double)band["db"], -24., 24.) * (inverse ? -1 : 1) / 40.);
        double alpha = std::sin(w) / (2 * std::clamp((double)band.getProperty("q", .8), .15, 12.)),
               den = 1 + alpha / a;
        b0 = (1 + alpha * a) / den;
        b1 = a1 = -2 * std::cos(w) / den;
        b2 = (1 - alpha * a) / den;
        a2 = (1 - alpha / a) / den;
        level = a * a;
        match = std::abs(level - 1.) > .01 && (bool)band.getProperty("match", true);
        smoothing = -std::expm1(-wire::frames / (sr * .7));
    }
    void apply(juce::AudioBuffer<float> &b, const Bell *reference = nullptr) {
        if (match && reference && observations > 80 && fullPower > 1.e-10 && bandPower > 1.e-12 &&
            reference->fullPower > 1.e-10) {
            // The residual of a bell and its reciprocal isolates the same band at either end.
            double ratio = reference->bandPower * fullPower / (reference->fullPower * bandPower);
            double correction = ratio > 1.07 ? std::clamp(std::sqrt(ratio), 1., 1.6) : 1.;
            makeup += smoothing * ((correction - 1.) * level / (1. - level) - makeup);
        }
        double residual = 0, power = 0;
        for (int c = 0; c < b.getNumChannels(); ++c)
            for (int i = 0; i < b.getNumSamples(); ++i) {
                double x = b.getSample(c, i), y = b0 * x + z1[c];
                z1[c] = b1 * x - a1 * y + z2[c];
                z2[c] = b2 * x - a2 * y;
                if (match) {
                    residual += (x - y) * (x - y);
                    double boosted = reference ? x : y;
                    power += boosted * boosted;
                }
                b.setSample(c, i, (float)(y + (reference && match ? makeup * (x - y) : 0.)));
            }
        if (match) {
            const double count = b.getNumSamples() * b.getNumChannels();
            bandPower += smoothing * (residual / count - bandPower);
            fullPower += smoothing * (power / count - fullPower);
            ++observations;
        }
    }
};
// A 64-sample Blackman-windowed sinc per base-rate period gives a symmetric 64-frame round-trip delay.
struct Fir {
    std::vector<double> h, z[2];
    std::vector<std::vector<double>> phases;
    size_t cursor[2]{};
    void init(int factor) {
        int half = 32 * factor;
        h.resize(2 * half + 1);
        double norm = 0;
        for (int i = -half; i <= half; ++i) {
            double w = juce::MathConstants<double>::pi * i / half,
                   x = juce::MathConstants<double>::pi * i * .94 / factor;
            norm += (h[i + half] = (i ? std::sin(x) / x : 1.) * (.42 + .5 * std::cos(w) + .08 * std::cos(2 * w)));
        }
        for (auto &v : h)
            v /= norm;
        phases.assign(factor, {});
        for (size_t j = 0; j < h.size(); ++j) phases[j % factor].push_back(h[j]);
        for (auto &lane : z) lane.assign(2 * h.size(), 0.);
        cursor[0] = cursor[1] = 0;
    }
    void store(int c, float x) {
        auto &i = cursor[c];
        auto &ring = z[c];
        i = i ? i - 1 : h.size() - 1;
        ring[i] = ring[i + h.size()] = x;
    }
    float phase(int c, int first, int stride) const {
        const auto &taps = stride == 1 ? h : phases[first];
        const auto *samples = z[c].data() + cursor[c];
        double sums[4]{};
        size_t j = 0;
        for (; j + 4 <= taps.size(); j += 4)
            for (int k = 0; k < 4; ++k) sums[k] += taps[j + k] * samples[j + k];
        double result = sums[0] + sums[1] + sums[2] + sums[3];
        for (; j < taps.size(); ++j) result += taps[j] * samples[j];
        return (float)result;
    }
};
} // namespace qianzou::filters
