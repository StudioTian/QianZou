#include "Music.h"
#include <cstddef>
#include <utility>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <numbers>
#include <numeric>
#include <set>

namespace qianzou {
namespace {
using Signal = std::vector<double>;
double interpolate(const Signal &s, double at) {
    auto i = (int64_t)std::floor(at);
    double f = at - i;
    auto x = [&](int64_t n) { return n >= 0 && n < (int64_t)s.size() ? s[(size_t)n] : 0.; };
    double a = x(i - 1), b = x(i), c = x(i + 1), d = x(i + 2);
    return b + .5 * f * (c - a + f * (2 * a - 5 * b + 4 * c - d + f * (3 * (b - c) + d - a)));
}
void rotatePhase(Signal &s, double rate, double frequency, bool reverse) {
    double k = std::tan(std::numbers::pi * std::clamp(frequency, 5., rate * .44) / rate), a = (k - 1) / (k + 1),
           z = 0;
    auto tick = [&](double &x) {
        double y = a * x + z;
        z = x - a * y;
        x = y;
    };
    if (reverse)
        for (auto i = s.rbegin(); i != s.rend(); ++i)
            tick(*i);
    else
        for (auto &x : s)
            tick(x);
}
Signal band(const Signal &s, double sr) {
    Signal b(s.size());
    double low = 0, dc = 0, k = 1 - std::exp(-2 * std::numbers::pi * 1500 / sr),
           h = 1 - std::exp(-2 * std::numbers::pi * 32 / sr);
    for (size_t i = 0; i < s.size(); ++i) {
        low += k * (s[i] - low);
        dc += h * (low - dc);
        b[i] = low - dc;
    }
    return b;
}
var setting(double ms, bool flip, double hz = 0, bool reverse = false) {
    auto v = object();
    put(v, "ms", ms);
    put(v, "invert", flip);
    put(v, "phaseHz", hz);
    put(v, "reverse", reverse);
    return v;
}
struct Fit {
    int lag = 0;
    double score = -2;
};
double scoreAt(const Signal &x, const Signal &y, const std::vector<int> &windows, int lag, int polarity,
               int width) {
    double xx = 0, yy = 0, xy = 0;
    for (auto start : windows)
        for (int j = start; j < start + width; j += 2) {
            double a = x[j], b = y[j + lag];
            xx += a * a;
            yy += b * b;
            xy += a * b;
        }
    return polarity * xy / std::sqrt(std::max(1e-30, xx * yy));
}
bool timePairs(const var &items) {
    if (!items.isArray())
        return false;
    for (int i = 0; i < items.size(); ++i) {
        if (items[i].size() != 2 || !std::isfinite((double)items[i][0]) || !std::isfinite((double)items[i][1]))
            return false;
    }
    return true;
}
var operation(var proposed, const var &u, String reason) {
    auto v = proposed.clone();
    overlayProperties(v, u);
    auto op = object();
    put(op, "proposed", proposed);
    put(op, "user", u);
    put(op, "value", v);
    put(op, "reason", reason);
    return op;
}
} // namespace
var measureDuiQi(const Signal &ref, const Signal &mic, double rate, bool rotation) {
    auto result = object(), options = object();
    auto x = band(ref, rate), y = band(mic, rate);
    const int lag = std::max(1, (int)std::round(rate * .022)), width = std::max(8, (int)std::round(rate * .065)),
              n = (int)std::min(x.size(), y.size());
    std::vector<std::pair<double, int>> peaks;
    for (int i = lag + 1; i + width + lag + 1 < n; i += width) {
        double energy = 0;
        for (int j = i; j < i + width; j += 2)
            energy += x[j] * x[j];
        if (energy > 1e-10)
            peaks.emplace_back(energy, i);
    }
    std::sort(peaks.rbegin(), peaks.rend());
    std::vector<int> windows;
    for (auto [power, i] : peaks) {
        if (windows.size() == 8)
            break;
        windows.push_back(i);
    }
    auto zero = setting(0, false);
    put(result, "options", options);
    put(result, "enabled", false);
    put(result, "offered", false);
    if (windows.empty()) {
        put(result, "reason", "No shared measurable attacks.");
        return result;
    }
    double before = scoreAt(x, y, windows, 0, 1, width), xx = 0, yy = 0;
    for (auto i : windows)
        for (int j = i; j < i + width; j += 2) {
            xx += x[j] * x[j];
            yy += y[j] * y[j];
        }
    double balance = 2 * std::sqrt(xx * yy) / std::max(1e-20, xx + yy);
    auto evaluate = [&](const Signal &source, int sign, bool onlyZero, double hz, bool reverse) {
        Fit best;
        for (int l = onlyZero ? 0 : -lag; l <= (onlyZero ? 0 : lag); ++l) {
            auto sc = scoreAt(x, source, windows, l, sign, width);
            if (sc > best.score + 1.e-8 || (std::abs(sc - best.score) < 1.e-8 && std::abs(l) < std::abs(best.lag)))
                best = {l, sc};
        }
        double delta = 0;
        if (!onlyZero && std::abs(best.lag) < lag) {
            double l = scoreAt(x, source, windows, best.lag - 1, sign, width),
                   r = scoreAt(x, source, windows, best.lag + 1, sign, width);
            if (2 * best.score - l - r > 1.e-10)
                delta = std::clamp(.5 * (r - l) / (2 * best.score - l - r), -.5, .5);
        }
        auto v = setting(-1000 * (best.lag + delta) / rate, sign < 0, hz, reverse);
        put(v, "correlation", best.score);
        put(v, "gainDb",
            10 * std::log10(std::max(1e-8, 1 + balance * best.score) / std::max(1e-8, 1 + balance * before)));
        return v;
    };
    auto a = evaluate(y, 1, false, 0, false), b = evaluate(y, -1, false, 0, false),
         c = evaluate(y, -1, true, 0, false);
    put(options, "A", a);
    put(options, "B", b);
    put(options, "C", c);
    auto best = (double)a["correlation"] >= (double)b["correlation"] ? a : b;
    if (rotation) {
        var d;
        double top = -2;
        for (double hz : {55., 85., 125., 200.})
            for (bool rev : {false, true}) {
                auto part = y;
                rotatePhase(part, rate, hz, rev);
                for (int sign : {1, -1}) {
                    auto v = evaluate(part, sign, false, hz, rev);
                    if ((double)v["correlation"] > top) {
                        d = v;
                        top = v["correlation"];
                    }
                }
            }
        put(options, "D", d);
        if (top > (double)best["correlation"] + .018)
            best = d;
    }
    bool use = (double)best["correlation"] > .53 && (double)best["gainDb"] > .12;
    put(options, "AUTO", use ? best : zero);
    put(result, "enabled", use);
    put(result, "offered", use);
    put(result, "before", before);
    put(result, "reason",
        "Correlation " + String(before, 2) + " to " + String((double)best["correlation"], 2) + ", summed band " +
            String((double)best["gainDb"], 2) + " dB over " + String((int)windows.size()) + " attack windows.");
    return result;
}
void applyMicDuiQi(Audio &audio, double rate, const var &v, bool applyPolarity) {
    double shift = std::clamp((double)v["ms"], -100., 100.) * rate / 1000;
    for (auto &s : audio) {
        if ((double)v["phaseHz"] > 0)
            rotatePhase(s, rate, v["phaseHz"], v["reverse"]);
        if (std::abs(shift) > 1e-9) {
            auto src = s;
            for (size_t i = 0; i < s.size(); ++i)
                s[i] = interpolate(src, i - shift);
        }
        if (applyPolarity && (bool)v["invert"])
            for (auto &x : s)
                x = -x;
    }
}
var vocalEvents(const Signal &env, double hop) {
    juce::Array<var> events;
    if (env.empty())
        return events;
    double peak = *std::max_element(env.begin(), env.end());
    int first = -1, last = 0;
    double recent = 0;
    auto end = [&] {
        if (first >= 0 && (last + 1 - first) * hop >= .045)
            events.add(juce::Array<var>{first * hop, (last + 1) * hop});
        first = -1;
    };
    for (int i = 0; i < (int)env.size(); ++i) {
        recent = std::max(env[i], recent * .97);
        if (env[i] > std::max({.00025, .018 * peak, .085 * recent})) {
            if (first < 0)
                first = i;
            last = i;
        } else if ((i - last) * hop >= .035)
            end();
    }
    end();
    return events;
}
var vocalMap(const var &events, const var &guide, double amount, double tolerance) {
    juce::Array<var> points;
    if (!timePairs(events) || !timePairs(guide))
        return points;
    int g = 0;
    double previous = -1;
    for (int i = 0; i < events.size(); ++i) {
        double a = events[i][0], b = events[i][1];
        while (g + 1 < guide.size() && std::abs((double)guide[g + 1][0] - a) < std::abs((double)guide[g][0] - a))
            ++g;
        if (g >= guide.size() || std::abs((double)guide[g][0] - a) > .24)
            continue;
        auto aim = [&](double t, double to) {
            return std::abs(to - t) * 1000 <= tolerance
                       ? t
                       : t + std::clamp(amount * .01, 0., 1.) * std::clamp(to - t, -.16, .16);
        };
        auto l = aim(a, guide[g][0]), r = aim(b, guide[g][1]);
        ++g;
        if (l <= previous || r <= l + .015)
            continue;
        points.add(juce::Array<var>{a, l});
        points.add(juce::Array<var>{b, r});
        previous = r;
    }
    return points;
}
double mappedTime(double time, const var &map, bool inverse) {
    int x = inverse ? 1 : 0, y = 1 - x;
    if (!map.size())
        return time;
    int lo = 0, hi = map.size();
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if ((double)map[mid][x] < time)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == map.size())
        return time + (double)map[lo - 1][y] - (double)map[lo - 1][x];
    double x0 = lo ? (double)map[lo - 1][x] : 0, y0 = lo ? (double)map[lo - 1][y] : 0, x1 = map[lo][x],
           y1 = map[lo][y];
    return x1 > x0 ? std::lerp(y0, y1, (time - x0) / (x1 - x0)) : y1;
}
void duiQiSyllables(Audio &a, double sr, const var &map) {
    if (!map.size() || !timePairs(map) || a.empty())
        return;
    bool moves = false;
    for (int i = 0; i < map.size(); ++i)
        moves |= std::abs((double)map[i][0] - (double)map[i][1]) > 1e-6;
    if (!moves)
        return;
    // Waveform-similarity overlap-add keeps the original pitch between syllable anchors.
    int hop = std::max(8, (int)(sr * .012)), search = std::max(1, (int)(sr * .003));
    auto input = a;
    for (auto &ch : a)
        std::fill(ch.begin(), ch.end(), 0.);
    int n = (int)a[0].size(), prior = -2 * hop;
    for (int pos = -hop; pos < n; pos += hop) {
        int centre = (int)std::llround(mappedTime((pos + hop) / sr, map, true) * sr) - hop, best = centre;
        if (pos >= 0) {
            double high = -2;
            for (int k = centre - search; k <= centre + search; k += 2) {
                double xy = 0, xx = 1e-20, yy = 1e-20;
                for (int j = 0; j < hop; j += 8) {
                    int p = prior + hop + j, q = k + j;
                    if (p < 0 || p >= n || q < 0 || q >= n)
                        continue;
                    double x = input[0][p], y = input[0][q];
                    xy += x * y;
                    xx += x * x;
                    yy += y * y;
                }
                double sc = xy / std::sqrt(xx * yy) - .001 * std::abs(k - centre) / search;
                if (sc > high) {
                    high = sc;
                    best = k;
                }
            }
        }
        for (int j = 0; j < 2 * hop; ++j) {
            int d = pos + j, s = best + j;
            if (d < 0 || d >= n || s < 0 || s >= n)
                continue;
            double w = .5 - .5 * std::cos(std::numbers::pi * j / hop);
            for (size_t ch = 0; ch < a.size(); ++ch)
                a[ch][d] += w * input[ch][s];
        }
        prior = best;
    }
}
String duiQiLabel(const var &op) {
    auto v = value(op);
    if (v["vocal"])
        return String((int)v["amount"]) + "%";
    String text = v["option"].toString() + " ";
    if ((bool)v["invert"])
        text += "Ø "_js;
    text += String((double)v["ms"], 2) + " ms";
    if ((double)v["phaseHz"] > 0)
        text += " φ "_js + String((int)(double)v["phaseHz"]) + " Hz";
    return text.trim();
}
void planDuiQi(Review &r, const Session &s, const var &state, bool raw) {
    auto measures = s.musicalAnalysis["duiQi"], voices = s.musicalAnalysis["voices"];
    String lead;
    for (auto &t : r.tracks)
        if (types()[t.classification.type].name == "Lead vocal")
            lead = t.name;
    std::map<String, var> vocal;
    for (auto &t : r.tracks) {
        auto &kind = types()[t.classification.type];
        auto entry = state[juce::Identifier(t.name)]["duiQi"];
        auto m = measures[juce::Identifier(t.name)];
        auto v = setting(0, false);
        String reason;
        if (kind.family == "Vocals") {
            auto ws = tokens(t.name);
            bool dbl = kind.name.containsIgnoreCase("double") || ws.contains("dbl") || ws.contains("dt") ||
                       ws.contains("double");
            String guide = dbl && t.name != lead ? lead : String{};
            if (dbl && (ws.contains("bv") || ws.contains("backing") || ws.contains("bgv")))
                for (auto &other : r.tracks)
                    if (other.name != t.name && types()[other.classification.type].name == "Backing vocals" &&
                        !other.name.containsIgnoreCase("dbl")) {
                        guide = other.name;
                        break;
                    }
            put(v, "vocal", true);
            put(v, "guide", guide);
            StringArray guides;
            for (auto &other : r.tracks)
                if (other.name != t.name && !other.removed &&
                    types()[other.classification.type].family == "Vocals")
                    guides.add(other.name);
            put(v, "guides", var(guides));
            put(v, "amount", 100.);
            bool leadPart = kind.name.startsWith("Lead vocal") || (guide.isNotEmpty() && guide == lead);
            put(v, "tolerance", leadPart ? 10. : 14.);
            put(v, "offered", true);
            put(v, "enabled", !raw && guide.isNotEmpty());
            auto op = operation(v, entry, "Syllable attacks and releases compared with the guide.");
            vocal[t.name] = op;
            put(t.plan, "duiQi", op);
            continue;
        }
        auto opts = m["options"];
        bool measured = opts.getDynamicObject() != nullptr;
        bool manual = kind.name == "Overheads" || kind.name == "Room" || kind.name == "Hi-hat" ||
                      kind.name == "Ride" || kind.name == "Cymbals";
        if (manual)
            opts = var{};
        if (measured && !manual)
            overlayProperties(v, opts["AUTO"]);
        put(v, "option", "AUTO");
        put(v, "reference", m["reference"]);
        put(v, "options", opts);
        put(v, "polarityOnly", kind.name == "Overheads");
        put(v, "offered", measured || manual);
        put(v, "enabled", !raw && !manual && (bool)m["enabled"]);
        reason = m["reason"].toString();
        if (manual)
            reason = "Recorded kit perspective. Manual polarity" +
                     String(kind.name == "Overheads" ? " only." : " or timing.") + " " + reason;
        auto op = operation(v, entry, reason.isEmpty() ? String("No related microphone measurement.") : reason);
        auto applied = value(op);
        String pick = applied["option"];
        if (pick != "USER" && opts[juce::Identifier(pick)].getDynamicObject())
            overlayProperties(applied, opts[juce::Identifier(pick)]);
        if (kind.name == "Overheads") {
            put(applied, "ms", 0.);
            put(applied, "phaseHz", 0.);
        }
        String details = op["reason"].toString();
        if (m.hasProperty("reference"))
            details += " Reference: " + m["reference"].toString() + ".";
        if (pick != "AUTO" && pick != "USER" && applied.hasProperty("gainDb"))
            details += " " + pick + " summed-band change " + String((double)applied["gainDb"], 2) + " dB.";
        put(op, "reason", details + " " + duiQiLabel(op));
        put(t.plan, "duiQi", op);
    }
    std::set<String> visiting, done;
    std::function<void(String)> resolve = [&](String name) {
        if (done.count(name))
            return;
        auto op = vocal.at(name), v = value(op);
        String guide = v["guide"];
        bool valid = enabled(op) && vocal.count(guide) && !visiting.count(guide) && guide != name;
        if (valid) {
            visiting.insert(name);
            resolve(guide);
            visiting.erase(name);
            auto target = voices[juce::Identifier(guide)].clone();
            auto parent = value(vocal.at(guide))["map"];
            if (enabled(vocal.at(guide)) && timePairs(target))
                for (int i = 0; i < target.size(); ++i)
                    for (int j = 0; j < 2; ++j)
                        target[i][j] = mappedTime(target[i][j], parent);
            auto map = vocalMap(voices[juce::Identifier(name)], target, v["amount"], v["tolerance"]);
            put(v, "map", map);
            put(v, "enabled", map.size() > 0);
            double peak = 0, total = 0;
            for (int k = 0; k < map.size(); ++k) {
                double ms = 1000 * std::abs((double)map[k][1] - (double)map[k][0]);
                total += ms;
                peak = std::max(peak, ms);
            }
            put(op, "reason",
                String(map.size() / 2) + " syllables matched to " + guide + " at " +
                    String((int)(double)v["amount"]) + "%; mean shift " +
                    String(total / std::max(1, map.size()), 1) + " ms, maximum " + String(peak, 1) + " ms.");
        } else
            put(v, "enabled", false);
        done.insert(name);
    };
    for (auto &[name, _] : vocal)
        resolve(name);
    std::map<String, StringArray> followers;
    for (auto &[name, op] : vocal)
        if (enabled(op))
            followers[value(op)["guide"].toString()].add(name);
    for (auto &[id, names] : followers) {
        auto op = vocal.at(id);
        put(op, "reason", op["reason"].toString() + " Guide for " + names.joinIntoString(", ") + ".");
    }
}
} // namespace qianzou
