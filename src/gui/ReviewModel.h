#pragma once
#include "core/Music.h"
#include "core/Core.h"
#include "core/SessionLibrary.h"
#include "core/Locale.h"
#include "core/Yamnet.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <map>

namespace qianzou::ui {
enum Column {
    number = 1,
    filename,
    instrument,
    hunYinQi,
    channels,
    peak,
    level,
    warnings,
    format,
    duration,
    samplePeak,
    activeRms,
    lufs,
    activity,
    gaps,
    plan,
    gain,
    hpf,
    lpf,
    zaoYinMen,
    dengHuaQi,
    quChuJingYin,
    xiaoFengQi,
    tiaoPingQi,
    polarity,
    duiQi,
    hum,
    dc,
    chain,
    output,
    outLevel
};
struct ColumnInfo {
    Column id;
    String name;
    int width;
    bool shown;
};
inline const ColumnInfo columns[]{{number, "#", 54, true},
                                      {filename, "Track", 174, true},
                                      {instrument, "Type", 165, true},
                                      {hunYinQi, "Mixer", 60, true},
                                      {channels, "Channels", 106, true},
                                      {peak, "PEAK", 83, true},
                                      {level, "Level", 86, true},
                                      {warnings, "Warnings", 154, true},
                                      {format, "Format", 145, false},
                                      {duration, "Duration", 75, false},
                                      {samplePeak, "Sample PEAK", 96, false},
                                      {activeRms, "Act. RMS", 80, false},
                                      {lufs, "LUFS", 74, false},
                                      {activity, "Active", 70, false},
                                      {gaps, "Gaps", 76, false},
                                      {plan, "Plan", 160, false},
                                      {gain, "Gain", 56, true},
                                      {hpf, "HPF", 52, true},
                                      {lpf, "LPF", 52, true},
                                      {zaoYinMen, "Gate", 52, true},
                                      {dengHuaQi, "EQ", 57, true},
                                      {quChuJingYin, "Strip silence", 80, true},
                                      {xiaoFengQi, "Clipper", 63, true},
                                      {tiaoPingQi, "Leveler", 65, false},
                                      {polarity, "Ø"_js, 42, false},
                                      {duiQi, "Align", 120, true},
                                      {hum, "Hum", 59, false},
                                      {dc, "DC", 53, false},
                                      {chain, "FX chain", 77, true},
                                      {output, "Output name", 175, true},
                                      {outLevel, "Out level", 82, true}};
inline std::vector<int> visibleColumns(const String &saved) {
    std::vector<int> ids;
    auto parts = StringArray::fromTokens(saved, ",", "");
    for (const auto &c : columns)
        if (saved.isEmpty() ? c.shown : parts.contains(String((int)c.id))) ids.push_back(c.id);
    if (ids.empty() && saved.isNotEmpty()) return visibleColumns({});
    return ids;
}
inline String encodeColumns(const std::vector<int> &ids) {
    StringArray parts;
    for (auto id : ids)
        parts.add(String(id));
    return parts.joinIntoString(",");
}
inline std::vector<int> trackRows(const Review &r, bool hideInactive) {
    std::vector<int> rows;
    for (int i = 0; i < (int)r.tracks.size(); ++i) {
        auto &t = r.tracks[i];
        if (!t.hidden && !t.removed && (!hideInactive || t.enabled)) rows.push_back(i);
    }
    return rows;
}
inline const String dash = "—"_js;
inline String outputLabel(const Track &track) { return track.output.isEmpty() ? dash : track.output; }
inline String numberLabel(const Track &track) { return track.copyTag.isNotEmpty() ? "↳"_js : track.outputNumber ? String(track.outputNumber) : String{}; }
inline String timeLabel(double seconds) {
    int n = (int)std::max(0., seconds);
    return String(n / 60) + ":" + String(n % 60).paddedLeft('0', 2);
}
inline double seconds(const var &d) {
    return (double)d["rate"] > 0 ? (double)d["samples"] / (double)d["rate"] : 0.;
}
inline String rateLabel(double rate) {
    return (std::fmod(rate, 1000.) == 0 ? String(juce::roundToInt(rate / 1000.)) : String(rate / 1000., 1)) +
           " kHz";
}
inline String formatLabel(const var &d) { return d["bits"].toString() + " bit · "_js + rateLabel(d["rate"]); }
inline String unitLabel(double value, const String &unit) {
    return (unit.startsWith(" dB") ? String(value, 1) : String(juce::roundToInt(value))) + unit;
}
inline String dbLabel(double db) { return db <= silenceDb ? "−∞"_js : String(db, 1); }
inline const Warning *warningOf(const Track &t, const String &name) {
    for (auto &w : t.warnings)
        if (w.name == name) return &w;
    return nullptr;
}
inline bool sameDecision(const var &a, const var &b) {
    if (a.getDynamicObject() && a.getDynamicObject() == b.getDynamicObject()) return true;
    if (a.getArray() && a.getArray() == b.getArray()) return true;
    if (!a.hasSameTypeAs(b)) return false;
    if (auto *left = a.getDynamicObject()) {
        auto *right = b.getDynamicObject();
        if (!right || left->getProperties().size() != right->getProperties().size()) return false;
        auto l = left->getProperties().asSpan(), r = right->getProperties().asSpan();
        if (std::equal(l.begin(), l.end(), r.begin(), [](auto &x, auto &y) { return x.name == y.name; })) {
            for (size_t i = 0; i < l.size(); ++i)
                if (!sameDecision(l[i].value, r[i].value)) return false;
        } else {
            std::map<String, const var *> names;
            for (auto &p : r)
                names.emplace(p.name.toString(), &p.value);
            for (auto &p : l) {
                auto item = names.find(p.name.toString());
                if (item == names.end() || !sameDecision(p.value, *item->second)) return false;
            }
        }
        return true;
    }
    if (auto *array = a.getArray()) {
        if (a.size() != b.size()) return false;
        for (int i = 0; i < array->size(); ++i)
            if (!sameDecision(a[i], b[i])) return false;
        return true;
    }
    return a == b;
}
inline void reflectDecisions(Track &t, const var &before, const var &entry) {
    t.enabled = entry.getProperty("enabled", t.enabled);
    t.hunYinQi = entry.getProperty("hunYinQi", t.hunYinQi);
    t.removed = entry.getProperty("removed", t.removed);
    t.hidden = entry.getProperty("hidden", t.hidden);
    for (auto &w : t.warnings)
        w.checked = w.name == "Bleed reduction" ? entry["quLouYin"].getProperty("enabled", w.checked)
                                                : entry.getProperty("fix_" + w.name, w.checked);
    auto plan = t.plan;
    if (auto *ops = t.plan.getDynamicObject())
        for (auto &p : ops->getProperties()) {
            if (!p.value.hasProperty("proposed") || before[p.name] == entry[p.name]) continue;
            if (plan.getDynamicObject() == ops) plan = copyObject(t.plan);
            auto op = copyObject(p.value);
            auto settings = copyObject(op["proposed"]);
            overlayProperties(settings, entry[p.name]);
            put(op, "user", entry[p.name]);
            put(op, "value", settings);
            put(plan, p.name, op);
        }
    t.plan = std::move(plan);
}
inline void reflectReview(Review &r, const var &before, const var &after) {
    std::map<String, var> prior, changed;
    if (auto *p = before.getDynamicObject())
        for (auto &entry : p->getProperties())
            prior.emplace(entry.name.toString(), entry.value);
    if (auto *p = after.getDynamicObject())
        for (auto &entry : p->getProperties()) {
            auto name = entry.name.toString();
            auto i = prior.find(name);
            if (i == prior.end() || i->second.getDynamicObject() != entry.value.getDynamicObject())
                changed.emplace(name, entry.value);
        }
    for (auto &t : r.tracks)
        if (auto i = changed.find(t.name); i != changed.end()) reflectDecisions(t, prior[t.name], i->second);
}
inline bool saveInclusion(const File &file, var &state, const Track &t, bool on) {
    bool empty = warningOf(t, "Empty"), duplicate = warningOf(t, "Duplicate");
    if (empty && duplicate)
        return saveDecisions(file, state, t.name, {{"enabled", on}, {"fix_Empty", !on}, {"fix_Duplicate", !on}});
    if (empty) return saveDecisions(file, state, t.name, {{"enabled", on}, {"fix_Empty", !on}});
    if (duplicate) return saveDecisions(file, state, t.name, {{"enabled", on}, {"fix_Duplicate", !on}});
    return saveDecisions(file, state, t.name, {{"enabled", on}});
}
inline bool saveWarning(const File &file, var &state, const Track &t, const Warning &w, bool on) {
    if (!w.selectable) return false;
    if(w.name=="Bleed reduction"){
        auto op=state.getProperty(t.name,{})["quLouYin"].clone();
        if(!op.getDynamicObject())op=object();
        put(op,"enabled",on);return saveDecisions(file,state,t.name,{{"quLouYin",op}});
    }
    juce::Identifier key("fix_" + w.name);
    if (w.name == "Empty" || w.name == "Duplicate") {
        auto *other = warningOf(t, w.name == "Empty" ? "Duplicate" : "Empty");
        return saveDecisions(file, state, t.name, {{key, on}, {"enabled", !on && !(other && other->checked)}});
    }
    return saveDecisions(file, state, t.name, {{key, on}},
                         w.name == "L/R pair" || w.name == "L/R level" ? t.partner : String{});
}
inline StringArray learnableWords(const String &name) {
    StringArray words;
    for (auto &token : tokens(name))
        if (!token.containsOnly("0123456789")) words.addIfNotAlreadyThere(token);
    return words;
}
inline const Warning *channelProposal(const Track &t) {
    if (t.parent.isEmpty())
        for (auto &w : t.warnings)
            if (w.name == "Fake stereo" || w.name == "Near mono" || w.name == "L/R pair") return &w;
    return nullptr;
}
inline String channelActionLabel(const Track &t, const Warning &w) {
    if (w.name != "L/R pair") return "→ MONO"_js;
    auto words = tokens(t.name);
    return t.joinedTo.isNotEmpty() || words.contains("right") || words.contains("r")
               ? "→ R of the pair"_js : "L+R → STEREO"_js;
}
inline String channelsLabel(const Track &t) {
    if(t.parent.isNotEmpty())return t.stereoCopy?"STEREO":"MONO";
    if (auto *proposal = channelProposal(t); proposal && proposal->checked)
        return channelActionLabel(t, *proposal);
    auto n = (int)t.data["channels"];
    return n == 1 ? String("MONO") : n == 2 ? String("STEREO") : String(n) + " CH";
}
inline String plannedActions(const Track &t) {
    StringArray items;
    for (auto &w : t.warnings)
        if (w.checked) items.add(w.action);
    return items.joinIntoString(", ");
}
inline String sessionSummary(const Review &review) {
    StringArray bits, rates;
    double longest = 0;
    for (auto &t : review.tracks) {
        bits.addIfNotAlreadyThere(t.data["bits"].toString());
        rates.addIfNotAlreadyThere(displayText(rateLabel(t.data["rate"])));
        longest = std::max(longest, seconds(t.data));
    }
    bits.sortNatural();
    rates.sortNatural();
    return displayMessage("{0} tracks · {1} bit · {2} · {3}"_js,
                          {String((int)review.tracks.size()), bits.joinIntoString("/"), rates.joinIntoString(" / "), timeLabel(longest)});
}
struct WarningRow {
    String track, type;
    Warning warning;
};
inline std::vector<WarningRow> warningRows(const Review &r) {
    std::vector<WarningRow> rows;
    for (auto &w : r.warnings)
        rows.push_back({{}, "Session", w});
    std::map<String, StringArray> groups;
    for (const auto &t : r.tracks)
        if (!t.removed && t.parent.isEmpty()) groups[t.sourceGroup].add(t.name);
    for (const auto &t : r.tracks) {
        if (t.removed || t.parent.isNotEmpty()) continue;
        auto add = [&](Warning w) { rows.push_back({t.name, t.classification.label(), std::move(w)}); };
        for (const auto &w : t.warnings)
            if (w.name == "Duplicate" || w.name == "L/R pair" || w.name == "L/R level") add(w);
        const auto &members = groups[t.sourceGroup];
        if (members.size() > 1 && members[0] == t.name && t.partner.isEmpty())
            add({"Linked source", "Information", members.joinIntoString(", "), Warning::grey});
        if (t.learnableType && !learnableWords(t.name).isEmpty())
            add({"Learnable rule", "Information", t.classification.label() + " · "_js + learnableWords(t.name).joinIntoString(", "), Warning::grey});
    }
    auto notes = r.music["notes"];
    for (int i = 0; i < notes["excludeTracks"].size(); ++i)
        rows.push_back({{}, "Session", {"Notes", "Leave out", notes["excludeTracks"][i].toString(), Warning::amber}});
    for (auto field : {"goodTake", "excludeTake"})
        if (notes.hasProperty(field))
            rows.push_back({{}, "Session", {"Notes", String(field) == "goodTake" ? "Good take" : "Exclude take",
                                            notes[field].toString(), Warning::grey}});
    return rows;
}
inline double spectrumX(double hz) { return std::log2(hz / 20.) / std::log2(1000.); }
inline double tiltedDb(double db, double hz) { return db + 4.5 * std::log2(hz / 1000.); }
inline double seekFraction(double x, double width) { return width > 0 ? std::clamp(x / width, 0., 1.) : 0.; }
struct AuditionStretch {
    double start = 0, end = 0;
    bool selected() const { return end > start; }
    static AuditionStretch drag(double a, double b) {
        return std::abs(a-b) < .04 ? AuditionStretch{} : AuditionStretch{std::min(a,b), std::max(a,b)};
    }
    void click(double at, double length, const std::vector<double> &parts) {
        if (!selected() || (at >= start && at < end)) return;
        auto next = std::upper_bound(parts.begin(), parts.end(), at);
        start = next == parts.begin() ? 0. : *std::prev(next);
        end = next == parts.end() ? length : *next;
    }
};
class MeterHold {
  public:
    using Pair = std::array<float, 2>;
    bool empty() const { return frames.empty(); }
    void clear() { frames.clear(); }
    Pair update(double milliseconds, Pair values, bool playing) {
        if (playing) frames.emplace_back(milliseconds, values);
        while (!frames.empty() && milliseconds - frames.front().first >= 1500.)
            frames.pop_front();
        Pair held{};
        for (auto &frame : frames)
            for (int c = 0; c < 2; ++c)
                held[c] = std::max(held[c], frame.second[c]);
        return held;
    }

