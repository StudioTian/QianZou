#include "DengHuaQi.h"
#include <cstddef>
#include <limits>
#include <memory>
#include <utility>
#include <vector>
#include "Core.h"
#include "HunYinQi.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <bit>
#include <complex>
#include <map>
#include <numeric>
#include <numbers>

namespace qianzou {
namespace {
double loudnessWeight(juce::AudioChannelSet::ChannelType channel) {
    using Set = juce::AudioChannelSet;
    if (channel == Set::LFE || channel == Set::LFE2)
        return 0;
    if (channel == Set::leftSurround || channel == Set::rightSurround || channel == Set::leftSurroundSide ||
        channel == Set::rightSurroundSide || channel == Set::leftSurroundRear || channel == Set::rightSurroundRear)
        return 1.41;
    return 1.;
}

constexpr double pi = std::numbers::pi;
using Values = std::vector<double>;
var arrayOf(const Values &values) {
    juce::Array<var> a;
    a.ensureStorageAllocated((int)values.size());
    for (auto v : values)
        a.add(v);
    return a;
}
double lufs(double energy) { return std::max(silenceDb, powerDb(energy) - 0.691); }
double gated(const Values &values, double threshold) {
    double total = 0;
    size_t count = 0;
    for (double v : values)
        if (lufs(v) >= threshold) {
            total += v;
            ++count;
        }
    return count ? total / count : 0;
}
double quantile(const Values &sorted, double fraction) {
    if (sorted.empty()) return 0;
    const double pos = (sorted.size() - 1) * fraction;
    const auto lower = (size_t)pos;
    return sorted[lower] + (pos - lower) * (sorted[(size_t)std::ceil(pos)] - sorted[lower]);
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
Biquad shelf(double rate) {
    double k = std::tan(pi * 1681.974450955533 / rate), q = 0.7071752369554196;
    double vh = std::pow(10., 3.999843853973347 / 20.), vb = std::pow(vh, 0.4996667741545416);
    double den = 1 + k / q + k * k;
    return {(vh + vb * k / q + k * k) / den, 2 * (k * k - vh) / den, (vh - vb * k / q + k * k) / den,
            2 * (k * k - 1) / den, (1 - k / q + k * k) / den};
}
Biquad highpass(double rate) {
    double k = std::tan(pi * 38.13547087602444 / rate), q = 0.5003270373238773, den = 1 + k / q + k * k;
    return {1, -2, 1, 2 * (k * k - 1) / den, (1 - k / q + k * k) / den};
}

class TruePeak {
    static constexpr int taps = 24;
    using Kernel = std::array<std::array<double, taps>, 3>;
    static const Kernel &kernel() {
        static const Kernel k = [] {
            Kernel result{};
            for (int p = 0; p < 3; ++p) {
                double scale = 0;
                for (int j = 0; j < taps; ++j) {
                    double x = j - (taps / 2 - 1) - (p + 1) * 0.25;
                    double w =
                        0.42 + 0.5 * std::cos(pi * x / (taps / 2)) + 0.08 * std::cos(2 * pi * x / (taps / 2));
                    scale += (result[p][j] = std::sin(pi * x) / (pi * x) * w);
                }
                for (double &coeff : result[p])
                    coeff /= scale;
            }
            return result;
        }();
        return k;
    }
    std::array<double, taps * 2> history{};
    int cursor = 0;
    double chunkMax = 0, previousMax = 0;

  public:
    double peak = 0;
    void tick(double x) {
        history[cursor] = history[cursor + taps] = x;
        chunkMax = std::max(chunkMax, std::abs(x));
        double bound = std::max(previousMax, chunkMax);
        if (++cursor == taps) {
            cursor = 0;
            previousMax = chunkMax;
            chunkMax = 0;
        }
        peak = std::max(peak, std::abs(x));
        static const double gainBound = [] {
            double maximum = 0;
            for (const auto &phase : kernel()) {
                double sum = 0;
                for (auto tap : phase)
                    sum += std::abs(tap);
                maximum = std::max(maximum, sum);
            }
            return maximum * (1. + 1.e-12);
        }();
        if (bound * gainBound <= peak) return;
        for (const auto &phase : kernel()) {
            double value = std::inner_product(phase.begin(), phase.end(), history.begin() + cursor, 0.);
            peak = std::max(peak, std::abs(value));
        }
    }
    void finish() {
        for (int i = 0; i < taps; ++i)
            tick(0);
    }
};

// A Hann-windowed radix-2 transform keeps the analysis in double precision.
class Spectrum {
    int n, used = 0;
    Values input, window;
    std::vector<std::complex<double>> fft, twiddles;
    std::vector<int> reversed;

  public:
    Values average, peak, current;
    double windowMean() const { return 2. * fft.front().real() / n; }
    int frames = 0;
    explicit Spectrum(int size)
        : n(size), input(n), window(n), fft(n), twiddles(n / 2), reversed(n), average(n / 2 + 1), peak(n / 2 + 1),
          current(n / 2 + 1) {
        for (int i = 0; i < n; ++i) {
            window[i] = 0.5 - 0.5 * std::cos(2 * pi * i / n);
            reversed[i] = (reversed[i / 2] / 2) + ((i % 2) * n / 2);
        }
        for (int i = 0; i < n / 2; ++i)
            twiddles[i] = std::polar(1., -2 * pi * i / n);
    }
    bool push(double x) {
        input[used++] = x;
        if (used != n) return false;
        used = 0;
        for (int i = 0; i < n; ++i)
            fft[reversed[i]] = input[i] * window[i];
        for (int len = 2; len <= n; len *= 2)
            for (int i = 0; i < n; i += len) {
                for (int j = 0; j < len / 2; ++j) {
                    auto a = fft[i + j], b = fft[i + j + len / 2] * twiddles[j * (n / len)];
                    fft[i + j] = a + b;
                    fft[i + j + len / 2] = a - b;
                }
            }
        double total = 0;
        for (int k = 0; k <= n / 2; ++k) {
            current[k] = std::norm(fft[k]) * (8.0 / (n * n));
            total += current[k];
        }
        if (total > 1e-9) {
            ++frames;
            for (int k = 0; k <= n / 2; ++k) {
                average[k] += current[k];
                peak[k] = std::max(peak[k], current[k]);
            }
        }
        return true;
    }
    bool needsPadding() const { return used != 0; }
};

struct HumPeaks {
    double power = 0, floor = 0, fundamental = 0;
    unsigned mask = 0;
};
using HumFrame = std::array<HumPeaks, 2>;
constexpr int humSize = 256;

HumPeaks mainsPeaks(const Values &bins, double binHz, int mains) {
    HumPeaks peaks;
    for (int h = 1; h <= 4; ++h) {
        int centre = juce::roundToInt(h * mains / binHz);
        int k = (int)(std::max_element(bins.begin() + centre - 1, bins.begin() + centre + 2) - bins.begin());
        double left = powerDb(bins[k - 1]), mid = powerDb(bins[k]), right = powerDb(bins[k + 1]);
        double floor = .25 * (bins[k - 3] + bins[k - 2] + bins[k + 2] + bins[k + 3]);
        if (mid < -90 || mid < powerDb(floor) + 12 || mid <= std::max(left, right)) continue;
        // Interpolate the Hann main lobe to distinguish nearby notes from a mains harmonic.
        double hz = binHz * (k + .5 * (left - right) / (left - 2 * mid + right));
        double target = h == 1 ? mains : h * peaks.fundamental;
        if (std::abs(hz - target) > (h == 1 ? .85 : 1.25)) continue;
        if (h == 1) peaks.fundamental = hz;
        peaks.mask |= 1u << (h - 1);
        peaks.power += (bins[k - 1] + bins[k] + bins[k + 1]) / 1.5;
        peaks.floor += floor;
    }
    return peaks;
}

void detectHum(const std::vector<HumFrame> &frames, const Values &energy, int hop, int frameSamples,
               double quietThreshold, int &mains, double &humDb, double &margin) {
    struct Evidence {
        int count = 0;
        double power = 0, floor = 0, offset = 0, squaredOffset = 0;
    };
    std::array<std::array<Evidence, 3>, 2> evidence{};
    constexpr unsigned masks[]{0b0111, 0b1011, 0b1101};
    int quiet = 0;
    for (size_t i = 0; i < frames.size(); ++i) {
        auto start = i * frameSamples / hop, last = ((i + 1) * frameSamples - 1) / hop;
        if (std::any_of(energy.begin() + start, energy.begin() + last + 1,
                        [quietThreshold](double level) { return level >= quietThreshold; })) continue;
        ++quiet;
        for (int f = 0; f < 2; ++f) {
            auto &p = frames[i][f];
            for (int pair = 0; pair < 3; ++pair) {
                if ((p.mask & masks[pair]) != masks[pair]) continue;
                auto &e = evidence[f][pair];
                double offset = p.fundamental - (f ? 60 : 50);
                ++e.count;
                e.power += p.power;
                e.floor += p.floor;
                e.offset += offset;
                e.squaredOffset += offset * offset;
            }
        }
    }
    for (int f = 0; f < 2; ++f)
        for (auto &e : evidence[f]) {
            if (e.count < 3 || e.count * 3 < quiet * 2) continue;
            double variance = e.squaredOffset / e.count - std::pow(e.offset / e.count, 2);
            double db = powerDb(e.power / e.count);
            if (variance > .35 * .35 || db <= -72 || db <= humDb) continue;
            mains = f ? 60 : 50;
            humDb = db;
            margin = db - powerDb(e.floor / e.count);
        }
}
struct Channel {
    Biquad a, b;
    TruePeak tp;
    Spectrum wide{2048}, low{1024}, humSpectrum{humSize};
    std::map<int, std::pair<int, Values>> lowByLevel;
    double frameEnergy = 0;
    std::vector<HumFrame> hum;
    Values activeMeans;
    double dc = 0, squares = 0, previous = 0, decimated = 0, weight = 1;
    int downCount = 0, run = 0;
    explicit Channel(double rate) : a(shelf(rate)), b(highpass(rate)) {}
};
File cacheFile(const File &file, const File &cache) {
    return cache.getChildFile("analysis").getChildFile(fileId(file) + ".json");
}
var failure(String message) {
    auto out = object();
    put(out, "error", message);
    return out;
}
} // namespace

std::vector<double> auditionSpectrum(const Audio &a) {
    Spectrum bins(2048);
    for (auto &ch : a) {
        size_t n = ch.size(), width = std::min<size_t>(2048, n);
        size_t frames = std::min<size_t>(64, (n + 2047) / 2048);
        for (size_t f = 0; f < frames; ++f) {
            size_t offset = frames == 1 ? 0 : f * (n - width) / (frames - 1);
            for (size_t i = 0; i < 2048; ++i)
                bins.push(i < width ? ch[offset + i] : 0.);
        }
    }
    for (auto &p : bins.average)
        p = powerDb(p / std::max(1, bins.frames));
    return bins.average;
}
var cacheAnalysisError(const File &file, const File &cache, const String &error, juce::int64 size, juce::int64 mtime) {
    auto record = failure(error);
    put(record, "version", ANALYSIS_VERSION);
    put(record, "size", size);
    put(record, "mtime", mtime);
    saveJson(cacheFile(file, cache), record);
    return record;
}
var cachedAnalysis(const File &file, const File &cache, String *error) {
    if (!file.existsAsFile())
        return {};
    auto v = juce::JSON::parse(cacheFile(file, cache));
    if (!v.isObject() || (int)v["version"] != ANALYSIS_VERSION || (juce::int64)v["size"] != file.getSize() ||
        (juce::int64)v["mtime"] != file.getLastModificationTime().toMilliseconds())
        return {};
    if (error) *error = v["error"].toString();
    if ((double)v["rate"] <= 0 ||
        (int)v["channels"] < 1 || v["pcmHash"].toString().length() != 64 || !v["waveMin"].isArray() ||
        !v["spectrum"].isArray() || !v["resonances"].isArray() || !v["sibilants"].isArray() ||
        !v["plosives"].isArray())
        return {};
    return v;
}
var analyse(const File &file, const File &cache, const Cancel &cancel) {
    if (auto hit = cachedAnalysis(file, cache); hit.isObject()) return hit;
    auto size = file.getSize(), mtime = file.getLastModificationTime().toMilliseconds();
    auto unreadable = [&](String error) { return cacheAnalysisError(file, cache, error, size, mtime); };
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (!reader) return unreadable("Cannot decode audio");
    auto length = reader->lengthInSamples;
    int nc = (int)reader->numChannels, bits = (int)reader->bitsPerSample;
    double rate = reader->sampleRate;
    if (nc < 1 || nc > 64 || !std::isfinite(rate) || rate < 4000 || rate > 768000 || length < 0)
        return unreadable("Unsupported channel count, sample rate or duration");
    if (bits <= 0 || bits > 32) return unreadable("Unsupported " + String(bits) + "-bit audio encoding");
    int decimation = juce::roundToInt(rate / 2048), hop = juce::roundToInt(rate / 10);
    double lowStep = rate / decimation / 1024;
    double humStep = rate / decimation / humSize;
    std::vector<Channel> ch;
    std::vector<DengHuaQiScan> dengHuaQiScans(nc);
    auto layout = reader->getChannelLayout().getChannelTypes();
    for (int c = 0; c < nc; ++c)
        ch.emplace_back(rate).weight = loudnessWeight(layout[c]);
    constexpr int blockSize = 4096;
    auto buckets = (int)std::min<juce::int64>(2000, length);
    Values waveMin(buckets, std::numeric_limits<double>::infinity()),
        waveMax(buckets, -std::numeric_limits<double>::infinity());
    Values signature, energy, weighted, loudBlocks, shortTerm;
    signature.reserve(4096);
    std::vector<std::vector<int>> buffer(nc, std::vector<int>(blockSize));
    std::vector<int *> ptr;
    for (auto &channel : buffer)
        ptr.push_back(channel.data());
    Values decoded(blockSize);
    auto sigCount = (int)std::min<juce::int64>(4096, length);
    auto sigPos = [&](int i) -> juce::int64 {
        if (i >= sigCount) return length;
        auto start = length * i / sigCount, end = length * (i + 1) / sigCount;
        return start + (juce::int64)((uint32_t(i) * 2654435761u) % uint64_t(std::max<juce::int64>(1, end - start)));
    };
    auto nextSig = sigPos(0);
    std::vector<double> hopEnergy(blockSize), hopWeighted(blockSize);
    Values vocalDb;double vocalEnergy=0;int vocalFrames=0,vocalHop=std::max(1,juce::roundToInt(.02*rate));
    double peak = 0, energySum = 0, kSum = 0, cross = 0;
    bool identical = true;
    unsigned int usedBits = 0;
    juce::int64 clips = 0, firstClip = -1;
    juce::MemoryBlock chain;
    int hopUsed = 0;
    for (juce::int64 offset = 0; offset < length; offset += blockSize) {
        if (cancel && cancel()) return failure("Cancelled");
        int n = (int)std::min<juce::int64>(length - offset, blockSize);
        if (!reader->read(ptr.data(), nc, offset, n, false))
            return unreadable("Audio read failed at sample " + String(offset));
        std::fill_n(hopEnergy.begin(), n, 0.);
        std::fill_n(hopWeighted.begin(), n, 0.);
        for (int c = 0; c < nc; ++c) {
            auto &s = ch[c];
            for (int i = 0; i < n; ++i) {
                int raw = buffer[c][i];
                double x = reader->usesFloatingPointData ? (double)std::bit_cast<float>(raw) : raw / 2147483648.;
                if (!std::isfinite(x)) return unreadable("Non-finite audio at sample " + String(offset + i));
                decoded[i] = x == 0 ? 0 : x;
                const auto idx = offset + i;
                if (!c && idx == nextSig) {
                    signature.push_back(x);
                    nextSig = sigPos((int)signature.size());
                }
                usedBits |= (unsigned int)raw;
                s.dc += x;
                s.squares += x * x;
                hopEnergy[i] += x * x / nc;
                auto k = s.b.tick(s.a.tick(x));
                hopWeighted[i] += s.weight * k * k;
                peak = std::max(peak, std::abs(x));
                s.tp.tick(x);
                int bucket = (int)(idx * buckets / length);
                waveMin[bucket] = std::min(waveMin[bucket], x);
                waveMax[bucket] = std::max(waveMax[bucket], x);
                if (std::abs(x) >= 0.999) {
                    s.run = (x == s.previous ? std::min(4, s.run + 1) : 1);
                    if (s.run == 3) {
                        ++clips;
                        if (firstClip < 0 || idx - 2 < firstClip) firstClip = idx - 2;
                    }
                } else
                    s.run = 0;
                s.previous = x;
                if (c == 1) {
                    auto leftRaw = buffer[0][i];
                    double l = reader->usesFloatingPointData ? (double)std::bit_cast<float>(leftRaw)
                                                             : leftRaw / 2147483648.;
                    cross += x * l;
                    identical = identical && x == l;
                }
                if (s.wide.push(x))
                    dengHuaQiScans[c].push(s.wide.current, rate, std::max(0., (idx + 1 - 2048) / rate));
                s.frameEnergy += x * x;
                s.decimated += x;
                if (++s.downCount == decimation) {
                    double sample = s.decimated / decimation;
                    if (s.low.push(sample)) {
                        int db = (int)std::floor(powerDb(s.frameEnergy / (1024 * decimation)));
                        if (db > -60) s.activeMeans.push_back(s.low.windowMean());
                        auto &[count, bins] = s.lowByLevel[db];
                        if (bins.empty())
                            bins.resize(s.low.current.size());
                        for (size_t k = 0; k < bins.size(); ++k)
                            bins[k] += s.low.current[k];
                        ++count;
                        s.frameEnergy = 0;
                    }
                    if (s.humSpectrum.push(sample))
                        s.hum.push_back({mainsPeaks(s.humSpectrum.current, humStep, 50),
                                         mainsPeaks(s.humSpectrum.current, humStep, 60)});
                    s.decimated = 0;
                    s.downCount = 0;
                }
            }
            auto digest = juce::SHA256(decoded.data(), n * sizeof(double)).getRawData();
            chain.append(digest.getData(), digest.getSize());
        }
        chain = juce::SHA256(chain).getRawData();
        for (int i = 0; i < n; ++i) {
            vocalEnergy+=hopEnergy[i];
            if(++vocalFrames==vocalHop || offset+i+1==length){vocalDb.push_back(powerDb(vocalEnergy/vocalFrames));vocalFrames=0;vocalEnergy=0;}
            energySum += hopEnergy[i];
            kSum += hopWeighted[i];
            ++hopUsed;
            if (hopUsed == hop || offset + i + 1 == length) {
                energy.push_back(energySum / hopUsed);
                if (hopUsed == hop) weighted.push_back(kSum / hopUsed);
                energySum = kSum = 0;
                hopUsed = 0;
            }
        }
    }
    auto threshold =
        energy.empty() ? 0. : std::max(1e-8, *std::max_element(energy.begin(), energy.end()) * 0.000316228);
    double tp = 0, humDb = silenceDb, humMargin = 0;
    int mains = 0;
    Values dc, avg(1025), maxSpec(1025), low(513), octaves(11);
    double drift = 0.;
    int frames = 0, lowFrames = 0;
    Values activeLow(513);
    int activeLowFrames = 0;
    for (size_t c = 0; c < ch.size(); ++c) {
        auto &s = ch[c];
        s.tp.finish();
        tp = std::max(tp, s.tp.peak);
        dc.push_back(s.dc / std::max<juce::int64>(1, length));
        if (s.activeMeans.size() >= 4) {
            std::sort(s.activeMeans.begin(), s.activeMeans.end());
            drift = std::max(drift, quantile(s.activeMeans, .9) - quantile(s.activeMeans, .1));
        }
        while (s.wide.needsPadding())
            if (s.wide.push(0))
                dengHuaQiScans[c].push(s.wide.current, rate, ((length - 1) / 2048) * 2048 / rate);
        if (s.downCount)
            s.low.push(s.decimated / s.downCount);
        while (s.low.needsPadding())
            s.low.push(0);
        frames += s.wide.frames;
        lowFrames += s.low.frames;
        for (size_t i = 0; i < avg.size(); ++i) {
            avg[i] += s.wide.average[i];
            maxSpec[i] = std::max(maxSpec[i], s.wide.peak[i]);
        }
        for (size_t i = 0; i < low.size(); ++i)
            low[i] += s.low.average[i];
        detectHum(s.hum, energy, hop, humSize * decimation, threshold, mains, humDb, humMargin);
        for (auto &[db, bucket] : s.lowByLevel)
            if (db >= std::floor(powerDb(threshold))) {
                for (size_t k = 0; k < activeLow.size(); ++k)
                    activeLow[k] += bucket.second[k];
                activeLowFrames += bucket.first;
            }
    }
    for (size_t i = 0; i < avg.size(); ++i) {
        avg[i] /= std::max(1, frames);
        if (i) {
            int band = juce::roundToInt(std::log2((i * rate / 2048) / 16.));
            if (band >= 0 && band < (int)octaves.size()) octaves[band] += avg[i] / 1.5;
        }
        avg[i] = powerDb(avg[i]);
        maxSpec[i] = powerDb(maxSpec[i]);
    }
    for (auto &v : low)
        v = powerDb(v / std::max(1, lowFrames));
    for (auto &v : octaves)
        v = powerDb(v);
    for (size_t end = 4; end <= weighted.size(); ++end) {
        loudBlocks.push_back(std::accumulate(weighted.begin() + end - 4, weighted.begin() + end, 0.) / 4);
        if (end >= 30 && end % 10 == 0)
            shortTerm.push_back(std::accumulate(weighted.begin() + end - 30, weighted.begin() + end, 0.) / 30);
    }
    auto integrated = lufs(gated(loudBlocks, std::max(-70., lufs(gated(loudBlocks, -70)) - 10)));
    auto lraGate = std::max(-70., lufs(gated(shortTerm, -70)) - 20.);
    Values lraValues;
    for (auto p : shortTerm)
        if (lufs(p) >= lraGate) lraValues.push_back(lufs(p));
    std::sort(lraValues.begin(), lraValues.end());
    double activeEnergy = 0, gapEnergy = 0;
    juce::int64 activeSamples = 0;
    juce::MemoryBlock envelope;
    for (size_t i = 0; i < energy.size(); ++i) {
        auto count = std::min<juce::int64>(hop, length - juce::int64(i) * hop);
        if (energy[i] >= threshold) {
            activeSamples += count;
            activeEnergy += energy[i] * count;
        } else
            gapEnergy += energy[i] * count;
        auto q = (uint8_t)juce::jlimit(0, 255, juce::roundToInt((powerDb(energy[i]) + 128) * 2));
        envelope.append(&q, 1);
    }
    auto rms = powerDb(activeEnergy / std::max<juce::int64>(1, activeSamples));
    double corr = 0;
    String relation = "normal";
    if (nc == 2 && length > 0) {
        auto cov = cross - ch[0].dc * ch[1].dc / length;
        auto variance = [&](int c) { return std::max(0., ch[c].squares - ch[c].dc * ch[c].dc / length); };
        auto den = std::sqrt(variance(0) * variance(1));
        if (den > 0) corr = juce::jlimit(-1., 1., cov / den);
        if (identical)
            relation = "identical";
        else if (corr < -0.98)
            relation = "opposite polarity";
        else if (corr > 0.995)
            relation = "near-identical";
    }
    var v = object();
    put(v,"vocalLevels",arrayOf(vocalDb));
    put(v, "version", ANALYSIS_VERSION);
    put(v, "size", size);
    put(v, "mtime", mtime);
    put(v, "rate", rate);
    auto stamp = reader->metadataValues.getValue(juce::WavAudioFormat::bwavTimeReference, {});
    if (stamp.isNotEmpty())
        put(v, "timeReference", stamp.getLargeIntValue());
    put(v, "samples", length);
    put(v, "channels", nc);
    put(v, "bits", bits);
    put(v, "realBits", reader->usesFloatingPointData || !usedBits ? bits : 32 - std::countr_zero(usedBits));
    put(v, "samplePeak", powerDb(peak * peak));
    put(v, "truePeak", powerDb(tp * tp));
    put(v, "rms", rms);
    put(v, "lufs", integrated);
    put(v, "momentary",
        loudBlocks.empty() ? silenceDb : lufs(*std::max_element(loudBlocks.begin(), loudBlocks.end())));
    put(v, "lra", quantile(lraValues, 0.95) - quantile(lraValues, 0.10));
    put(v, "lraWindows", (int)lraValues.size());
    put(v, "activity", 100. * activeSamples / std::max<juce::int64>(1, length));
    Values hits, decays, floors;
    for (size_t i = 1; i + 1 < energy.size(); ++i) {
        if (energy[i] > 1.e-9 && energy[i] <= energy[i - 1] && energy[i] < energy[i + 1])
            floors.push_back(powerDb(energy[i]));
        if (energy[i] > threshold && energy[i] > energy[i - 1] && energy[i] >= energy[i + 1]) {
            hits.push_back(powerDb(energy[i]));
            size_t end = i + 1;
            while (end < energy.size() && energy[end] > energy[i] * .1 && energy[end] <= energy[end - 1])
                ++end;
            decays.push_back(100. * (end - i));
        }
    }
    std::sort(hits.begin(), hits.end());
    std::sort(floors.begin(), floors.end());
    std::sort(decays.begin(), decays.end());
    put(v, "quietHits",
        floors.empty() ? powerDb(gapEnergy / std::max<juce::int64>(1, length - activeSamples))
                       : quantile(floors, .35));
    put(v, "hitLevel", hits.empty() ? rms : quantile(hits, .7));
    int soft = 0;
    for (double db : hits)
        if (db < quantile(hits, .85) - 12)
            ++soft;
    put(v, "softHitFraction", hits.size() >= 4 ? double(soft) / hits.size() : 0.);
    put(v, "hitDecayMs", decays.empty() ? 100. : quantile(decays, .5));
    put(v, "gap", powerDb(gapEnergy / std::max<juce::int64>(1, length - activeSamples)));
    put(v, "dc", arrayOf(dc));
    put(v, "dcDrift", drift);
    put(v, "clipCount", clips);
    put(v, "firstClip", firstClip);
    put(v, "humHz", mains);
    put(v, "humDb", humDb);
    put(v, "humMargin", humMargin);
    put(v, "relation", relation);
    put(v, "correlation", corr);
    put(v, "crest",
        peak > 0 ? powerDb(peak * peak) -
                       powerDb(std::accumulate(ch.begin(), ch.end(), 0.,
                                               [](double acc, const Channel &c) { return acc + c.squares; }) /
                               (nc * (double)length))
                 : 0.);
    put(v, "octaves", arrayOf(octaves));
    put(v, "lowSpectrum", arrayOf(low));
    if (activeLowFrames) {
        for (auto &p : activeLow)
            p = powerDb(p / activeLowFrames);
        put(v, "activeLowSpectrum", arrayOf(activeLow));
    }
    size_t longestGap = 0, runGap = 0;
    for (auto e : energy) {
        runGap = e < threshold ? runGap + 1 : 0;
        longestGap = std::max(longestGap, runGap);
    }
    put(v, "longestGap", longestGap * hop / rate);
    auto first = std::find_if(energy.begin(), energy.end(), [&](double e) { return e > threshold; });
    put(v, "firstNote", first == energy.end() ? 0. : (first - energy.begin()) * hop / rate);
    put(v, "lowBinHz", lowStep);
    storeDengHuaQiMeasurements(v,dengHuaQiScans,avg,rate/2048);
    put(v, "spectrum", arrayOf(avg));
    put(v, "spectrumPeak", arrayOf(maxSpec));
    put(v, "binHz", rate / 2048);
    put(v, "waveMin", arrayOf(waveMin));
    put(v, "waveMax", arrayOf(waveMax));
    put(v, "signature", arrayOf(signature));
    put(v, "pcmHash", juce::SHA256(chain).toHexString());
    put(v, "envelopeHash", juce::SHA256(envelope).toHexString());
    if (cancel && cancel()) return failure("Cancelled");
    if (!file.existsAsFile() || size != file.getSize() || mtime != file.getLastModificationTime().toMilliseconds())
        return failure("File changed during analysis");
    if (!saveJson(cacheFile(file, cache), v)) put(v, "cacheError", "Cannot save analysis cache");
    return v;
}
Levels measure(const Audio &audio, double rate, bool measureTruePeak) {
    Levels m;
    if (audio.empty() || audio.front().empty())
        return m;
    const size_t n = audio.front().size(), hop = std::max(1, juce::roundToInt(rate / 10));
    Values plain((n + hop - 1) / hop), weighted(plain.size()), blocks, shortTerm;
    double peak = 0;
    auto layout = juce::AudioChannelSet::canonicalChannelSet((int)audio.size()).getChannelTypes();
    int index = 0;
    for (auto &channel : audio) {
        auto weight = loudnessWeight(layout[index++]);
        TruePeak tp;
        auto a = shelf(rate), b = highpass(rate);
        for (size_t i = 0; i < n; ++i) {
            double x = channel[i], y = b.tick(a.tick(x));
            plain[i / hop] += x * x / audio.size();
            weighted[i / hop] += weight * y * y;
            if (measureTruePeak) tp.tick(x);
        }
        if (measureTruePeak) tp.finish();
        peak = std::max(peak, tp.peak);
    }
    for (size_t i = 0; i < plain.size(); ++i) {
        auto count = std::min(hop, n - i * hop);
        plain[i] /= count;
        weighted[i] /= count;
        if (count != hop)
            continue;
        if (i >= 3)
            blocks.push_back(std::accumulate(weighted.begin() + i - 3, weighted.begin() + i + 1, 0.) / 4);
        if (i >= 29 && (i + 1) % 10 == 0)
            shortTerm.push_back(std::accumulate(weighted.begin() + i - 29, weighted.begin() + i + 1, 0.) / 30);
    }
    auto threshold = std::max(1.e-8, *std::max_element(plain.begin(), plain.end()) * .000316228);
    double sum = 0;
    size_t samples = 0;
    for (size_t i = 0; i < plain.size(); ++i)
        if (plain[i] >= threshold) {
            auto k = std::min(hop, n - i * hop);
            sum += plain[i] * k;
            samples += k;
        }
    m.rms = powerDb(sum / std::max<size_t>(1, samples));
    m.peak = powerDb(peak * peak);
    m.integrated = lufs(gated(blocks, std::max(-70., lufs(gated(blocks, -70)) - 10)));
    m.momentary = blocks.empty() ? silenceDb : lufs(*std::max_element(blocks.begin(), blocks.end()));
    m.shortMax = shortTerm.empty() ? silenceDb : lufs(*std::max_element(shortTerm.begin(), shortTerm.end()));
    double rangeThreshold = std::max(-70., lufs(gated(shortTerm, -70)) - 20);
    Values range;
    for (double e : shortTerm)
        if (lufs(e) >= rangeThreshold)
            range.push_back(lufs(e));
    std::sort(range.begin(), range.end());
    m.range = quantile(range, .95) - quantile(range, .1);
    return m;
}
struct HunYinQiMeter::Data {
    double rate;
    int hop, n = 0;
    double energy = 0, pk = 0, tp = 0;
    double masterPower = 0, channelPower = 0, step = 0;
    int ballisticsMs = 300;
    Biquad shelves[2], passes[2];
    TruePeak peaks[2];
    std::deque<double> hops;
    std::map<int, std::pair<double, int>> histogram;
    Reading result;
    explicit Data(double sr)
        : rate(sr), hop(std::max(1, juce::roundToInt(sr * .1))), shelves{shelf(sr), shelf(sr)},
          passes{highpass(sr), highpass(sr)} { setBallistics(300); }
    void setBallistics(int ms) {
        ballisticsMs = std::max(1, ms);
        step = -std::expm1(-1000. / (rate * ballisticsMs));
    }
    void sample(double l, double r, double preFaderPower) {
        masterPower += step * ((l * l + r * r) * .5 - masterPower);
        channelPower += step * (preFaderPower - channelPower);
        int c = 0;
        for (double x : {l, r}) {
            auto y = passes[c].tick(shelves[c].tick(x));
            energy += y * y;
            pk = std::max(pk, std::abs(x));
            peaks[c].tick(x);
            tp = std::max(tp, peaks[c].peak);
            ++c;
        }
        finishSample();
    }
    void finishSample() {
        if (++n < hop)
            return;
        hops.push_back(energy / n);
        if (hops.size() > 30)
            hops.pop_front();
        result.shortTerm = lufs(std::accumulate(hops.begin(), hops.end(), 0.) / hops.size());
        result.peak = powerDb(pk * pk);
        result.truePeak = powerDb(tp * tp);
        result.maximum = std::max(result.maximum, result.truePeak);
        if (hops.size() >= 4) {
            double block = std::accumulate(hops.end() - 4, hops.end(), 0.) / 4;
            if (lufs(block) >= -70) {
                auto &bin = histogram[(int)std::floor(10 * lufs(block))];
                bin.first += block;
                ++bin.second;
            }
            auto average = [&](int floor) {
                double sum = 0;
                int64_t count = 0;
                for (auto it = histogram.lower_bound(floor); it != histogram.end(); ++it) {
                    sum += it->second.first;
                    count += it->second.second;
                }
                return count ? lufs(sum / count) : silenceDb;
            };
            result.integrated = average((int)std::floor(10 * std::max(-70., average(-700) - 10)));
        }
        n = 0;
        energy = pk = tp = 0;
        for (auto &p : peaks)
            p.peak = 0;
    }
};
HunYinQiMeter::HunYinQiMeter(double rate) { reset(rate); }
HunYinQiMeter::~HunYinQiMeter() = default;
void HunYinQiMeter::reset(double rate) { data = std::make_unique<Data>(rate); }
void HunYinQiMeter::setBallistics(int ms) { data->setBallistics(ms); }
void HunYinQiMeter::push(double l, double r, double preFaderPower) { data->sample(l, r, preFaderPower); }
void HunYinQiMeter::pushLoudness(const Audio &audio) {
    if (audio.empty()) return;
    auto *right = audio.size() > 1 ? audio[1].data() : nullptr;
    for (size_t i = 0; i < audio.front().size(); ++i) {
        double l = data->passes[0].tick(data->shelves[0].tick(audio[0][i]));
        double r = right ? data->passes[1].tick(data->shelves[1].tick(right[i])) : 0.;
        data->energy += l * l + r * r;
        data->finishSample();
    }
}
void HunYinQiMeter::decay(double seconds) {
    double factor = std::exp(-std::max(0., seconds) * 1000. / data->ballisticsMs);
    data->masterPower *= factor;
    data->channelPower *= factor;
}
HunYinQiMeter::Reading HunYinQiMeter::reading() const {
    auto result = data->result;
    result.rms = powerDb(data->masterPower);
    result.channelRms = powerDb(data->channelPower);
    return result;
}
} // namespace qianzou
