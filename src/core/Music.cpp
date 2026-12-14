#include "Music.h"
#include "SessionLibrary.h"
#include "RenderMedia.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <map>
#include <numbers>
#include <numeric>
#include <set>

namespace qianzou {
using Signal = std::vector<double>;
constexpr double sr = 8000., hop = .005, featureHop = .25;
double BeatGrid::atBar(double index) const {
    double at = downbeat, prior = 0, span = bar();
    for (auto [oneBased, tempo] : changes) {
        double next = oneBased - 1.;
        if (index < next)
            break;
        at += (next - prior) * span;
        span = 240. * numerator / (denominator * tempo);
        prior = next;
    }
    return at + (index - prior) * span;
}
double BeatGrid::barAt(double seconds) const {
    double at = downbeat, prior = 0, span = bar();
    if (span <= 0)
        return 0;
    for (auto [oneBased, tempo] : changes) {
        double next = oneBased - 1., end = at + (next - prior) * span;
        if (seconds < end)
            break;
        at = end;
        span = 240. * numerator / (denominator * tempo);
        prior = next;
    }
    return prior + (seconds - at) / span;
}
double BeatGrid::nearest(double t) const { return bar() > 0 ? atBar(std::round(barAt(t))) : t; }
double BeatGrid::leadIn() const {
    if (bar() <= 0)
        return 0;
    double rest = std::fmod(std::max(0., downbeat), bar());
    return rest < .0001 || bar() - rest < .0001 ? 0 : bar() - rest;
}
BeatGrid beatGrid(const var &m, bool includeVariable) {
    BeatGrid g{((bool)m["fixed"] || includeVariable) ? (double)m["bpm"] : 0., std::max(0., (double)m["downbeat"]),
               std::clamp((int)m.getProperty("numerator", 4), 1, 16),
               std::clamp((int)m.getProperty("denominator", 4), 1, 16)};
    for (int i = 0; i < m["changes"].size(); ++i) {
        auto change = m["changes"][i];
        int bar = change["bar"];
        double bpm = change["bpm"];
        if (bar >= 1 && bpm >= 30 && bpm <= 320)
            g.changes[bar] = bpm;
    }
    std::map<double, double> timed;
    for (int i = 0; i < m["changes"].size(); ++i) {
        auto c = m["changes"][i];
        double at = c["at"], bpm = c["bpm"];
        if (c.hasProperty("at") && at >= 0 && bpm >= 30 && bpm <= 320)
            timed[at] = bpm;
    }
    if (g.bpm > 0)
        for (auto [at, bpm] : timed)
            g.changes[g.barAt(at) + 1.] = bpm;
    return g;
}
namespace {
struct Hit {
    double time, weight;
};
std::vector<Hit> attacks(const Signal &e, double step) {
    std::vector<Hit> hits;
    if (e.empty())
        return hits;
    double max = *std::max_element(e.begin(), e.end());
    for (int i = 0; i < (int)e.size(); ++i)
        if (e[i] > std::max(1e-8, .035 * max) && (i == 0 || e[i] >= e[i - 1]) &&
            (i + 1 == (int)e.size() || e[i] > e[i + 1])) {
            if (!hits.empty() && i * step - hits.back().time < .085) {
                if (e[i] > hits.back().weight)
                    hits.back() = {i * step, e[i]};
            } else
                hits.push_back({i * step, e[i]});
        }
    return hits;
}
Signal mono(const File &f, const Cancel &cancel) {
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(f));
    if (!reader || reader->sampleRate < sr / 2 || reader->lengthInSamples == 0)
        return {};
    Signal out((size_t)std::ceil(reader->lengthInSamples * sr / reader->sampleRate));
    juce::AudioBuffer<float> block(std::min(2, (int)reader->numChannels), 8192);
    double k = 1 - std::exp(-2 * std::numbers::pi * 3000 / reader->sampleRate), a = 0, b = 0;
    size_t previous = 0;
    for (juce::int64 pos = 0; pos < reader->lengthInSamples; pos += 8192) {
        if (cancel && cancel())
            return {};
        int n = (int)std::min<juce::int64>(8192, reader->lengthInSamples - pos);
        if (!reader->read(&block, 0, n, pos, true, true))
            return {};
        for (int i = 0; i < n; ++i) {
            double x = block.getSample(0, i);
            if (block.getNumChannels() > 1)
                x = .5 * (x + block.getSample(1, i));
            a += k * (x - a);
            b += k * (a - b);
            auto end = std::min(out.size(), (size_t)std::ceil((pos + i + 1) * sr / reader->sampleRate));
            while (previous < end)
                out[previous++] = b;
        }
    }
    return out;
}
Signal envelope(const Signal &s) {
    int frame = (int)(sr * hop);
    Signal e((s.size() + frame - 1) / frame);
    for (size_t i = 0; i < s.size(); ++i)
        e[i / frame] += s[i] * s[i];
    for (auto &v : e)
        v = std::sqrt(v / frame);
    return e;
}
void spectrum(std::vector<std::complex<double>> &a) {
    int n = (int)a.size();
    for (int i = 1, j = 0; i < n; ++i) {
        int k = n >> 1;
        while (j & k) {
            j ^= k;
            k >>= 1;
        }
        j ^= k;
        if (i < j)
            std::swap(a[i], a[j]);
    }
    for (int len = 2; len <= n; len *= 2) {
        auto step = std::polar(1., -2 * std::numbers::pi / len);
        for (int i = 0; i < n; i += len) {
            std::complex<double> w = 1.;
            for (int j = 0; j < len / 2; ++j) {
                auto u = a[i + j], v = w * a[i + j + len / 2];
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= step;
            }
        }
    }
}
void chromagram(const Signal &s, std::array<double, 12> &chroma, std::vector<Signal> &features) {
    constexpr int n = 4096;
    std::vector<std::complex<double>> bins(n);
    Signal win(n);
    for (int j = 0; j < n; ++j)
        win[j] = .5 - .5 * std::cos(2 * std::numbers::pi * j / n);
    for (size_t pos = 0, frame = 0; pos < s.size(); pos += (int)(sr * featureHop), ++frame) {
        for (int j = 0; j < n; ++j)
            bins[j] = (pos + j < s.size() ? s[pos + j] : 0) * win[j];
        spectrum(bins);
        std::array<double, 12> pc{};
        double peak = 0;
        for (int i = 18; i < 1100; ++i)
            peak = std::max(peak, std::abs(bins[i]));
        if (peak < .008)
            continue;
        for (int i = 18; i < 1100; ++i) {
            double y = std::abs(bins[i]), l = std::abs(bins[i - 1]), r = std::abs(bins[i + 1]);
            if (y < peak * .065 || y <= l || y < r)
                continue;
            double hz = (i + .5 * (r - l) / std::max(1e-12, 2 * y - l - r)) * sr / n;
            int note = juce::roundToInt(69 + 12 * std::log2(hz / 440));
            pc[(note % 12 + 12) % 12] += y;
        }
        double norm = std::accumulate(pc.begin(), pc.end(), 0.);
        if (norm <= 0)
            continue;
        for (int k = 0; k < 12; ++k) {
            double weight = pc[k] / norm;
            chroma[k] += weight;
            features[frame][k] += weight;
        }
    }
}
} // namespace
var detectPulse(const Signal &e, double step) {
    auto out = object();
    put(out, "fixed", false);
    put(out, "numerator", 4);
    put(out, "denominator", 4);
    auto hits = attacks(e, step);
    if (hits.size() < 5)
        return out;
    std::map<int, double> periods;
    for (size_t i = 1; i < hits.size(); ++i)
        for (size_t d = 1; d <= 3 && i >= d; ++d) {
            double gap = (hits[i].time - hits[i - d].time) / d;
            if (gap >= .27 && gap <= 1.35)
                periods[juce::roundToInt(gap / .01)] += std::sqrt(hits[i].weight * hits[i - d].weight) / d;
        }
    if (periods.empty())
        return out;
    auto top =
        std::max_element(periods.begin(), periods.end(), [](auto a, auto b) { return a.second < b.second; });
    double seed = top->first * .01;
    // Regress local inter-onset intervals first. Small frame quantisation errors must not accumulate over a song.
    double sum = 0, count = 0;
    for (size_t i = 1; i < hits.size(); ++i) {
        double gap = hits[i].time - hits[i - 1].time;
        int beats = std::max(1, juce::roundToInt(gap / seed));
        if (std::abs(gap - beats * seed) < .045) {
            sum += gap;
            count += beats;
        }
    }
    double period = count ? sum / count : seed;
    std::complex<double> ph{};
    double total = 0;
    for (auto h : hits) {
        ph += std::polar(h.weight, 2 * std::numbers::pi * h.time / period);
        total += h.weight;
    }
    double phase = std::arg(ph) * period / (2 * std::numbers::pi);
    for (int iter = 0; iter < 2; ++iter) {
        double sx = 0, sy = 0, sxx = 0, sxy = 0, w = 0;
        for (auto h : hits) {
            auto beat = std::round((h.time - phase) / period);
            if (std::abs(h.time - phase - beat * period) > .09 * period)
                continue;
            sx += beat * h.weight;
            sy += h.time * h.weight;
            sxx += beat * beat * h.weight;
            sxy += beat * h.time * h.weight;
            w += h.weight;
        }
        if (w > 0 && sxx * w > sx * sx) {
            period = (sxy * w - sx * sy) / (sxx * w - sx * sx);
            phase = (sy - sx * period) / w;
        }
    }
    int first = (int)std::round((hits.front().time - phase) / period);
    double covered = 0;
    std::vector<std::pair<int, double>> beats;
    for (auto h : hits) {
        int b = juce::roundToInt((h.time - phase) / period);
        if (std::abs(h.time - phase - b * period) < std::max(.021, period * .07)) {
            covered += h.weight;
            beats.emplace_back(b - first, h.weight);
        }
    }
    double confidence = covered / total;
    put(out, "bpm", std::round(6000 / period) / 100);
    put(out, "confidence", confidence);
    bool fixed = confidence > .78 && beats.size() >= 5;
    put(out, "fixed", fixed);
    int metre = 4, accent = 0;
    double strength = .055;
    for (int m : {4, 3}) {
        std::array<double, 4> energy{}, n{};
        for (auto [b, w] : beats) {
            int k = (b % m + m) % m;
            energy[k] += w;
            ++n[k];
        }
        double mean = 0;
        bool enough = true;
        for (int k = 0; k < m; ++k) {
            enough &= n[k] >= 2;
            energy[k] /= std::max(1., n[k]);
            mean += energy[k] / m;
        }
        auto peak = std::max_element(energy.begin(), energy.begin() + m);
        double contrast = (*peak - mean) / std::max(1e-12, mean);
        if (enough && contrast > strength) {
            strength = contrast;
            metre = m;
            accent = (int)(peak - energy.begin());
        }
    }
    put(out, "numerator", metre);
    put(out, "downbeat", std::max(0., phase + (first + accent) * period));
    return out;
}
String musicalKey(const std::array<double, 12> &pc, const std::array<double, 12> &bass, double &confidence) {
    // Give tonic and third the largest contrast; fifths alone do not distinguish the mode.
    constexpr double major[]{5.4, .2, 1.8, .35, 3.7, 2.2, .25, 3.6, .25, 1.8, .45, 1.4};
    constexpr double minor[]{5.4, .25, 1.5, 3.8, .25, 2., .25, 3.6, 2.15, .45, 2.25, .85};
    double p = std::accumulate(pc.begin(), pc.end(), 0.), b = std::accumulate(bass.begin(), bass.end(), 0.);
    if (p < 1e-8) {
        confidence = 0;
        return {};
    }
    double best = -10, second = -10;
    int root = 0;
    bool min = false;
    for (bool m : {false, true})
        for (int r = 0; r < 12; ++r) {
            const auto &profile = m ? minor : major;
            double mean = std::accumulate(profile, profile + 12, 0.) / 12, xy = 0, xx = 0, yy = 0;
            for (int i = 0; i < 12; ++i) {
                double x = pc[(i + r) % 12] / p - 1. / 12, y = profile[i] - mean;
                xy += x * y;
                xx += x * x;
                yy += y * y;
            }
            double score = xy / std::sqrt(std::max(1e-16, xx * yy)) + (b ? .33 * bass[r] / b : 0);
            if (score > best) {
                second = best;
                best = score;
                root = r;
                min = m;
            } else
                second = std::max(second, score);
        }
    confidence = std::clamp((best - second) * 4, 0., 1.);
    if (best < .25)
        return "mode unclear";
    static const StringArray notes{"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    double thirds = std::max(pc[(root + 3) % 12], pc[(root + 4) % 12]);
    bool absentThird = thirds < .08 * std::max(pc[root], pc[(root + 7) % 12]);
    return notes[root] + (confidence < .065 || absentThird ? " (mode unclear)" : min ? " minor" : " major");
}
var findSections(const std::vector<Signal> &features, double dt, BeatGrid grid) {
    juce::Array<var> parts;
    auto add = [&](double at) {
        auto m = object();
        put(m, "at", at);
        put(m, "name", "");
        parts.add(m);
    };
    add(0);
    if (features.empty())
        return parts;
    int width = std::max(2, juce::roundToInt(1.75 / dt)), n = (int)features.size();
    Signal scores(n);
    for (int i = width; i + width <= n; ++i) {
        double diff = 0, scale = 0;
        for (size_t k = 0; k < features[0].size(); ++k) {
            double a = 0, b = 0;
            for (int j = 0; j < width; ++j) {
                a += features[i - 1 - j][k];
                b += features[i + j][k];
            }
            diff += (a - b) * (a - b);
            scale += a * a + b * b;
        }
        scores[i] = std::sqrt(diff / std::max(1e-10, scale));
    }
    double last = 0;
    for (int i = width; i + width <= n; ++i) {
        if (scores[i] < .36 ||
            scores[i] < *std::max_element(scores.begin() + i - width, scores.begin() + std::min(n, i + width + 1)))
            continue;
        double at = grid.nearest(i * dt);
        if (at - last >= 2. && at < n * dt - .3) {
            add(at);
            last = at;
        }
    }
    return parts;
}
var sessionMarkers(const var &music, const var &mix) {
    auto program = music["markers"], saved = mix["markers"], basis = mix["markerBasis"];
    if (!saved.isArray() || !(bool)mix.getProperty("markersEdited", true))
        return program;
    if (!basis.isArray())
        return saved;
    std::map<String, var> current, previous;
    for (int i = 0; i < program.size(); ++i)
        current[program[i]["id"].toString()] = program[i];
    for (int i = 0; i < basis.size(); ++i)
        previous[basis[i]["id"].toString()] = basis[i];
    juce::Array<var> parts;
    for (int i = 0; i < saved.size(); ++i) {
        auto part = saved[i];
        auto id = part["id"].toString();
        auto old = previous.find(id);
        if (id.isEmpty() || old == previous.end() || (double)part["at"] != (double)old->second["at"] ||
            part["name"].toString() != old->second["name"].toString())
            parts.add(part);
        else if (current.count(id))
            parts.add(current.at(id));
    }
    for (auto &[id, part] : current)
        if (!previous.count(id))
            parts.add(part);
    std::stable_sort(parts.begin(), parts.end(),
                     [](const var &a, const var &b) { return (double)a["at"] < (double)b["at"]; });
    return parts;
}
String keyLetters(String key) {
    key = key.trim().replace("♭"_js, "b").replace("♯"_js, "#");
    bool minor = key.endsWithIgnoreCase(" minor") || key.endsWithChar('m');
    if (key.endsWithIgnoreCase(" minor") || key.endsWithIgnoreCase(" major")) key = key.dropLastCharacters(6);
    else if (minor) key = key.dropLastCharacters(1);
    if (key.isEmpty() || key.length() > 2 || !String("ABCDEFG").contains(key.substring(0, 1).toUpperCase()) ||
        (key.length() == 2 && !String("b#").contains(key.substring(1))))
        return {};
    return key.substring(0, 1).toUpperCase() + key.substring(1) + (minor ? "m" : "");
}
var musicalDecisions(const var &analysis, const var &state) {
    auto m = analysis["detected"].clone();
    if (!m.getDynamicObject())
        m = object();
    auto docs = analysis["documents"];
    auto stored = state["notes"];
    if (stored.hasProperty("documents") && stored["baseline"] == analysis["documentId"])
        docs = stored["documents"];
    String text;
    if (auto *a = docs.getArray())
        for (auto &d : *a)
            text += d["text"].toString() + "\n";
    auto notes = parseNotes(text);
    auto pasted = parseNotes(stored["message"].toString());
    if (auto *p = pasted.getDynamicObject())
        for (auto &v : p->getProperties()) {
            if (v.value.isArray()) {
                auto all = notes[v.name].clone();
                if (auto *items = v.value.getArray())
                    for (auto &item : *items)
                        all.append(item);
                put(notes, v.name, all);
            } else
                put(notes, v.name, v.value);
        }
    put(m,"measuredBpm",m["bpm"]);put(m,"measuredFixed",m["fixed"]);
    put(m, "measuredKey", m["key"]);
    put(m,"tempoMismatch",(double)m["bpm"]>0 && (double)notes["bpm"]>0 && !relatedTempo(m["bpm"],notes["bpm"]));
    put(m, "notes", notes);
    put(m, "documents", docs);
    put(m, "tempoSource", "detected");
    put(m, "keySource", "detected");
    for (auto key : {"bpm", "numerator", "denominator", "key"})
        if (notes.hasProperty(key)) {
            put(m, key, notes[key]);
            if (String(key) == "key") put(m, "keySource", "from Notes");
            if (String(key) == "bpm")
            {
                put(m, "tempoSource", "from Notes");
                put(m, "fixed", true);
            }
        }
    auto timing = state["timing"];
    if (timing["tempoSource"] == "detected" && (double)m["measuredBpm"] > 0) {
        put(m, "bpm", m["measuredBpm"]);
        put(m, "fixed", m["measuredFixed"]);
        put(m, "tempoSource", "detected");
    } else if (double hand = timing["bpm"]; hand >= 30 && hand <= 320) {
        put(m, "bpm", hand);
        put(m, "fixed", true);
        put(m, "tempoSource", "manual");
    }
    if (timing["keySource"] == "detected") {
        put(m, "key", m["measuredKey"]);
        put(m, "keySource", "detected");
    } else if (auto hand = keyLetters(timing["key"].toString()); hand.isNotEmpty()) {
        put(m, "key", hand);
        put(m, "keySource", "manual");
    }
    put(m, "changes", notes["changes"]);
    auto parts = findSections({}, featureHop, {});
    if (auto a = analysis["sections"]; a.isArray())
        parts = a.clone();
    for (int i = 0; i < parts.size(); ++i)
        put(parts[i], "id", "section-" + String((double)parts[i]["at"], 3));
    for (int i = 1; i < parts.size(); ++i)
        put(parts[i], "at", beatGrid(m).nearest(parts[i]["at"]));
    for (int i = 0; i < notes["markers"].size(); ++i) {
        auto v = notes["markers"][i].clone();
        put(v, "id", "note-" + v["name"].toString() + "-" + String((double)v["at"], 3));
        bool found = false;
        for (int j = 0; j < parts.size(); ++j)
            if (std::abs((double)parts[j]["at"] - (double)v["at"]) < .35) {
                parts[j] = v;
                found = true;
                break;
            }
        if (!found)
            parts.append(v);
    }
    if (auto *a = parts.getArray())
        std::stable_sort(a->begin(), a->end(), [](auto &x, auto &y) { return (double)x["at"] < (double)y["at"]; });
    put(m, "markers", parts);
    return m;
}
static String trackSignature(const Review &r) {
    String signature = "M4-music-5";
    for (auto &t : r.tracks) {
        if (t.parent.isNotEmpty()) continue;
        signature += "|" + t.name + "|" + t.data["pcmHash"].toString() + "|" + t.data["rate"].toString() + "|" +
                     t.data["samples"].toString() + "|" + t.classification.label() + "|" + t.sourceGroup + "|" +
                     t.partner + String(int(t.enabled)) + String(int(t.removed)) + t.data["timeReference"].toString();
    }
    return juce::SHA256(signature.toRawUTF8(), signature.getNumBytesAsUTF8()).toHexString();
}
bool musicInputsChanged(const Session &s, const Review &r) {
    return s.musicalAnalysis["inputKey"].toString() != trackSignature(r) ||
           s.musicalAnalysis["documentSignature"].toString() != documentSignature(s);
}
bool analyseMusic(Session &s, Review &r, const Settings &prefs, const var &state, const Cancel &cancel, bool cacheOnly,
                  const StageProgress &progress) {
    auto report = [&](AnalysisStage stage, int done, int total, const String &name = {}) {
        if (progress) progress(stage, done, total, name);
    };
    auto finish = [&] {
        // Once the measurements are cached the remaining plan is installed atomically.
        report(planningTracks, 0, (int)r.tracks.size());
        if (cancel && cancel()) return false;
        applyPlans(r, s, state, progress ? ItemProgress([&](int done, int total, const String &name) {
            report(planningTracks, done, total, name);
        }) : ItemProgress{});
        return true;
    };
    auto key = trackSignature(r);
    auto documents = documentSignature(s);
    if (s.musicalAnalysis["inputKey"].toString() == key && s.musicalAnalysis["documentSignature"].toString() == documents) {
        for (auto stage : {vocals, relations, alignment}) report(stage, 1, 1, "Cached");
        return finish();
    }
    auto dir = sessionCache(prefs, s);
    auto file = dir.getChildFile("music").getChildFile(key + ".json");
    auto analysis = juce::JSON::parse(file);
    if (!analysis.isObject()) {
        auto legacy = prefs.cache.getChildFile("music").getChildFile(key + ".json");
        analysis = juce::JSON::parse(legacy);
        if (analysis.hasProperty("detected")) saveJson(file, analysis);
    }
    if (cacheOnly && !analysis.hasProperty("detected")) return false;
    auto docs = readDocuments(s);
    auto json = juce::JSON::toString(docs, true);
    auto documentId = String::toHexString(json.hashCode64());
    auto inputs = copyObject(s.musicalAnalysis);
    put(inputs, "documents", docs);
    put(inputs, "documentId", documentId);
    s.musicalAnalysis = inputs;
    applyPlans(r, s, state);
    std::erase_if(r.tracks, [](const Track& t){return t.parent.isNotEmpty();});
    if (!analysis.hasProperty("detected")) {
        analysis = object();
        auto voices = object(), duiQiSettings = object();
        std::array<double, 12> tonal{}, bass{};
        std::vector<Signal> features;
        Signal onsets, drumOnsets, sum;
        int preferred = 0;
        auto priority = [](const Track &t) {
            auto type = types()[t.classification.type];
            return type.name == "Click"                    ? 3
                   : type.name == "Kick"                   ? 2
                   : type.family == "Drums and percussion" ? 1
                                                           : 0;
        };
        for (auto &t : r.tracks)
            if (t.enabled && !t.removed)
                preferred = std::max(preferred, priority(t));
        std::map<String, std::vector<const Track *>> groups;
        const Track *close = nullptr;
        std::vector<const Track *> distant;
        int trackIndex = 0;
        auto placedSignal = [&](const Track &t) {
            auto signal = mono(s.trackRoot.getChildFile(t.sourceName()), cancel);
            auto offset = std::llround(double(t.plan["timelineStart"]) * sr);
            if (offset > 0) signal.insert(signal.begin(), size_t(offset), 0.);
            return signal;
        };
        for (auto &t : r.tracks) {
            if (cancel && cancel())
                return false;
            auto &kind = types()[t.classification.type];
            int idx = trackIndex++;
            report(vocals, idx, (int)r.tracks.size(), t.name);
            if (t.removed)
                continue;
            auto signal = placedSignal(t);
            auto e = envelope(signal);
            if (kind.family == "Vocals")
                put(voices, t.name, vocalEvents(e, hop));
            if (!t.enabled)
                continue;

            if (!preferred) {
                sum.resize(std::max(sum.size(), signal.size()));
                for (size_t i = 0; i < signal.size(); ++i)
                    sum[i] += signal[i];
            }
            if (priority(t) > 0) {
                drumOnsets.resize(std::max(drumOnsets.size(), e.size()));
                double peak = e.empty() ? 0 : *std::max_element(e.begin(), e.end());
                // Kick and snare mark alternating beats; lighter cymbal subdivisions carry less weight.
                double weight = kind.name == "Kick" ? 1. : kind.name == "Snare" ? .85 : .28;
                for (size_t i = 0; i < e.size(); ++i)
                    drumOnsets[i] += weight * std::max(0., e[i] - (i ? e[i - 1] : 0.)) / std::max(1.e-8, peak);
            }
            if (preferred && priority(t) == preferred) {
                onsets.resize(std::max(onsets.size(), e.size()));
                double max = e.empty() ? 0 : *std::max_element(e.begin(), e.end());
                for (size_t i = 0; i < e.size(); ++i)
                    onsets[i] += std::max(0., e[i] - (i ? e[i - 1] : 0)) / std::max(1e-8, max);
            }
            auto frames = (signal.size() + 1999) / 2000;
            features.resize(std::max(features.size(), frames), Signal(12 + r.tracks.size()));
            for (size_t i = 0; i < e.size(); ++i)
                features[i / 50][12 + idx] += e[i] / 50;
            if (kind.family != "Drums and percussion" && kind.family != "Effects" && kind.name != "Click" &&
                kind.name != "Mix") {
                std::array<double, 12> pc{};
                chromagram(signal, pc, features);
                for (int i = 0; i < 12; ++i) {
                    tonal[i] += pc[i];
                    if (kind.family == "Bass")
                        bass[i] += pc[i];
                }
            }
        }
        report(vocals, trackIndex, trackIndex);
        int related = 0;
        for (const auto &t : r.tracks) {
            report(relations, related++, trackIndex, t.name);
            if (cancel && cancel()) return false;
            if (!t.enabled || t.removed) continue;
            const auto &kind = types()[t.classification.type];
            if (kind.name == "Overheads" || kind.name == "Room")
                distant.push_back(&t);
            if (kind.name == "Snare" || (!close && kind.name == "Kick"))
                close = &t;
            if (StringArray{"Kick", "Snare", "Tom", "Electric bass", "Electric guitar", "Acoustic guitar"}
                    .contains(kind.name) &&
                t.partner.isEmpty() && t.classification.version != "Sample")
                groups[t.sourceGroup].push_back(&t);
        }
        if (!preferred) {
            onsets = envelope(sum);
            for (size_t i = onsets.size(); i-- > 1;)
                onsets[i] = std::max(0., onsets[i] - onsets[i - 1]);
        }
        auto d = detectPulse(onsets, hop);
        if (preferred && (preferred != 3 || !(bool)d["fixed"])) {
            auto kit = detectPulse(drumOnsets, hop);
            if ((bool)kit["fixed"] &&
                (!(bool)d["fixed"] ||
                 ((double)kit["bpm"] >= 1.8 * (double)d["bpm"] && (double)kit["bpm"] <= 188. &&
                  (double)kit["confidence"] >= (double)d["confidence"] - .08)))
                d = kit;
        }
        double confidence = 0;
        put(d, "key", musicalKey(tonal, bass, confidence));
        put(d, "keyConfidence", confidence);
        put(analysis, "sections", findSections(features, featureHop, {}));
        put(analysis, "detected", d);
        put(analysis, "voices", voices);
        report(relations, related, trackIndex);
        int pairs = close ? (int)distant.size() : 0, aligned = 0;
        for (const auto &[id, members] : groups) pairs += std::max(0, (int)members.size() - 1);
        report(alignment, 0, pairs);
        auto measure = [&](const Track &ref, const Track &mic, const Signal &x, bool rotate, Signal *groupSum) {
            if (cancel && cancel())
                return;
            report(alignment, aligned, pairs, mic.name);
            auto signal = placedSignal(mic);
            auto m = measureDuiQi(x, signal, sr, rotate);
            put(m, "reference", ref.name);
            put(duiQiSettings, mic.name, m);
            report(alignment, ++aligned, pairs, mic.name);
            if (groupSum && (bool)m["enabled"]) {
                Audio aligned{std::move(signal)};
                applyMicDuiQi(aligned, sr, m["options"]["AUTO"]);
                groupSum->resize(std::max(groupSum->size(), aligned[0].size()));
                for (size_t i = 0; i < aligned[0].size(); ++i)
                    (*groupSum)[i] += aligned[0][i];
            }
        };
        for (auto &[key, g] : groups) {
            if (g.size() < 2)
                continue;
            auto ref = g.front();
            for (auto *t : g)
                if (StringArray{"DI", "In", "Top"}.contains(t->classification.version)) {
                    ref = t;
                    break;
                }
            auto x = placedSignal(*ref);
            for (auto *t : g)
                if (t != ref)
                    measure(*ref, *t, x,
                            types()[t->classification.type].name == "Kick" ||
                                types()[t->classification.type].family == "Bass",
                            g.size() > 2 ? &x : nullptr);
        }
        if (close && !distant.empty()) {
            auto x = placedSignal(*close);
            for (auto *t : distant)
                measure(*close, *t, x, false, nullptr);
        }
        if (cancel && cancel())
            return false;
        put(analysis, "duiQi", duiQiSettings);
        saveJson(file, analysis);
    } else {
        for (auto stage : {vocals, relations, alignment}) report(stage, 1, 1, "Cached");
    }
    put(analysis, "inputKey", key);
    put(analysis, "documentSignature", documents);
    put(analysis, "documents", docs);
    put(analysis, "documentId", documentId);
    s.musicalAnalysis = analysis;
    auto info = object();
    put(info, "measured", analysis["detected"]["bpm"]);
    put(info, "bpm", musicalDecisions(analysis, {})["bpm"]);
    saveJson(dir.getChildFile("tempo.json"), info);
    return finish();
}
} // namespace qianzou
