#include "DengHuaQi.h"
#include <cstddef>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <numbers>
#include <bit>
#include <numeric>

namespace qianzou {
namespace {
constexpr double pi = std::numbers::pi;
using Signal = std::vector<double>;
double amp(double db) { return std::pow(10., db / 20.); }
double number(const var &v, const char *key, double fallback, double lo, double hi) {
    double x = v.getProperty(key, fallback);
    return std::isfinite(x) ? std::clamp(x, lo, hi) : fallback;
}
void event(juce::Array<var> &events, double at, double end, double hz, double strength) {
    if (!events.isEmpty()) {
        auto &v = events.getReference(events.size() - 1);
        if (at <= (double)v["end"] + .009) {
            put(v, "end", std::max(end, (double)v["end"]));
            if (strength > (double)v["strength"]) {
                put(v, "strength", strength);
                put(v, "hz", hz);
            }
            return;
        }
    }
    auto v = object();
    put(v, "start", at);
    put(v, "end", end);
    put(v, "hz", hz);
    put(v, "strength", strength);
    events.add(v);
}
double prominence(const Signal &p, int i) {
    double left = 0, right = 0;
    for (int d = 3; d <= 7; ++d) {
        left += p[i - d];
        right += p[i + d];
    }
    return powerDb(p[i]) - powerDb(std::max(left, right) / 5.);
}
struct Curve {
    double low, mid, high, q;
    std::array<double, 3> weights(double hz) const {
        double oct = std::log2(std::max(1., hz) / mid) * q;
        return {1. / (1. + std::pow(hz / low, 3.)), std::exp(-.5 * oct * oct),
                1. / (1. + std::pow(high / std::max(1., hz), 3.))};
    }
};
Curve shape(const var &v) {
    return {number(v, "lowHz", 180, 35, 1200), number(v, "midHz", 1100, 120, 6500),
            number(v, "highHz", 4600, 1000, 18000), number(v, "q", 1, .35, 3.)};
}
struct Response {
    Curve curve;
    std::array<double, 3> gains{};
    double trim = 0;
    explicit Response(const var &v) : curve(shape(v)) {
        double tone = number(v, "tone", 100, 0, 150) / 100, fix = number(v, "fix", 100, 0, 150) / 100;
        int i = 0;
        for (auto key : {"low", "mid", "high"}) {
            double base = v[juce::Identifier(String("auto") + key)];
            gains[i++] = tone * ((base < 0 ? base * fix : base) + number(v, key, 0, -15, 15));
        }
        trim = v["trim"];
    }
    double db(double hz) const {
        auto w = curve.weights(hz);
        return trim + std::inner_product(w.begin(), w.end(), gains.begin(), 0.);
    }
};
// Reference values describe energy per octave relative to the centre of the instrument's usable range.
// Sparse or absent bands are excluded from the fit so a lone note cannot request broadband boosts.
std::array<double, 3> target(const Type &k) {
    static const std::map<String, std::array<double, 3>> curves{{"Kick", {7, -2, -8}},
                                                                {"Snare", {0, 2, -2}},
                                                                {"Tom", {5, 0, -6}},
                                                                {"Overheads", {-3, 0, 2}},
                                                                {"Hi-hat", {-8, 0, 4}},
                                                                {"Ride", {-6, 1, 3}},
                                                                {"Cymbals", {-6, 0, 3}},
                                                                {"Room", {2, -1, -4}},
                                                                {"Drum Stem", {1, 0, -1}},
                                                                {"Drum loop", {1, 0, -1}},
                                                                {"Claps", {-5, 2, 0}},
                                                                {"Shaker", {-8, -1, 4}},
                                                                {"Tambourine", {-6, 0, 3}},
                                                                {"Congas/bongos/cajón"_js, {4, 1, -3}},
                                                                {"Percussion (other)", {0, 1, 0}},
                                                                {"Electric bass", {6, 0, -7}},
                                                                {"Double bass", {5, 1, -5}},
                                                                {"Synth bass / 808", {7, -1, -8}},
                                                                {"Lead vocal", {-4, 2, -2}},
                                                                {"Lead vocal double", {-4, 1, -2}},
                                                                {"Backing vocals", {-4, 1, -3}},
                                                                {"Choir (ensemble)", {-2, 1, -2}},
                                                                {"Acoustic guitar", {-2, 0, 1}},
                                                                {"Electric guitar", {-3, 2, -4}},
                                                                {"Banjo/mandolin/ukulele", {-5, 2, 0}},
                                                                {"Electric piano", {2, 0, -3}},
                                                                {"Organ", {1, 1, -4}},
                                                                {"Synth pad", {1, -1, -1}},
                                                                {"Lead synth", {-2, 2, 0}},
                                                                {"Vibraphone/marimba/glockenspiel", {-2, 1, -2}},
                                                                {"Strings (section)", {-1, 1, 2}},
                                                                {"Violin/viola", {-5, 2, 1}},
                                                                {"Cello", {3, 1, -2}},
                                                                {"Harp", {1, 0, 1}},
                                                                {"Brass (section)", {-2, 2, 0}},
                                                                {"Trumpet", {-5, 3, 1}},
                                                                {"Trombone", {1, 2, -2}},
                                                                {"Saxophone", {-2, 2, -2}},
                                                                {"Flute/clarinet…"_js, {-5, 1, 1}},
                                                                {"Harmonica", {-5, 2, -1}}};
    if (auto it = curves.find(k.name); it != curves.end())
        return it->second;
    // A flat octave-energy reference suits piano and unspecified or electronic sources.
    return {0, 0, 0};
}
std::array<double, 3> fitCurve(const Track &t, Curve curve) {
    auto bins = t.data["spectrum"];
    double step = t.data["binHz"];
    auto ref = target(types()[t.classification.type]);
    if (!bins.isArray() || step <= 0)
        return {};
    std::array<double, 24> bands{};
    bands.fill(silenceDb);
    for (int j = 0; j < 24; ++j) {
        double hz = 64 * std::exp2(j / 3.), lower = hz / std::exp2(1. / 6), upper = hz * std::exp2(1. / 6.);
        if (lower < step || upper > step * (bins.size() - 1))
            continue;
        int lo = (int)std::ceil(lower / step), hi = (int)std::ceil(upper / step);
        if (hi <= lo)
            continue;
        double p = 0;
        for (int i = lo; i < hi; ++i)
            p += std::pow(10., (double)bins[i] / 10);
        bands[j] = powerDb(p / (hi - lo) * (upper - lower) / step);
    }
    double strongest = *std::max_element(bands.begin(), bands.end()), matrix[4][5]{};
    int count = 0;
    for (int j = 0; j < 24; ++j)
        if (bands[j] > -100 && bands[j] > strongest - 30) {
            ++count;
            auto w = curve.weights(64 * std::exp2(j / 3.));
            std::array<double, 4> a{1, w[0], w[1], w[2]};
            double y = std::inner_product(w.begin(), w.end(), ref.begin(), 0.) - bands[j];
            for (int i = 0; i < 4; ++i) {
                for (int k = 0; k < 4; ++k)
                    matrix[i][k] += a[i] * a[k];
                matrix[i][4] += a[i] * y;
            }
        }
    if (count < 7)
        return {};
    for (int i = 1; i < 4; ++i)
        matrix[i][i] += .24; // Shrink poorly supported bands toward unity.
    for (int i = 0; i < 4; ++i) {
        auto pivot = matrix[i][i];
        for (int k = i; k < 5; ++k)
            matrix[i][k] /= pivot;
        for (int j = 0; j < 4; ++j)
            if (i != j) {
                double f = matrix[j][i];
                for (int k = i; k < 5; ++k)
                    matrix[j][k] -= f * matrix[i][k];
            }
    }
    return {std::clamp(matrix[1][4], -7., 7.), std::clamp(matrix[2][4], -5., 5.),
            std::clamp(matrix[3][4], -7., 7.)};
}
void spectralFilter(Audio &a, double rate, const std::function<double(double)> &gain) {
    size_t n = std::bit_ceil((size_t)std::clamp(rate / 10., 2048., 32768.));
    Signal response(n);
    for (size_t i = 0; i <= n / 2; ++i) {
        response[i] = gain(rate * i / n);
        if (i)
            response[n - i] = response[i];
    }
    zeroPhaseResponse(a, response);
}
void timedCut(Audio &a, double rate, const var &events, double reduction, bool quChiYin) {
    if (reduction <= 0 || !events.size() || a.empty())
        return;
    // Process each marked event with lookaround. Cosine ramps leave the surrounding vowel bit-for-bit intact.
    for (int j = 0; j < events.size(); ++j) {
        auto e = events[j];
        double hz = number(e, "hz", quChiYin ? 6500 : 85, 25, rate * .49);
        size_t first = (size_t)std::clamp(std::floor((double)e["start"] * rate), 0., (double)a[0].size());
        size_t end = (size_t)std::clamp(std::ceil((double)e["end"] * rate), 0., (double)a[0].size());
        if (end <= first)
            continue;
        size_t pad = (size_t)(rate * .038), lo = first > pad ? first - pad : 0,
               hi = std::min(a[0].size(), end + pad);
        Audio band;
        for (auto &s : a)
            band.emplace_back(s.begin() + lo, s.begin() + hi);
        spectralFilter(band, rate, [&](double f) {
            if (!quChiYin)
                return 1. / (1 + std::pow(f / std::clamp(2.1 * hz, 95., 210.), 6.));
            return std::exp(-.5 * std::pow(std::log2(std::max(1., f) / hz) / .48, 2));
        });
        double cut = 1 - amp(-std::min(reduction, std::max(0., (double)e["strength"])));
        double ramp = std::max(1., std::min(.007 * rate, (end - first) / 3.));
        for (size_t i = first; i < end; ++i) {
            double blend = .5 - .5 * std::cos(pi * std::clamp(std::min(i - first, end - 1 - i) / ramp, 0., 1.));
            for (size_t ch = 0; ch < a.size(); ++ch)
                a[ch][i] -= cut * blend * band[ch][i - lo];
        }
    }
}
void applyGongZhenYiZhi(Audio &a, double rate, const var &bands, double depth, bool drum, double protect) {
    for (int i = 0; i < bands.size(); ++i) {
        double hz = bands[i]["hz"];
        if (hz < protect || hz >= .48 * rate)
            continue;
        double w = 2 * pi * hz / rate, alpha = std::sin(w) / (2 * 17.), den = 1 + alpha, b = alpha / den,
               a1 = -2 * std::cos(w) / den, a2 = (1 - alpha) / den;
        double maxCut = 1 - amp(-std::min(depth, (double)bands[i]["db"]));
        const double fast = std::exp(-1 / (rate * .005)), slow = std::exp(-1 / (rate * .065));
        for (auto &s : a) {
            double z1 = 0, z2 = 0, r = 0, total = 0, body = 0;
            int guard = 0;
            for (auto &x : s) {
                double band = b * x + z1;
                z1 = z2 - a1 * band;
                z2 = -b * x - a2 * band;
                total = fast * total + (1 - fast) * x * x;
                r = fast * r + (1 - fast) * band * band;
                if (drum && total > 3.5 * std::max(1.e-9, body))
                    guard = (int)(.012 * rate);
                body = slow * body + (1 - slow) * x * x;
                double mix = std::clamp((r / std::max(1.e-12, total) - .028) / .17, 0., 1.);
                if (guard > 0)
                    --guard;
                else
                    x -= maxCut * mix * band;
            }
        }
    }
}
// A centred 63-tap Blackman half-band runs only on the nonlinear residual. Cascaded 2x stages
// reject folded harmonics while the unshaped signal keeps its original samples and timing.
const Signal &halfband() {
    static const Signal h = [] {
        Signal taps(63);
        double sum = 0;
        for (int k = -31; k <= 31; ++k) {
            double win = .42 + .5 * std::cos(pi * k / 31) + .08 * std::cos(2 * pi * k / 31);
            taps[k + 31] = k == 0 ? .5 : (k % 2 ? std::sin(.5 * pi * k) / (pi * k) * win : 0.);
            if (k)
                sum += taps[k + 31];
        }
        for (int i = 0; i < 63; ++i)
            if (i != 31)
                taps[i] *= .5 / sum;
        return taps;
    }();
    return h;
}
template <typename Sample>
inline double halfbandPairs(Sample sample) {
    const auto &taps = halfband();
    double sums[4]{};
    for (int j = 0; j < 16; j += 4)
        for (int k = 0; k < 4; ++k) sums[k] += taps[2 * (j + k)] * sample(j + k);
    return sums[0] + sums[1] + sums[2] + sums[3];
}
Signal twice(const Signal &in) {
    Signal out(in.size() * 2);
    auto at = [&](int64_t i) { return i >= 0 && i < int64_t(in.size()) ? in[i] : 0.; };
    for (int64_t i = 0; i < int64_t(in.size()); ++i) {
        out[2 * i] = in[i];
        double odd = i >= 15 && i + 16 < int64_t(in.size())
            ? halfbandPairs([&](int k) { return in[i + 16 - k] + in[i - 15 + k]; })
            : halfbandPairs([&](int k) { return at(i + 16 - k) + at(i - 15 + k); });
        out[2 * i + 1] = 2 * odd;
    }
    return out;
}
Signal half(const Signal &in) {
    Signal out(in.size() / 2);
    auto at = [&](int64_t i) { return i >= 0 && i < int64_t(in.size()) ? in[i] : 0.; };
    for (int64_t i = 0; i < int64_t(out.size()); ++i) {
        auto p = 2 * i;
        double odd = p >= 31 && p + 31 < int64_t(in.size())
            ? halfbandPairs([&](int k) { return in[p - 31 + 2*k] + in[p + 31 - 2*k]; })
            : halfbandPairs([&](int k) { return at(p - 31 + 2*k) + at(p + 31 - 2*k); });
        out[i] = .5 * in[p] + odd;
    }
    return out;
}
enum class Shape { soft, medium, hard, tube };
Shape character(String name) {
    return name == "Tube"     ? Shape::tube
           : name == "Hard"   ? Shape::hard
           : name == "Medium" ? Shape::medium
                              : Shape::soft;
}
double bend(double x, Shape c) {
    double a = std::abs(x), k = c == Shape::hard     ? .93
                                : c == Shape::medium ? .72
                                : c == Shape::tube   ? (x < 0 ? .55 : .82)
                                                     : .58;
    if (a <= k)
        return x;
    double u = (a - k) / (1 - k), shaped;
    if (c == Shape::hard)
        shaped = u < 1 ? u - u * u * .5 : .5;
    else if (c == Shape::medium)
        shaped = u / std::sqrt(1 + u * u);
    else
        shaped = std::tanh(u);
    return std::copysign(k + (1 - k) * shaped, x);
}
} // namespace
void DengHuaQiScan::push(const Signal &p, double rate, double start) {
    int n = (int)p.size();
    if (n < 24)
        return;
    double step = rate / (2 * (n - 1)), total = std::accumulate(p.begin() + 1, p.end(), 0.);
    if (total < 1e-8)
        return;
    if (votes.empty()) {
        votes.resize(n);
        frequencySum.resize(n);
    }
    ++activeFrames;
    auto peak = *std::max_element(p.begin() + 1, p.end());
    double low = 0, mid = 0, high = 0, lowHz = 0, highHz = 0;
    for (int i = 1; i < n; ++i) {
        double f = i * step;
        if (f >= 25 && f < 145) {
            low += p[i];
            lowHz += f * p[i];
        }
        if (f >= 170 && f < 3700)
            mid += p[i];
        if (f >= 4300 && f < 12200) {
            high += p[i];
            highHz += f * p[i];
        }
        if (i < 7 || i + 7 >= n || f < 90 || f > 15000 || p[i] < peak * .0008 || p[i] <= p[i - 1] ||
            p[i] < p[i + 1])
            continue;
        if (prominence(p, i) > 9.) {
            double l = powerDb(p[i - 1]), c = powerDb(p[i]), r = powerDb(p[i + 1]);
            votes[i]++;
            frequencySum[i] += (i + std::clamp(.5 * (r - l) / std::max(.001, 2 * c - r - l), -.5, .5)) * step;
        }
    }
    double end = start + 1 / step;
    if (high > 2.e-7 && high > .43 * total)
        event(esses, start, end, highHz / high, std::clamp(powerDb(high / std::max(1.e-10, mid)) + 6., 0., 16.));
    if (low > 1.e-6 && low > .64 * total)
        event(blasts, start, end, lowHz / low, std::clamp(powerDb(low / std::max(1.e-10, mid)) + 3., 0., 24.));
}
void storeDengHuaQiMeasurements(var &v, const std::vector<DengHuaQiScan> &scans, const Signal &meanDb, double step) {
    std::vector<std::pair<double, var>> candidates;
    Signal p;
    for (auto db : meanDb)
        p.push_back(std::pow(10., db / 10.));
    juce::Array<var> ss, pp;
    for (auto &s : scans) {
        for (size_t i = 7; i + 7 < s.votes.size(); ++i)
            if (s.votes[i] >= std::max(3, (int)std::ceil(.24 * s.activeFrames))) {
                double db = prominence(p, (int)i);
                if (db < 8)
                    continue;
                auto b = object();
                put(b, "hz", s.frequencySum[i] / s.votes[i]);
                put(b, "db", std::clamp((db - 4) * .56, 1., 12.));
                put(b, "persistence", (double)s.votes[i] / s.activeFrames);
                candidates.emplace_back(db * std::sqrt((double)s.votes[i] / s.activeFrames), b);
            }
        ss.addArray(s.esses);
        pp.addArray(s.blasts);
    }
    std::sort(candidates.begin(), candidates.end(), [](auto &a, auto &b) { return a.first > b.first; });
    juce::Array<var> chosen;
    for (auto &[score, b] : candidates) {
        bool near = false;
        for (auto &other : chosen)
            near |= std::abs((double)other["hz"] - (double)b["hz"]) < std::max(step * 2, .055 * (double)b["hz"]);
        if (!near)
            chosen.add(b);
        if (chosen.size() == 4)
            break;
    }
    auto shortEvents = [](juce::Array<var> &all, double maxDuration) {
        for (int i = all.size(); i-- > 0;)
            if ((double)all[i]["end"] - (double)all[i]["start"] > maxDuration || (double)all[i]["strength"] < 1)
                all.remove(i);
    };
    auto merge = [](juce::Array<var> &events) {
        std::vector<var> sorted(events.begin(), events.end());
        std::sort(sorted.begin(), sorted.end(),
                  [](auto &a, auto &b) { return (double)a["start"] < (double)b["start"]; });
        events.clear();
        for (auto &v : sorted)
            event(events, v["start"], v["end"], v["hz"], v["strength"]);
    };
    merge(ss);
    merge(pp);
    shortEvents(ss, .55);
    shortEvents(pp, .31);
    put(v, "resonances", chosen);
    put(v, "sibilants", ss);
    put(v, "plosives", pp);
}
var dengHuaQiProposal(const Track &t, const String &preset, double fundamental) {
    auto v = object();
    auto &type = types()[t.classification.type];
    bool voice = type.family == "Vocals";
    bool offer = type.family != "Effects" && type.name != "Click track" && type.name != "Mix";
    put(v, "enabled",
        offer && !(type.family == "Guitars" && t.classification.version == "DI") && preset != "Clean only" &&
            preset != "As recorded");
    put(v, "offered", offer);
    put(v, "tone", preset == "Gentle" ? 58. : 100.);
    put(v, "fix", preset == "Gentle" ? 65. : 100.);
    put(v, "lowHz", type.family == "Bass" || type.name == "Kick" ? 110. : 210.);
    put(v, "midHz", voice ? 1350. : 970.);
    put(v, "highHz", voice ? 5200. : 4300.);
    put(v, "q", .95);
    auto gains = fitCurve(t, shape(v));
    int i = 0;
    for (auto k : {"low", "mid", "high"}) {
        put(v, k, 0.);
        put(v, String("auto") + k, gains[i++]);
    }
    put(v, "gongZhenYiZhi", t.data["resonances"].size() > 0);
    put(v, "gongZhenYiZhiDb", preset == "Gentle" ? 3.5 : 7.);
    put(v, "voice", voice);
    put(v, "drum", type.family == "Drums and percussion");
    put(v, "protectHz", type.name == "Kick" ? std::max(130., fundamental * 1.5) : 0.);
    put(v, "quChiYin", voice && t.data["sibilants"].size() > 0);
    put(v, "quChiYinDb", 5.);
    put(v, "quPenMai", voice && t.data["plosives"].size() > 0);
    put(v, "quPenMaiDb", 10.);
    return v;
}
void updateDengHuaQiTrim(var &v, const var &d) {
    put(v, "trim", 0.);
    Response response(v);
    double in = 0, out = 0;
    auto bins = d["spectrum"];
    double step = d["binHz"];
    for (int i = 1; i < bins.size(); ++i) {
        double power = std::pow(10., (double)bins[i] / 10.);
        in += power;
        out += power * std::pow(10., response.db(step * i) / 10.);
    }
    if (in > 1.e-12 && out > 1.e-12)
        put(v, "trim", powerDb(in / out));
}
var xiaoFengQiProposal(const Track &t, const String &preset) {
    auto v = object();
    auto &k = types()[t.classification.type];
    double crest = t.data["crest"];
    bool autoType =
        k.family == "Drums and percussion" && !StringArray{"Room", "Drum Stem", "Drum loop"}.contains(k.name);
    bool use = autoType && crest > 11. && (double)t.data["truePeak"] > -55.;
    put(v, "enabled", use && preset != "As recorded" && preset != "Clean only");
    put(v, "offered", use);
    put(v, "character",
        k.name == "Tom" || k.family == "Vocals"                                  ? "Tube"
        : StringArray{"Overheads", "Cymbals", "Hi-hat", "Ride"}.contains(k.name) ? "Hard"
        : k.name == "Kick" || k.family == "Bass"                                 ? "Medium"
                                                                                 : "Soft");
    // Leave roughly 11 dB of crest; shave a third of the excess, capped at 5 dB automatically.
    put(v, "shave", std::clamp(.34 * (crest - 9.), .7, 5.));
    put(v, "peakMatch", true);
    return v;
}
double dengHuaQiParameter(const String &key, double x) {
    if (key == "lowHz")
        return std::round(std::clamp(x, 35., 1200.));
    if (key == "midHz")
        return std::round(std::clamp(x, 120., 6500.));
    if (key == "highHz")
        return std::round(std::clamp(x, 1000., 18000.));
    if (key == "q")
        return std::round(20 * std::clamp(x, .35, 3.)) / 20;
    if (key == "tone" || key == "fix")
        return std::round(std::clamp(x, 0., 150.));
    return std::round(10 * std::clamp(x, -15., 15.)) / 10.;
}
double dengHuaQiResponse(const var &v, double hz) { return Response(v).db(hz); }
double combinedResponse(const Track &t, double hz, int hpfOrder) {
    auto op = t.plan["dengHuaQi"];
    double db = enabled(op) ? dengHuaQiResponse(value(op), hz) : 0;
    double rate = std::max(4000., (double)t.data["rate"]);
    for (bool hp : {true, false}) {
        auto f = t.plan[hp ? "hpf" : "lpf"];
        if (!enabled(f))
            continue;
        auto v = value(f);
        double cut = number(v, "hz", hp ? 40 : 18000, 5., rate * .48);
        int slope = filterSlope(v, hp, hpfOrder);
        double ratio = std::tan(pi * std::min(hz / rate, .499999)) / std::tan(pi * cut / rate);
        db -= 10 * std::log10(1 + std::pow(hp ? 1 / std::max(1.e-8, ratio) : ratio, slope / 3.));
    }
    return db;
}
void dengHuaQiWarnings(Track &t) {
    std::erase_if(t.warnings, [](const Warning &w) {
        return w.name == "Sibilance" || w.name == "Plosives" || w.name == "Resonance";
    });
    auto op = t.plan["dengHuaQi"], v = value(op);
    for (auto [key, label, switchKey, dbKey] : {std::tuple{"sibilants", NEEDS_TRANS("Sibilance"), "quChiYin", "quChiYinDb"},
                                                {"plosives", NEEDS_TRANS("Plosives"), "quPenMai", "quPenMaiDb"},
                                                {"resonances", NEEDS_TRANS("Resonance"), "gongZhenYiZhi", "gongZhenYiZhiDb"}}) {
        bool ring = String(key) == "resonances";
        if (!ring && !(bool)v["voice"])
            continue;
        auto marks = t.data[key];
        if (!marks.size())
            continue;
        int worst = -1, count = 0;
        double sum = 0, attenuation = 0;
        for (int i = 0; i < marks.size(); ++i) {
            double hz = marks[i]["hz"];
            if (ring && hz < (double)v["protectHz"])
                continue;
            ++count;
            sum += hz;
            attenuation += std::min((double)v[dbKey], (double)marks[i][ring ? "db" : "strength"]);
            if (worst < 0 ||
                (double)marks[i][ring ? "db" : "strength"] > (double)marks[worst][ring ? "db" : "strength"])
                worst = i;
        }
        if (!count)
            continue;
        bool fixed = enabled(op) && (!ring || (double)v["tone"] > 0) && (bool)v[switchKey] && (double)v[dbKey] > 0;
        String detail = String(count) + (ring ? " persistent peaks" : " events") + ", centre " +
                        String(sum / count, 0) + " Hz; strongest " + String((double)marks[worst]["hz"], 0) + " Hz";
        if (!ring)
            detail += " at " + String((double)marks[worst]["start"], 2) + " s";
        if (fixed)
            detail += ". Planned mean cut " + String(attenuation / count, 1) + " dB.";
        t.warnings.push_back({label,
                              ring                         ? "Resonance control"
                              : String(key) == "sibilants" ? "De-esser"
                                                           : "Plosive reduction",
                              detail, fixed ? Warning::grey : Warning::amber, false, fixed});
    }
}
void applyDengHuaQi(Audio &a, double rate, const var &v, const var &d) {
    if (!(bool)v["enabled"] || a.empty())
        return;
    Response eq(v);
    if (std::any_of(eq.gains.begin(), eq.gains.end(), [](double x) { return std::abs(x) > 1.e-8; }))
        spectralFilter(a, rate, [&](double hz) { return amp(eq.db(hz)); });
    if (number(v, "tone", 100, 0, 150) > 0 && v["gongZhenYiZhi"])
        applyGongZhenYiZhi(a, rate, d["resonances"], number(v, "gongZhenYiZhiDb", 7, 0, 24), v["drum"], v["protectHz"]);
    if (v["voice"] && v["quChiYin"])
        timedCut(a, rate, d["sibilants"], number(v, "quChiYinDb", 5, 0, 12), true);
    if (v["voice"] && v["quPenMai"])
        timedCut(a, rate, d["plosives"], number(v, "quPenMaiDb", 10, 0, 24), false);
}
double xiaoFengQiCurve(double x, String c) { return bend(x, character(c)); }
XiaoFengQiReading applyXiaoFengQi(Audio &a, double sr, const var &v, double ceiling, const Cancel &cancel) {
    XiaoFengQiReading r;
    if (!v["enabled"] || a.empty() || a.front().empty())
        return r;
    const double shave = number(v, "shave", 2, 0, 10);
    if (shave == 0)
        return r;
    r.inputPeak = measure(a, sr).peak;
    if (r.inputPeak <= silenceDb)
        return r;
    // Estimate the usual loud transient from active 40 ms maxima. Outliers can be at most 8 dB above it.
    Signal peaks;
    size_t window = std::max(1, (int)(sr * .04));
    double loud = amp(r.inputPeak - 20);
    for (size_t i = 0; i < a[0].size(); i += window) {
        double peak = 0;
        for (auto &ch : a)
            for (size_t j = i; j < std::min(i + window, ch.size()); ++j)
                peak = std::max(peak, std::abs(ch[j]));
        if (peak >= loud)
            peaks.push_back(peak);
    }
    double typical = r.inputPeak;
    if (!peaks.empty()) {
        auto q = peaks.begin() + (size_t)(.85 * (peaks.size() - 1));
        std::nth_element(peaks.begin(), q, peaks.end());
        typical = std::max(r.inputPeak - 8, powerDb((*q) * (*q)));
    }
    r.knee = typical - shave;
    double cap = amp(r.knee);
    auto c = character(v["character"].toString());
    int stages = sr <= 64000 ? 2 : 1;
    for (auto &s : a) {
        Signal carry;
        // 64 original-rate samples cover both centred interpolation/decimation stages.
        for (size_t pos = 0; pos < s.size(); pos += 65536) {
            if (cancel && cancel()) throw std::runtime_error("Cancelled");
            size_t end = std::min(s.size(), pos + 65536), right = std::min(s.size(), end + 64);
            Signal block = carry;
            size_t left = carry.size();
            block.insert(block.end(), s.begin() + pos, s.begin() + right);
            carry.assign(s.begin() + end - std::min<size_t>(64, end - pos), s.begin() + end);
            auto up = twice(block);
            if (stages == 2)
                up = twice(up);
            for (auto &x : up)
                x = cap * bend(x / cap, c) - x;
            auto residual = half(up);
            if (stages == 2)
                residual = half(residual);
            for (size_t i = pos; i < end; ++i)
                s[i] += residual[left + i - pos];
        }
    }
    double shaved = measure(a, sr).peak;
    r.reduction = r.inputPeak - shaved;
    r.makeup = std::min((bool)v.getProperty("peakMatch", true) ? r.reduction : 0., ceiling - shaved);
    double gain = amp(r.makeup);
    for (auto &ch : a)
        for (auto &x : ch)
            x *= gain;
    return r;
}
Audio difference(const Audio &after, const Audio &before) {
    auto out = after;
    if (before.empty())
        return out;
    for (size_t c = 0; c < out.size(); ++c) {
        auto &original = before[std::min(c, before.size() - 1)];
        for (size_t i = 0; i < std::min(out[c].size(), original.size()); ++i)
            out[c][i] -= original[i];
    }
    return out;
}
} // namespace qianzou
