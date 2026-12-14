#include "XiaoGuoQiChuanJie.h"
#include <exception>
#include <initializer_list>
#include <utility>
#include <vector>
#include "Yamnet.h"
#include "Core.h"
#include "Music.h"
#include "RenderMedia.h"
#include "SessionLibrary.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <latch>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace qianzou {
bool saveState(const File& file,const var& state){
    auto saved=object();if(auto* obj=state.getDynamicObject())for(auto& p:obj->getProperties())
        if(p.name!=juce::Identifier("xiaoGuoQiChuanJieLibrary"))put(saved,p.name,p.value);
    return saveJson(file,saved);
}
var readState(const Settings &s, const Session &source) {
    auto session = source;
    if (session.decisionId.isEmpty()) sessionEntry(s, session).bind(session);
    auto state = juce::JSON::parse(stateFile(s, session));
    if (!state.isObject())
        state = object();
    auto location = juce::JSON::parse(stateFile(s, session).withFileExtension(".render.json"));
    if (location.hasProperty("folder")) put(state, "lastRenderFolder", location["folder"]);
    auto profile = juce::JSON::parse(s.home.getChildFile("workflow.json"));
    if (profile.isObject() && session.alternative.isEmpty() && session.decisionId == "original") {
        auto cfg = state["sessionOptions"].clone();
        if (!cfg.isObject())
            cfg = object();
        for (auto key : {"preset", "format"})
            if (profile.hasProperty(key) && !cfg.hasProperty(key))
                put(cfg, key, profile[key]);
        if (profile.hasProperty("destination") && !cfg["render"].hasProperty("destination")) {
            if (!state.hasProperty("lastRenderFolder")) {
                auto existing = renderedFolder(session, state);
                if (existing != File{}) put(state, "lastRenderFolder", existing.getFullPathName());
            }
            auto render = cfg["render"].clone();
            if (!render.isObject())
                render = object();
            put(render, "destination", profile["destination"]);
            put(cfg, "render", render);
        }
        put(state, "sessionOptions", cfg);
    }
    resolveChains(state,s);
    return state;
}
bool saveWorkflow(const Settings &s, const var &base, const var &edit) {
    auto changes = object();
    for (auto key : {"preset", "format", "destination"}) {
        bool dest = String(key) == "destination";
        auto old = dest ? base["render"][key] : base[key], next = dest ? edit["render"][key] : edit[key];
        if (!next.isVoid() && juce::JSON::toString(old, true) != juce::JSON::toString(next, true))
            put(changes, key, next);
    }
    if (changes.getDynamicObject()->getProperties().size() == 0)
        return true;
    auto file = s.home.getChildFile("workflow.json");
    juce::InterProcessLock lock("QianZou-workflow-" + fileId(file));
    if (!lock.enter(1000))
        return false;
    auto profile = juce::JSON::parse(file);
    if (!profile.isObject())
        profile = object();
    overlayProperties(profile, changes);
    return saveJson(file, profile);
}
void setTrackType(var &state, const Track &track, int type, const String &version) {
    bool changed = track.classification.type != type || track.classification.version != version;
    auto next = copyObject(state);
    for (auto &name : {track.sourceName(), track.partner}) {
        if (name.isEmpty()) continue;
        auto old = state.getProperty(name, {});
        auto entry = changed ? object() : copyObject(old);
        if (changed)
            for (auto key : {"handName", "enabled", "removed", "hidden", "hunYinQi", "fix_Empty", "fix_Duplicate"})
                if (old.hasProperty(key)) put(entry, key, old[key]);
        put(entry, "type", types()[type].name);
        put(entry, "version", version);
        put(next, name, entry);
    }
    state = std::move(next);
}
bool saveDecisions(const File &file, var &state, const String &track,
                   std::initializer_list<std::pair<juce::Identifier, var>> changes, const String &partner) {
    auto next = copyObject(state);
    for (auto &name : {track, partner}) {
        if (name.isEmpty()) continue;
        auto entry = copyObject(next.getProperty(juce::Identifier(name), {}));
        for (const auto &[key, value] : changes) put(entry, key, value);
        put(next, name, entry);
    }
    if (file != File{} && !saveState(file, next)) return false;
    state = std::move(next);
    return true;
}
namespace {
String db(double x) { return String(x, 1) + " dB"; }
void inspect(Track &t) {
    using W = Warning;
    auto &v = t.data;
    auto addWarning = [&](String name, String action, String detail, W::Severity severity, bool selectable = false,
                   bool on = false) { t.warnings.push_back({name, action, detail, severity, selectable, on}); };
    auto sp = (double)v["samplePeak"], rms = (double)v["rms"];
    if (sp < -72) addWarning("Empty", "Leave out", "Highest sample " + db(sp) + " FS", W::grey, true, true);
    auto r = v["relation"].toString(), coeff = String((double)v["correlation"], 4);
    if (r == "identical")
        addWarning("Fake stereo", "Convert to mono",
            "Both channels are identical across " + v["samples"].toString() + " samples.", W::grey, true, true);
    if (r == "near-identical") addWarning("Near mono", "Convert to mono", "Stereo correlation " + coeff, W::amber, true);
    if (r == "opposite polarity")
        addWarning("OUT Ø"_js, "Invert right channel", "Stereo correlation " + coeff, W::red, true, true);
    if ((int)v["humHz"])
        addWarning("Hum", "Remove hum",
            v["humHz"].toString() + " Hz at " + db(v["humDb"]) + ", " + db(v["humMargin"]) +
                " above the local floor.",
            W::amber, true, true);
    if ((double)v["gap"] > -55 && (double)v["activity"] < 99.5)
        addWarning("Bleed/Noise", "Gate gaps",
            "Gap RMS " + db(v["gap"]) + ", activity " + String((double)v["activity"], 1) + "%.", W::amber, true);
    if ((juce::int64)v["clipCount"] > 0)
        addWarning("Clipping", "Check by ear",
            v["clipCount"].toString() + " flat runs. First at " +
                String((double)v["firstClip"] / (double)v["rate"], 3) + " s.",
            W::red);
    if ((double)v["truePeak"] > 0)
        addWarning("True peak", "Adjust gain", "4× interpolated peak "_js + String((double)v["truePeak"], 2) + " dBTP.",
            W::red);
    double dc = 0;
    if (auto *a = v["dc"].getArray())
        for (auto &x : *a)
            dc = std::max(dc, std::abs((double)x));
    if (double(v["dcDrift"]) > .002)
        addWarning("DC", "Subtract offset", "Slow DC drift", W::amber);
    else if (dc > 0.001)
        addWarning("DC", "Subtract offset", "Largest channel mean " + String(dc * 100, 2) + "% of full scale.", W::amber);
    if (sp >= -72 && rms < -42) addWarning("Low level", "Raise gain", "Active RMS " + db(rms) + " FS.", W::amber);
    if ((int)v["realBits"] < (int)v["bits"])
        addWarning("Bits", "Information",
            v["realBits"].toString() + " effective bits in a " + v["bits"].toString() + "-bit file.", W::grey);
}
String pairKey(const String &name, String &side) {
    auto t = tokens(name);
    for (int i = t.size(); --i >= 0;) {
        if (t[i] == "l" || t[i] == "left" || t[i] == "r" || t[i] == "right") {
            side = t[i].substring(0, 1);
            t.remove(i);
            auto path = name.replaceCharacter('\\', '/');
            return path.substring(0, path.lastIndexOfChar('/') + 1) + t.joinIntoString(" ");
        }
    }
    return {};
}
double correlation(const var &a, const var &b) {
    auto n = a.size();
    if (n < 2 || n != b.size()) return 0;
    double x = 0, y = 0, xx = 0, yy = 0, xy = 0;
    for (int i = 0; i < n; ++i) {
        double l = a[i], r = b[i];
        x += l;
        y += r;
        xx += l * l;
        yy += r * r;
        xy += l * r;
    }
    auto norm = std::sqrt(std::max(0., xx - x * x / n) * std::max(0., yy - y * y / n));
    return norm ? juce::jlimit(-1., 1., (xy - x * y / n) / norm) : 0;
}
} // namespace
Review review(const Session &s, const std::map<String, var> &results, const Aliases &aliases, const var &state,
              const ItemProgress &classified) {
    using W = Warning;
    Review out;
    std::map<String, String> originals;
    std::map<String, std::array<std::vector<int>, 2>> sides;
    std::map<int, int> mains;
    std::set<int> rates;
    for (auto name : s.tracks) {
        auto it = results.find(name);
        if (it == results.end() || !it->second.hasProperty("pcmHash")) continue;
        auto &t = out.tracks.emplace_back();
        t.name = name;
        t.data = it->second;
        if (classified) classified((int)out.tracks.size()-1, (int)results.size(), name);
        t.classification = classify(name, aliases);
        auto saved = state.getProperty(juce::Identifier(name), {});
        if (int id = findType(saved["type"].toString()); id >= 0) {
            t.learnableType = t.classification.type != id;
            auto version = saved["version"].toString();
            t.classification = {id, types()[id].versions.contains(version) ? version : String{}, "Set by hand", 1};
        }
        t.removed = saved.getProperty("removed", false);
        t.hidden = saved.getProperty("hidden", false);
        inspect(t);
        auto &v = t.data;
        rates.insert((int)v["rate"]);
        if (int hz = v["humHz"]) ++mains[hz];
        String fingerprint = v["pcmHash"].toString() + ":" + v["samples"].toString() + ":" +
                             v["channels"].toString() + ":" + v["rate"].toString();
        auto [original, unique] = originals.emplace(fingerprint, name);
        if (!unique)
            t.warnings.push_back(
                {"Duplicate", "Leave copy out",
                 "Decoded audio matches " + original->second + " (" + v["samples"].toString() + " frames).",
                 W::grey, true, true});
        String side;
        auto key = pairKey(name, side);
        if (key.isNotEmpty() && (int)v["channels"] == 1)
            sides[key][side == "l" ? 0 : 1].push_back((int)out.tracks.size() - 1);
    }
    applySoundTypes(out,state);
    for (const auto &[key, pair] : sides) {
        if (pair[0].size() != 1 || pair[1].size() != 1) continue;
        auto &l = out.tracks[pair[0][0]];
        auto &r = out.tracks[pair[1][0]];
        auto aligned = (double)l.data["rate"] == (double)r.data["rate"] &&
                       (juce::int64)l.data["samples"] == (juce::int64)r.data["samples"];
        auto corr = aligned ? correlation(l.data["signature"], r.data["signature"]) : 0.;
        auto diff = std::abs((double)l.data["rms"] - (double)r.data["rms"]);
        bool stereo = aligned && std::abs(corr) >= 0.55 && diff <= 12;
        l.partner = r.name;
        r.partner = l.name;
        auto decision =
            l.classification.confidence >= r.classification.confidence ? l.classification : r.classification;
        l.classification = r.classification = decision;
        for (auto *t : {&l, &r}) {
            auto detail = t->partner + " · correlation "_js + String(corr, 2) + ", active level difference " +
                          db(diff) + (stereo ? ". Likely stereo pair." : ". Possible doubled takes.");
            t->warnings.push_back({"L/R pair", "Join in stereo", detail, W::amber, true, stereo});
            if (diff > 2.) t->warnings.push_back({"L/R level", "Match L/R", detail, W::amber, true, false});
        }
    }
    auto leadType = findType("Lead vocal");
    Track *lead = nullptr;
    int bestRank = 4;
    for (auto &t : out.tracks)
        if (t.classification.type == leadType) {
            auto words = tokens(t.name);
            int rank = t.classification.reason == "Set by hand"                                      ? 0
                       : (words.contains("lead") || words.contains("ldvox") || words.contains("lv")) ? 1
                                                                                                     : t.classification.reason.startsWith("Heard:") ? 3 : 2;
            if (rank < bestRank) {
                lead = &t;
                bestRank = rank;
            }
        }
    if (lead)
        for (auto &t : out.tracks)
            if (&t != lead && lead->partner != t.name && t.classification.type == leadType)
                t.classification = {
                    findType("Backing vocals"), {}, "Another track is the session lead vocal", 0.80};
    if (rates.size() > 1) {
        StringArray values;
        for (auto rate : rates)
            values.add(String(rate / 1000., 1) + " kHz");
        out.warnings.push_back({"Mixed sample rates", "Conform at render", values.joinIntoString(", "), W::amber});
    }
    if (!mains.empty()) {
        StringArray counts;
        for (auto [hz, n] : mains)
            counts.add(String(hz) + " Hz on " + String(n) + (n == 1 ? " track" : " tracks"));
        out.warnings.push_back({"Mains", "Information", counts.joinIntoString(", "), W::grey});
    }
    for (const auto &[name, error] : s.unreadable)
        out.warnings.push_back({"Unreadable", "Check source file", name + " · "_js + error, W::red});
    std::stable_sort(out.tracks.begin(), out.tracks.end(),
                     [](const Track &a, const Track &b) { return a.classification.type < b.classification.type; });
    int number = 0;
    bool haveRoom = false;
    for (auto &t : out.tracks) {
        auto entry = state.getProperty(juce::Identifier(t.name), {});
        for (auto &w : t.warnings)
            if (w.selectable) {
                auto key = "fix_" + w.name;
                if (w.name == "OUT Ø"_js && !entry.hasProperty(key)) key = legacyLabel(key);
                w.checked = entry.getProperty(key, w.checked);
                if ((w.name == "Duplicate" || w.name == "Empty") && w.checked) t.enabled = false;
            }
        t.enabled = entry.getProperty("enabled", t.enabled);
        const auto &type = types()[t.classification.type];
        bool firstRoom = type.name == "Room" && !t.removed && !haveRoom;
        haveRoom |= firstRoom;
        bool activityBased = type.family == "Guitars" || type.family == "Keyboards and synths" ||
                             type.family == "Strings" || type.family == "Winds";
        bool proposed = firstRoom || type.name == "Drum Stem" || type.name == "Kick" || type.name == "Snare" ||
                        type.name == "Hi-hat" || type.name == "Overheads" || type.family == "Bass" ||
                        type.name == "Lead vocal" || (activityBased && (double)t.data["activity"] >= 40.);
        t.hunYinQi = entry.getProperty("hunYinQi", proposed);
        if (t.enabled && !t.removed) {
            t.outputNumber = ++number;
            t.output = String(number).paddedLeft('0', 2) + "_" + autoName(t.name, t.classification);
        }
    }
    applyPlans(out, s, state);
    return out;
}
AnalysisJob::AnalysisJob(Session source, Settings settings, var state) : session(std::move(source)) {
    since = juce::Time::getMillisecondCounterHiRes();
    worker = std::thread([this, settings = std::move(settings), state = std::move(state)] {
        auto cancel = [this] { return stopping.load(); };
        auto report = [&](AnalysisStage stage, int done, int total, const String &name) {
            std::lock_guard lock(mutex);
            if (stage != status.step) {
                const auto now = juce::Time::getMillisecondCounterHiRes();
                status.seconds[status.step] += (now - since) / 1000;
                since = now;
                status.step = stage;
            }
            status.finished = status.completed[stage] = done;
            status.total = status.totals[stage] = total;
            status.current = name;
        };
        auto p = prepare(session, settings, cancel, nullptr, [&](int done, int total, const String &name) {
            report(extracting, done, total, name);
        });
        if (p.wasOk() && !cancel()) {
            juce::ThreadPool pool(juce::jlimit(1, 4, juce::SystemStats::getNumCpus()));
            std::vector<String> names;
            for (auto name : session.tracks)
                if (!session.unreadable.count(name)) names.push_back(name);
            auto run = [&](AnalysisStage stage, auto work) {
                report(stage, 0, (int)names.size(), {});
                std::latch pending(names.size());
                for (const auto &name : names)
                    pool.addJob([&, name] {
                        auto finished = juce::ScopeGuard([&] { pending.count_down(); });
                        if (cancel()) return;
                        {
                            std::lock_guard lock(mutex);
                            status.current = name;
                        }
                        try {
                            work(name);
                        } catch (const std::exception &exception) {
                            std::lock_guard lock(mutex);
                            p = juce::Result::fail(String::fromUTF8(exception.what()));
                        }
                        std::lock_guard lock(mutex);
                        status.completed[stage] = ++status.finished;
                    });
                pending.wait();
            };
            run(measuring, [&](const String &name) {
                auto d = analyse(session.trackRoot.getChildFile(name), settings.cache, cancel);
                std::lock_guard lock(mutex);
                if (d.hasProperty("error")) {
                    if (!cancel()) session.unreadable[name] = d["error"].toString();
                } else measurements.emplace(name, std::move(d));
            });
            if (!cancel() && p.wasOk()) {
                std::erase_if(names, [&](const String &name) { return !measurements.count(name); });
                auto model = Yamnet::installed(settings);
                if (!model->layers.empty())
                    run(instruments, [&](const String &name) {
                        auto heard = soundAnalysis(session.trackRoot.getChildFile(name), settings.cache, *model, cancel);
                        std::lock_guard lock(mutex);
                        put(measurements.at(name), "heard", heard);
                    });
                else report(instruments, 0, (int)names.size(), {});
                if (!cancel() && p.wasOk()) {
                    try {
                        ItemProgress classified;
                        if (model->layers.empty())
                            classified = [&](int done, int total, const String &name) { report(instruments, done, total, name); };
                        result = review(session, measurements, settings.aliases, state, classified);
                        report(instruments, (int)names.size(), (int)names.size(), {});
                        analyseMusic(session, result, settings, state, cancel, false, report);
                    } catch (const std::exception &exception) {
                        p = juce::Result::fail(String::fromUTF8(exception.what()));
                    }
                }
            }
        }
        std::lock_guard lock(mutex);
        status.seconds[status.step] += (juce::Time::getMillisecondCounterHiRes() - since) / 1000;
        status.error = p.getErrorMessage();
        status.cancelled = cancel();
        status.done = true;
    });
}
void AnalysisJob::cancel() {
    std::lock_guard lock(mutex);
    if (status.canCancel()) stopping = true;
}
AnalysisJob::~AnalysisJob() {
    cancel();
    if (worker.joinable()) worker.join();
}
Progress AnalysisJob::progress() const {
    std::lock_guard lock(mutex);
    auto p = status;
    if (!p.done) p.seconds[p.step] += (juce::Time::getMillisecondCounterHiRes() - since) / 1000;
    return p;
}
} // namespace qianzou
