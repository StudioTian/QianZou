#include "XiaoGuoQiChuanJie.h"
#include <cstddef>
#include "DengHuaQi.h"
#include "Music.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <vector>
#if JUCE_MAC
#include <Accelerate/Accelerate.h>
#endif

namespace qianzou {
namespace {
constexpr double pi = std::numbers::pi, tau = 2 * pi;
using Signal = std::vector<double>;
using Complex = std::complex<double>;
double amp(double db) { return std::pow(10., db / 20); }
size_t frames(double seconds, double rate) { return (size_t)std::max(0., std::round(seconds * rate)); }
double param(const var &v, const char *key, double def, double lo, double hi) {
    double x = v.getProperty(key, def);
    return std::isfinite(x) ? std::clamp(x, lo, hi) : def;
}
struct Biquad {
    double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
    double tick(double x) {
        double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};
void minimum(Signal &s, double rate, double hz, int order, bool high) {
    double k = std::tan(pi * hz / rate);
    if (order % 2) {
        double b = (high ? 1 : k) / (1 + k);
        Biquad f{b, high ? -b : b, 0, (k - 1) / (k + 1), 0};
        for (auto &x : s)
            x = f.tick(x);
    }
    for (int j = 0; j < order / 2; ++j) {
        double q = .5 / std::sin(pi * (2 * j + 1) / (2 * order)), den = 1 + k / q + k * k;
        double b = (high ? 1 : k * k) / den;
        Biquad f{b, (high ? -2 : 2) * b, b, 2 * (k * k - 1) / den, (1 - k / q + k * k) / den};
        for (auto &x : s)
            x = f.tick(x);
    }
}
class FourierTransform {
  public:
    explicit FourierTransform(size_t size)
#if JUCE_MAC
        : order(std::countr_zero(size)), real(size), imag(size), setup(vDSP_create_fftsetupD(order, kFFTRadix2)) {
        if (!setup) throw std::bad_alloc();
    }
    ~FourierTransform() { vDSP_destroy_fftsetupD(setup); }
#else
        : reversed(size), rotations(size - 1) {
        for (size_t i = 1; i < size; ++i) reversed[i] = (reversed[i / 2] / 2) + (i % 2) * (size / 2);
        for (size_t half = 1; half < size; half *= 2) {
            auto step = std::polar(1., -pi / half);
            Complex w = 1.;
            for (size_t j = 0; j < half; ++j, w *= step) rotations[half - 1 + j] = w;
        }
    }
#endif
    FourierTransform(const FourierTransform &) = delete;
    FourierTransform &operator=(const FourierTransform &) = delete;
    void perform(std::vector<Complex> &a, bool inverse) {
        size_t n = a.size();
#if JUCE_MAC
        for (size_t i = 0; i < n; ++i) { real[i] = a[i].real(); imag[i] = a[i].imag(); }
        DSPDoubleSplitComplex data{real.data(), imag.data()};
        vDSP_fft_zipD(setup, &data, 1, order, inverse ? FFT_INVERSE : FFT_FORWARD);
        double scale = inverse ? 1. / n : 1.;
        for (size_t i = 0; i < n; ++i) a[i] = {real[i] * scale, imag[i] * scale};
#else
        for (size_t i = 0; i < n; ++i)
            if (i < reversed[i]) std::swap(a[i], a[reversed[i]]);
        for (size_t half = 1; half < n; half *= 2)
            for (size_t i = 0; i < n; i += 2 * half)
                for (size_t j = 0; j < half; ++j) {
                    auto w = rotations[half - 1 + j];
                    auto x = a[i + j], y = (inverse ? std::conj(w) : w) * a[i + j + half];
                    a[i + j] = x + y;
                    a[i + j + half] = x - y;
                }
        if (inverse) for (auto &x : a) x /= n;
#endif
    }
  private:
#if JUCE_MAC
    vDSP_Length order;
    Signal real, imag;
    FFTSetupD setup;
#else
    std::vector<size_t> reversed;
    std::vector<Complex> rotations;
#endif
};
// Half-block overlap discards both periodic boundaries; real even response has no group delay.
void zeroFilter(Audio &a, double rate, double hz, int order, bool high, bool ultra = false) {
    size_t n = std::bit_ceil((size_t)std::clamp(8 * order * rate / std::max(10., hz), 2048., 262144.));
    Signal response(n);
    for (size_t i = 0; i <= n / 2; ++i) {
        double f = rate * i / n, g;
        if (ultra) {
            double u = std::clamp((f - 20000.) / (std::min(22000., rate * .5) - 20000.), 0., 1.);
            g = .5 + .5 * std::cos(pi * u);
        } else {
            double t = std::tan(pi * std::min(.499999999, f / rate)) / std::tan(pi * hz / rate);
            g = 1 / std::sqrt(1 + std::pow(high ? 1 / std::max(1.e-20, t) : t, 2 * order));
        }
        response[i] = g;
        if (i)
            response[n - i] = g;
    }
    zeroPhaseResponse(a,response);
}
void removeDc(Audio &a, double rate) {
    size_t hop = std::max<size_t>(1, frames(.1, rate));
    for (auto &s : a) {
        Signal power;
        double max = 0;
        for (size_t i = 0; i < s.size(); i += hop) {
            auto end = std::min(s.size(), i + hop);
            double p = std::inner_product(s.begin() + i, s.begin() + end, s.begin() + i, 0.) / (end - i);
            power.push_back(p);
            max = std::max(max, p);
        }
        double total = 0;
        size_t count = 0;
        for (size_t i = 0; i < s.size(); ++i)
            if (power[i / hop] >= std::max(1.e-8, max * .000316228) && s[i] != 0) {
                total += s[i];
                ++count;
            }
        double dc = total / std::max<size_t>(1, count);
        for (auto &x : s)
            if (x != 0)
                x -= dc;
    }
}
Audio commonFormat(const Session &s, const Track &t, double target, const Settings &settings, const Cancel &cancel) {
    double rate = 0;
    auto a = readAudio(s.trackRoot.getChildFile(t.sourceName()), rate);
    if (rate != target)
        a = resample(a, rate, target, cancel);
    if (settings.dcMode != "off" && enabled(t.plan["dc"]))
        removeDc(a, target);
    applyTrackPolarity(a, t, false);
    if (a.size() == 2 && enabled(t.plan["polarity"]))
        for (auto &x : a[1])
            x = -x;
    if (a.size() == 2 && enabled(t.plan["mono"])) {
        for (size_t i = 0; i < a[0].size(); ++i)
            a[0][i] = (a[0][i] + a[1][i]) * .5;
        a.resize(1);
    }
    return a;
}
void correctHum(Audio &a, const Track &t, double target, const Settings &settings) {
    if (enabled(t.plan["hum"]))
        subtractHum(a, target, (int)value(t.plan["hum"])["hz"], settings.humMethod == "notch");
}
void alignMic(Audio &a, const Track &t, double target) {
    if (enabled(t.plan["duiQi"]) && !(bool)value(t.plan["duiQi"])["vocal"])
        applyMicDuiQi(a, target, value(t.plan["duiQi"]), false);
    auto start = std::llround(double(t.plan["timelineStart"]) * target);
    if (start > 0)
        for (auto &lane : a) lane.insert(lane.begin(), size_t(start), 0.);
}
Audio corrected(const Session &s, const Track &t, double target, const Settings &settings, const Cancel &cancel) {
    auto audio = commonFormat(s, t, target, settings, cancel);
    correctHum(audio, t, target, settings);
    alignMic(audio, t, target);
    return audio;
}
void filterDrift(Signal &samples, double rate) {
    if (samples.empty()) return;
    // Two opposite passes give zero phase and a combined -3 dB corner at 2 Hz.
    const double pole = std::tan(pi * 2. / rate) * std::sqrt(std::sqrt(2.) - 1.);
    const double step = 2. * pole / (1. + pole);
    auto pass = [step](auto first, auto last) {
        double baseline = *first;
        for (; first != last; ++first) {
            double difference = *first - baseline;
            baseline += step * difference;
            *first = (1. - step / 2.) * difference;
        }
    };
    pass(samples.begin(), samples.end());
    pass(samples.rbegin(), samples.rend());
}
void scale(Audio &a, double mult) {
    for (auto &s : a)
        for (auto &x : s)
            x *= mult;
}
// Four Hann windows overlap each sample. Power from independent spill guides adds in each bin.
class BleedSpectrum {
  public:
    static constexpr int size = 512, hop = size / 4, bands = size / 2 + 1;
    BleedSpectrum() {
        for (int i = 0; i < size; ++i) window[i] = .5 - .5 * std::cos(tau * i / size);
    }
    void accumulate(double *noise, const Signal &guide, int64_t start) {
        analyse(guide, start);
        for (int i = 0; i < bands; ++i) noise[i] += std::norm(bins[i]);
    }
    void remove(Audio &removed, const Audio &target, int64_t start, const double *noise, double strength) {
        for (size_t c = 0; c < target.size(); ++c) {
            analyse(target[c], start);
            for (int i = 0; i < size; ++i)
                bins[i] *= strength * std::min(.86, noise[std::min(i, size - i)] / (std::norm(bins[i]) + 1.e-18));
            fft.perform(bins, true);
            for (int i = 0; i < size; ++i) {
                auto pos = start + i;
                if (pos >= 0 && pos < int64_t(removed[c].size())) removed[c][pos] += bins[i].real() * window[i] / 1.5;
            }
        }
    }
  private:
    FourierTransform fft{size};
    std::vector<Complex> bins = std::vector<Complex>(size);
    std::array<double, size> window{};
    void analyse(const Signal &signal, int64_t start) {
        for (int i = 0; i < size; ++i) {
            auto pos = start + i;
            bins[i] = pos >= 0 && pos < int64_t(signal.size()) ? window[i] * signal[pos] : 0.;
        }
        fft.perform(bins, false);
    }
};
void subtractBleed(Audio &target, const Audio &removed) {
    for (size_t c = 0; c < target.size(); ++c)
        for (size_t i = 0; i < target[c].size(); ++i) target[c][i] -= removed[c][i];
}
} // namespace
void applyTrackPolarity(Audio &audio, const Track &t, bool invertAtAlign) {
    auto polarity = t.plan["invertTrack"], align = t.plan["duiQi"];
    bool alignInverts = enabled(align) && !(bool)value(align)["vocal"] && (bool)value(align)["invert"];
    bool invert = polarity.isObject() ? enabled(polarity) : alignInverts;
    if (invert != (invertAtAlign && alignInverts))
        for (auto &lane : audio)
            for (auto &x : lane) x = -x;
}
void applyQuLouYin(Audio &target, const Audio &references, double amount) {
    if (amount <= 0 || target.empty() || target.front().empty()) return;
    bool signal = false;
    for (const auto &ref : references)
        signal |= std::any_of(ref.begin(), ref.end(), [](double x) { return x != 0.; });
    if (!signal) return;
    BleedSpectrum spectrum;
    Audio removed(target.size(), Signal(target.front().size()));
    double strength = std::clamp(amount / 100., 0., 1.);
    for (int64_t start = spectrum.hop - spectrum.size; start < int64_t(target.front().size()); start += spectrum.hop) {
        std::array<double, BleedSpectrum::bands> noise{};
        for (const auto &ref : references) spectrum.accumulate(noise.data(), ref, start);
        spectrum.remove(removed, target, start, noise.data(), strength);
    }
    subtractBleed(target, removed);
}
void zeroPhaseResponse(Audio &a, const std::vector<double> &response) {
    size_t n=response.size(),pad=n/4,step=n/2;
    FourierTransform fft(n);
    std::vector<Complex> work(n);
    for (auto &s : a) {
        Signal dest(s.size());
        for (size_t pos = 0; pos < s.size(); pos += step) {
            std::fill(work.begin(), work.end(), Complex{});
            size_t first = pos > pad ? pos - pad : 0, end = std::min(s.size(), pos + n - pad);
            for (size_t j = first; j < end; ++j)
                work[j + pad - pos] = s[j];
            fft.perform(work, false);
            for (size_t j = 0; j < n; ++j)
                work[j] *= response[j];
            fft.perform(work, true);
            for (size_t j = 0; j < std::min(step, s.size() - pos); ++j)
                dest[pos + j] = work[pad + j].real();
        }
        s.swap(dest);
    }
}
Audio readAudio(const File &f, double &rate) {
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(f));
    if (!r || r->numChannels < 1 || r->numChannels > 64 || r->lengthInSamples < 0)
        throw std::runtime_error(("Cannot read " + f.getFullPathName()).toStdString());
    rate = r->sampleRate;
    Audio a(r->numChannels);
    for (auto &channel : a) channel.resize((size_t)r->lengthInSamples);
    constexpr int block = 8192;
    std::vector<std::vector<int>> buf(r->numChannels, std::vector<int>(block));
    std::vector<int *> ptr;
    for (auto &s : buf)
        ptr.push_back(s.data());
    for (size_t i = 0; i < a[0].size(); i += block) {
        int n = (int)std::min<size_t>(block, a[0].size() - i);
        if (!r->read(ptr.data(), (int)a.size(), (juce::int64)i, n, false))
            throw std::runtime_error("Audio read failed");
        for (size_t c = 0; c < a.size(); ++c)
            for (int j = 0; j < n; ++j) {
                double x = r->usesFloatingPointData ? std::bit_cast<float>(buf[c][j]) : buf[c][j] / 2147483648.;
                if (!std::isfinite(x))
                    throw std::runtime_error("Non-finite audio");
                a[c][i + j] = x;
            }
    }
    return a;
}
Audio resampleWindow(const Audio &in, double from, double to, int64_t inputStart, int64_t outputStart, size_t frames,
                     const Cancel &cancel) {
    if (from <= 0 || to <= 0)
        throw std::runtime_error("Invalid sample rate");
    if (from == to || in.empty())
        return in;
    double ratio = to / from, cut = .94 * std::min(1., ratio);
    // Blackman-Harris window, 128 input-side zero crossings; interpolated phases avoid a phase-quantisation spur.
    int radius = (int)std::ceil(128 / std::min(1., ratio)), taps = 2 * radius, phases = 512;
    thread_local double lastRatio = 0;
    thread_local Signal bank;
    if (lastRatio != ratio) {
        bank.resize((phases + 1) * taps);
        for (int p = 0; p <= phases; ++p) {
            double sum = 0;
            for (int j = 0; j < taps; ++j) {
                double t = j - radius + 1 - double(p) / phases, angle = pi * t / radius;
                double window =
                    .35875 + .48829 * std::cos(angle) + .14128 * std::cos(2 * angle) + .01168 * std::cos(3 * angle);
                double w = window * (std::abs(t) < 1.e-12 ? cut : std::sin(pi * t * cut) / (pi * t));
                bank[p * taps + j] = w;
                sum += w;
            }
            for (int j = 0; j < taps; ++j)
                bank[p * taps + j] /= sum;
        }
        lastRatio = ratio;
    }
    Audio out(in.size());
    for (size_t c = 0; c < in.size(); ++c) {
        out[c].resize(frames);
        for (size_t i = 0; i < out[c].size(); ++i) {
            if (i % 8192 == 0 && cancel && cancel()) throw std::runtime_error("Cancelled");
            double pos = (outputStart + int64_t(i)) / ratio;
            auto centre = (int64_t)std::floor(pos);
            double phase = (pos - centre) * phases;
            int p = std::min(phases - 1, (int)phase);
            double frac = phase - p;
            int64_t begin = centre - inputStart - radius + 1;
            int lo = (int)std::max<int64_t>(0, -begin),
                hi = (int)std::min<int64_t>(taps, (int64_t)in[c].size() - begin);
            double a = 0, b = 0;
            auto *row = bank.data() + p * taps;
            for (int j = lo; j < hi; ++j) {
                auto x = in[c][begin + j];
                a += x * row[j];
                b += x * row[j + taps];
            }
            out[c][i] = std::lerp(a, b, frac);
        }
    }
    return out;
}
Audio resample(const Audio &in, double from, double to, const Cancel &cancel) {
    if (from <= 0 || to <= 0) throw std::runtime_error("Invalid sample rate");
    if (from == to || in.empty()) return in;
    return resampleWindow(in, from, to, 0, 0, (size_t)std::llround(in.front().size() * to / from), cancel);
}
void filter(Audio &a, double rate, double hz, int slope, bool high, bool zero) {
    hz = std::clamp(hz, 5., rate * .48);
    int order = std::clamp(slope / 6, 1, 8);
    if (zero)
        zeroFilter(a, rate, hz, order, high);
    else
        for (auto &s : a)
            minimum(s, rate, hz, order, high);
}
void subtractHum(Audio &a, double rate, int hz, bool notch) {
    if (hz != 50 && hz != 60)
        return;
    for (auto &s : a) {
        if (s.empty())
            continue;
        if (notch) {
            for (int h = 1; h <= 4; ++h) {
                double w = tau * hz * h / rate, alpha = std::sin(w) / (hz * h), den = 1 + alpha;
                Biquad f{1 / den, -2 * std::cos(w) / den, 1 / den, -2 * std::cos(w) / den, (1 - alpha) / den};
                for (auto &x : s)
                    x = f.tick(x);
            }
            continue;
        }
        size_t hop = frames(.2, rate), n = s.size();
        if (!hop)
            continue;
        struct Fit {
            std::array<Complex, 4> coeff{};
            double energy = 0;
            size_t centre = 0;
        };
        std::vector<Fit> fits;
        for (size_t i = 0; i + hop <= n; i += hop) {
            Fit f;
            f.centre = i + hop / 2;
            std::array<Complex, 4> osc, step;
            for (int h = 0; h < 4; ++h) {
                double w = -tau * hz * (h + 1) / rate;
                osc[h] = std::polar(1., w * i);
                step[h] = std::polar(1., w);
            }
            for (size_t j = 0; j < hop; ++j) {
                auto x = s[i + j];
                f.energy += x * x / hop;
                for (int h = 0; h < 4; ++h) {
                    f.coeff[h] += x * osc[h];
                    osc[h] *= step[h];
                }
            }
            for (auto &v : f.coeff)
                v *= 2. / hop;
            fits.push_back(f);
        }
        if (fits.empty())
            continue;
        Signal levels;
        for (auto &f : fits)
            levels.push_back(f.energy);
        std::sort(levels.begin(), levels.end());
        double quiet = levels[(levels.size() - 1) / 4] * 1.65 + 1.e-12;
        std::erase_if(fits, [&](auto &f) { return f.energy > quiet; });
        if (fits.empty())
            continue;
        size_t right = 0;
        Signal correction(hop);
        std::array<Complex, 4> osc, step;
        for (int h = 0; h < 4; ++h) {
            osc[h] = 1;
            step[h] = std::polar(1., tau * hz * (h + 1) / rate);
        }
        for (size_t pos = 0; pos < n; pos += hop) {
            auto count = std::min(hop, n - pos);
            double diff = 0;
            for (size_t j = 0; j < count; ++j) {
                size_t i = pos + j;
                while (right + 1 < fits.size() && fits[right].centre < i)
                    ++right;
                auto &b = fits[right], &l = fits[right ? right - 1 : 0];
                double mix =
                    b.centre == l.centre ? 0. : std::clamp((double(i) - l.centre) / (b.centre - l.centre), 0., 1.);
                double noise = 0;
                for (int h = 0; h < 4; ++h) {
                    noise += ((l.coeff[h] + mix * (b.coeff[h] - l.coeff[h])) * osc[h]).real();
                    osc[h] *= step[h];
                }
                correction[j] = noise;
                diff += noise * (noise - 2 * s[i]);
            }
            if (diff < 0)
                for (size_t j = 0; j < count; ++j)
                    s[pos + j] -= correction[j];
        }
    }
}
void applyDrumSidechain(Audio &audio, const Audio &key, double rate, double spill, double floorDb,
                        double rangeDb, bool snare, double releaseMs, const var &groupHits) {
    if (audio.empty() || key.empty() || spill <= 0 || rangeDb <= 0) return;
    auto n = std::min(audio.front().size(), key.front().size());
    auto hop = std::max<size_t>(1, frames(.003, rate));
    double floor = amp(std::clamp(floorDb, -90., -12.)), minGain = amp(-rangeDb);
    double gain = 1., lowGain = 1., pole = std::exp(-tau * 115. / rate);
    std::vector<double> lows(audio.size());
    size_t protectUntil = 0;
    int hit = 0;
    auto hold = frames(.001 * std::clamp(releaseMs, 20., 500.), rate);
    for (size_t i = 0; i < n; i += hop) {
        auto end = std::min(n, i + hop);
        double targetPeak = 0, keyPeak = 0;
        for (size_t j = i; j < end; ++j) {
            for (auto &c : key) keyPeak = std::max(keyPeak, std::abs(c[j]));
            for (auto &c : audio) targetPeak = std::max(targetPeak, std::abs(c[j]));
        }
        double predicted = spill * keyPeak;
        while (hit < groupHits.size() && double(groupHits[hit]) * rate < end) {
            protectUntil = end + hold;
            ++hit;
        }
        if (targetPeak > std::max(floor * 2., predicted * 1.65))
            protectUntil = end + hold;
        double duck = predicted > floor ? std::clamp(floor / predicted, minGain, 1.) : 1.;
        double wanted = i < protectUntil ? 1. : duck;
        double bass = snare && i < protectUntil ? duck : 1.;
        for (size_t j = i; j < end; ++j) {
            gain += (wanted - gain) / double(end - j);
            lowGain += (bass - lowGain) / double(end - j);
            for (size_t c = 0; c < audio.size(); ++c) {
                double x = audio[c][j];
                lows[c] += (1. - pole) * (x - lows[c]);
                audio[c][j] = gain * (x + (lowGain - 1.) * lows[c]);
            }
        }
    }
}
void applyZaoYinMen(Audio &a, double rate, const var &v) {
    if (a.empty() || (double)v.getProperty("range", 18.) == 0.)
        return;
    Audio det = a;
    double hp = param(v, "detectHP", 20, 0, rate * .45), lp = param(v, "detectLP", 16000, 20, rate * .48);
    for (auto &s : det) {
        if (hp > 0)
            minimum(s, rate, hp, 2, true);
        minimum(s, rate, lp, 2, false);
    }
    double open = amp(param(v, "threshold", -40, -120, 0)), close = open * amp(-param(v, "hysteresis", 4, 0, 30));
    double ratio = param(v, "ratio", 4, 1, 100), floor = amp(-param(v, "range", 18, 0, 120));
    auto smooth = [&](const char *key, double ms) {
        return std::exp(-1. / (rate * .001 * param(v, key, ms, .05, 5000)));
    };
    double attack = smooth("attack", 2), release = smooth("release", 80), gain = floor, env = 0,
           peakRelease = std::exp(-1. / (.012 * rate));
    size_t ahead = frames(.001 * param(v, "lookahead", 3, 0, 100), rate),
           hold = frames(.001 * param(v, "hold", 40, 0, 3000), rate), until = 0;
    bool opened = false;
    for (size_t i = 0; i < a.front().size(); ++i) {
        size_t k = std::min(i + ahead, a.front().size() - 1);
        double peak = 0;
        for (auto &s : det)
            peak = std::max(peak, std::abs(s[k]));
        env = std::max(peak, env * peakRelease);
        if (env >= open || (opened && env >= close)) {
            opened = true;
            until = i + hold;
        } else if (i >= until)
            opened = false;
        double target = opened ? 1. : std::max(floor, std::pow(std::min(1., env / open), ratio - 1));
        gain = target + (gain - target) * (target > gain ? attack : release);
        for (auto &s : a)
            s[i] *= gain;
    }
}
std::vector<Clip> quChuJingYinClips(const Audio &a, double rate, const var &v) {
    std::vector<Clip> clips;
    if (a.empty() || a[0].empty())
        return clips;
    auto ms = [&](const char *k, double d) { return .001 * param(v, k, d, 0, 10000); };
    double open = amp(param(v, "open", -44, -120, 0)),
           close = amp(std::min(param(v, "close", -50, -130, 0), param(v, "open", -44, -120, 0)));
    if ((bool)v.getProperty("link", false))
        close = open;
    size_t n = a[0].size(), hop = std::max<size_t>(1, frames(.002, rate)),
           minOff = frames(ms("minClosed", 200), rate);
    size_t start = n, last = 0;
    auto emit = [&] {
        if (start < n && (last - start) / rate >= ms("minOpen", 20)) {
            Clip clip{std::max(0., start / rate - ms("pre", 20)), std::min(n / rate, last / rate + ms("post", 80)),
                      ms("fadeIn", 3), ms("fadeOut", 12)};
            if (!clips.empty() && clips.back().end >= clip.start)
                clips.back().end = clip.end;
            else
                clips.push_back(clip);
        }
        start = n;
    };
    for (size_t i = 0; i < n; i += hop) {
        auto end = std::min(n, i + hop);
        double peak = 0;
        for (auto &s : a)
            for (size_t j = i; j < end; ++j)
                peak = std::max(peak, std::abs(s[j]));
        if (start == n && peak >= open)
            start = i;
        if (start < n) {
            if (peak >= close)
                last = end;
            else if (end - last >= minOff)
                emit();
        }
    }
    emit();
    return clips;
}
void applyClips(Audio &a, double rate, const std::vector<Clip> &clips) {
    if (a.empty())
        return;
    size_t idx = 0;
    for (size_t i = 0; i < a[0].size(); ++i) {
        double t = i / rate;
        while (idx < clips.size() && clips[idx].end <= t)
            ++idx;
        double gain = 0;
        if (idx < clips.size() && t >= clips[idx].start) {
            auto &c = clips[idx];
            gain = std::clamp(std::min(c.fadeIn > 0 ? (t - c.start) / c.fadeIn : 1.,
                                       c.fadeOut > 0 ? (c.end - t) / c.fadeOut : 1.),
                              0., 1.);
        }
        for (auto &s : a)
            s[i] *= gain;
    }
}
static void reduceBleed(Audio &audio, const Session &s, const Track &t, double rate, double micGain,
                        const Settings &settings, const Cancel &cancel) {
    auto bleed = value(t.plan["quLouYin"]);
    if ((bool)bleed["enabled"] && (double)bleed["amount"] > 0 && bleed["references"].isArray()) {
        const auto &refs = *bleed["references"].getArray();
        auto readGuide = [&](const var &ref) {
            Track mic;
            mic.name = ref["name"].toString();
            mic.plan = ref["corrections"];
            auto lanes = corrected(s, mic, rate, settings, cancel);
            double scale = micGain * (double)ref["spill"] / lanes.size();
            auto mono = std::move(lanes.front());
            for (auto &x : mono) x *= scale;
            for (size_t c = 1; c < lanes.size(); ++c)
                for (size_t i = 0; i < mono.size(); ++i) mono[i] += lanes[c][i] * scale;
            return mono;
        };
        if (refs.size() <= 1) {
            Audio guides;
            if (!refs.isEmpty()) guides.push_back(readGuide(refs.getReference(0)));
            applyQuLouYin(audio, guides, bleed["amount"]);
        } else if (!audio.empty() && !audio.front().empty()) {
            juce::TemporaryFile powers;
            auto out = powers.getFile().createOutputStream();
            if (!out) throw std::runtime_error("Cannot create bleed reference cache");
            BleedSpectrum spectrum;
            constexpr int group = 128, bands = BleedSpectrum::bands;
            Signal batch(group * bands);
            auto length = int64_t(audio.front().size());
            auto walk = [&](auto process) {
                for (int64_t start = spectrum.hop - spectrum.size; start < length; start += group * spectrum.hop) {
                    if (cancel && cancel()) throw std::runtime_error("Cancelled");
                    int n = int(std::min<int64_t>(group, (length - start + spectrum.hop - 1) / spectrum.hop));
                    process(start, n, int(n * bands * sizeof(double)));
                }
            };
            for (int k = 0; k < refs.size(); ++k) {
                auto guide = readGuide(refs.getReference(k));
                juce::FileInputStream in(powers.getFile());
                if (!in.openedOk() || !out->setPosition(0)) throw std::runtime_error("Cannot read bleed reference cache");
                walk([&](int64_t start, int n, int bytes) {
                    if (!k) std::fill_n(batch.begin(), n * bands, 0.);
                    else if (in.read(batch.data(), bytes) != bytes) throw std::runtime_error("Incomplete bleed reference cache");
                    for (int i = 0; i < n; ++i)
                        spectrum.accumulate(batch.data() + i * bands, guide, start + i * spectrum.hop);
                    if (!out->write(batch.data(), bytes)) throw std::runtime_error("Bleed reference cache is full");
                });
                out->flush();
                if (out->getStatus().failed()) throw std::runtime_error("Bleed reference cache is full");
            }
            out.reset();
            juce::FileInputStream in(powers.getFile());
            Audio removed(audio.size(), Signal(audio.front().size()));
            double strength = std::clamp(double(bleed["amount"]) / 100., 0., 1.);
            walk([&](int64_t start, int n, int bytes) {
                if (in.read(batch.data(), bytes) != bytes) throw std::runtime_error("Incomplete bleed reference cache");
                for (int i = 0; i < n; ++i)
                    spectrum.remove(removed, audio, start + i * spectrum.hop, batch.data() + i * bands, strength);
            });
            subtractBleed(audio, removed);
        }
    }
}
Prepared prepareAudio(const Session &s, const Track &t, double rate, const Settings &settings, bool stopBeforeZaoYinMen,
                      const Cancel &cancel) {
    Prepared p;
    p.audio = commonFormat(s, t, rate, settings, cancel);
    auto partner = t.plan["joinTrack"].toString();
    Track other;
    double match = 1.;
    if (partner.isNotEmpty()) {
        other.name = partner;
        other.plan = t.plan["joinPlan"];
        auto right = commonFormat(s, other, rate, settings, cancel);
        if (p.audio.size() != 1 || right.size() != 1)
            throw std::runtime_error("Stereo join requires two mono files");
        match = t.plan.getProperty("joinGain", 1.);
        scale(right, match);
        // Extend the shorter mic before Align, so a delayed hit can ring into its partner's tail.
        auto offset = [rate](const Track &mic) {
            return size_t(std::max(0LL, std::llround(double(mic.plan["timelineStart"]) * rate)));
        };
        auto leftStart = offset(t), rightStart = offset(other);
        auto end = std::max(leftStart + p.audio[0].size(), rightStart + right[0].size());
        p.audio[0].resize(end - leftStart);
        right[0].resize(end - rightStart);
        p.audio.push_back(std::move(right[0]));
    }
    // Joined channels keep their own microphone measurements and bypass boxes.
    auto perSource = [&](auto process) {
        if (partner.isEmpty()) {
            process(p.audio, t);
            return;
        }
        Audio lane(1);
        for (size_t c = 0; c < 2; ++c) {
            lane[0].swap(p.audio[c]);
            process(lane, c == 0 ? t : other);
            lane[0].swap(p.audio[c]);
        }
    };
    perSource([&](Audio &a, const Track &mic) { correctHum(a, mic, rate, settings); });
    perSource([&](Audio &a, const Track &mic) { alignMic(a, mic, rate); });
    perSource([&](Audio &a, const Track &mic) { reduceBleed(a, s, mic, rate, &mic == &other ? match : 1., settings, cancel); });
    for (bool hp : {true, false}) {
        if (cancel && cancel()) throw std::runtime_error("Cancelled");
        auto op = t.plan[hp ? "hpf" : "lpf"];
        if (!enabled(op))
            continue;
        auto v = value(op);
        auto phase = v["phase"].toString();
        if (phase == "Auto")
            phase = v["autoPhase"].toString();
        filter(p.audio, rate, v["hz"], filterSlope(v, hp, settings.hpfOrder), hp, !hp || phase != "Min");
    }
    if (settings.dcMode == "filter")
        perSource([&](Audio &a, const Track &mic) {
            if (enabled(mic.plan["dc"]))
                for (auto &lane : a) filterDrift(lane, rate);
        });
    if(stopBeforeZaoYinMen)return p;
    if (enabled(t.plan["zaoYinMen"])) {
        auto gate = value(t.plan["zaoYinMen"]);
        auto guide = t.plan["scGuide"];
        if (gate["sc"] && guide.isObject() && double(gate["scRange"]) > 0) {
            Track key;
            key.name = guide["name"].toString();
            key.plan = guide["corrections"];
            auto detector = corrected(s, key, rate, settings, cancel);
            applyDrumSidechain(p.audio, detector, rate, guide["spill"], t.data.getProperty("gap", -80.),
                               gate["scRange"], types()[t.classification.type].name == "Snare", gate["release"],
                               t.plan["scGroupHits"]);
        }
        applyZaoYinMen(p.audio, rate, gate);
    }
    if (cancel && cancel()) throw std::runtime_error("Cancelled");
    auto measurements = t.data;
    double offset = t.plan["timelineStart"];
    if (offset > 0 && enabled(t.plan["dengHuaQi"])) {
        measurements = copyObject(t.data);
        for (auto key : {"sibilants", "plosives"}) {
            auto events = t.data[key].clone();
            if (auto *list = events.getArray())
                for (auto &event : *list)
                    for (auto bound : {"start", "end"}) put(event, bound, double(event[bound]) + offset);
            put(measurements, key, events);
        }
    }
    applyDengHuaQi(p.audio, rate, value(t.plan["dengHuaQi"]), measurements);
    if (enabled(t.plan["quChuJingYin"]))
        p.clips = quChuJingYinClips(p.audio, rate, value(t.plan["quChuJingYin"]));
    return p;
}
static double targetGain(const Levels &m, const var &gain) {
    auto v = value(gain);
    auto mode = v["measure"].toString();
    double db = mode == "PEAK" ? m.peak : mode == "LUFS" ? m.integrated : m.rms;
    if (!enabled(gain) || mode == "Off" || db <= silenceDb)
        return 0;
    return (double)v["target"] - db;
}
double requestedGain(const Audio &a, double rate, const var &gain, double maxBoost) {
    if (!enabled(gain) || value(gain)["measure"].toString() == "Off") return 0;
    auto m = measure(a, rate);
    return std::min({maxBoost, targetGain(m, gain), (double)value(gain)["ceiling"] - m.peak});
}
Levels processOutput(Audio &a, double rate, double gain, double ceiling, const var &xiaoFengQi,
                     XiaoFengQiReading *reading, const Track *track, XiaoGuoQiChuanJieResult *fx,
                     const Cancel &cancel, bool xiaoGuoQiChuanJieInputOnly) {
    scale(a, amp(gain));
    if (rate * .5 > 20000.)
        zeroFilter(a, rate, 20000, 4, false, true);
    if (enabled(xiaoFengQi)) {
        auto result = applyXiaoFengQi(a, rate, value(xiaoFengQi), ceiling, cancel);
        if (reading)
            *reading = result;
    }
    if(track){
        int layout=track->plan["copyChannels"];
        if(layout==1 && a.size()==2){for(size_t i=0;i<a[0].size();++i)a[0][i]=.5*(a[0][i]+a[1][i]);a.resize(1);}
        if(layout==2 && a.size()==1)a.push_back(a.front());
        bool kuanDu=enabled(track->plan["kuanDu"]); Audio original;
        if(kuanDu){original=a;applyKuanDu(a,rate,value(track->plan["kuanDu"]));}
        if(xiaoGuoQiChuanJieInputOnly)return measure(a,rate);
        auto result=processXiaoGuoQiChuanJie(a,rate,value(track->plan["xiaoGuoQiChuanJie"]),cancel);
        if(kuanDu){result.residual=monoLoss(a);result.monoLoss=monoLoss(a,&original);}
        if(fx)*fx=std::move(result);
    }
    return measure(a, rate);
}
double finalLevelTrim(const Levels &levels, const Track *track, double ceiling) {
    auto chain = track ? value(track->plan["xiaoGuoQiChuanJie"]) : var{};
    double trim = (bool)chain["enabled"] && chain["plugins"].size() ? targetGain(levels, track->plan["gain"]) : 0.;
    return std::min(trim, ceiling - levels.peak);
}
Levels finishAudio(Audio &a, double rate, double &gain, double ceiling, const var &xiaoFengQi,
                   XiaoFengQiReading *reading, const Track *track, XiaoGuoQiChuanJieResult *fx,
                   const Cancel &cancel, bool xiaoGuoQiChuanJieInputOnly) {
    auto levels = processOutput(a, rate, gain, ceiling, xiaoFengQi, reading, track, fx, cancel, xiaoGuoQiChuanJieInputOnly);
    if (xiaoGuoQiChuanJieInputOnly) return levels;
    double trim = finalLevelTrim(levels, track, ceiling);
    gain += trim;
    return applyFinalLevel(a, rate, trim, levels);
}
Levels applyFinalLevel(Audio &a, double rate, double trim, const Levels &before,
                       const std::function<void(const Audio &)> &samplesReady) {
    if (trim != 0.) scale(a, amp(trim));
    bool faded = false;
    for (auto &s : a)
        if (!s.empty()) {
            size_t n = std::min(s.size(), frames(.005, rate));
            bool first = std::abs(s.front()) > 1.e-7, last = std::abs(s.back()) > 1.e-7;
            if (!first && !last) continue;
            faded = true;
            for (size_t i = 0; i < n; ++i) {
                double g = double(i) / std::max<size_t>(1, n - 1);
                if (first)
                    s[i] *= g;
                if (last)
                    s[s.size() - 1 - i] *= g;
            }
        }
    if (samplesReady) samplesReady(a);
    return faded || trim != 0. ? measure(a, rate) : before;
}
} // namespace qianzou
