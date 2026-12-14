#include "Yamnet.h"
#include "Processing.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <numbers>
#include <span>

namespace qianzou {
namespace {
constexpr int patchFrames = 96, melBins = 64, win = 400, hop = 160, fftSize = 512;
constexpr int patchSamples = (patchFrames - 1) * hop + win, patchHop = 48 * hop;
struct Frontend {
    juce::dsp::FFT fft{9};
    std::array<float, win> window{};
    struct Band {
        int index;
        float weight;
    };
    std::array<std::vector<Band>, fftSize / 2 + 1> filters;
    Frontend() {
        for (int i = 0; i < win; ++i)
            window[i] = float(.5 - .5 * std::cos(2 * std::numbers::pi * i / win));
        auto mel = [](double hz) { return 1127. * std::log1p(hz / 700.); };
        for (int i = 1; i <= fftSize / 2; ++i) {
            double p = (mel(16000. * i / fftSize) - mel(125.)) * (melBins + 1) / (mel(7500.) - mel(125.));
            for (int b = 0; b < melBins; ++b)
                if (double w = 1. - std::abs(p - (b + 1)); w > 0)
                    filters[i].push_back({b, (float)w});
        }
    }
};
constexpr int widths[]{32, 64, 128, 128, 256, 256, 512, 512, 512, 512, 512, 512, 1024, 1024};
constexpr int strides[]{2, 1, 2, 1, 2, 1, 2, 1, 1, 1, 1, 1, 2, 1};
} // namespace
int Yamnet::patchCount(size_t n) {
    return n <= patchSamples ? 1 : 1 + (int)((n - patchSamples + patchHop - 1) / patchHop);
}
Activation Yamnet::frontend(std::span<const float> samples, int patch) {
    static thread_local Frontend f;
    Activation a{patchFrames, melBins, 1, std::vector<float>(patchFrames * melBins)};
    for (int row = 0; row < patchFrames; ++row) {
        size_t start = (size_t)patch * patchHop + row * hop;
        std::array<float, fftSize * 2> spectrum{};
        for (int j = 0; j < win && start + j < samples.size(); ++j)
            spectrum[j] = samples[start + j] * f.window[j];
        f.fft.performFrequencyOnlyForwardTransform(spectrum.data(), true);
        float *out = a.data.data() + row * melBins;
        for (int k = 1; k <= fftSize / 2; ++k)
            for (auto b : f.filters[k])
                out[b.index] += spectrum[k] * b.weight;
        for (int b = 0; b < melBins; ++b)
            out[b] = std::log(out[b] + .001f);
    }
    return a;
}
Yamnet Yamnet::read(const File &f, bool officialShape) {
    Yamnet m;
    if (!f.existsAsFile()) {
        m.status = "Sound classification disabled. Install the Google YAMNet model.";
        return m;
    }
    try {
        auto in = f.createInputStream();
        if (!in || f.getSize() > 32 * 1024 * 1024)
            throw std::runtime_error("Invalid model size");
        auto require = [](bool v) {
            if (!v)
                throw std::runtime_error("Invalid YAMNet weight file");
        };
        char magic[8];
        require(in->read(magic, 8) == 8 && !std::memcmp(magic, "QZYAM001", 8));
        int classes = in->readInt(), count = in->readInt();
        require(classes > 0 && classes <= 521 && (!officialShape || classes == 521) && count == 28);
        for (int i = 0; i < classes; ++i) {
            int n = in->readInt();
            require(n > 0 && n < 1024 && n <= in->getNumBytesRemaining());
            juce::MemoryBlock bytes;
            require(in->readIntoMemoryBlock(bytes, n) == (size_t)n);
            m.classes.add(String::fromUTF8((const char *)bytes.getData(), n));
        }
        int channels = 1;
        auto floats = [&](size_t n) {
            require(n <= 2097152 && (juce::int64)(4 * n) <= in->getNumBytesRemaining());
            std::vector<float> v(n);
            require(in->read(v.data(), (int)(4 * n)) == (int)(4 * n));
            for (float x : v)
                require(std::isfinite(x));
            return v;
        };
        for (int i = 0; i < count; ++i) {
            int kind = in->readInt(), ci = in->readInt(), co = in->readInt(), stride = in->readInt();
            bool dense = i == 27, depth = !dense && i % 2 == 1;
            int stage = (i + 1) / 2;
            require(kind == (dense ? 3 : depth ? 1 : i ? 2 : 0) && ci == channels && co > 0 && co <= 1024);
            require(stride == (dense || (!depth && i > 0) ? 1 : strides[stage]));
            require(dense ? co == classes : depth ? co == ci : !officialShape || co == widths[stage]);
            size_t n = depth ? 9 * ci : (size_t)ci * co * (i == 0 ? 9 : 1);
            m.layers.push_back({kind, ci, co, stride, floats(n), floats(co)});
            channels = co;
        }
        require(in->getNumBytesRemaining() == 0);
        m.fingerprint = juce::SHA256(f).toHexString();
        m.status = "Sound classification enabled (Google YAMNet).";
    } catch (const std::exception &e) {
        m = {};
        m.status = "Sound classification disabled. " + String(e.what());
    }
    return m;
}
std::shared_ptr<const Yamnet> Yamnet::installed(const Settings &s) {
    static std::mutex mutex;
    static File last;
    static juce::int64 stamp = -1, bytes = -1;
    static std::shared_ptr<const Yamnet> cached;
    auto f = s.home.getChildFile("models/yamnet.bin");
    std::lock_guard lock(mutex);
    auto t = f.getLastModificationTime().toMilliseconds(), n = f.getSize();
    if (f != last || stamp != t || bytes != n || !cached) {
        cached = std::make_shared<Yamnet>(read(f));
        last = f;
        stamp = t;
        bytes = n;
    }
    return cached;
}
std::vector<float> Yamnet::predict(Activation x, const Trace &trace, const Cancel &cancel) const {
    for (auto &l : layers) {
        if (cancel && cancel())
            return {};
        if (l.kind == 3) {
            std::vector<float> pool(l.input);
            int area = x.rows * x.cols;
            for (int p = 0; p < area; ++p)
                for (int c = 0; c < l.input; ++c)
                    pool[c] += x.data[p * l.input + c] / area;
            if (trace)
                trace({1, 1, l.input, pool});
            auto y = l.bias;
            for (int c = 0; c < l.input; ++c)
                for (int j = 0; j < l.output; ++j)
                    y[j] += pool[c] * l.weights[c * l.output + j];
            for (auto &v : y)
                v = 1.f / (1.f + std::exp(-v));
            if (trace)
                trace({1, 1, l.output, y});
            return y;
        }
        int k = l.kind == 2 ? 1 : 3, h = (x.rows + l.stride - 1) / l.stride,
            w = (x.cols + l.stride - 1) / l.stride;
        int top = std::max(0, (h - 1) * l.stride + k - x.rows) / 2,
            left = std::max(0, (w - 1) * l.stride + k - x.cols) / 2;
        Activation y{h, w, l.output, std::vector<float>(h * w * l.output)};
        for (int r = 0; r < h; ++r)
            for (int col = 0; col < w; ++col) {
                auto *dst = y.data.data() + (r * w + col) * l.output;
                std::copy(l.bias.begin(), l.bias.end(), dst);
                for (int ky = 0; ky < k; ++ky)
                    for (int kx = 0; kx < k; ++kx) {
                        int row = r * l.stride + ky - top, ix = col * l.stride + kx - left;
                        if (row < 0 || row >= x.rows || ix < 0 || ix >= x.cols)
                            continue;
                        auto *src = x.data.data() + (row * x.cols + ix) * l.input;
                        if (l.kind == 1) {
                            auto *kernel = l.weights.data() + (ky * k + kx) * l.input;
                            for (int c = 0; c < l.input; ++c)
                                dst[c] += src[c] * kernel[c];
                        } else {
                            auto *kernel = l.weights.data() + (ky * k + kx) * l.input * l.output;
                            for (int c = 0; c < l.input; ++c) {
                                juce::FloatVectorOperations::addWithMultiply(dst, kernel, src[c], l.output);
                                kernel += l.output;
                            }
                        }
                    }
                for (int c = 0; c < l.output; ++c)
                    dst[c] = std::max(0.f, dst[c]);
            }
        x = std::move(y);
        if (trace)
            trace(x);
    }
    return {};
}
var cachedSoundAnalysis(const File &file, const File &cache, const Yamnet &net) {
    auto path = cache.getChildFile("analysis").getChildFile(fileId(file) + ".sound.json");
    auto size = file.getSize(), mtime = file.getLastModificationTime().toMilliseconds();
    auto saved = juce::JSON::parse(path);
    if (saved["model"].toString() == net.fingerprint && (int)saved["version"] == ANALYSIS_VERSION &&
        (juce::int64)saved["size"] == size && (juce::int64)saved["mtime"] == mtime && saved["heard"].isArray())
        return saved["heard"];
    return {};
}
var soundAnalysis(const File &file, const File &cache, const Yamnet &net, const Cancel &cancel) {
    if (net.layers.empty())
        return {};
    auto size = file.getSize(), mtime = file.getLastModificationTime().toMilliseconds();
    if (auto heard = cachedSoundAnalysis(file, cache, net); heard.isArray()) return heard;
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(file));
    if (!reader || reader->sampleRate < 4000 || reader->sampleRate > 768000 || reader->lengthInSamples <= 0 ||
        reader->numChannels > 64)
        return {};
    int width = std::max(1, juce::roundToInt(patchSamples * reader->sampleRate / 16000.));
    // Audition one energetic patch in each third so silence and long intros do not dominate the vote.
    int thirds = std::clamp((int)std::min<juce::int64>(3, reader->lengthInSamples / width), 1, 3);
    std::vector<float> scores(net.classes.size());
    int used = 0;
    for (int part = 0; part < thirds; ++part) {
        Audio best;
        double power = 0;
        auto from = reader->lengthInSamples * part / thirds, to = reader->lengthInSamples * (part + 1) / thirds;
        for (int j = 0; j < 4; ++j) {
            if (cancel && cancel())
                return {};
            auto start = from + std::max<juce::int64>(0, to - from - width) * j / 3;
            juce::AudioBuffer<float> block((int)reader->numChannels, width);
            block.clear();
            if (!reader->read(&block, 0, width, start, true, true))
                return {};
            Audio mono(1, std::vector<double>(width));
            double energy = 0, bestChannel = 0;
            int strongest = 0;
            for (int c = 0; c < block.getNumChannels(); ++c) {
                double channel = 0;
                for (int i = 0; i < width; ++i) {
                    double x = block.getSample(c, i);
                    mono[0][i] += x / block.getNumChannels();
                    channel += x * x;
                }
                if (channel > bestChannel) {
                    bestChannel = channel;
                    strongest = c;
                }
            }
            for (double v : mono[0])
                energy += v * v;
            if (energy < .02 * bestChannel) {
                std::copy_n(block.getReadPointer(strongest), width, mono[0].begin());
                energy = bestChannel;
            }
            if (energy > power) {
                power = energy;
                best = std::move(mono);
            }
            if (to - from <= width)
                break;
        }
        if (best.empty() || power / width < 1.e-10)
            continue;
        auto signal = resample(best, reader->sampleRate, 16000.);
        std::vector<float> input(signal[0].size());
        std::transform(signal[0].begin(), signal[0].end(), input.begin(),
                       [](double v) { return static_cast<float>(v); });
        auto vote = net.predict(Yamnet::frontend(input), {}, cancel);
        if (vote.empty())
            return {};
        for (size_t c = 0; c < vote.size(); ++c)
            scores[c] += vote[c];
        ++used;
    }
    for (auto &v : scores)
        v /= std::max(1, used);
    auto heard = heardTypes(net.classes, scores);
    if ((cancel && cancel()) || size != file.getSize() || mtime != file.getLastModificationTime().toMilliseconds())
        return {};
    auto v = object();
    put(v, "version", ANALYSIS_VERSION);
    put(v, "model", net.fingerprint);
    put(v, "size", size);
    put(v, "mtime", mtime);
    put(v, "heard", heard);
    saveJson(cache.getChildFile("analysis").getChildFile(fileId(file) + ".sound.json"), v);
    return heard;
}
} // namespace qianzou
