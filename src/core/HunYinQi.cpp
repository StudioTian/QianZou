#include "HunYinQi.h"
#include <cstddef>
#include <iterator>
#include <utility>
#include <vector>
#include "XiaoGuoQiChuanJie.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <numeric>
#include <set>
namespace qianzou {
double faderPosition(double db) {
    return std::pow(std::clamp((db - faderFloor) / (faderTop - faderFloor), 0., 1.), 2.);
}
double faderDb(double pos) { return faderFloor + (faderTop - faderFloor) * std::sqrt(std::clamp(pos, 0., 1.)); }
double faderGain(double db) { return db <= faderFloor ? 0. : std::pow(10., std::min(db, faderTop) / 20); }
std::pair<double, double> panGains(double p, double law) {
    p = std::clamp(p, -1., 1.);
    double t = (p + 1) * .5;
    if (law == 0)
        return {std::min(1., 2 * (1 - t)), std::min(1., 2 * t)};
    if (t == 0)
        return {1, 0};
    if (t == 1)
        return {0, 1};
    double power = law == -3 ? 1. : law / (-3.01029995664);
    return {std::pow(std::cos(t * std::numbers::pi / 2), power),
            std::pow(std::sin(t * std::numbers::pi / 2), power)};
}
Stretch clampStretch(Stretch s, double duration, double bpm) { return clampStretch(s, duration, BeatGrid{bpm}); }
Stretch clampStretch(Stretch s, double duration, BeatGrid grid) {
    if (duration <= 0)
        return {};
    double lo = std::min(4., duration), hi = std::min(120., duration);
    s.length = std::clamp(s.length, lo, hi);
    if (grid.bpm > 0) {
        auto first = std::ceil(grid.barAt(0.)), last = std::floor(grid.barAt(duration) + 1.e-9);
        auto left = std::clamp(std::round(grid.barAt(s.start)), first, std::max(first, last));
        double bars = std::max(1., std::round(grid.barAt(s.start + s.length) - grid.barAt(s.start)));
        left = std::max(first, std::min(left, last - bars));
        auto start = grid.atBar(left);
        auto minBars = std::ceil(grid.barAt(start + lo) - left - 1.e-9);
        auto maxBars = std::min(last - left, std::floor(grid.barAt(start + hi) - left + 1.e-9));
        if (maxBars >= minBars) {
            s.start = start;
            s.length = grid.atBar(left + std::clamp(bars, minBars, maxBars)) - start;
        }
    }
    s.start = std::clamp(s.start, 0., duration - s.length);
    return s;
}
Stretch proposeStretch(const std::vector<double> &e, double duration, double bpm) {
    return proposeStretch(e, duration, BeatGrid{bpm});
}
Stretch proposeStretch(const std::vector<double> &e, double duration, BeatGrid grid) {
    auto s = clampStretch({grid.downbeat, grid.bpm > 0 ? 8 * grid.bar() : 30}, duration, grid);
    if (e.empty() || duration <= 0)
        return s;
    auto n = std::clamp<size_t>((size_t)std::round(s.length / duration * e.size()), 1, e.size());
    double sum = 0, best = -1;
    for (size_t i = 0; i < e.size(); ++i) {
        sum += e[i];
        if (i >= n)
            sum -= e[i - n];
        if (i + 1 >= n && sum > best) {
            best = sum;
            s.start = duration * (i + 1 - n) / e.size();
        }
    }
    if (grid.bpm > 0) {
        auto index = std::round(grid.barAt(s.start));
        s.start = grid.atBar(index);
        s.length = grid.atBar(index + 8) - s.start;
    }
    return clampStretch(s, duration, grid);
}
namespace {
juce::Array<var> markerRows(const std::vector<Part> &parts) {
    juce::Array<var> markers;
    for (auto &p : parts) {
        auto m = object();
        put(m, "at", p.at);
        put(m, "name", p.name);
        if (p.id.isNotEmpty()) put(m, "id", p.id);
        markers.add(m);
    }
    return markers;
}
String doubleKey(String id) {
    auto ws = tokens(id);
    StringArray key;
    for (auto w : ws)
        if (!StringArray{"l", "r", "left", "right", "dt", "dbl", "double", "dup", "copy"}.contains(w) &&
            !w.containsOnly("0123456789"))
            key.add(w);
    return key.joinIntoString(" ");
}
bool isDouble(const Track &a, const Track &b) {
    if (a.partner == b.name && a.joinedTo.isEmpty() && b.joinedTo.isEmpty())
        return true;
    auto words = tokens(a.name + " " + b.name);
    return (a.classification.type == b.classification.type ||
            (types()[a.classification.type].family == "Vocals" &&
             types()[b.classification.type].family == "Vocals")) &&
           doubleKey(a.name) == doubleKey(b.name) &&
           (words.contains("dt") || words.contains("dbl") || words.contains("double") || words.contains("dup") ||
            words.contains("copy"));
}
} // namespace
HunYinQiDesk::HunYinQiDesk(const Review &r, const var &saved, double tempo,
                           std::optional<std::vector<double>> retainedOverview)
    : bpm(tempo), overview(retainedOverview ? std::move(*retainedOverview) : std::vector<double>(1024)), prior(saved) {
    grid = beatGrid(r.music);
    if (tempo > 0)
        grid.bpm = tempo;
    bpm = grid.bpm;
    started = saved.getProperty("started", false);
    master = saved.getProperty("master", 0.);
    reference = saved["reference"].toString();
    std::map<String, var> savedChannels;
    if (auto *obj = saved["channels"].getDynamicObject())
        for (auto &entry : obj->getProperties())
            savedChannels.emplace(entry.name.toString(), entry.value);
    std::set<String> members;
    std::vector<const Track *> included;
    for (auto &t : r.tracks) {
        if (t.hunYinQi && !t.removed)
            members.insert(t.joinedTo.isEmpty() ? t.name : t.joinedTo);
        if (!t.removed && (t.enabled || t.hunYinQi) && (double)t.data["rate"] > 0)
            duration = std::max(duration, double(t.plan["timelineStart"]) + (double)t.data["samples"] / (double)t.data["rate"] + xiaoGuoQiChuanJieTailSeconds(value(t.plan["xiaoGuoQiChuanJie"])));
    }
    for (auto &t : r.tracks) {
        if (!retainedOverview && t.parent.isEmpty() && duration > 0 && (double)t.data["rate"] > 0 &&
            (t.enabled || t.hunYinQi) && !t.removed) {
            auto &hi = t.data["waveMax"], &lo = t.data["waveMin"];
            double length = (double)t.data["samples"] / (double)t.data["rate"];
            double start = t.plan["timelineStart"];
            for (size_t i = 0; hi.size() && lo.size() && i < overview.size() && i * duration / overview.size() < start + length; ++i) {
                double at = i * duration / overview.size() - start;
                if (at < 0) continue;
                int k = (int)(at / length * hi.size());
                if (k < hi.size() && k < lo.size()) {
                    double peak = std::max(std::abs((double)lo[k]), std::abs((double)hi[k]));
                    overview[i] += peak * peak;
                }
            }
        }
        if (!members.count(t.name) || t.removed)
            continue;
        auto &c = channels.emplace_back();
        c.id = t.name;
        c.output = t.output;
        c.type = t.classification.label();
        c.family = types()[t.classification.type].family;
        c.tape = t.output.isEmpty() ? cleanName(t.name) : t.output;
        int number=t.outputNumber>0?t.outputNumber:t.parent.isNotEmpty()?t.output.getIntValue():0;
        if (number > 0) {
            auto prefix = String(number).paddedLeft('0', 2);
            if (c.tape.startsWith(prefix) && c.tape.length() > prefix.length() &&
                String(" _-").containsChar(c.tape[prefix.length()]))
                c.tape = c.tape.substring(prefix.length()).trimCharactersAtStart(" _-");
        }
        auto it = savedChannels.find(c.id);
        auto entry = it == savedChannels.end() ? var{} : it->second;
        c.db = entry.getProperty("db", -35.);
        c.pan = std::clamp((double)entry.getProperty("pan", 0.), -1., 1.);
        c.copy=t.parent.isNotEmpty(); c.panLocked=enabled(t.plan["kuanDu"]); if(c.panLocked)c.pan=0;
        if(c.copy)c.mute=entry.getProperty("mute",true);
        c.panEdited = entry.getProperty("panEdited", false);
        c.link = entry["link"].toString();
        c.moved = entry.getProperty("moved", false);
        c.needsStart = !c.moved && (entry.getProperty("needsStart", false) || !started ||
                                    (entry.getDynamicObject() && entry["type"].toString() != c.type));
        if (!included.empty() && !entry.getDynamicObject() && isDouble(*included.back(), t)) {
            auto &left = channels[channels.size() - 2];
            left.link = c.id;
            if (StringArray{"Guitars", "Keyboards and synths", "Strings", "Winds"}.contains(c.family)) {
                double spread = .5 + .15 * ((channels.size() / 2) % 3);
                if (!left.panEdited)
                    left.pan = -spread;
                c.pan = spread;
            }
        }
        included.push_back(&t);
    }
    stretch = saved.hasProperty("length") ? clampStretch({saved["start"], saved["length"]}, duration, grid)
                                          : proposeStretch(overview, duration, grid);
    markerBasis = r.music["markers"];
    auto markers = sessionMarkers(r.music, saved);
    if (auto *a = markers.getArray()) {
        for (auto &v : *a) {
            if ((double)v["at"] < 0 || (double)v["at"] > duration)
                continue;
            auto index = addPart(v["at"], v["name"].toString(), true);
            parts[index].id = v["id"].toString();
        }
    } else if (duration > 0)
        parts.push_back({0, {}});
    initialMarkers = markerRows(parts);
    if (!channels.empty())
        select(0);
}
void HunYinQiDesk::startFaders(const std::map<String, double> &levels) {
    auto level = [&](const HunYinQiChannel &c) {
        auto it = levels.find(c.id);
        return it == levels.end() ? -18. : std::clamp(it->second, -75., 0.);
    };
    double lead = -18, overhead = -24;
    for (auto &c : channels)
        if (c.type == "Lead vocal")
            lead = level(c) - 3;
    for (auto &c : channels)
        if (c.type.startsWith("Overheads")) {
            overhead = std::min(lead - 5, level(c));
            break;
        }
    // Leave the lead 3 dB of fader headroom; balance the kit around overheads, bass 4 dB and BVs 9 dB below lead.
    for (auto &c : channels)
        if (c.needsStart) {
            double target = c.type == "Lead vocal"                                    ? lead
                            : c.family == "Vocals"                                    ? lead - 9
                            : c.family == "Bass"                                      ? lead - 4
                            : c.type.startsWith("Kick") || c.type.startsWith("Snare") ? overhead + 2
                            : c.type == "Room"                                        ? overhead - 6
                                                                                      : overhead;
            c.db = c.family == "Vocals" || c.family == "Bass" || c.family == "Drums and percussion"
                       ? std::clamp(target - level(c), -50., 8.)
                       : -35.;
            c.needsStart = false;
        }
    started = true;
}
void HunYinQiDesk::select(int i, bool ctrl, bool shift, bool passSolo) {
    if (!juce::isPositiveAndBelow(i, (int)channels.size()))
        return;
    if (passSolo && !ctrl && !shift && i != primary &&
        std::count_if(channels.begin(), channels.end(), [](auto &c) { return c.solo; }) == 1) {
        for (auto &c : channels)
            c.solo = false;
        channels[i].solo = true;
        channels[i].mute = false;
    }
    if (shift && anchor >= 0) {
        if (!ctrl)
            picked.clear();
        for (int j = std::min(i, anchor); j <= std::max(i, anchor); ++j)
            picked.insert(j);
    } else if (ctrl) {
        if (picked.count(i) && picked.size() > 1)
            picked.erase(i);
        else
            picked.insert(i);
        anchor = i;
    } else {
        picked = {i};
        anchor = i;
    }
    if (!picked.count(primary))
        primary = picked.count(i) ? i : *picked.begin();
}
std::set<int> HunYinQiDesk::moveFader(int i, double delta, bool alt, size_t *linkVisits) {
    if (!juce::isPositiveAndBelow(i, (int)channels.size()))
        return {};
    auto group = !alt && picked.count(i) ? picked : std::set<int>{i};
    if (!alt) {
        auto original = group;
        auto linked = [&](int left) {
            if (linkVisits) ++*linkVisits;
            return channels[left].link == channels[left + 1].id;
        };
        int last = -1;
        for (int j : original) {
            if (j <= last) continue;
            for (int k = j; k > 0 && linked(k - 1); --k) group.insert(k - 1);
            last = j;
            while (last + 1 < (int)channels.size() && linked(last))
                group.insert(++last);
        }
    }
    for (int j : group) {
        channels[j].db += delta;
        channels[j].moved = true;
        channels[j].needsStart = false;
    }
    return group;
}
void HunYinQiDesk::link(int i, bool range) {
    if (!juce::isPositiveAndBelow(i, (int)channels.size() - 1))
        return;
    bool on = channels[i].link != channels[i + 1].id;
    int from = range && chainAnchor >= 0 ? chainAnchor : i;
    for (int k = std::min(i, from); k <= std::max(i, from); ++k)
        channels[k].link = on ? channels[k + 1].id : String{};
    chainAnchor = i;
}
void HunYinQiDesk::listen(int i, bool solo) {
    if (!juce::isPositiveAndBelow(i, (int)channels.size()))
        return;
    if (!picked.count(i))
        select(i, false, false, false);
    bool on = !(solo ? channels[i].solo : channels[i].mute);
    for (int j : picked) {
        auto &c = channels[j];
        if (solo) {
            c.solo = on;
            if (on)
                c.mute = false;
        } else {
            c.mute = on;
            if (on)
                c.solo = false;
        }
    }
}
bool HunYinQiDesk::audible(int i) const {
    return juce::isPositiveAndBelow(i, int(channels.size())) && !channels[i].mute &&
           (channels[i].solo || std::none_of(channels.begin(), channels.end(), [](auto &c) { return c.solo; }));
}
Stretch HunYinQiDesk::stretchAt(double at) const {
    if (parts.size() < 2)
        return clampStretch({at, stretch.length}, duration, grid);
    auto next = std::upper_bound(parts.begin(), parts.end(), at,
                                 [](double time, const Part &part) { return time < part.at; });
    double start = next == parts.begin() ? 0. : std::prev(next)->at;
    double end = duration;
    for (; next != parts.end(); ++next)
        if (std::abs(next->at - start - stretch.length) < std::abs(end - start - stretch.length))
            end = next->at;
    return clampStretch({start, end - start}, duration, grid);
}
int HunYinQiDesk::addPart(double at, String name, bool free) {
    if (bpm > 0 && !free)
        at = grid.nearest(at);
    at = std::clamp(at, 0., duration);
    auto it = std::lower_bound(parts.begin(), parts.end(), at, [](auto &p, double t) { return p.at < t; });
    int i = (int)(it - parts.begin());
    if (it != parts.end() && std::abs(it->at - at) < .000001)
        return i;
    parts.insert(it, {at, name});
    return i;
}
void HunYinQiDesk::movePart(int i, double at, bool free) {
    if (!juce::isPositiveAndBelow(i, (int)parts.size()))
        return;
    if (bpm > 0 && !free)
        at = grid.nearest(at);
    double lo = i ? std::nextafter(parts[i - 1].at, duration) : 0,
           hi = i + 1 < (int)parts.size() ? std::nextafter(parts[i + 1].at, 0.) : duration;
    if (lo <= hi)
        parts[i].at = std::clamp(at, lo, hi);
}
var HunYinQiDesk::save() const {
    auto out = copyObject(prior);
    auto entries = copyObject(out["channels"]);
    for (auto &c : channels) {
        auto e = object();
        put(e, "db", c.db);
        put(e, "pan", c.pan);
        if(c.copy)put(e,"mute",c.mute);
        put(e, "panEdited", c.panEdited);
        put(e, "type", c.type);
        put(e, "moved", c.moved);
        put(e, "needsStart", c.needsStart);
        put(e, "link", c.link);
        put(entries, c.id, e);
    }
    put(out, "channels", entries);
    put(out, "started", started);
    put(out, "master", master);
    put(out, "reference", reference);
    put(out, "start", stretch.start);
    put(out, "length", stretch.length);
    auto markers = markerRows(parts);
    if (markerBasis.isArray() && (prior.hasProperty("markerBasis") || !prior.hasProperty("markers") ||
                                  !(bool)prior.getProperty("markersEdited", true)))
        put(out, "markerBasis", markerBasis);
    put(out, "markersEdited",
        (prior["markers"].isArray() && (bool)prior.getProperty("markersEdited", true)) ||
            juce::JSON::toString(markers) != juce::JSON::toString(initialMarkers));
    put(out, "markers", markers);
    return out;
}
} // namespace qianzou