  private:
    std::deque<std::pair<double, Pair>> frames;
};
struct OpenedSession {
    Session session;
    var state;
    std::map<String, var> data;
    Review result;
    int pending = 0, estimatedSeconds = 0;
};
inline OpenedSession openCached(Session session, const Settings &s, const Cancel &cancel = {}, bool refreshMusic = false) {
    OpenedSession out;
    auto entry = sessionEntry(s, session);
    if (!entry.valid) {
        out.session = std::move(session);
        out.session.error = TRANS("Invalid QianZou session file.");
        return out;
    }
    entry.bind(session);
    out.state = readState(s, session);
    StringArray pendingExtraction;
    auto prepared = prepare(session, s, cancel, &pendingExtraction);
    session.error = prepared.getErrorMessage();
    juce::int64 uncachedBytes = 0;
    auto model=Yamnet::installed(s);
    if (prepared.wasOk())
        for (auto &name : session.tracks) {
            if (cancel && cancel()) break;
            if (session.unreadable.count(name)) continue;
            auto file = session.trackRoot.getChildFile(name);
            String error;
            auto cached = pendingExtraction.contains(name) ? var{} : cachedAnalysis(file, s.cache, &error);
            if (error.isNotEmpty()) {
                session.unreadable[name] = error;
                continue;
            }
            if (cached.isObject()) {
                if (!model->layers.empty()) {
                    auto heard = cachedSoundAnalysis(file, s.cache, *model);
                    if (heard.isArray()) put(cached, "heard", heard);
                    else ++out.pending;
                }
                out.data.emplace(name, std::move(cached));
            } else {
                ++out.pending;
                uncachedBytes += file.getSize();
            }
        }
    if (!pendingExtraction.isEmpty() && !out.pending) ++out.pending;
    if (!out.pending && prepared.wasOk() && !out.data.empty()) {
        try {
            auto result = review(session, out.data, s.aliases, out.state);
            if (analyseMusic(session, result, s, out.state, cancel, !refreshMusic))
                out.result = std::move(result);
            else
                out.pending = (int)out.data.size();
        } catch (const std::exception &exception) {
            session.error = String::fromUTF8(exception.what());
        }
    }
    if (out.pending) {
        if (!uncachedBytes && session.archive) uncachedBytes = session.source.getSize();
        out.estimatedSeconds = std::max(1, out.pending / 2 + (int)(uncachedBytes / (16 * 1024 * 1024)));
    }
    out.session = std::move(session);
    return out;
}
} // namespace qianzou::ui
