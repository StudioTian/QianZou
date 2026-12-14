#include "TiaoPingQi.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace qianzou {
namespace {
double median(std::vector<double> a) {
    if (a.empty())
        return silenceDb;
    std::sort(a.begin(), a.end());
    return (a[(a.size() - 1) / 2] + a[a.size() / 2]) * .5;
}
double gainDb(double db) { return std::pow(10., db / 20.); }
double moved(double delta, const var &v, const char *up, const char *down, double range) {
    return std::clamp(delta * std::clamp((double)v[delta > 0 ? up : down], 0., 100.) / 100., -range, range);
}
std::vector<GainPoint> ramp(const std::vector<RideRegion> &segments, double width) {
    std::vector<GainPoint> points;
    for (auto &s : segments) {
        double edge = std::min(width, (s.end - s.start) * .24);
        for (auto p :
             {GainPoint{s.start, 1}, {s.start + edge, gainDb(s.db)}, {s.end - edge, gainDb(s.db)}, {s.end, 1}}) {
            if (!points.empty() && p.at == points.back().at)
                points.back() = p;
            else
                points.push_back(p);
        }
    }
    return points;
}
} // namespace
StringArray tiaoPingQiPresets() { return {"Lead vocal", "Backing vocals", "Gentle", "Firm"}; }
var tiaoPingQiSettings(String s) {
    auto v = object();
    put(v, "preset", s);
    put(v, "phrases", true);
    put(v, "words", true);
    bool firm = s == "Firm", gentle = s == "Gentle", backing = s == "Backing vocals";
    put(v, "up", firm ? 100. : gentle ? 45. : backing ? 85. : 92.);
    put(v, "down", firm ? 100. : gentle ? 38. : backing ? 86. : 80.);
    put(v, "range", firm ? 12. : gentle ? 4. : 8.);
    put(v, "wordUp", firm ? 94. : gentle ? 32. : 65.);
    put(v, "wordDown", firm ? 95. : gentle ? 40. : 76.);
    put(v, "breaths", firm ? 4. : gentle ? 1. : 2.5);
    return v;
}
std::vector<double> vocalLevels(const Audio &audio, double rate) {
    std::vector<double> db;
    if (audio.empty())
        return db;
    size_t hop = std::max(1, juce::roundToInt(.02 * rate));
    for (size_t pos = 0; pos < audio[0].size(); pos += hop) {
        size_t end = std::min(pos + hop, audio[0].size());
        double e = 0;
        for (auto &ch : audio)
            for (size_t i = pos; i < end; ++i)
                e += ch[i] * ch[i];
        db.push_back(powerDb(e / ((end - pos) * audio.size())));
    }
    return db;
}
double envelopeGain(const std::vector<GainPoint> &points, double at) {
    if (points.empty())
        return 1;
    auto it = std::upper_bound(points.begin(), points.end(), at, [](double t, auto &p) { return t < p.at; });
    if (it == points.begin())
        return it->gain;
    if (it == points.end())
        return points.back().gain;
    auto &a = it[-1];
    return std::lerp(a.gain, it->gain, (at - a.at) / (it->at - a.at));
}
Ride levelRide(const std::vector<double> &db, double hop, const var &v, const Ride *guide) {
    Ride r;
    if (db.empty() || hop <= 0)
        return r;
    auto top = *std::max_element(db.begin(), db.end());
    double floor = std::max(-67., top - 32.);
    // Bridge short articulations. Require a sustained change from the local word to draw a new pencil stroke.
    std::vector<std::pair<int, int>> spans;
    for (int i = 0; i < (int)db.size(); ++i)
        if (db[i] > floor) {
            if (spans.empty() || (i - spans.back().second) * hop >= .34)
                spans.emplace_back(i, i + 1);
            else
                spans.back().second = i + 1;
        }
    for (auto [a, b] : spans) {
        std::vector<double> active;
        for (int i = a; i < b; ++i)
            if (db[i] > floor)
                active.push_back(db[i]);
        r.phrases.push_back({a * hop, b * hop, median(active), 0});
    }
    for (int k = 0; k < (int)spans.size(); ++k) {
        auto [a, b] = spans[k];
        auto &p = r.phrases[k];
        std::vector<double> near;
        int firstPhrase = std::clamp(k - 2, 0, std::max(0, (int)spans.size() - 5));
        for (int j = firstPhrase; j < std::min(firstPhrase + 5, (int)spans.size()); ++j)
            near.push_back(r.phrases[j].level);
        double target = median(near);
        if ((bool)v["phrases"] && p.end - p.start >= .14 && p.level > target - 23.) {
            if (guide) {
                double middle = (p.start + p.end) * .5;
                for (auto &q : guide->phrases)
                    if (middle >= q.start - .12 && middle <= q.end + .12) {
                        p.db = q.db;
                        break;
                    }
            } else
                p.db = moved(target - p.level, v, "up", "down", std::clamp((double)v["range"], 0., 24.));
            auto edit = v["manual"].getProperty("p" + String(k), {});
            if (!edit.isVoid()) {
                double db = edit.isObject() ? (double)edit["db"] : (double)edit;
                double strength = edit.getProperty("strength", 0.);
                p.db = std::clamp(strength > 0 ? db * (double)v[db > 0 ? "up" : "down"] / strength : db, -24., 24.);
            }
        }
        if (!(bool)v["words"])
            continue;
        int first = a;
        std::vector<RideRegion> words;
        auto finish = [&](int end) {
            if (end <= first)
                return;
            std::vector<double> body;
            for (int i = first; i < end; ++i)
                if (db[i] > floor)
                    body.push_back(db[i]);
            if (!body.empty())
                words.push_back({first * hop, end * hop, median(body), 0});
        };
        for (int i = a + 1; i < b; ++i) {
            if (db[i] <= floor) {
                finish(i);
                while (i + 1 < b && db[i + 1] <= floor)
                    ++i;
                first = i + 1;
                continue;
            }
            if (i - first < 3 || (i - first) * hop < .10 || i + 2 >= b)
                continue;
            double prior = median({db[i - 1], db[i - 2], db[i - 3]});
            double next = median({db[i], db[i + 1], db[i + 2]});
            if (std::abs(next - prior) > 3. && std::abs(db[i] - prior) > 2.) {
                finish(i);
                first = i;
            }
        }
        finish(b);
        for (int j = 0; j < (int)words.size(); ++j) {
            auto &word = words[j];
            near.clear();
            for (int i = std::max(0, j - 2); i <= std::min(j + 2, (int)words.size() - 1); ++i)
                near.push_back(words[i].level);
            auto delta = median(near) - word.level;
            word.breath = word.end - word.start < .16 && word.level < p.level - 12.;
            word.db = word.breath             ? -std::clamp((double)v["breaths"], 0., 18.)
                      : std::abs(delta) > 1.6 ? moved(delta, v, "wordUp", "wordDown", 8.)
                                              : 0;
            if (std::abs(word.db) > .1)
                r.words.push_back(word);
        }
    }
    // Phrase changes cross the pause. Word transitions use 18 ms shoulders inside the phrase.
    std::vector<GainPoint> phrase;
    for (size_t i = 0; i < r.phrases.size(); ++i) {
        auto &p = r.phrases[i];
        phrase.push_back({p.start, gainDb(p.db)});
        phrase.push_back({p.end, gainDb(p.db)});
    }
    auto word = ramp(r.words, .018);
    std::vector<double> times;
    for (auto &list : {&phrase, &word})
        for (auto &p : *list)
            times.push_back(p.at);
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    for (auto at : times)
        r.points.push_back({at, envelopeGain(phrase, at) * envelopeGain(word, at)});
    auto spread = [&](bool after) {
        std::vector<double> levels;
        for (auto &p : r.phrases)
            levels.push_back(p.level + (after ? p.db : 0));
        if (levels.empty())
            return 0.;
        auto [lo, hi] = std::minmax_element(levels.begin(), levels.end());
        return *hi - *lo;
    };
    r.beforeSpread = spread(false);
    r.afterSpread = spread(true);
    if (std::none_of(r.points.begin(), r.points.end(), [](auto &p) { return std::abs(p.gain - 1) > 1.e-7; }))
        r.points.clear();
    return r;
}
String Ride::counts() const {
    auto n = std::count_if(phrases.begin(), phrases.end(), [](auto &p) { return std::abs(p.db) > .1; });
    return String((int)n) + (n == 1 ? " phrase, " : " phrases, ") + String((int)words.size()) +
           (words.size() == 1 ? " word ride" : " word rides");
}
String Ride::summary() const {
    return counts() + " (largest " +
           String(std::accumulate(words.begin(), words.end(), 0.,
                                  [](double peak, const auto &w) { return std::max(peak, std::abs(w.db)); }),
                  1) +
           " dB). Phrase spread before " + String(beforeSpread, 1) + " dB, after " + String(afterSpread, 1) +
           " dB.";
}
void applyRide(Audio &a, double rate, const std::vector<GainPoint> &points) {
    if (points.empty() || a.empty())
        return;
    size_t k = 0;
    for (size_t i = 0; i < a[0].size(); ++i) {
        double t = i / rate;
        while (k + 1 < points.size() && points[k + 1].at <= t)
            ++k;
        double gain = points[k].gain;
        if (k + 1 < points.size() && t > points[k].at)
            gain = std::lerp(gain, points[k + 1].gain, (t - points[k].at) / (points[k + 1].at - points[k].at));
        for (auto &ch : a)
            ch[i] *= gain;
    }
}
var envelopeData(const std::vector<GainPoint> &p, double shift) {
    juce::Array<var> a;
    for (auto point : p)
        a.add(juce::Array<var>{point.at + shift, point.gain});
    return a;
}
std::vector<GainPoint> readEnvelope(const var &a) {
    std::vector<GainPoint> out;
    for (int i = 0; i < a.size(); ++i)
        if (a[i].size() == 2)
            out.push_back({a[i][0], a[i][1]});
    return out;
}
void editTiaoPingQi(var &state, const Review &review, const Track &source, const var &overrides) {
    auto group = [](const Track &t) { return t.plan.getProperty("levelGuide", t.name).toString(); };
    auto op = source.plan["tiaoPingQi"];
    bool active = overrides.getProperty("enabled", op["proposed"]["enabled"]);
    for (auto &t : review.tracks) {
        bool main = t.name == source.name;
        if (!main && (active == enabled(op) || group(t) != group(source)))
            continue;
        auto entry = state.getProperty(t.name, {}).clone();
        if (!entry.isObject())
            entry = object();
        auto v = main ? overrides : entry["tiaoPingQi"].clone();
        if (!main) {
            if (!v.isObject())
                v = object();
            put(v, "enabled", active);
        }
        if (v.isObject())
            put(entry, "tiaoPingQi", v.clone());
        else
            entry.getDynamicObject()->removeProperty("tiaoPingQi");
        put(state, t.name, entry);
    }
}
void planTiaoPingQi(Track &t) {
    std::erase_if(t.warnings, [](auto &w) { return w.name == "Dynamics"; });
    if (types()[t.classification.type].family != "Vocals")
        return;
    std::vector<double> db;
    auto a = t.data["vocalLevels"];
    for (int i = 0; i < a.size(); ++i)
        db.push_back(a[i]);
    auto op = t.plan["tiaoPingQi"];
    auto ride = levelRide(db, .02, value(op));
    double movement = 0.;
    for (const auto &point : ride.points)
        movement = std::max(movement, std::abs(20. * std::log10(point.gain)));
    put(op, "movement", movement);
    put(op, "reason", "Input estimate: " + ride.summary());
    if (ride.beforeSpread >= 5. || !ride.words.empty()) {
        bool fixed = enabled(op) && !ride.points.empty();
        t.warnings.push_back({"Dynamics", "Leveler", op["reason"].toString(),
                              fixed ? Warning::grey : Warning::amber, false, fixed});
    }
}
} // namespace qianzou
